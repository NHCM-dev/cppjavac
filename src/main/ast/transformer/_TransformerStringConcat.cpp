//
// Created by NHCM on 2026/12/18.
//

#include "ASTTransformer.h"
#include "TypedLoweringWalker.h"

namespace javac
{
    class StringLoweringWalker : public TypedLoweringWalker
    {
    public:
        StringLoweringWalker(semantic::SemanticResult& semantics, semantic::SymbolId builderClass, bool combine)
        : TypedLoweringWalker(semantics), builderClass(builderClass), combine(combine)
        {}

    protected:
        semantic::SymbolId builderClass;
        bool combine;

        ast::ArithmeticExpr* stringAdd(ast::Expr* expr) const;

        void collectPartSlots(uptr<ast::Expr>& expr, std::vector<uptr<ast::Expr>*>& slots,
            std::vector<const ast::Expr*>& additions);

        void expression(uptr<ast::Expr>& expr) override;

        uptr<ast::Expr> buildConcat(std::vector<uptr<ast::Expr>>& parts, TypeId stringType);
        semantic::InvocationInfo appendMethod(TypeId type, TypeId stringType, TypeId builderType);
    };

    ast::ArithmeticExpr* StringLoweringWalker::stringAdd(ast::Expr* expr) const
    {
        auto* add = dynamic_cast<ast::ArithmeticExpr*>(expr);
        if (!add || add->op != ast::ArithmeticOp::Add)
            return nullptr;

        const auto* info = semantics.findExpression(*add);
        const auto* type = info ? semantics.findType(info->type) : nullptr;
        const auto* declared = type ? std::get_if<semantic::DeclaredType>(type) : nullptr;
        if (declared && semantics.requireTypeSymbol(declared->declaration).canonicalName == JAVA_LANG_STRING)
        {
            return add;
        }
        return nullptr;
    }

    void StringLoweringWalker::collectPartSlots(uptr<ast::Expr>& expr, std::vector<uptr<ast::Expr>*>& slots,
        std::vector<const ast::Expr*>& additions)
    {
        auto* add = stringAdd(expr.get());
        const auto* info = add ? semantics.findExpression(*add) : nullptr;
        if (add && !(info && info->constantValue))
        {
            additions.push_back(add);
            collectPartSlots(add->left, slots, additions);
            slots.push_back(&add->right);
        } else
        {
            slots.push_back(&expr);
        }
    }

    void StringLoweringWalker::expression(uptr<ast::Expr>& expr)
    {
        auto* add = stringAdd(expr.get());
        if (!add)
        {
            LoweringWalker::expression(expr);
            return;
        }

        const auto info = semantics.requireExpression(*expr);
        std::vector<uptr<ast::Expr>*> slots;
        std::vector<const ast::Expr*> additions;
        if (combine && !info.constantValue)
            collectPartSlots(expr, slots, additions);
        else
        {
            slots = {&add->left, &add->right};
            additions.push_back(add);
        }

        std::vector<uptr<ast::Expr>> parts;
        parts.reserve(slots.size());
        for (auto* slot : slots)
        {
            expression(*slot);
            parts.push_back(smove(*slot));
        }

        auto replacement = buildConcat(parts, info.type);
        // Java constant strings retain their identity even if the expression is evaluated at run time.
        if (info.constantValue)
            replacement = call(runtimeMethod(JAVA_LANG_STRING, u"intern", 0), smove(replacement), info.type);
        replacement->range = expr->range;
        semantics.expressions.insert_or_assign(replacement.get(), info);
        for (const auto* addition : additions)
        {
            semantics.expressions.erase(addition);
            semantics.references.erase(addition);
            semantics.lookupContexts.erase(addition);
        }
        expr = smove(replacement);
    }

