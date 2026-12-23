#include "ASTTransformer.h"
#include "TypedLoweringWalker.h"

namespace javac
{
    namespace
    {
        using semantic::SymbolId;
        using semantic::TypeId;

        class InlineArrays : public TypedLoweringWalker
        {
        public:
            explicit InlineArrays(semantic::SemanticResult& semantics) : TypedLoweringWalker(semantics) {}

        private:
            using ClassTemplates = transformer_detail::ClassTemplates;

            ClassTemplates* templates = nullptr;

            void declaration(ast::Decl& declaration) override
            {
                auto* type = dynamic_cast<ast::TypeDecl*>(&declaration);
                if (!type)
                    return LoweringWalker::declaration(declaration);

                ClassTemplates localTemplates{
                    .scope = semantics.requireTypeSymbol(semantics.requireDeclarationId(*type)).memberScope
                };
                auto* previous = std::exchange(templates,
                    dynamic_cast<ast::ClassDecl*>(type) || dynamic_cast<ast::EnumDecl*>(type) ? &localTemplates : nullptr);
                LoweringWalker::declaration(declaration);
                templates = previous;
                type->members.insert(type->members.begin(), std::make_move_iterator(localTemplates.fields.begin()),
                    std::make_move_iterator(localTemplates.fields.end()));
            }

            using ArrayShape = transformer_detail::ArrayShape;

            static const ast::ArrayInitializerExpr* initializer(const ast::Expr& expr)
            {
                if (const auto* array = dynamic_cast<const ast::NewArrayExpr*>(&expr))
                {
                    const auto& type = array->elementType;
                    if (!type.annotations.empty() || std::ranges::any_of(type.nameParts, [](const auto& part)
                    {
                        return !part.annotations.empty() || !part.typeArguments.empty();
                    }) || std::ranges::any_of(array->dimensions, [](const auto& dimension)
                    {
                        return !dimension.annotations.empty();
                    }))
                        return nullptr;
                    return array->initializer.get();
                }
                return dynamic_cast<const ast::ArrayInitializerExpr*>(&expr);
            }

            opt<ArrayShape> constantShape(const ast::Expr& expr)
            {
                const auto* list = initializer(expr);
                const auto* info = semantics.findExpression(expr);
                const auto* type = info ? semantics.findType(info->type) : nullptr;
                const auto* array = type ? std::get_if<semantic::ArrayType>(type) : nullptr;
                if (!list || !array)
                    return std::nullopt;
                const bool primitiveComponent =
                    std::holds_alternative<PrimitiveType>(semantics.requireType(array->component));
                ArrayShape shape{.type = info->type, .initializer = list};
                for (const auto& element : list->elements)
                {
                    auto child = constantShape(*element);
                    if (!child)
                    {
                        const auto* value = semantics.findExpression(*element);
                        if (!dynamic_cast<const ast::NullExpr*>(ast::unparenthesizedExpr(element.get()))
                            && (!value || !value->constantValue
                                || (!primitiveComponent && !std::holds_alternative<ustr>(*value->constantValue))))
                            return std::nullopt; // Boxing could introduce identity that a shallow copy would share.
                    }
                    shape.hasNestedArrays |= child.has_value();
                    shape.nested.push_back(smove(child));
                }
                return shape;
            }

            uptr<ast::NewArrayExpr> newArray(TypeId type, uptr<ast::ArrayInitializerExpr> initializer)
            {
                auto array = makeUniq<ast::NewArrayExpr>();
                auto base = type;
                while (const auto* dimension = std::get_if<semantic::ArrayType>(&semantics.requireType(base)))
                {
                    array->dimensions.emplace_back();
                    base = dimension->component;
                }
                array->elementType.objectType = ast::ObjectType::Inferred;
                semantics.writtenTypes.emplace(&array->elementType, base);
                array->initializer = smove(initializer);
                semantics.expressions.emplace(array.get(), semantic::ExpressionInfo{.type = type});
                return array;
            }

            uptr<ast::ArrayInitializerExpr> listFor(TypeId type)
            {
                auto result = makeUniq<ast::ArrayInitializerExpr>();
                semantics.expressions.emplace(result.get(), semantic::ExpressionInfo{.type = type});
                return result;
            }

            uptr<ast::NewArrayExpr> buildTemplate(const ArrayShape& shape)
            {
                auto list = listFor(shape.type);
                for (std::size_t i = 0; i < shape.nested.size(); ++i)
                {
                    if (shape.nested[i])
                    {
                        list->elements.push_back(buildTemplate(*shape.nested[i]));
                        continue;
                    }
                    const auto info = semantics.requireExpression(*shape.initializer->elements[i]);
                    auto value = info.constantValue ? constantLiteral(*info.constantValue)
                        : uptr<ast::Expr>(makeUniq<ast::NullExpr>());
                    semantics.expressions.emplace(value.get(), info);
                    list->elements.push_back(smove(value));
                }
                return newArray(shape.type, smove(list));
            }

