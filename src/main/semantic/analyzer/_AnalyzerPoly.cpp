#include "SemanticAnalyzer.h"

#include <algorithm>
#include <tuple>

namespace javac::semantic
{
    static bool isLambdaStatementExpression(const ast::Expr* input)
    {
        return dynamic_cast<const ast::AssignExpr*>(input) || dynamic_cast<const ast::IncDecExpr*>(input)
            || dynamic_cast<const ast::CallExpr*>(input) || dynamic_cast<const ast::NewExpr*>(input);
    }

    static std::pair<bool, bool> lambdaReturns(const ast::Statement* input)
    {
        if (const auto* statement = dynamic_cast<const ast::ReturnStatement*>(input))
        {
            return {statement->value != nullptr, statement->value == nullptr};
        }
        const auto join = [](std::pair<bool, bool> left, std::pair<bool, bool> right)
        {
            return std::pair{left.first || right.first, left.second || right.second};
        };
        if (const auto* block = dynamic_cast<const ast::BlockStatement*>(input))
        {
            std::pair<bool, bool> returns{};
            for (const auto& statement : block->statements)
            {
                returns = join(returns, lambdaReturns(statement.get()));
            }
            return returns;
        }
        if (const auto* branch = dynamic_cast<const ast::IfStatement*>(input))
        {
            return join(lambdaReturns(branch->thenBranch.get()), lambdaReturns(branch->elseBranch.get()));
        }
        if (const auto* loop = dynamic_cast<const ast::WhileStatement*>(input))
        {
            return lambdaReturns(loop->body.get());
        }
        if (const auto* loop = dynamic_cast<const ast::ForStatement*>(input))
        {
            return lambdaReturns(loop->body.get());
        }
        if (const auto* loop = dynamic_cast<const ast::DoWhileStatement*>(input))
        {
            return lambdaReturns(loop->body.get());
        }
        if (const auto* loop = dynamic_cast<const ast::EnhancedForStatement*>(input))
        {
            return lambdaReturns(loop->body.get());
        }
        if (const auto* labeled = dynamic_cast<const ast::LabeledStatement*>(input))
        {
            return lambdaReturns(labeled->statement.get());
        }
        if (const auto* synchronized = dynamic_cast<const ast::SynchronizedStatement*>(input))
        {
            return lambdaReturns(synchronized->body.get());
        }
        if (const auto* attempt = dynamic_cast<const ast::TryStatement*>(input))
        {
            auto returns = join(lambdaReturns(attempt->tryBlock.get()), lambdaReturns(attempt->finallyBlock.get()));
            for (const auto& item : attempt->catches)
            {
                returns = join(returns, lambdaReturns(item.body.get()));
            }
            return returns;
        }
        return {};
    }

    const ast::Expr* SemanticAnalyzer::polyArgument(const ast::Expr* input)
    {
        input = ast::unparenthesizedExpr(input);
        if (dynamic_cast<const ast::LambdaExpr*>(input) || dynamic_cast<const ast::MethodRefExpr*>(input))
        {
            return input;
        }
        return nullptr;
    }

    opt<PrimitiveType> SemanticAnalyzer::conditionalPrimitive(TypeId type)
    {
        const TypeRecord& record = queryType(type);
        if (const PrimitiveType* primitive = std::get_if<PrimitiveType>(&record))
        {
            return *primitive;
        }
        if (const DeclaredType* declared = std::get_if<DeclaredType>(&record))
        {
            return unboxedPrimitiveType(queryAsTypeSymbol(declared->declaration).canonicalName);
        }
        return std::nullopt;
    }

    static bool isPrimitiveConditional(opt<PrimitiveType> left, opt<PrimitiveType> right)
    {
        return left && right && (*left == PrimitiveType::Boolean) == (*right == PrimitiveType::Boolean);
    }

