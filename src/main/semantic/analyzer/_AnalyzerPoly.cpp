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

    static std::pair<bool, bool> lambdaReturns(const ast::Statement* input,
                                                std::vector<const ast::Expr*>* results = nullptr)
    {
        if (const auto* statement = dynamic_cast<const ast::ReturnStatement*>(input))
        {
            if (results && statement->value)
            {
                results->push_back(statement->value.get());
            }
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
                returns = join(returns, lambdaReturns(statement.get(), results));
            }
            return returns;
        }
        if (const auto* branch = dynamic_cast<const ast::IfStatement*>(input))
        {
            return join(lambdaReturns(branch->thenBranch.get(), results), lambdaReturns(branch->elseBranch.get(), results));
        }
        if (const auto* loop = dynamic_cast<const ast::WhileStatement*>(input))
        {
            return lambdaReturns(loop->body.get(), results);
        }
        if (const ast::DoWhileStatement* loop = dynamic_cast<const ast::DoWhileStatement*>(input))
        {
            return lambdaReturns(loop->body.get(), results);
        }
        if (const ast::SwitchStatement* selection = dynamic_cast<const ast::SwitchStatement*>(input))
        {
            std::pair<bool, bool> returns{};
            for (const ast::SwitchCase& group : selection->cases)
            {
                for (const uptr<ast::Statement>& child : group.statements)
                {
                    returns = join(returns, lambdaReturns(child.get(), results));
                }
                returns = join(returns, lambdaReturns(group.ruleStatement.get(), results));
            }
            return returns;
        }
        if (const auto* loop = dynamic_cast<const ast::ForStatement*>(input))
        {
            return lambdaReturns(loop->body.get(), results);
        }
        if (const auto* loop = dynamic_cast<const ast::DoWhileStatement*>(input))
        {
            return lambdaReturns(loop->body.get(), results);
        }
        if (const auto* loop = dynamic_cast<const ast::EnhancedForStatement*>(input))
        {
            return lambdaReturns(loop->body.get(), results);
        }
        if (const auto* labeled = dynamic_cast<const ast::LabeledStatement*>(input))
        {
            return lambdaReturns(labeled->statement.get(), results);
        }
        if (const auto* synchronized = dynamic_cast<const ast::SynchronizedStatement*>(input))
        {
            return lambdaReturns(synchronized->body.get(), results);
        }
        if (const auto* attempt = dynamic_cast<const ast::TryStatement*>(input))
        {
            auto returns = join(lambdaReturns(attempt->tryBlock.get(), results), lambdaReturns(attempt->finallyBlock.get(), results));
            for (const auto& item : attempt->catches)
            {
                returns = join(returns, lambdaReturns(item.body.get(), results));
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
        if (type == TypeId::Invalid)
        {
            return std::nullopt;
        }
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

    ScopeId SemanticAnalyzer::lambdaInferenceScope(const ast::LambdaExpr& lambda,
        const ExecutableSignature& function, ScopeId scope)
    {
        if (lambda.parameters.empty())
        {
            return scope;
        }
        ScopeRecord context{.kind = ScopeKind::Lambda, .parent = scope, .owner = queryScope(scope).owner};
        for (std::size_t i = 0; i < lambda.parameters.size(); ++i)
        {
            const ast::ParameterDecl& parameter = *lambda.parameters[i];
            const SymbolId symbol = addSymbol(SymbolRecord{
                .name = parameter.name,
                .owner = context.owner,
                .data = VariableSymbol{.kind = VariableKind::LambdaParameter, .type = function.parameterTypes[i]}
            });
            context.variables[parameter.name].push_back({.symbol = symbol});
        }
        return addScope(smove(context));
    }

    void SemanticAnalyzer::collectPolyConstraints(ExecutableSymbol& method, const ast::Expr* expression,
        TypeId formal, SourceUnitId unit, ScopeId scope, const std::unordered_map<SymbolId, TypeId>& bindings,
        std::vector<InferenceConstraint>& constraints, DeferredPolyConstraints& deferred)
    {
        expression = ast::unparenthesizedExpr(expression);
        if (const auto* initializer = dynamic_cast<const ast::ArrayInitializerExpr*>(expression))
        {
            if (const auto* array = std::get_if<ArrayType>(&queryType(formal)); array && initializer->designators.empty())
            {
                const auto component = array->component;
                for (const auto& element : initializer->elements)
                {
                    const auto value = probeExpression(element.get(), unit, scope);
                    collectInferenceConstraints(method, component, value.type, InferenceRelation::LowerBound, constraints);
                    collectPolyConstraints(method, element.get(), component, unit, scope, bindings, constraints, deferred);
                }
            }
            else if (const auto collection = braceInitializer(formal, unit, scope))
            {
                const auto constrain = [&](const ast::Expr& element, TypeId type)
                {
                    const auto value = probeExpression(&element, unit, scope);
                    collectInferenceConstraints(method, type, value.type, InferenceRelation::LowerBound, constraints);
                    collectPolyConstraints(method, &element, type, unit, scope, bindings, constraints, deferred);
                };
                if (!initializer->designators.empty())
                {
                    if (const auto order = recordArgumentOrder(*initializer, *collection, unit, false))
                        for (std::size_t i = 0; i < order->size(); ++i)
                            constrain(*initializer->elements[i], collection->elementTypes[(*order)[i]]);
                    return;
                }
                if (collection->insertion == SymbolId::Invalid)
                {
                    if (initializer->elements.size() == collection->elementTypes.size())
                        for (std::size_t i = 0; i < collection->elementTypes.size(); ++i)
                            constrain(*initializer->elements[i], collection->elementTypes[i]);
                    return;
                }
                for (const auto& element : initializer->elements)
                {
                    if (collection->elementTypes.size() == 1)
                        constrain(*element, collection->elementTypes.front());
                    else if (const auto* entry = dynamic_cast<const ast::ArrayInitializerExpr*>(element.get());
                        entry && entry->elements.size() == 2)
                        for (std::size_t i = 0; i < 2; ++i)
                            constrain(*entry->elements[i], collection->elementTypes[i]);
                }
            }
            return;
        }
        if (const ast::ConditionalExpr* conditional = dynamic_cast<const ast::ConditionalExpr*>(expression))
        {
            const std::size_t before = constraints.size();
            collectPolyConstraints(method, conditional->whenTrue.get(), formal, unit, scope, bindings, constraints,
                                   deferred);
            const std::size_t afterTrue = constraints.size();
            collectPolyConstraints(method, conditional->whenFalse.get(), formal, unit, scope, bindings, constraints,
                                   deferred);
            const std::size_t afterFalse = constraints.size();
            const auto addStandaloneArm = [&](const ast::Expr* arm)
            {
                const ExpressionProbe value = probeExpression(arm, unit, scope);
                if (!value.defaultedTypeArguments)
                {
                    collectInferenceConstraints(method, formal, value.type, InferenceRelation::LowerBound, constraints);
                }
            };
            if (afterTrue == before && afterFalse > afterTrue)
            {
                addStandaloneArm(conditional->whenTrue.get());
            }
            else if (afterTrue > before && afterFalse == afterTrue)
            {
                addStandaloneArm(conditional->whenFalse.get());
            }
            return;
        }
        const ast::LambdaExpr* lambda = dynamic_cast<const ast::LambdaExpr*>(expression);
        const ast::MethodRefExpr* reference = dynamic_cast<const ast::MethodRefExpr*>(expression);
        if (!lambda && !reference)
        {
            if (const ast::CallExpr* call = dynamic_cast<const ast::CallExpr*>(expression);
                call && call->typeArguments.empty() && mentionsInferenceVariable(formal, method.typeParameters))
            {
                InvocationProbe invocation = probeInvocation(*call, unit, scope, TypeId::Invalid, true,
                                                             deferred.applicability);
                const TypeId target = substituteType(formal, bindings);
                if (invocation.openReturn == TypeId::Invalid && !mentionsInferenceVariable(target, method.typeParameters))
                {
                    invocation = probeInvocation(*call, unit, scope, target, true, deferred.applicability);
                }
                if (invocation.openReturn != TypeId::Invalid)
                {
                    importInvocationBounds(method, invocation, formal, constraints, call);
                    return;
                }
            }
            const ast::NewExpr* creation = dynamic_cast<const ast::NewExpr*>(expression);
            if (dynamic_cast<const ast::CallExpr*>(expression) || (creation && usesDiamond(*creation)))
            {
                const ExpressionProbe value = probeExpression(expression, unit, scope);
                if (!value.defaultedTypeArguments && !value.targetIndependent)
                {
                    std::vector<InferenceConstraint> nested;
                    collectInferenceConstraints(method, formal, value.type, InferenceRelation::LowerBound, nested);
                    // An inner poly call can be retargeted after the enclosing bounds are solved.
                    for (InferenceConstraint& bound : nested)
                    {
                        if (bound.relation == InferenceRelation::Equal)
                        {
                            bound.relation = InferenceRelation::LowerBound;
                        }
                    }
                    constraints.insert(constraints.end(), nested.begin(), nested.end());
                }
            }
            return;
        }
        const opt<ExecutableSignature> function = functionalSignature(formal);
        TypeId target = substituteType(formal, bindings);
        if (lambda)
        {
            target = lambdaTargetType(*lambda, target, unit, scope);
        }
        const opt<ExecutableSignature> contextual = functionalSignature(target);
        if (!function || !contextual)
        {
            return;
        }
        using enum PolyConstraintKind;
        const bool inferExceptions = !deferred.applicability
            && std::ranges::any_of(function->thrownTypes, [&](TypeId thrown)
            {
                return mentionsInferenceVariable(thrown, method.typeParameters);
            });
        if (reference)
        {
            ExecutableSignature exact;
            const ReferenceShape shape = referenceShape(*reference, contextual->parameterTypes.size(), unit, scope,
                                                       &exact);
            if (shape == ReferenceShape::Exact && exact.returnType != TypeId::Invalid)
            {
                for (std::size_t i = 0; i < exact.parameterTypes.size(); ++i)
                {
                    collectInferenceConstraints(method, function->parameterTypes[i], exact.parameterTypes[i],
                                                InferenceRelation::UpperBound, constraints);
                }
                collectInferenceConstraints(method, function->returnType, exact.returnType,
                                            InferenceRelation::LowerBound, constraints);
                if (inferExceptions)
                {
                    collectFunctionalThrows(method, *function, *contextual, exact.thrownTypes, unit, constraints);
                }
                return;
            }
            if (deferred.applicability && shape == ReferenceShape::Inexact)
            {
                return;
            }
            if (shape == ReferenceShape::None)
            {
                return;
            }
            const bool inexact = shape == ReferenceShape::Inexact;
            if (inferExceptions && !deferPolyConstraint(method, *function, deferred, CheckedExceptions, inexact, inexact))
            {
                InvocationInfo exceptionInvocation;
                if (analyzeMethodReference(*reference, target, unit, scope, false, &exceptionInvocation,
                                           false, nullptr, false) != TypeId::Invalid)
                {
                    collectFunctionalThrows(method, *function, *contextual, exceptionInvocation.signature.thrownTypes,
                                            unit, constraints);
                }
            }
            if (inexact && deferPolyConstraint(method, *function, deferred, Compatibility))
            {
                return;
            }
            InvocationInfo invocation;
            InvocationProbe inference;
            bool resolved = false;
            if (shape == ReferenceShape::Inexact
                && !mentionsInferenceVariable(contextual->returnType, method.typeParameters))
            {
                resolved = analyzeMethodReference(*reference, target, unit, scope, false, &invocation, false,
                                                  &inference, false) != TypeId::Invalid;
            }
            if (!resolved)
            {
                resolved = analyzeMethodReference(*reference, target, unit, scope, false, &invocation, true,
                                                  &inference) != TypeId::Invalid;
            }
            if (resolved)
            {
                if (inference.openReturn != TypeId::Invalid
                    && (!inference.defaultedTypeArguments
                        || !std::holds_alternative<TypeVariable>(queryType(function->returnType))))
                {
                    importInvocationBounds(method, inference, function->returnType, constraints);
                }
                else
                {
                    collectInferenceConstraints(method, function->returnType, invocation.signature.returnType,
                                                InferenceRelation::LowerBound, constraints);
                }
            }
        }
        else
        {
            if (lambda->parameters.size() != function->parameterTypes.size() || scope == ScopeId::Invalid)
            {
                return;
            }
            ExecutableSignature bodySignature = *contextual;
            bool implicitParameters = false;
            for (std::size_t i = 0; i < lambda->parameters.size(); ++i)
            {
                const ast::ParameterDecl& parameter = *lambda->parameters[i];
                if (!parameter.type || parameter.type->objectType == ast::ObjectType::Inferred)
                {
                    implicitParameters = true;
                    continue;
                }
                const TypeId written = writtenLambdaParameterType(parameter, unit, scope);
                if (written != TypeId::Invalid)
                {
                    bodySignature.parameterTypes[i] = written;
                }
                const std::size_t first = constraints.size();
                collectInferenceConstraints(method, function->parameterTypes[i], written, InferenceRelation::Equal,
                                            constraints);
                for (std::size_t j = first; j < constraints.size(); ++j)
                {
                    constraints[j].explicitLambdaParameter = constraints[j].relation == InferenceRelation::Equal;
                }
            }
            if (inferExceptions && !deferPolyConstraint(method, *function, deferred, CheckedExceptions,
                                                        implicitParameters, true))
            {
                const std::vector<TypeId> thrown = probeLambdaExceptions(*lambda, target, unit, scope);
                collectFunctionalThrows(method, *function, *contextual, thrown, unit, constraints);
            }
            if (implicitParameters && (deferred.applicability
                || deferPolyConstraint(method, *function, deferred, Compatibility)))
            {
                return;
            }
            std::vector<const ast::Expr*> results;
            if (lambda->exprBody)
            {
                results.push_back(lambda->exprBody.get());
            }
            else
            {
                lambdaReturns(lambda->blockBody.get(), &results);
            }
            const ScopeId body = lambdaInferenceScope(*lambda, bodySignature, scope);
            const bool previousProbe = probingLambdaBody;
            probingLambdaBody = true;
            for (const ast::Expr* value : results)
            {
                const std::size_t before = constraints.size();
                collectPolyConstraints(method, value, function->returnType, unit, body, bindings, constraints, deferred);
                if (constraints.size() != before)
                {
                    continue;
                }
                const ExpressionProbe probe = probeExpression(value, unit, body);
                TypeId hint = TypeId::Invalid;
                if (!probe.defaultedTypeArguments)
                {
                    hint = probe.type;
                }
                if (hint == TypeId::Invalid)
                {
                    hint = lambdaExpressionHint(*lambda, value, bodySignature, unit, scope);
                }
                collectInferenceConstraints(method, function->returnType, hint, InferenceRelation::LowerBound, constraints);
            }
            probingLambdaBody = previousProbe;
        }
    }

    std::vector<TypeId> SemanticAnalyzer::probeLambdaExceptions(const ast::LambdaExpr& lambda, TypeId target,
        SourceUnitId unit, ScopeId scope)
    {
        // The ordinary body analyzer computes escaping exceptions, including catches, rethrows and resource closing.
        auto state = std::make_tuple(result.declarations, result.references, result.introducedScopes,
            result.lookupContexts, result.writtenTypes, result.expressions, result.invocations, result.enhancedForInvocations, result.functionalTargets, result.methodBridges,
            catchRethrows, result.localFunctionCaptures, parameterDefaults, methodsWithDefaults,
            statementCompletion, reachableBreaks, reachableContinues, anonymousClassErrors);
        const std::size_t errorCount = result.errors.size();
        const std::size_t writtenCount = writtenTypeArguments.size();
        const std::size_t annotationCount = typeAnnotationSites.size();
        const SymbolId lastSymbol{symbolIdCounter};
        const bool previousProbe = probingLambdaBody;
        probingLambdaBody = false;

        std::vector<TypeId> thrown;
        analyzeLambda(lambda, target, unit, scope, &thrown);

        probingLambdaBody = previousProbe;
        result.errors.resize(errorCount);
        writtenTypeArguments.resize(writtenCount);
        typeAnnotationSites.resize(annotationCount);
        std::erase_if(result.classes, [&](const auto& entry)
        {
            return entry.second > lastSymbol && std::holds_alternative<SourceDeclaration>(querySymbol(entry.second).origin);
        });
        std::erase_if(sourceTypesByBinaryName, [&](const auto& entry) { return entry.second > lastSymbol; });
        std::tie(result.declarations, result.references, result.introducedScopes, result.lookupContexts,
                 result.writtenTypes, result.expressions, result.invocations, result.enhancedForInvocations, result.functionalTargets, result.methodBridges,
                 catchRethrows, result.localFunctionCaptures, parameterDefaults, methodsWithDefaults, statementCompletion,
                 reachableBreaks, reachableContinues, anonymousClassErrors) = smove(state);
        return thrown;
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

    ExpressionProbe SemanticAnalyzer::probeExpression(const ast::Expr* input,
        SourceUnitId sourceUnitId, ScopeId scopeId, TypeId expected, bool loose, bool applicabilityOnly)
    {
        input = ast::unparenthesizedExpr(input);
        if (const auto* initializer = dynamic_cast<const ast::ArrayInitializerExpr*>(input))
        {
            if (expected == TypeId::Invalid)
                return {};
            const auto* array = std::get_if<ArrayType>(&queryType(expected));
            const auto accepts = [&](const ast::Expr& element, TypeId type)
            {
                const auto value = probeExpression(&element, sourceUnitId, scopeId, type, true, applicabilityOnly);
                return value.type != TypeId::Invalid && canAssign(element, value.type, type, sourceUnitId, scopeId);
            };
            if (array)
            {
                if (!initializer->designators.empty() || (initializer->implicitCreation && !allowImplicitNewArray)
                    || !isReifiable(expected))
                    return {};
                const auto component = array->component;
                for (const auto& element : initializer->elements)
                    if (!accepts(*element, component))
                        return {};
                return {.type = expected};
            }
            const auto collection = braceInitializer(expected, sourceUnitId, scopeId);
            if (!collection)
                return {};
            const auto& types = collection->elementTypes;
            if (!initializer->designators.empty())
            {
                const auto order = recordArgumentOrder(*initializer, *collection, sourceUnitId, false);
                if (!order)
                    return {};
                for (std::size_t i = 0; i < order->size(); ++i)
                    if (!accepts(*initializer->elements[i], types[(*order)[i]]))
                        return {};
                return {.type = expected};
            }
            if (collection->insertion == SymbolId::Invalid)
            {
                if (initializer->elements.size() != types.size())
                    return {};
                for (std::size_t i = 0; i < types.size(); ++i)
                    if (!accepts(*initializer->elements[i], types[i]))
                        return {};
                return {.type = expected};
            }
            for (const auto& element : initializer->elements)
            {
                if (types.size() == 1)
                {
                    if (!accepts(*element, types.front()))
                        return {};
                    continue;
                }
                const auto* entry = dynamic_cast<const ast::ArrayInitializerExpr*>(element.get());
                if (!entry || !entry->designators.empty() || entry->elements.size() != 2
                    || !accepts(*entry->elements[0], types[0]) || !accepts(*entry->elements[1], types[1]))
                    return {};
            }
            return {.type = expected};
        }
        if (const ast::NewExpr* creation = dynamic_cast<const ast::NewExpr*>(input);
            creation && usesDiamond(*creation))
        {
            const std::size_t errorCount = result.errors.size();
            InvocationProbe probe{.applicabilityOnly = applicabilityOnly};
            const TypeId type = analyzeCreation(*creation, sourceUnitId, scopeId, expected, &probe);
            if (result.errors.size() != errorCount)
            {
                result.errors.resize(errorCount);
                return {};
            }
            return {.type = type, .defaultedTypeArguments = probe.defaultedTypeArguments};
        }
        if (const ast::CallExpr* call = dynamic_cast<const ast::CallExpr*>(input))
        {
            const InvocationProbe probe = probeInvocation(*call, sourceUnitId, scopeId, expected, false,
                                                           applicabilityOnly);
            ExpressionProbe expression{
                .type = captureConversion(*call, probe.invocation.signature.returnType),
                .defaultedTypeArguments = probe.defaultedTypeArguments
            };
            if (const SymbolId* method = std::get_if<SymbolId>(&probe.invocation.target);
                method && *method != SymbolId::Invalid)
            {
                const ExecutableSymbol& executable = queryAsExecutableSymbol(*method);
                expression.primitive = conditionalPrimitive(executable.returnType);
                expression.targetIndependent = executable.typeParameters.empty() || !call->typeArguments.empty();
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

            const auto whenMatched = patternScope(conditional->condition.get(), true, scopeId);
            const auto whenUnmatched = patternScope(conditional->condition.get(), false, scopeId);
            const ExpressionProbe left = probeExpression(conditional->whenTrue.get(), sourceUnitId, whenMatched);
            const ExpressionProbe right = probeExpression(conditional->whenFalse.get(), sourceUnitId, whenUnmatched);
            const bool primitive = isPrimitiveConditional(left.primitive, right.primitive);
            if (expected != TypeId::Invalid && !primitive)
            {
                const ExpressionProbe whenTrue = probeExpression(conditional->whenTrue.get(), sourceUnitId, whenMatched,
                                                                  expected, loose, applicabilityOnly);
                const ExpressionProbe whenFalse = probeExpression(conditional->whenFalse.get(), sourceUnitId, whenUnmatched,
                                                                   expected, loose, applicabilityOnly);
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
                .defaultedTypeArguments = left.defaultedTypeArguments || right.defaultedTypeArguments,
                .targetIndependent = primitive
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

    bool SemanticAnalyzer::canProjectInvocationArgument(const ast::Expr* input, TypeId target, SourceUnitId unit,
        ScopeId scope, bool loose, std::span<const TypeId> explicitTypes)
    {
        if (explicitTypes.empty())
        {
            return false;
        }
        input = ast::unparenthesizedExpr(input);
        if (const ast::ConditionalExpr* conditional = dynamic_cast<const ast::ConditionalExpr*>(input))
        {
            const ExpressionProbe condition = probeExpression(conditional->condition.get(), unit, scope);
            if (!canInvokeWith(condition.type, typeBoolean(), true))
            {
                return false;
            }
            const auto compatibleArm = [&](const ast::Expr* arm, ScopeId armScope)
            {
                const ExpressionProbe contextual = probeExpression(arm, unit, armScope, target, loose);
                return canInvokeWith(contextual.type, target, loose)
                    || canProjectInvocationArgument(arm, target, unit, armScope, loose, explicitTypes);
            };
            return compatibleArm(conditional->whenTrue.get(), patternScope(conditional->condition.get(), true, scope))
                && compatibleArm(conditional->whenFalse.get(), patternScope(conditional->condition.get(), false, scope));
        }
        const ast::CallExpr* call = dynamic_cast<const ast::CallExpr*>(input);
        if (!call || !call->typeArguments.empty())
        {
            return false;
        }
        const ExpressionProbe standalone = probeExpression(call, unit, scope);
        return !standalone.targetIndependent && standalone.type != TypeId::Invalid
            && matchesInvocationCaptureProjection(standalone.type, target, explicitTypes);
    }

    TypeId SemanticAnalyzer::analyzeProjectedInvocationArgument(const ast::Expr* input, TypeId target, SourceUnitId unit,
        ScopeId scope)
    {
        const ast::Expr* expression = ast::unparenthesizedExpr(input);
        if (const ast::ConditionalExpr* conditional = dynamic_cast<const ast::ConditionalExpr*>(expression))
        {
            const TypeId type = analyzeConditional(*conditional, target, unit, scope, true);
            result.expressions[expression].type = type;
            result.expressions[input].type = type;
            return type;
        }
        return analyzeExpression(input, unit, scope, target);
    }

    TypeId SemanticAnalyzer::analyzeConditional(const ast::ConditionalExpr& input, TypeId expected,
        SourceUnitId sourceUnitId, ScopeId scopeId, bool projected)
    {
        analyzeCondition(input.condition.get(), sourceUnitId, scopeId);
        const auto whenMatched = patternScope(input.condition.get(), true, scopeId);
        const auto whenUnmatched = patternScope(input.condition.get(), false, scopeId);
        ExpressionProbe left = probeExpression(input.whenTrue.get(), sourceUnitId, whenMatched);
        ExpressionProbe right = probeExpression(input.whenFalse.get(), sourceUnitId, whenUnmatched);
        if (expected != TypeId::Invalid && !isPrimitiveConditional(left.primitive, right.primitive))
        {
            const std::size_t errorsBefore = result.errors.size();
            const auto analyzeArm = [&](const ast::Expr* arm, ScopeId armScope)
            {
                if (projected)
                {
                    return analyzeProjectedInvocationArgument(arm, expected, sourceUnitId, armScope);
                }
                return analyzeInitializer(arm, expected, sourceUnitId, armScope);
            };
            const TypeId whenTrue = analyzeArm(input.whenTrue.get(), whenMatched);
            const TypeId whenFalse = analyzeArm(input.whenFalse.get(), whenUnmatched);
            if (whenTrue != TypeId::Invalid && whenFalse != TypeId::Invalid && result.errors.size() == errorsBefore)
            {
                return expected;
            }
            return TypeId::Invalid;
        }

        left.type = analyzeExpression(input.whenTrue.get(), sourceUnitId, whenMatched);
        right.type = analyzeExpression(input.whenFalse.get(), sourceUnitId, whenUnmatched);
        return standaloneConditionalType(input, left, right, sourceUnitId, scopeId);
    }

    TypeId SemanticAnalyzer::lambdaResultHint(const ast::LambdaExpr& input,
        const ExecutableSignature& signature, SourceUnitId unit, ScopeId scopeId)
    {
        return lambdaExpressionHint(input, input.exprBody.get(), signature, unit, scopeId);
    }

    TypeId SemanticAnalyzer::lambdaExpressionHint(const ast::LambdaExpr& input, const ast::Expr* value,
        const ExecutableSignature& signature, SourceUnitId unit, ScopeId scopeId)
    {
        value = ast::unparenthesizedExpr(value);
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
        if (const ast::CallExpr* call = dynamic_cast<const ast::CallExpr*>(value);
            call && scopeId != ScopeId::Invalid && !input.parameters.empty() && call->arguments.empty())
        {
            if (const ast::MemberAccessExpr* member = dynamic_cast<const ast::MemberAccessExpr*>(call->callee.get()))
            {
                const TypeId receiver = lambdaExpressionHint(input, member->receiver.get(), signature, unit, scopeId);
                if (receiver != TypeId::Invalid)
                {
                    InvocationProbe probe;
                    const std::vector<SymbolId> candidates = findReceiverMembers(receiver, member->name, MemberKind::Method);
                    if (resolveInvocation(*call, member, member->name, call->typeArguments, {}, candidates,
                                          receiver, unit, scopeId, false, true, false, nullptr, &probe) != SymbolId::Invalid)
                    {
                        return probe.invocation.signature.returnType;
                    }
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
        const ast::NewExpr* creation = dynamic_cast<const ast::NewExpr*>(value);
        const bool canProbe = input.exprBody || (creation && !creation->qualifier && creation->arguments.empty());
        if (value && canProbe && scopeId != ScopeId::Invalid && input.parameters.empty())
        {
            const ExpressionProbe hint = probeExpression(value, unit, scopeId);
            if (!hint.defaultedTypeArguments)
            {
                return hint.type;
            }
        }
        return TypeId::Invalid;
    }

    bool SemanticAnalyzer::isPotentiallyCompatible(const ast::Expr& input, TypeId target,
        SourceUnitId sourceUnitId, ScopeId scopeId)
    {
        const ast::LambdaExpr* lambda = dynamic_cast<const ast::LambdaExpr*>(&input);
        if (lambda)
        {
            target = lambdaTargetType(*lambda, target, sourceUnitId, scopeId);
        }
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
                    && analyzeMethodReference(*reference, target, sourceUnitId, scopeId, false, nullptr, false,
                                              nullptr, false) != TypeId::Invalid);
        }
        if (!lambda || lambda->parameters.size() != signature->parameterTypes.size())
        {
            return false;
        }
        for (std::size_t i = 0; i < lambda->parameters.size(); ++i)
        {
            const ast::ParameterDecl& parameter = *lambda->parameters[i];
            if (parameter.type && parameter.type->objectType != ast::ObjectType::Inferred)
            {
                const TypeId written = writtenLambdaParameterType(parameter, sourceUnitId, scopeId);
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
        if (canInvokeWith(right, left, false))
        {
            return false;
        }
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
                || analyzeMethodReference(*reference, left, sourceUnitId, scopeId, false, &binding, false,
                                          nullptr, false) == TypeId::Invalid))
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

    ReferenceShape SemanticAnalyzer::referenceShape(const ast::MethodRefExpr& input,
    std::size_t arity, SourceUnitId sourceUnitId, ScopeId scopeId, ExecutableSignature* exactSignature)
    {
        const auto [qualifier, typeName] = resolveReferenceQualifier(input, sourceUnitId, scopeId, false);
        if (qualifier == TypeId::Invalid)
        {
            return ReferenceShape::None;
        }
        if (!input.methodName && std::holds_alternative<ArrayType>(queryType(qualifier)))
        {
            if (arity == 1 && exactSignature)
            {
                *exactSignature = ExecutableSignature{.parameterTypes = {typeInt()}, .returnType = qualifier};
            }
            return arity == 1 ? ReferenceShape::Exact : ReferenceShape::None;
        }

        std::vector<SymbolId> candidates;
        const bool superAccess = dynamic_cast<const ast::SuperExpr*>(input.exprQualifier.get()) != nullptr;
        if (input.methodName)
        {
            candidates = findReceiverMembers(qualifier, *input.methodName, MemberKind::Method, superAccess);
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
                || !isMemberAccessible(candidate, sourceUnitId, scopeId, qualifier, superAccess))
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
            if (exactSignature && method.typeParameters.empty())
            {
                const std::unordered_map<SymbolId, TypeId> bindings =
                    receiverBindings(projectReceiver(qualifier, symbol.owner, input.exprQualifier.get()));
                exactSignature->returnType = qualifier;
                if (input.methodName)
                {
                    exactSignature->returnType = substituteType(method.returnType, bindings);
                }
                if (receiver)
                {
                    exactSignature->parameterTypes.push_back(qualifier);
                }
                for (SymbolId parameter : method.parameters)
                {
                    exactSignature->parameterTypes.push_back(substituteType(queryAsVariableSymbol(parameter).type,
                                                                            bindings));
                }
                for (TypeId thrown : method.thrownTypes)
                {
                    exactSignature->thrownTypes.push_back(substituteType(thrown, bindings));
                }
            }
        }
        return shape;
    }

    TypeId SemanticAnalyzer::analyzeMethodReference(const ast::MethodRefExpr& input, TypeId target,
        SourceUnitId sourceUnitId, ScopeId scopeId, bool reportErrors,
        InvocationInfo* binding, bool inferResult, InvocationProbe* inference, bool checkExceptions)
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
        std::vector<SymbolId> contracts;
        const opt<ExecutableSignature> signature = functionalSignature(target, reportErrors ? &contracts : nullptr);
        if (!signature)
        {
            return invalid();
        }

        const auto [qualifier, typeName] = resolveReferenceQualifier(input, sourceUnitId, scopeId, reportErrors);
        if (qualifier == TypeId::Invalid)
        {
            return invalid();
        }
        if (reportErrors)
            for (const auto& argument : input.typeArguments)
                if (resolveType(argument, sourceUnitId, scopeId) == TypeId::Invalid)
                    return invalid();

        const bool returnIgnored = inferResult || signature->returnType == typeVoid();
        const auto accept = [&](InvocationInfo invocation)
        {
            if (checkExceptions && !inferResult && !invocation.signature.thrownTypes.empty())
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
                result.functionalTargets.insert_or_assign(&input,
                    FunctionalTarget{.groundType = target, .signature = *signature,
                        .contracts = smove(contracts), .boundReference = !typeName});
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
                               TypeId receiver) -> opt<InvocationProbe>
        {
            InvocationProbe found{.retainBounds = inference != nullptr};
            const bool superAccess = dynamic_cast<const ast::SuperExpr*>(input.exprQualifier.get()) != nullptr;
            if (resolveInvocation(input, nullptr, name, input.typeArguments, {}, smove(candidates), receiver,
                                  sourceUnitId, scopeId, false, true, superAccess, &parameters, &found, expected)
                == SymbolId::Invalid)
            {
                return std::nullopt;
            }
            return found;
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
            opt<InvocationProbe> selected =
                probe(type.canonicalName, signature->parameterTypes, type.constructors, qualifier);
            if (!selected)
            {
                return invalid();
            }
            selected->invocation.signature.returnType = qualifier;
            return accept(smove(selected->invocation));
        }

        std::vector<SymbolId> staticMethods;
        std::vector<SymbolId> instanceMethods;
        std::vector<SymbolId> inaccessible;
        const bool superAccess = dynamic_cast<const ast::SuperExpr*>(input.exprQualifier.get()) != nullptr;
        for (SymbolId method : findReceiverMembers(qualifier, *input.methodName, MemberKind::Method, superAccess))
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
        opt<InvocationProbe> selected;
        if (typeName)
        {
            selected = probe(*input.methodName, signature->parameterTypes, smove(staticMethods), qualifier);
            if (!signature->parameterTypes.empty()
                && canInvokeWith(signature->parameterTypes.front(), qualifier, false))
            {
                const std::vector<TypeId> arguments(signature->parameterTypes.begin() + 1,
                                                    signature->parameterTypes.end());
                opt<InvocationProbe> unbound =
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
            || (!returnIgnored && !canInvokeWith(selected->invocation.signature.returnType, signature->returnType, true)))
        {
            if (reportErrors && !selected && !inaccessible.empty())
            {
                noticeError(SemanticErrorKind::InaccessibleSymbol, sourceUnitId, input.range, inaccessible, {qualifier},
                            std::nullopt, *input.methodName);
            }
            return invalid();
        }
        InvocationInfo invocation = smove(selected->invocation);
        if (inference)
        {
            *inference = smove(*selected);
        }
        return accept(smove(invocation));
    }

    TypeId SemanticAnalyzer::writtenLambdaParameterType(const ast::ParameterDecl& parameter,
        SourceUnitId unit, ScopeId scope)
    {
        TypeId written = resolveType(*parameter.type, unit, scope, false);
        for (std::size_t depth = 0; written != TypeId::Invalid
             && depth < parameter.dimensions.size() + parameter.varargs.has_value(); ++depth)
        {
            written = addType(ArrayType{.component = written});
        }
        return written;
    }

    TypeId SemanticAnalyzer::lambdaTargetType(const ast::LambdaExpr& lambda, TypeId target,
        SourceUnitId unit, ScopeId scope)
    {
        if (target == TypeId::Invalid)
        {
            return target;
        }
        const DeclaredType* declared = std::get_if<DeclaredType>(&queryType(target));
        if (!declared || lambda.parameters.empty() || std::ranges::any_of(lambda.parameters,
            [](const uptr<ast::ParameterDecl>& parameter)
            {
                return !parameter->type || parameter->type->objectType == ast::ObjectType::Inferred;
            }))
        {
            return target;
        }
        ExecutableSymbol inference;
        DeclaredType open = *declared;
        const std::vector<SymbolId>& parameters = queryAsTypeSymbol(declared->declaration).typeParameters;
        const std::size_t count = std::min(parameters.size(), declared->arguments.size());
        for (std::size_t i = 0; i < count; ++i)
        {
            if (std::holds_alternative<WildcardType>(queryType(declared->arguments[i])))
            {
                inference.typeParameters.push_back(parameters[i]);
                open.arguments[i] = addType(TypeVariable{.declaration = parameters[i]});
            }
        }
        if (inference.typeParameters.empty())
        {
            return target;
        }

        const opt<ExecutableSignature> signature = functionalSignature(addType(smove(open)));
        if (!signature || signature->parameterTypes.size() != lambda.parameters.size())
        {
            return target;
        }
        std::vector<InferenceConstraint> constraints;
        for (std::size_t i = 0; i < lambda.parameters.size(); ++i)
        {
            const TypeId written = writtenLambdaParameterType(*lambda.parameters[i], unit, scope);
            if (written == TypeId::Invalid || std::holds_alternative<PrimitiveType>(queryType(written)))
            {
                continue;
            }
            collectInferenceConstraints(inference, signature->parameterTypes[i], written, InferenceRelation::Equal,
                                        constraints);
        }
        std::unordered_map<SymbolId, TypeId> bindings;
        if (!solveInferenceConstraints(inference, constraints, bindings) || bindings.empty())
        {
            return target;
        }

        DeclaredType ground = *declared;
        for (std::size_t i = 0; i < count; ++i)
        {
            if (const auto binding = bindings.find(parameters[i]); binding != bindings.end())
            {
                ground.arguments[i] = binding->second;
            }
        }
        const TypeId grounded = addType(smove(ground));
        if (!canInvokeWith(grounded, target, false))
        {
            return target;
        }
        const std::unordered_map<SymbolId, TypeId> groundBindings = receiverBindings(grounded);
        for (const auto& [parameter, argument] : bindings)
        {
            for (TypeId bound : queryAsTypeParameterSymbol(parameter).upperBounds)
            {
                if (!canInvokeWith(argument, substituteType(bound, groundBindings), false))
                {
                    return target;
                }
            }
        }
        return grounded;
    }

    opt<ExecutableSignature> SemanticAnalyzer::functionalSignature(TypeId target, std::vector<SymbolId>* contracts)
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
                opt<ExecutableSignature> candidate = functionalSignature(bound, contracts);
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
                if (contracts && !jcutils::contains(*contracts, method))
                    contracts->push_back(method);
                if (sam != SymbolId::Invalid && !hidesMethod(sam, method))
                {
                    const SymbolRecord& previous = querySymbol(sam);
                    const ExecutableSymbol& prior = queryAsExecutableSymbol(sam);
                    const auto priorBindings = receiverBindings(projectReceiver(target, previous.owner));
                    auto bindings = receiverBindings(projectReceiver(target, querySymbol(method).owner));
                    if (prior.typeParameters.size() != executable.typeParameters.size())
                        return std::nullopt;
                    for (std::size_t i = 0; i < prior.typeParameters.size(); ++i)
                    {
                        bindings.try_emplace(executable.typeParameters[i],
                                             addType(TypeVariable{.declaration = prior.typeParameters[i]}));
                    }
                    if (previous.name != name
                        || !std::ranges::equal(prior.parameters, executable.parameters,
                                               [&](SymbolId left, SymbolId right)
                                               {
                                                   return sameInvocationType(
                                                       substituteType(queryAsVariableSymbol(left).type, priorBindings),
                                                       substituteType(queryAsVariableSymbol(right).type, bindings));
                                               }))
                    {
                        return std::nullopt;
                    }
                    const TypeId priorReturn = substituteType(prior.returnType, priorBindings);
                    const TypeId returnType = substituteType(executable.returnType, bindings);
                    if (priorReturn == TypeId::Invalid || returnType == TypeId::Invalid)
                        return std::nullopt;
                    if (sameInvocationType(priorReturn, returnType))
                        continue;
                    if (std::holds_alternative<PrimitiveType>(queryType(priorReturn))
                        || std::holds_alternative<PrimitiveType>(queryType(returnType)))
                        return std::nullopt;
                    if (canInvokeWith(priorReturn, returnType, false))
                    {
                        continue;
                    }
                    if (!canInvokeWith(returnType, priorReturn, false))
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
