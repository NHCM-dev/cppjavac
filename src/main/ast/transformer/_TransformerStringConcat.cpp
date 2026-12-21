//
// Created by NHCM on 2026/12/18.
//

#include "ASTTransformer.h"
#include "main/core/def/GeneratedNames.h"
#include "TypedLoweringWalker.h"

namespace javac
{
    class StringLoweringWalker : public TypedLoweringWalker
    {
    public:
        explicit StringLoweringWalker(semantic::SemanticResult& semantics, semantic::SymbolId concatMethod)
        : TypedLoweringWalker(semantics), concatMethod(concatMethod)
        {}

    protected:
        semantic::SymbolId concatMethod;

        ast::ArithmeticExpr* stringAdd(ast::Expr* expr) const;

        void collectPartSlots(uptr<ast::Expr>& expr, std::vector<uptr<ast::Expr>*>& slots,
            std::vector<const ast::Expr*>& additions);

        void expression(uptr<ast::Expr>& expr) override;

        // Parts are in evaluation order and retain their semantic bindings.
        // Move them into the replacement on success. Leave them intact when returning nullptr.
        uptr<ast::Expr> buildConcat(std::vector<uptr<ast::Expr>>& parts, TypeId stringType);
        uptr<ast::NameExpr> className(semantic::SymbolId id);
        uptr<ast::Expr> convertPart(uptr<ast::Expr> part, TypeId stringType);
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
        if (!stringAdd(expr.get()))
        {
            LoweringWalker::expression(expr);
            return;
        }

        const auto info = semantics.requireExpression(*expr);
        if (info.constantValue)
        {
            auto literal = makeUniq<ast::StringExpr>();
            literal->value = std::get<ustr>(*info.constantValue);
            literal->range = expr->range;
            discardConstant(expr.get());
            semantics.expressions.emplace(literal.get(), info);
            expr = smove(literal);
            return;
        }

        std::vector<uptr<ast::Expr>*> slots;
        std::vector<const ast::Expr*> additions;
        collectPartSlots(expr, slots, additions);

        std::vector<uptr<ast::Expr>> parts;
        parts.reserve(slots.size());
        for (auto* slot : slots)
        {
            expression(*slot);
            parts.push_back(smove(*slot));
        }

        auto replacement = buildConcat(parts, info.type);
        if (!replacement)
        {
            for (std::size_t i = 0; i < slots.size(); ++i)
                *slots[i] = smove(parts[i]);
            return;
        }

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