    TypeId SemanticAnalyzer::standaloneConditionalType(const ast::ConditionalExpr& input,
        const ExpressionProbe& left, const ExpressionProbe& right, SourceUnitId sourceUnitId, ScopeId scopeId)
    {
        if (left.type == TypeId::Invalid || right.type == TypeId::Invalid
            || left.type == typeVoid() || right.type == typeVoid())
        {
            return TypeId::Invalid;
        }
        if (sameInvocationType(left.type, right.type))
        {
            return left.type;
        }
        if (isPrimitiveConditional(left.primitive, right.primitive))
        {
            const PrimitiveType first = *left.primitive;
            const PrimitiveType second = *right.primitive;
            if (first == second)
            {
                return typePrimitive(first);
            }
            if ((first == PrimitiveType::Byte && second == PrimitiveType::Short)
                || (first == PrimitiveType::Short && second == PrimitiveType::Byte))
            {
                return typePrimitive(PrimitiveType::Short);
            }

            const auto fitsSmallPrimitive = [&](const ast::Expr& expression, TypeId from, PrimitiveType to)
            {
                if (from != typeInt() || (to != PrimitiveType::Byte && to != PrimitiveType::Short
                    && to != PrimitiveType::Char))
                {
                    return false;
                }
                return canAssign(expression, from, typePrimitive(to), sourceUnitId, scopeId);
            };
            if (fitsSmallPrimitive(*input.whenTrue, left.type, second))
            {
                return typePrimitive(second);
            }
            if (fitsSmallPrimitive(*input.whenFalse, right.type, first))
            {
                return typePrimitive(first);
            }
            return typePrimitive(std::max({first, second, PrimitiveType::Int}));
        }

        const auto box = [&](TypeId type)
        {
            if (const PrimitiveType* primitive = std::get_if<PrimitiveType>(&queryType(type)))
            {
                const SymbolId boxed = resolveTypeSymbol(boxedPrimitiveName(*primitive), sourceUnitId);
                if (boxed == SymbolId::Invalid)
                {
                    return TypeId::Invalid;
                }
                return addType(DeclaredType{.declaration = boxed});
            }
            return type;
        };
        const TypeId first = box(left.type);
        const TypeId second = box(right.type);
        if (first == TypeId::Invalid || second == TypeId::Invalid)
        {
            return TypeId::Invalid;
        }
        return commonReferenceType(first, second);
    }

    SemanticAnalyzer::ExpressionProbe SemanticAnalyzer::probeExpression(const ast::Expr* input,
        SourceUnitId sourceUnitId, ScopeId scopeId, TypeId expected, bool loose)
    {
        input = ast::unparenthesizedExpr(input);
        if (const ast::CallExpr* call = dynamic_cast<const ast::CallExpr*>(input))
        {
            const InvocationProbe probe = probeInvocation(*call, sourceUnitId, scopeId, expected);
            ExpressionProbe expression{
                .type = probe.invocation.signature.returnType,
                .defaultedTypeArguments = probe.defaultedTypeArguments
            };
            if (const SymbolId* method = std::get_if<SymbolId>(&probe.invocation.target);
                method && *method != SymbolId::Invalid)
            {
                expression.primitive = conditionalPrimitive(queryAsExecutableSymbol(*method).returnType);
            }
            return expression;
        }
        if (const ast::ConditionalExpr* conditional = dynamic_cast<const ast::ConditionalExpr*>(input))
        {
            const ExpressionProbe condition = probeExpression(conditional->condition.get(), sourceUnitId, scopeId);
            if (!canInvokeWith(condition.type, typeBoolean(), true))
            {
                return {};
            }

            const ExpressionProbe left = probeExpression(conditional->whenTrue.get(), sourceUnitId, scopeId);
            const ExpressionProbe right = probeExpression(conditional->whenFalse.get(), sourceUnitId, scopeId);
            const bool primitive = isPrimitiveConditional(left.primitive, right.primitive);
            if (expected != TypeId::Invalid && !primitive)
            {
                const ExpressionProbe whenTrue = probeExpression(conditional->whenTrue.get(), sourceUnitId, scopeId,
                                                                  expected, loose);
                const ExpressionProbe whenFalse = probeExpression(conditional->whenFalse.get(), sourceUnitId, scopeId,
                                                                   expected, loose);
                if (whenTrue.type != typeVoid() && whenFalse.type != typeVoid()
                    && canInvokeWith(whenTrue.type, expected, loose) && canInvokeWith(whenFalse.type, expected, loose))
                {
                    return {.type = expected};
                }
                return {};
            }

            const TypeId type = standaloneConditionalType(*conditional, left, right, sourceUnitId, scopeId);
            ExpressionProbe expression{
                .type = type,
                .defaultedTypeArguments = left.defaultedTypeArguments || right.defaultedTypeArguments
            };
            if (primitive)
            {
                expression.primitive = conditionalPrimitive(type);
            }
            return expression;
        }
        if (const ast::Expr* poly = polyArgument(input))
        {
            if (expected != TypeId::Invalid && isPotentiallyCompatible(*poly, expected, sourceUnitId, scopeId))
            {
                return {.type = expected};
            }
            return {};
        }

        const std::size_t errorsBefore = result.errors.size();
        const TypeId type = analyzeExpression(input, sourceUnitId, scopeId);
        if (result.errors.size() != errorsBefore)
        {
            result.errors.erase(result.errors.begin() + errorsBefore, result.errors.end());
            return {};
        }
        return {.type = type, .primitive = conditionalPrimitive(type)};
    }