            SymbolId addTemplate(const ArrayShape& shape)
            {
                auto field = makeUniq<ast::FieldDecl>();
                const std::vector flags{FlagType::Private, FlagType::Static, FlagType::Final};
                for (const auto flag : flags)
                    field->modifiers.emplace_back().flagType = flag;
                field->type.objectType = ast::ObjectType::Inferred;
                semantics.writtenTypes.emplace(&field->type, shape.type);
                auto& variable = field->declarators.emplace_back();
                const auto suffix = std::to_string(templates->fields.size());
                variable.name = u"cppjavac-array-" + ustr(suffix.begin(), suffix.end());
                variable.initializer = buildTemplate(shape);
                const auto id = bindVariable(variable, templates->scope, variable.name,
                    semantic::VariableSymbol{.kind = semantic::VariableKind::Field, .type = shape.type}, flags);
                templates->fields.push_back(smove(field));
                return id;
            }

            // An Object-valued element can contain an array whose actual type is narrower.
            using TemplatePath = std::vector<std::pair<std::size_t, TypeId>>;

            uptr<ast::Expr> templateAt(SymbolId field, const TemplatePath& indices)
            {
                auto name = makeUniq<ast::NameExpr>();
                name->name = semantics.requireSymbol(field).name;
                auto type = semantics.requireVariable(field).type;
                semantics.references.emplace(name.get(), field);
                semantics.expressions.emplace(name.get(), semantic::ExpressionInfo{.type = type});
                uptr<ast::Expr> receiver = smove(name);
                for (const auto& [index, actual] : indices)
                {
                    type = std::get<semantic::ArrayType>(semantics.requireType(type)).component;
                    auto literal = makeUniq<ast::IntExpr>();
                    literal->value = static_cast<jint>(index);
                    semantics.expressions.emplace(literal.get(),
                        semantic::ExpressionInfo{.type = internType(PrimitiveType::Int), .constantValue = literal->value});
                    auto element = makeUniq<ast::ArrayAccessExpr>();
                    element->arrayExpr = smove(receiver);
                    element->indexExpr = smove(literal);
                    semantics.expressions.emplace(element.get(), semantic::ExpressionInfo{.type = type});
                    receiver = smove(element);
                    if (actual != TypeId::Invalid && actual != type)
                    {
                        auto cast = makeUniq<ast::ConversionExpr>();
                        cast->kind = ast::ConversionKind::CheckCast;
                        cast->value = smove(receiver);
                        type = actual;
                        semantics.expressions.emplace(cast.get(), semantic::ExpressionInfo{.type = type});
                        receiver = smove(cast);
                    }
                }
                return receiver;
            }

            uptr<ast::Expr> copyTemplate(const ArrayShape& shape, SymbolId field, TemplatePath& indices)
            {
                if (shape.hasNestedArrays)
                {
                    // Clone each row separately, preserving both ragged shape and array identity.
                    auto outer = listFor(shape.type);
                    for (std::size_t i = 0; i < shape.nested.size(); ++i)
                    {
                        indices.emplace_back(i, shape.nested[i] ? shape.nested[i]->type : TypeId::Invalid);
                        if (shape.nested[i])
                            outer->elements.push_back(copyTemplate(*shape.nested[i], field, indices));
                        else
                            outer->elements.push_back(templateAt(field, indices));
                        indices.pop_back();
                    }
                    return newArray(shape.type, smove(outer));
                }

                auto source = templateAt(field, indices);
                auto invocation = runtimeMethod(JAVA_LANG_OBJECT, u"clone", 0);
                invocation.receiverType = semantics.requireExpressionType(*source);
                const auto returned = invocation.signature.returnType;
                auto copy = makeUniq<ast::ConversionExpr>();
                copy->kind = ast::ConversionKind::CheckCast;
                copy->value = call(smove(invocation), smove(source), returned);
                semantics.expressions.emplace(copy.get(), semantic::ExpressionInfo{.type = shape.type});
                return copy;
            }

            void expression(uptr<ast::Expr>& expr) override
            {
                if (!expr)
                    return;
                if (templates && expr->range)
                {
                    if (const auto shape = constantShape(*expr))
                    {
                        const auto field = addTemplate(*shape);
                        TemplatePath indices;
                        auto replacement = copyTemplate(*shape, field, indices);
                        replacement->range = expr->range;
                        discardConstant(expr.get());
                        expr = smove(replacement);
                        return;
                    }
                }
                LoweringWalker::expression(expr);
                if (auto* array = dynamic_cast<ast::ArrayInitializerExpr*>(expr.get()); array && array->implicitCreation)
                {
                    const auto type = semantics.requireExpressionType(*array);
                    auto initializer = uptr<ast::ArrayInitializerExpr>(static_cast<ast::ArrayInitializerExpr*>(expr.release()));
                    const auto range = initializer->range;
                    auto creation = newArray(type, smove(initializer));
                    creation->range = range;
                    expr = smove(creation);
                }
            }
        };
    }

    void ASTTransformer::inlineArrays(ast::ParserResult& parserResult)
    {
        InlineArrays(semantics).walk(parserResult.compilationUnit);
    }
}