    ast::CompilationUnit generateStrConcatClass()
    {
        ast::CompilationUnit compilationUnit;
        ast::PackageDecl packageDecl;
        packageDecl.name = generated::STRING_CONCAT_PACKAGE;
        compilationUnit.packageDecl = smove(packageDecl);
        compilationUnit.unitType = ast::CompilationUnitType::Ordinary;

        uptr<ast::ClassDecl> classDecl = makeUniq<ast::ClassDecl>();
        classDecl->name = generated::STRING_CONCAT_CLASS;
        ast::ModifierFlag publicFlag;
        publicFlag.flagType = FlagType::Public;
        ast::ModifierFlag finalFlag;
        finalFlag.flagType = FlagType::Final;
        classDecl->modifiers.push_back(smove(publicFlag));
        classDecl->modifiers.push_back(smove(finalFlag));

        const auto exactTypeNode = [&](std::initializer_list<ustr> strs)
        {
            ast::TypeNode node;
            node.objectType = ast::ObjectType::Class;
            for (const auto& name : strs)
            {
                ast::TypeNamePart part;
                part.name = name;
                node.nameParts.push_back(std::move(part));
            }
            return node;
        };
        const auto primitiveTypeNode = [&](PrimitiveType type)
        {
            ast::TypeNode node;
            node.objectType = ast::ObjectType::Primitive;
            node.primitiveType = type;
            return node;
        };
        const auto arrayTypeNode = [&](ast::TypeNode type)
        {
            ast::TypeNode node;
            node.objectType = ast::ObjectType::Array;
            node.elementType = makeUniq<ast::TypeNode>(smove(type));
            node.dimensions.emplace_back();
            return node;
        };

        const auto nameExpr = [&](ustr name)
        {
            uptr<ast::NameExpr> expr = makeUniq<ast::NameExpr>();
            expr->name = name;
            return smove(expr);
        };
        const auto callExactExpr = [&](std::initializer_list<ustr> qualifiers,
                               const ustr& methodName,
                               std::vector<uptr<ast::Expr>> arguments = {}) -> uptr<ast::CallExpr>
        {
            auto expr = makeUniq<ast::CallExpr>();
            expr->arguments = smove(arguments);

            if (qualifiers.size() == 0)
            {
                expr->callee = nameExpr(methodName);
                return expr;
            }

            auto qualifier = qualifiers.begin();
            uptr<ast::Expr> receiver = nameExpr(*qualifier);
            for (++qualifier; qualifier != qualifiers.end(); ++qualifier)
            {
                auto member = makeUniq<ast::MemberAccessExpr>();
                member->receiver = smove(receiver);
                member->name = *qualifier;
                receiver = smove(member);
            }

            auto callee = makeUniq<ast::MemberAccessExpr>();
            callee->receiver = smove(receiver);
            callee->name = methodName;
            expr->callee = smove(callee);
            return expr;
        };
        const auto compareExpr = [&](ast::CompareOp op, uptr<ast::Expr> left, uptr<ast::Expr> right)
        {
            uptr<ast::CompareExpr> compareExpr = makeUniq<ast::CompareExpr>();
            compareExpr->op = op;
            compareExpr->left = smove(left);
            compareExpr->right = smove(right);
            return compareExpr;
        };
        const auto intVarDecl = [&](const ustr& name, jint val)
        {
            ast::VariableDecl decl;

            decl.type = primitiveTypeNode(PrimitiveType::Int);
            ast::VariableDeclarator declarator;
            declarator.name = name;
            ast::IntExpr zero;
            zero.value = val;
            declarator.initializer = makeUniq<ast::IntExpr>(smove(zero));
            decl.declarators.push_back(smove(declarator));

            return decl;
        };
        const auto assignExpr = [&](uptr<ast::Expr> left, uptr<ast::Expr> right)
        {
            uptr<ast::AssignExpr> e = makeUniq<ast::AssignExpr>();
            e->op = ast::AssignOp::Assign;
            e->left = smove(left);
            e->right = smove(right);
            return e;
        };

        ast::MethodDecl methodDecl;
        methodDecl.name = generated::STRING_CONCAT_METHOD;
        publicFlag = {};
        publicFlag.flagType = FlagType::Public;
        ast::ModifierFlag staticFlag;
        staticFlag.flagType = FlagType::Static;
        methodDecl.modifiers.push_back(smove(publicFlag));
        methodDecl.modifiers.push_back(smove(staticFlag));

        uptr<ast::ParameterDecl> parameterDecl = makeUniq<ast::ParameterDecl>();
        parameterDecl->type = exactTypeNode({u"java", u"lang", u"String"});
        parameterDecl->varargs = ast::ArrayDimension{};
        parameterDecl->name = generated::STRING_CONCAT_INPUT;
        methodDecl.parameters.push_back(std::move(parameterDecl));

        methodDecl.returnType = exactTypeNode({u"java", u"lang", u"String"});

        uptr<ast::BlockStatement> methodBody = makeUniq<ast::BlockStatement>();

        uptr<ast::VariableDecl> lengthDecl = makeUniq<ast::VariableDecl>(intVarDecl(generated::LENGTH, 0));
        uptr<ast::DeclStatement> lengthStmt = makeUniq<ast::DeclStatement>();
        lengthStmt->declaration = smove(lengthDecl);
        methodBody->statements.push_back(smove(lengthStmt));

        {
            uptr<ast::EnhancedForStatement> calcStrLengthFor = makeUniq<ast::EnhancedForStatement>();
            {
                calcStrLengthFor->iterableExpr = nameExpr(generated::STRING_CONCAT_INPUT);

                uptr<ast::VariableDecl> elementDecl = makeUniq<ast::VariableDecl>();
                elementDecl->type = exactTypeNode({u"java", u"lang", u"String"});
                ast::VariableDeclarator declarator;
                declarator.name = generated::STRING_CONCAT_ELEMENT;
                elementDecl->declarators.push_back(smove(declarator));
                calcStrLengthFor->variableDecl = smove(*elementDecl);
            }
            {
                uptr<ast::ExprStatement> assignStmt = makeUniq<ast::ExprStatement>();

                uptr<ast::ConditionalExpr> strLenGet = makeUniq<ast::ConditionalExpr>();
                strLenGet->condition = compareExpr(ast::CompareOp::Equal, nameExpr(generated::STRING_CONCAT_ELEMENT), makeUniq<ast::NullExpr>());
                uptr<ast::IntExpr> four = makeUniq<ast::IntExpr>();
                four->value = 4;
                strLenGet->whenTrue = smove(four);
                strLenGet->whenFalse = smove(callExactExpr({generated::STRING_CONCAT_ELEMENT}, u"length"));

                std::vector<uptr<ast::Expr>> args;
                args.push_back(nameExpr(generated::LENGTH));
                args.push_back(smove(strLenGet));

                uptr<ast::CallExpr> callMathAddExact = callExactExpr(
                    {u"java", u"lang", u"Math"}, u"addExact",
                    smove(args));

                assignStmt->expression = assignExpr(
                    nameExpr(generated::LENGTH), smove(callMathAddExact));

                uptr<ast::BlockStatement> block = makeUniq<ast::BlockStatement>();
                block->statements.push_back(smove(assignStmt));
                calcStrLengthFor->body = smove(block);
            }
            methodBody->statements.push_back(smove(calcStrLengthFor));
        }

        uptr<ast::VariableDecl> bufferDecl = makeUniq<ast::VariableDecl>();
        {
            bufferDecl->type = arrayTypeNode(primitiveTypeNode(PrimitiveType::Char));
            ast::VariableDeclarator declarator;
            declarator.name = generated::BUFFER;

            uptr<ast::NewArrayExpr> newArr = makeUniq<ast::NewArrayExpr>();
            newArr->elementType = primitiveTypeNode(PrimitiveType::Char);
            ast::ArrayDimensionExpr dimensionExpr;
            dimensionExpr.sizeExpr = nameExpr(generated::LENGTH);
            newArr->dimensions.push_back(smove(dimensionExpr));

            declarator.initializer = smove(newArr);
            bufferDecl->declarators.push_back(smove(declarator));
        }
        uptr<ast::DeclStatement> bufferStmt = makeUniq<ast::DeclStatement>();
        bufferStmt->declaration = smove(bufferDecl);
        methodBody->statements.push_back(smove(bufferStmt));

        uptr<ast::VariableDecl> offsetDecl = makeUniq<ast::VariableDecl>(intVarDecl(generated::OFFSET, 0));
        uptr<ast::DeclStatement> offsetStmt = makeUniq<ast::DeclStatement>();
        offsetStmt->declaration = smove(offsetDecl);
        methodBody->statements.push_back(smove(offsetStmt));

        uptr<ast::EnhancedForStatement> copyDataFor = makeUniq<ast::EnhancedForStatement>();
        uptr<ast::BlockStatement> copyDataForBlock = makeUniq<ast::BlockStatement>();
        {
            copyDataFor->iterableExpr = nameExpr(generated::STRING_CONCAT_INPUT);

            uptr<ast::VariableDecl> elementDecl = makeUniq<ast::VariableDecl>();
            elementDecl->type = exactTypeNode({u"java", u"lang", u"String"});
            ast::VariableDeclarator declarator;
            declarator.name = generated::STRING_CONCAT_ELEMENT;
            elementDecl->declarators.push_back(smove(declarator));
            copyDataFor->variableDecl = smove(*elementDecl);
        }
        {
            uptr<ast::IfStatement> ifElseStmt = makeUniq<ast::IfStatement>();
            ifElseStmt->condition = compareExpr(ast::CompareOp::Equal, nameExpr(generated::STRING_CONCAT_ELEMENT), makeUniq<ast::NullExpr>());

            uptr<ast::BlockStatement> thenBlock = makeUniq<ast::BlockStatement>();

            for (jchar ch : {u'n', u'u', u'l', u'l'})
            {
                uptr<ast::ExprStatement> assignStmt = makeUniq<ast::ExprStatement>();

                uptr<ast::ArrayAccessExpr> arrayAccess = makeUniq<ast::ArrayAccessExpr>();
                arrayAccess->arrayExpr = nameExpr(generated::BUFFER);

                uptr<ast::IncDecExpr> offsetpp = makeUniq<ast::IncDecExpr>();
                offsetpp->op = ast::IncDecOp::PlusPlus;
                offsetpp->isPostfix = true;
                offsetpp->operand = nameExpr(generated::OFFSET);
                arrayAccess->indexExpr = smove(offsetpp);

                uptr<ast::CharExpr> charExpr = makeUniq<ast::CharExpr>();
                charExpr->value = ch;

                assignStmt->expression = assignExpr(smove(arrayAccess), smove(charExpr));
                thenBlock->statements.push_back(smove(assignStmt));
            }
            ifElseStmt->thenBranch = smove(thenBlock);

            uptr<ast::BlockStatement> elseBlock = makeUniq<ast::BlockStatement>();

            uptr<ast::ForStatement> charAtFor = makeUniq<ast::ForStatement>();
            {
                {
                    ast::VariableDecl decl;
                    decl.type = primitiveTypeNode(PrimitiveType::Int);

                    ast::VariableDeclarator declaratorI;
                    declaratorI.name = generated::STRING_CONCAT_INDEX;
                    ast::IntExpr zero;
                    zero.value = 0;
                    declaratorI.initializer = makeUniq<ast::IntExpr>(smove(zero));
                    ast::VariableDeclarator declaratorLen;
                    declaratorLen.name = generated::STRING_CONCAT_ELEMENT_LENGTH;
                    declaratorLen.initializer = callExactExpr({generated::STRING_CONCAT_ELEMENT}, u"length");

                    decl.declarators.push_back(smove(declaratorI));
                    decl.declarators.push_back(smove(declaratorLen));

                    charAtFor->initializerDecl = smove(decl);
                }

                charAtFor->condition = compareExpr(ast::CompareOp::Less, nameExpr(generated::STRING_CONCAT_INDEX), nameExpr(generated::STRING_CONCAT_ELEMENT_LENGTH));

                uptr<ast::IncDecExpr> ipp = makeUniq<ast::IncDecExpr>();
                ipp->isPostfix = true;
                ipp->op = ast::IncDecOp::PlusPlus;
                ipp->operand = nameExpr(generated::STRING_CONCAT_INDEX);
                charAtFor->updateExprs.push_back(smove(ipp));
            }

            uptr<ast::BlockStatement> charAtForBlock = makeUniq<ast::BlockStatement>();
            {
                uptr<ast::ExprStatement> assignStmt = makeUniq<ast::ExprStatement>();

                uptr<ast::ArrayAccessExpr> arrayAccess = makeUniq<ast::ArrayAccessExpr>();
                arrayAccess->arrayExpr = nameExpr(generated::BUFFER);

                uptr<ast::IncDecExpr> offsetpp = makeUniq<ast::IncDecExpr>();
                offsetpp->op = ast::IncDecOp::PlusPlus;
                offsetpp->isPostfix = true;
                offsetpp->operand = nameExpr(generated::OFFSET);
                arrayAccess->indexExpr = smove(offsetpp);

                std::vector<uptr<ast::Expr>> args;
                args.push_back(nameExpr(generated::STRING_CONCAT_INDEX));
                uptr<ast::CallExpr> charAtCall = callExactExpr({generated::STRING_CONCAT_ELEMENT}, u"charAt", smove(args));

                assignStmt->expression = assignExpr(smove(arrayAccess), smove(charAtCall));
                charAtForBlock->statements.push_back(smove(assignStmt));
            }
            charAtFor->body = smove(charAtForBlock);
            elseBlock->statements.push_back(smove(charAtFor));
            ifElseStmt->elseBranch = smove(elseBlock);
            copyDataForBlock->statements.push_back(smove(ifElseStmt));
        }
        copyDataFor->body = smove(copyDataForBlock);
        methodBody->statements.push_back(smove(copyDataFor));

        uptr<ast::NewExpr> newStr = makeUniq<ast::NewExpr>();
        newStr->type = exactTypeNode({u"java", u"lang", u"String"});
        newStr->arguments.push_back(nameExpr(generated::BUFFER));

        uptr<ast::ReturnStatement> returnStmt = makeUniq<ast::ReturnStatement>();
        returnStmt->value = smove(newStr);
        methodBody->statements.push_back(smove(returnStmt));

        methodDecl.body = smove(methodBody);
        classDecl->members.push_back(makeUniq<ast::MethodDecl>(smove(methodDecl)));
        compilationUnit.decls.push_back(smove(classDecl));
        return compilationUnit;
    }