    TypeId SemanticAnalyzer::analyzeConditional(const ast::ConditionalExpr& input, TypeId expected,
                                                 SourceUnitId sourceUnitId, ScopeId scopeId)
    {
        analyzeCondition(input.condition.get(), sourceUnitId, scopeId);
        ExpressionProbe left = probeExpression(input.whenTrue.get(), sourceUnitId, scopeId);
        ExpressionProbe right = probeExpression(input.whenFalse.get(), sourceUnitId, scopeId);
        if (expected != TypeId::Invalid && !isPrimitiveConditional(left.primitive, right.primitive))
        {
            const std::size_t errorsBefore = result.errors.size();
            const TypeId whenTrue = analyzeInitializer(input.whenTrue.get(), expected, sourceUnitId, scopeId);
            const TypeId whenFalse = analyzeInitializer(input.whenFalse.get(), expected, sourceUnitId, scopeId);
            if (whenTrue != TypeId::Invalid && whenFalse != TypeId::Invalid && result.errors.size() == errorsBefore)
            {
                return expected;
            }
            return TypeId::Invalid;
        }

        left.type = analyzeExpression(input.whenTrue.get(), sourceUnitId, scopeId);
        right.type = analyzeExpression(input.whenFalse.get(), sourceUnitId, scopeId);
        return standaloneConditionalType(input, left, right, sourceUnitId, scopeId);
    }

    TypeId SemanticAnalyzer::lambdaResultHint(const ast::LambdaExpr& input,
        const ExecutableSignature& signature, SourceUnitId unit, ScopeId scopeId)
    {
        const ast::Expr* value = input.exprBody.get();
        while (const auto* paren = dynamic_cast<const ast::ParenExpr*>(value))
        {
            value = paren->expression.get();
        }
        if (const auto* name = dynamic_cast<const ast::NameExpr*>(value))
        {
            for (std::size_t i = 0; i < std::min(input.parameters.size(), signature.parameterTypes.size()); ++i)
            {
                if (input.parameters[i]->name == name->name)
                {
                    return signature.parameterTypes[i];
                }
            }
        }
        if (dynamic_cast<const ast::IntExpr*>(value))
        {
            return typeInt();
        }
        if (dynamic_cast<const ast::LongExpr*>(value))
        {
            return typeLong();
        }
        if (dynamic_cast<const ast::FloatExpr*>(value))
        {
            return typeFloat();
        }
        if (dynamic_cast<const ast::DoubleExpr*>(value))
        {
            return typeDouble();
        }
        if (dynamic_cast<const ast::CharExpr*>(value))
        {
            return typeChar();
        }
        if (dynamic_cast<const ast::BooleanExpr*>(value))
        {
            return typeBoolean();
        }
        if (dynamic_cast<const ast::StringExpr*>(value))
        {
            const SymbolId string = resolveTypeSymbol(JAVA_LANG_STRING, unit);
            if (string != SymbolId::Invalid)
            {
                return addType(DeclaredType{.declaration = string});
            }
        }
        if (dynamic_cast<const ast::NullExpr*>(value))
        {
            return addType(SpecialType::Null);
        }
        if (const ast::CallExpr* call = dynamic_cast<const ast::CallExpr*>(value);
            call && scopeId != ScopeId::Invalid && input.parameters.empty())
        {
            return probeInvocation(*call, unit, scopeId).invocation.signature.returnType;
        }
        return TypeId::Invalid;
    }