    semantic::InvocationInfo StringLoweringWalker::appendMethod(TypeId type, TypeId stringType, TypeId builderType)
    {
        const auto& part = semantics.requireType(type);
        const auto* primitive = std::get_if<PrimitiveType>(&part);
        const auto* declared = std::get_if<semantic::DeclaredType>(&part);
        const auto string = std::get<semantic::DeclaredType>(semantics.requireType(stringType)).declaration;
        const auto kind = primitive ? (*primitive == PrimitiveType::Byte || *primitive == PrimitiveType::Short
            ? PrimitiveType::Int : *primitive) : PrimitiveType::Int;
        const auto& scope = semantics.requireScope(semantics.requireTypeSymbol(builderClass).memberScope);
        for (const auto& entry : scope.methods.at(u"append"))
        {
            const auto& method = semantics.requireExecutable(entry.symbol);
            const auto* returns = std::get_if<semantic::DeclaredType>(&semantics.requireType(method.returnType));
            if (method.parameters.size() != 1 || !returns || returns->declaration != builderClass)
                continue;
            const auto parameter = semantics.requireParameter(method, 0).type;
            const auto& record = semantics.requireType(parameter);
            if (primitive)
            {
                const auto* candidate = std::get_if<PrimitiveType>(&record);
                if (!candidate || *candidate != kind)
                    continue;
            }
            else
            {
                const auto* candidate = std::get_if<semantic::DeclaredType>(&record);
                // All other references (including char[] and CharSequence) use Object conversion.
                const bool isString = declared && declared->declaration == string;
                if (!candidate || (isString ? candidate->declaration != string
                    : semantics.requireTypeSymbol(candidate->declaration).canonicalName != JAVA_LANG_OBJECT))
                    continue;
            }
            return {.target = entry.symbol, .receiverType = builderType,
                .signature = {.parameterTypes = {parameter}, .returnType = builderType}};
        }
        throw std::logic_error("Missing StringBuilder.append overload");
    }

    uptr<ast::Expr> StringLoweringWalker::buildConcat(std::vector<uptr<ast::Expr>>& parts, TypeId stringType)
    {
        const auto builderType = internType(semantic::DeclaredType{.declaration = builderClass});
        const auto& builder = semantics.requireTypeSymbol(builderClass);
        const auto constructor = std::ranges::find_if(builder.constructors, [&](semantic::SymbolId id)
        {
            return semantics.requireExecutable(id).parameters.empty();
        });
        if (constructor == builder.constructors.end())
            throw std::logic_error("Missing StringBuilder constructor");

        auto creation = makeUniq<ast::NewExpr>();
        creation->type.objectType = ast::ObjectType::Class;
        for (const ustr_view part : {u"java", u"lang", u"StringBuilder"})
            creation->type.nameParts.emplace_back().name = part;
        semantics.writtenTypes.emplace(&creation->type, builderType);
        semantics.references.emplace(&creation->type, builderClass);
        semantics.invocations.emplace(creation.get(), semantic::InvocationInfo{
            .target = *constructor, .receiverType = builderType,
            .signature = {.returnType = semantics.requireExecutable(*constructor).returnType}
        });
        semantics.expressions.emplace(creation.get(), semantic::ExpressionInfo{.type = builderType});
        uptr<ast::Expr> chain = smove(creation);
        for (auto& part : parts)
        {
            const auto source = semantics.requireExpressionType(*part);
            auto invocation = appendMethod(source, stringType, builderType);
            const auto target = invocation.signature.parameterTypes.front();
            if (const auto* primitive = std::get_if<PrimitiveType>(&semantics.requireType(source));
                primitive && (*primitive == PrimitiveType::Byte || *primitive == PrimitiveType::Short))
            {
                auto conversion = makeUniq<ast::ConversionExpr>();
                conversion->kind = ast::ConversionKind::Primitive;
                conversion->range = part->range;
                conversion->value = smove(part);
                semantics.expressions.emplace(conversion.get(), semantic::ExpressionInfo{.type = target});
                part = smove(conversion);
            }
            auto append = call(smove(invocation), smove(chain), builderType);
            append->arguments.push_back(smove(part));
            chain = smove(append);
        }
        const auto& methods = semantics.requireScope(builder.memberScope).methods.at(u"toString");
        const auto toString = std::ranges::find_if(methods, [&](const auto& entry)
        {
            return semantics.requireExecutable(entry.symbol).parameters.empty();
        });
        if (toString == methods.end())
            throw std::logic_error("Missing StringBuilder.toString");
        return call(semantic::InvocationInfo{
            .target = toString->symbol, .receiverType = builderType, .signature = {.returnType = stringType}
        }, smove(chain), stringType);
    }

    void ASTTransformer::stringConcat(ast::ParserResult& parserResult)
    {
        for (const auto& [id, unit] : semantics.sourceUnits)
        {
            if (unit.tree != &parserResult.compilationUnit)
                continue;
            if (const auto builder = semantics.stringBuilders.find(unit.module); builder != semantics.stringBuilders.end())
                StringLoweringWalker(semantics, builder->second,
                    optimizations.contains(JavacOptimization::StringConcatenation)).walk(parserResult.compilationUnit);
            return;
        }
    }
}