    uptr<ast::NameExpr> StringLoweringWalker::className(semantic::SymbolId id)
    {
        auto name = makeUniq<ast::NameExpr>();
        name->name = semantics.requireSymbol(id).name;
        semantics.references.emplace(name.get(), id);
        semantics.expressions.emplace(name.get(), semantic::ExpressionInfo{
            .type = internType(semantic::DeclaredType{.declaration = id})
        });
        return name;
    }

    uptr<ast::Expr> StringLoweringWalker::convertPart(uptr<ast::Expr> part, TypeId stringType)
    {
        const auto& type = semantics.requireType(semantics.requireExpressionType(*part));
        const auto string = std::get<semantic::DeclaredType>(semantics.requireType(stringType)).declaration;
        const auto* reference = std::get_if<semantic::DeclaredType>(&type);
        if (reference && reference->declaration == string)
            return part;

        const auto* primitive = std::get_if<PrimitiveType>(&type);
        opt<PrimitiveType> target;
        if (primitive)
            target = *primitive == PrimitiveType::Byte || *primitive == PrimitiveType::Short
                ? PrimitiveType::Int : *primitive;

        const auto& scope = semantics.requireScope(semantics.requireTypeSymbol(string).memberScope);
        for (const auto& entry : scope.methods.at(u"valueOf"))
        {
            const auto& method = semantics.requireExecutable(entry.symbol);
            if (method.parameters.size() != 1)
                continue;
            const auto parameter = semantics.requireParameter(method, 0).type;
            const auto& parameterType = semantics.requireType(parameter);
            if (target)
            {
                const auto* kind = std::get_if<PrimitiveType>(&parameterType);
                if (!kind || *kind != *target)
                    continue;
                if (*primitive != *target)
                {
                    auto conversion = makeUniq<ast::ConversionExpr>();
                    conversion->kind = ast::ConversionKind::Primitive;
                    conversion->range = part->range;
                    conversion->value = smove(part);
                    semantics.expressions.emplace(conversion.get(), semantic::ExpressionInfo{
                        .type = parameter, .targetType = parameter
                    });
                    part = smove(conversion);
                }
            } else
            {
                const auto* object = std::get_if<semantic::DeclaredType>(&parameterType);
                if (!object || semantics.requireTypeSymbol(object->declaration).canonicalName != JAVA_LANG_OBJECT)
                    continue;
            }

            auto valueOf = call(semantic::InvocationInfo{
                .target = entry.symbol, .receiverType = stringType,
                .signature = {.parameterTypes = {parameter}, .returnType = stringType}
            }, className(string), stringType);
            valueOf->range = part->range;
            valueOf->arguments.push_back(smove(part));
            return valueOf;
        }
        throw std::logic_error("Missing String.valueOf overload for concatenation");
    }