    bool SemanticAnalyzer::isPotentiallyCompatible(const ast::Expr& input, TypeId target,
        SourceUnitId sourceUnitId, ScopeId scopeId)
    {
        const opt<ExecutableSignature> signature = functionalSignature(target);
        if (!signature)
        {
            return false;
        }
        if (const auto* reference = dynamic_cast<const ast::MethodRefExpr*>(&input))
        {
            const ReferenceShape shape =
                referenceShape(*reference, signature->parameterTypes.size(), sourceUnitId, scopeId);
            return shape == ReferenceShape::Inexact
                || (shape == ReferenceShape::Exact
                    && analyzeMethodReference(*reference, target, sourceUnitId, scopeId, false) != TypeId::Invalid);
        }
        const auto* lambda = dynamic_cast<const ast::LambdaExpr*>(&input);
        if (!lambda || lambda->parameters.size() != signature->parameterTypes.size())
        {
            return false;
        }
        for (std::size_t i = 0; i < lambda->parameters.size(); ++i)
        {
            const ast::ParameterDecl& parameter = *lambda->parameters[i];
            if (parameter.type && parameter.type->objectType != ast::ObjectType::Inferred)
            {
                TypeId written = resolveType(*parameter.type, sourceUnitId, scopeId, false);
                for (std::size_t depth = 0;
                     written != TypeId::Invalid && depth < parameter.dimensions.size() + parameter.varargs.has_value();
                     ++depth)
                {
                    written = addType(ArrayType{.component = written});
                }
                if (!sameInvocationType(written, signature->parameterTypes[i]))
                {
                    return false;
                }
            }
        }
        const bool returnsVoid = signature->returnType == typeVoid();
        if (lambda->exprBody)
        {
            if (returnsVoid)
            {
                return isLambdaStatementExpression(lambda->exprBody.get());
            }
            const bool explicitlyTyped = std::ranges::all_of(
                lambda->parameters, [](const auto& parameter)
                {
                    return parameter->type && parameter->type->objectType != ast::ObjectType::Inferred;
                });
            const TypeId hint = explicitlyTyped ? lambdaResultHint(*lambda, *signature, sourceUnitId) : TypeId::Invalid;
            return hint == TypeId::Invalid
                || canAssign(*lambda->exprBody, hint, signature->returnType, sourceUnitId, scopeId);
        }
        const auto [valueReturn, voidReturn] = lambdaReturns(lambda->blockBody.get());
        if (returnsVoid)
        {
            return !valueReturn;
        }
        const opt<bool> completes = lambda->blockBody ? completesNormally(*lambda->blockBody) : std::nullopt;
        return !voidReturn && (completes ? !*completes : valueReturn);
    }

    bool SemanticAnalyzer::isMoreSpecificPolyTarget(const ast::Expr& input, TypeId left, TypeId right,
        SourceUnitId sourceUnitId, ScopeId scopeId)
    {
        const auto* lambda = dynamic_cast<const ast::LambdaExpr*>(&input);
        const auto* reference = dynamic_cast<const ast::MethodRefExpr*>(&input);
        if (lambda
            && std::ranges::any_of(
                lambda->parameters, [](const auto& parameter)
                {
                    return !parameter->type || parameter->type->objectType == ast::ObjectType::Inferred;
                }))
        {
            return false;
        }
        const opt<ExecutableSignature> a = functionalSignature(left);
        const opt<ExecutableSignature> b = functionalSignature(right);
        if (!a || !b
            || !std::ranges::equal(a->parameterTypes, b->parameterTypes,
                                   [&](TypeId first, TypeId second)
                                   {
                                       return sameInvocationType(first, second);
                                   }))
        {
            return false;
        }
        InvocationInfo binding;
        if (reference
            && (referenceShape(*reference, a->parameterTypes.size(), sourceUnitId, scopeId) != ReferenceShape::Exact
                || analyzeMethodReference(*reference, left, sourceUnitId, scopeId, false, &binding) == TypeId::Invalid))
        {
            return false;
        }
        if (b->returnType == typeVoid())
        {
            return true;
        }
        if (a->returnType == typeVoid())
        {
            return false;
        }
        if (canInvokeWith(a->returnType, b->returnType, false))
        {
            return true;
        }
        const bool aPrimitive = std::holds_alternative<PrimitiveType>(queryType(a->returnType));
        const bool bPrimitive = std::holds_alternative<PrimitiveType>(queryType(b->returnType));
        const TypeId hint = reference ? binding.signature.returnType : lambdaResultHint(*lambda, *a, sourceUnitId);
        return aPrimitive != bPrimitive && hint != TypeId::Invalid
            && std::holds_alternative<PrimitiveType>(queryType(hint)) == aPrimitive;
    }

    std::pair<TypeId, bool> SemanticAnalyzer::resolveReferenceQualifier(const ast::MethodRefExpr& input,
    SourceUnitId sourceUnitId, ScopeId scopeId, bool reportErrors)
    {
        if (input.typeQualifier)
        {
            return {resolveType(*input.typeQualifier, sourceUnitId, scopeId, reportErrors), true};
        }
        const std::size_t errorsBefore = result.errors.size();
        const auto qualifier = resolveMemberReceiver(input.exprQualifier.get(), sourceUnitId, scopeId);
        if (!reportErrors)
        {
            result.errors.resize(errorsBefore);
        }
        return qualifier;
    }

    SemanticAnalyzer::ReferenceShape SemanticAnalyzer::referenceShape(const ast::MethodRefExpr& input,
    std::size_t arity, SourceUnitId sourceUnitId, ScopeId scopeId)
    {
        const auto [qualifier, typeName] = resolveReferenceQualifier(input, sourceUnitId, scopeId, false);
        if (qualifier == TypeId::Invalid)
        {
            return ReferenceShape::None;
        }
        if (!input.methodName && std::holds_alternative<ArrayType>(queryType(qualifier)))
        {
            return arity == 1 ? ReferenceShape::Exact : ReferenceShape::None;
        }

        std::vector<SymbolId> candidates;
        if (input.methodName)
        {
            candidates = findReceiverMembers(qualifier, *input.methodName, MemberKind::Method);
        } else
        {
            const DeclaredType* declared = std::get_if<DeclaredType>(&queryType(qualifier));
            if (!declared)
            {
                return ReferenceShape::None;
            }
            ensureConstructors(declared->declaration);
            candidates = queryAsTypeSymbol(declared->declaration).constructors;
        }

        ReferenceShape shape = ReferenceShape::None;
        for (SymbolId candidate : candidates)
        {
            const SymbolRecord& symbol = querySymbol(candidate);
            const ExecutableSymbol& method = queryAsExecutableSymbol(candidate);
            const bool isStatic = jcutils::contains(symbol.modifiers, FlagType::Static);
            if ((input.methodName && !typeName && isStatic)
                || !isMemberAccessible(candidate, sourceUnitId, scopeId, qualifier))
            {
                continue;
            }

            const std::size_t receiver = input.methodName && typeName && !isStatic ? 1 : 0;
            const std::size_t count = method.parameters.size() + receiver;
            if (method.isVarargs ? arity + 1 < count : arity != count)
            {
                continue;
            }
            if (shape == ReferenceShape::Exact || method.isVarargs
                || (!method.typeParameters.empty() && input.typeArguments.empty()))
            {
                return ReferenceShape::Inexact;
            }
            shape = ReferenceShape::Exact;
        }
        return shape;
    }