    uptr<ast::Expr> StringLoweringWalker::buildConcat(std::vector<uptr<ast::Expr>>& parts, TypeId stringType)
    {
        if (concatMethod == semantic::SymbolId::Invalid)
            throw std::logic_error("Missing generated string concatenation method");

        const auto& executable = semantics.requireExecutable(concatMethod);
        const auto arrayType = semantics.requireParameter(executable, 0).type;
        const auto owner = semantics.requireSymbol(concatMethod).owner;
        auto receiver = className(owner);
        const auto receiverType = semantics.requireExpressionType(*receiver);
        auto concat = call(semantic::InvocationInfo{
            .target = concatMethod, .receiverType = receiverType,
            .signature = {.parameterTypes = {arrayType}, .returnType = stringType}
        }, smove(receiver), stringType);

        auto array = makeUniq<ast::NewArrayExpr>();
        array->elementType.nameParts.emplace_back().name = u"java";
        array->elementType.nameParts.emplace_back().name = u"lang";
        array->elementType.nameParts.emplace_back().name = u"String";
        semantics.writtenTypes.emplace(&array->elementType, stringType);
        array->dimensions.emplace_back();
        array->initializer = makeUniq<ast::ArrayInitializerExpr>();
        for (auto& part : parts)
            array->initializer->elements.push_back(convertPart(smove(part), stringType));

        const semantic::ExpressionInfo arrayInfo{.type = arrayType, .targetType = arrayType};
        semantics.expressions.emplace(array->initializer.get(), arrayInfo);
        semantics.expressions.emplace(array.get(), arrayInfo);
        concat->arguments.push_back(smove(array));
        return concat;
    }

    void ASTTransformer::stringConcat(ast::ParserResult& parserResult)
    {
        auto method = semantic::SymbolId::Invalid;
        for (const auto& [id, unit] : semantics.sourceUnits)
        {
            if (unit.tree == &parserResult.compilationUnit)
            {
                if (const auto binding = semantics.stringConcatMethods.find(unit.module);
                    binding != semantics.stringConcatMethods.end())
                    method = binding->second;
                break;
            }
        }
        StringLoweringWalker(semantics, method).walk(parserResult.compilationUnit);
    }
}