    TypeId SemanticAnalyzer::analyzeMethodReference(const ast::MethodRefExpr& input, TypeId target,
        SourceUnitId sourceUnitId, ScopeId scopeId, bool reportErrors,
        InvocationInfo* binding)
    {
        const std::size_t errorsBefore = result.errors.size();
        const auto invalid = [&]
        {
            if (!reportErrors)
            {
                result.errors.resize(errorsBefore);
            } else if (result.errors.size() == errorsBefore)
            {
                noticeError(SemanticErrorKind::InvalidMethodReference, sourceUnitId, input.range, {}, {target},
                            std::nullopt, input.methodName ? ustr_view(*input.methodName) : ustr_view(u"new"));
            }
            return TypeId::Invalid;
        };
        const opt<ExecutableSignature> signature = functionalSignature(target);
        if (!signature)
        {
            return invalid();
        }

        const auto [qualifier, typeName] = resolveReferenceQualifier(input, sourceUnitId, scopeId, reportErrors);
        if (qualifier == TypeId::Invalid)
        {
            return invalid();
        }

        const bool returnIgnored = signature->returnType == typeVoid();
        const auto accept = [&](InvocationInfo invocation)
        {
            if (!invocation.signature.thrownTypes.empty())
            {
                const SymbolId runtime = resolveTypeSymbol(JAVA_LANG_RUNTIME_EXCEPTION, sourceUnitId);
                const SymbolId error = resolveTypeSymbol(JAVA_LANG_ERROR, sourceUnitId);
                for (TypeId thrown : invocation.signature.thrownTypes)
                {
                    const auto* declared = std::get_if<DeclaredType>(&queryType(thrown));
                    if (declared
                        && (isSubtypeOf(declared->declaration, runtime) || isSubtypeOf(declared->declaration, error)))
                    {
                        continue;
                    }
                    if (!std::ranges::any_of(signature->thrownTypes,
                                             [&](TypeId allowed)
                                             {
                                                 return canInvokeWith(thrown, allowed, false);
                                             }))
                    {
                        return invalid();
                    }
                }
            }
            if (reportErrors)
            {
                if (const auto* method = std::get_if<SymbolId>(&invocation.target))
                {
                    result.references.insert_or_assign(&input, *method);
                }
                result.invocations.insert_or_assign(&input, smove(invocation));
                result.expressions[&input] = ExpressionInfo{.type = target, .targetType = target};
            } else if (binding)
            {
                *binding = smove(invocation);
            }
            return target;
        };

        if (!input.methodName && std::holds_alternative<ArrayType>(queryType(qualifier)))
        {
            if (signature->parameterTypes.size() != 1
                || !canInvokeWith(signature->parameterTypes.front(), typeInt(), true)
                || (!returnIgnored && !canInvokeWith(qualifier, signature->returnType, true)))
            {
                return invalid();
            }
            return accept(InvocationInfo{
                .target = ArrayConstructorTarget{.arrayType = qualifier},
                .receiverType = qualifier,
                .signature = {.parameterTypes = {typeInt()}, .returnType = qualifier}
            });
        }

        const TypeId expected = returnIgnored ? TypeId::Invalid : signature->returnType;
        const auto probe = [&](ustr_view name, const std::vector<TypeId>& parameters, std::vector<SymbolId> candidates,
                               TypeId receiver) -> opt<InvocationInfo>
        {
            InvocationProbe found;
            const bool superAccess = dynamic_cast<const ast::SuperExpr*>(input.exprQualifier.get()) != nullptr;
            if (resolveInvocation(input, nullptr, name, input.typeArguments, {}, smove(candidates), receiver,
                                  sourceUnitId, scopeId, false, true, superAccess, &parameters, &found, expected)
                == SymbolId::Invalid)
            {
                return std::nullopt;
            }
            return smove(found.invocation);
        };

        if (!input.methodName)
        {
            const DeclaredType* declared = std::get_if<DeclaredType>(&queryType(qualifier));
            if (!declared)
            {
                return invalid();
            }
            const SymbolId owner = declared->declaration;
            const TypeSymbol& type = queryAsTypeSymbol(owner);
            if (requiresEnclosingInstance(owner) && !hasEnclosingInstance(querySymbol(owner).owner, scopeId))
            {
                if (reportErrors)
                {
                    noticeError(SemanticErrorKind::MissingEnclosingInstance, sourceUnitId, input.range,
                                {querySymbol(owner).owner}, {qualifier});
                }
                return invalid();
            }
            if (!typeName || type.kind == TypeDeclarationKind::Interface || type.kind == TypeDeclarationKind::Enum
                || jcutils::contains(querySymbol(owner).modifiers, FlagType::Abstract)
                || (!returnIgnored && !canInvokeWith(qualifier, signature->returnType, true)))
            {
                return invalid();
            }
            ensureConstructors(owner);
            opt<InvocationInfo> selected =
                probe(type.canonicalName, signature->parameterTypes, type.constructors, qualifier);
            if (!selected)
            {
                return invalid();
            }
            selected->signature.returnType = qualifier;
            return accept(smove(*selected));
        }

        std::vector<SymbolId> staticMethods;
        std::vector<SymbolId> instanceMethods;
        std::vector<SymbolId> inaccessible;
        const bool superAccess = dynamic_cast<const ast::SuperExpr*>(input.exprQualifier.get()) != nullptr;
        for (SymbolId method : findReceiverMembers(qualifier, *input.methodName, MemberKind::Method))
        {
            if (!isMemberAccessible(method, sourceUnitId, scopeId, qualifier, superAccess))
            {
                inaccessible.push_back(method);
                continue;
            }
            auto& methods =
                jcutils::contains(querySymbol(method).modifiers, FlagType::Static) ? staticMethods : instanceMethods;
            methods.push_back(method);
        }
        opt<InvocationInfo> selected;
        if (typeName)
        {
            selected = probe(*input.methodName, signature->parameterTypes, smove(staticMethods), qualifier);
            if (!signature->parameterTypes.empty()
                && canInvokeWith(signature->parameterTypes.front(), qualifier, false))
            {
                const std::vector<TypeId> arguments(signature->parameterTypes.begin() + 1,
                                                    signature->parameterTypes.end());
                opt<InvocationInfo> unbound =
                    probe(*input.methodName, arguments, smove(instanceMethods), signature->parameterTypes.front());
                if (selected && unbound)
                {
                    return invalid();
                }
                if (unbound)
                {
                    selected = smove(unbound);
                }
            }
        } else
        {
            selected = probe(*input.methodName, signature->parameterTypes, smove(instanceMethods), qualifier);
        }
        if (!selected
            || (!returnIgnored && !canInvokeWith(selected->signature.returnType, signature->returnType, true)))
        {
            if (reportErrors && !selected && !inaccessible.empty())
            {
                noticeError(SemanticErrorKind::InaccessibleSymbol, sourceUnitId, input.range, inaccessible, {qualifier},
                            std::nullopt, *input.methodName);
            }
            return invalid();
        }
        return accept(smove(*selected));
    }

    opt<ExecutableSignature> SemanticAnalyzer::functionalSignature(TypeId target)
    {
        if (target == TypeId::Invalid)
        {
            return std::nullopt;
        }
        if (const auto* intersection = std::get_if<IntersectionType>(&queryType(target)))
        {
            opt<ExecutableSignature> signature;
            for (TypeId bound : intersection->bounds)
            {
                opt<ExecutableSignature> candidate = functionalSignature(bound);
                if (!candidate) continue;
                if (signature && (!sameInvocationType(signature->returnType, candidate->returnType)
                    || !std::ranges::equal(signature->parameterTypes, candidate->parameterTypes,
                        [&](TypeId left, TypeId right) { return sameInvocationType(left, right); })))
                {
                    return std::nullopt;
                }
                signature = smove(candidate);
            }
            return signature;
        }
        const DeclaredType* declared = std::get_if<DeclaredType>(&queryType(target));
        if (!declared || queryAsTypeSymbol(declared->declaration).kind != TypeDeclarationKind::Interface)
        {
            return std::nullopt;
        }

        const SymbolId interface = declared->declaration;
        loadExternalMembers(interface);

        std::unordered_set<SymbolId> visited;
        std::unordered_set<ustr> methodNames;
        const auto collect = [&](auto&& self, SymbolId owner) -> void
        {
            if (!visited.insert(owner).second)
            {
                return;
            }
            loadExternalMembers(owner);
            const TypeSymbol& memberType = queryAsTypeSymbol(owner);
            for (const auto& [name, entries] : queryScope(memberType.memberScope).methods)
            {
                methodNames.insert(name);
            }
            for (TypeId supertype : memberType.interfaces)
            {
                if (const auto* parent = std::get_if<DeclaredType>(&queryType(supertype)))
                {
                    self(self, parent->declaration);
                }
            }
        };
        collect(collect, interface);
        SymbolId sam = SymbolId::Invalid;
        for (const ustr& name : methodNames)
        {
            for (SymbolId method : findMembers(interface, name, MemberKind::Method))
            {
                if (!jcutils::contains(querySymbol(method).modifiers, FlagType::Abstract))
                {
                    continue;
                }
                const ExecutableSymbol& executable = queryAsExecutableSymbol(method);
                if ((name == u"toString" || name == u"hashCode") && executable.parameters.empty())
                {
                    continue;
                }
                if (name == u"equals" && executable.parameters.size() == 1
                    && isType(queryAsVariableSymbol(executable.parameters.front()).type, JAVA_LANG_OBJECT))
                {
                    continue;
                }
                if (sam != SymbolId::Invalid && !hidesMethod(sam, method))
                {
                    const SymbolRecord& previous = querySymbol(sam);
                    const ExecutableSymbol& prior = queryAsExecutableSymbol(sam);
                    if (previous.name != name
                        || !std::ranges::equal(prior.parameters, executable.parameters,
                                               [&](SymbolId left, SymbolId right)
                                               {
                                                   return sameInvocationType(queryAsVariableSymbol(left).type,
                                                                             queryAsVariableSymbol(right).type);
                                               }))
                    {
                        return std::nullopt;
                    }
                    if (canInvokeWith(prior.returnType, executable.returnType, false))
                    {
                        continue;
                    }
                    if (!canInvokeWith(executable.returnType, prior.returnType, false))
                    {
                        return std::nullopt;
                    }
                }
                sam = method;
            }
        }
        if (sam == SymbolId::Invalid)
        {
            return std::nullopt;
        }

        const SymbolId owner = querySymbol(sam).owner;
        auto bindings = receiverBindings(projectReceiver(target, owner));
        for (auto& [parameter, actual] : bindings)
        {
            if (const auto* wildcard = std::get_if<WildcardType>(&queryType(actual)))
            {
                if (wildcard->kind == WildcardKind::Unbounded)
                {
                    const SymbolId object = resolveTypeSymbol(JAVA_LANG_OBJECT, SourceUnitId::Invalid);
                    if (object == SymbolId::Invalid)
                    {
                        return std::nullopt;
                    }
                    actual = addType(DeclaredType{.declaration = object});
                } else
                {
                    actual = wildcard->bound;
                }
            }
        }
        const ExecutableSymbol& method = queryAsExecutableSymbol(sam);
        ExecutableSignature signature{.returnType = substituteType(method.returnType, bindings)};
        for (SymbolId parameter : method.parameters)
        {
            signature.parameterTypes.push_back(substituteType(queryAsVariableSymbol(parameter).type, bindings));
        }
        for (TypeId thrown : method.thrownTypes)
        {
            signature.thrownTypes.push_back(substituteType(thrown, bindings));
        }
        return signature;
    }
} // namespace javac::semantic
