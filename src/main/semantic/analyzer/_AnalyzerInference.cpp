#include "SemanticAnalyzer.h"

#include <algorithm>

namespace javac::semantic
{
    TypeId SemanticAnalyzer::inferDiamondInterface(TypeId type, TypeId expected)
    {
        DeclaredType open = std::get<DeclaredType>(queryType(type));
        ExecutableSymbol signature{.typeParameters = queryAsTypeSymbol(open.declaration).typeParameters};
        for (SymbolId parameter : signature.typeParameters)
        {
            open.arguments.push_back(addType(TypeVariable{.declaration = parameter}));
        }
        const TypeId candidate = addType(smove(open));
        auto bindings = receiverBindings(type);
        std::vector<InferenceConstraint> constraints;
        collectInferenceConstraints(signature, candidate, expected, InferenceRelation::UpperBound, constraints);
        if (!solveInferenceConstraints(signature, constraints, bindings))
        {
            return TypeId::Invalid;
        }
        for (SymbolId parameter : signature.typeParameters)
        {
            if (!bindings.contains(parameter))
            {
                const std::vector<TypeId>& bounds = queryAsTypeParameterSymbol(parameter).upperBounds;
                if (bounds.empty())
                {
                    const SymbolId object = resolveTypeSymbol(JAVA_LANG_OBJECT, SourceUnitId::Invalid);
                    if (object == SymbolId::Invalid)
                    {
                        return TypeId::Invalid;
                    }
                    bindings.emplace(parameter, addType(DeclaredType{.declaration = object}));
                }
                else
                {
                    bindings.emplace(parameter, substituteType(bounds.front(), bindings));
                }
            }
            for (TypeId bound : queryAsTypeParameterSymbol(parameter).upperBounds)
            {
                if (!canInvokeWith(bindings.at(parameter), substituteType(bound, bindings), false))
                {
                    return TypeId::Invalid;
                }
            }
        }
        return substituteType(candidate, bindings);
    }

    void SemanticAnalyzer::collectInferenceConstraints(const ExecutableSymbol& method, TypeId formal, TypeId actual,
        InferenceRelation relation, std::vector<InferenceConstraint>& constraints)
    {
        if (formal == TypeId::Invalid || actual == TypeId::Invalid)
        {
            return;
        }
        using enum InferenceRelation;
        const TypeRecord& expected = queryType(formal);
        const TypeRecord& provided = queryType(actual);
        if (const WildcardType* wildcard = std::get_if<WildcardType>(&expected))
        {
            if (wildcard->kind == WildcardKind::Unbounded)
            {
                return;
            }
            const WildcardType* other = std::get_if<WildcardType>(&provided);
            const CapturedType* capture = std::get_if<CapturedType>(&provided);
            if (relation == Equal && capture)
            {
                const WildcardType& captured = std::get<WildcardType>(queryType(capture->wildcard));
                if (captured.kind == wildcard->kind)
                {
                    collectInferenceConstraints(method, wildcard->bound, captured.bound, Equal, constraints);
                }
                return;
            }
            if (other)
            {
                actual = other->bound;
            }
            else if (capture && wildcard->kind == WildcardKind::Super)
            {
                actual = capture->lowerBound;
            }
            const InferenceRelation bound = wildcard->kind == WildcardKind::Extends ? LowerBound : UpperBound;
            collectInferenceConstraints(method, wildcard->bound, actual, bound, constraints);
            return;
        }
        if (const WildcardType* wildcard = std::get_if<WildcardType>(&provided))
        {
            if (wildcard->kind == WildcardKind::Unbounded)
            {
                return;
            }
            const InferenceRelation bound = wildcard->kind == WildcardKind::Extends ? UpperBound : LowerBound;
            collectInferenceConstraints(method, formal, wildcard->bound, bound, constraints);
            return;
        }
        const TypeVariable* expectedVariable = std::get_if<TypeVariable>(&expected);
        const TypeVariable* providedVariable = std::get_if<TypeVariable>(&provided);
        const bool formalInference = expectedVariable && jcutils::contains(method.typeParameters,
                                                                           expectedVariable->declaration);
        const bool actualInference = providedVariable && jcutils::contains(method.typeParameters,
                                                                           providedVariable->declaration);
        if (actualInference && !std::holds_alternative<SpecialType>(expected))
        {
            InferenceRelation inverse = relation;
            if (relation == LowerBound)
            {
                inverse = UpperBound;
            }
            else if (relation == UpperBound)
            {
                inverse = LowerBound;
            }
            if (!formalInference || expectedVariable->declaration != providedVariable->declaration)
            {
                constraints.push_back({providedVariable->declaration, formal, inverse});
            }
        }
        if (formalInference)
        {
            if (std::holds_alternative<SpecialType>(provided)
                || (actualInference && expectedVariable->declaration == providedVariable->declaration))
            {
                return;
            }
            if (const PrimitiveType* primitive = std::get_if<PrimitiveType>(&provided))
            {
                const SymbolId boxed = resolveTypeSymbol(boxedPrimitiveName(*primitive), SourceUnitId::Invalid);
                if (boxed == SymbolId::Invalid)
                {
                    return;
                }
                actual = addType(DeclaredType{.declaration = boxed});
            }
            constraints.push_back({expectedVariable->declaration, actual, relation});
            return;
        }
        if (const ArrayType* array = std::get_if<ArrayType>(&expected))
        {
            if (const ArrayType* value = std::get_if<ArrayType>(&provided))
            {
                if (!std::holds_alternative<PrimitiveType>(queryType(value->component)))
                {
                    collectInferenceConstraints(method, array->component, value->component, relation, constraints);
                }
            }
            return;
        }

        const DeclaredType* left = std::get_if<DeclaredType>(&expected);
        const DeclaredType* right = std::get_if<DeclaredType>(&provided);
        if (relation == UpperBound && right)
        {
            const TypeId projected = projectReceiver(formal, right->declaration);
            if (projected == TypeId::Invalid)
            {
                return;
            }
            left = std::get_if<DeclaredType>(&queryType(projected));
        }
        else if (relation == LowerBound && left)
        {
            if (const PrimitiveType* primitive = std::get_if<PrimitiveType>(&provided))
            {
                const SymbolId boxed = resolveTypeSymbol(boxedPrimitiveName(*primitive), SourceUnitId::Invalid);
                if (boxed == SymbolId::Invalid)
                {
                    return;
                }
                actual = addType(DeclaredType{.declaration = boxed});
            }
            const TypeId projected = projectReceiver(actual, left->declaration);
            if (projected == TypeId::Invalid)
            {
                return;
            }
            right = std::get_if<DeclaredType>(&queryType(projected));
        }
        if (left && right && left->declaration == right->declaration && left->arguments.size() == right->arguments.size())
        {
            for (std::size_t i = 0; i < left->arguments.size(); ++i)
            {
                collectInferenceConstraints(method, left->arguments[i], right->arguments[i], Equal, constraints);
            }
        }
    }

    bool SemanticAnalyzer::mentionsInferenceVariable(TypeId type, std::span<const SymbolId> variables)
    {
        if (type == TypeId::Invalid)
        {
            return false;
        }
        const TypeRecord& record = queryType(type);
        if (const TypeVariable* variable = std::get_if<TypeVariable>(&record))
        {
            return jcutils::contains(variables, variable->declaration);
        }
        if (const ArrayType* array = std::get_if<ArrayType>(&record))
        {
            return mentionsInferenceVariable(array->component, variables);
        }
        if (const WildcardType* wildcard = std::get_if<WildcardType>(&record))
        {
            return mentionsInferenceVariable(wildcard->bound, variables);
        }
        const auto mentions = [&](TypeId component) { return mentionsInferenceVariable(component, variables); };
        if (const DeclaredType* declared = std::get_if<DeclaredType>(&record))
        {
            return mentions(declared->enclosingType) || std::ranges::any_of(declared->arguments, mentions);
        }
        if (const IntersectionType* intersection = std::get_if<IntersectionType>(&record))
        {
            return std::ranges::any_of(intersection->bounds, mentions);
        }
        return false;
    }

    void SemanticAnalyzer::collectSharedGenericUpperBounds(const ExecutableSymbol& method, TypeId first,
        TypeId second, std::vector<InferenceConstraint>& bounds)
    {
        std::vector<TypeId> pending{first};
        std::unordered_set<SymbolId> visited;
        while (!pending.empty())
        {
            const TypeId type = pending.back();
            pending.pop_back();
            if (type == TypeId::Invalid)
            {
                continue;
            }
            const DeclaredType* declared = std::get_if<DeclaredType>(&queryType(type));
            if (!declared || !visited.insert(declared->declaration).second)
            {
                continue;
            }
            if (!declared->arguments.empty())
            {
                const TypeId projected = projectReceiver(second, declared->declaration);
                if (projected != TypeId::Invalid)
                {
                    const DeclaredType& other = std::get<DeclaredType>(queryType(projected));
                    for (std::size_t i = 0; i < std::min(declared->arguments.size(), other.arguments.size()); ++i)
                    {
                        const TypeId left = declared->arguments[i];
                        const TypeId right = other.arguments[i];
                        if (!std::holds_alternative<WildcardType>(queryType(left))
                            && !std::holds_alternative<WildcardType>(queryType(right)))
                        {
                            collectInferenceConstraints(method, left, right, InferenceRelation::Equal, bounds);
                        }
                    }
                }
            }
            const TypeSymbol& symbol = queryAsTypeSymbol(declared->declaration);
            const std::unordered_map<SymbolId, TypeId> replacements = receiverBindings(type);
            pending.push_back(substituteType(symbol.superclass, replacements));
            for (TypeId parent : symbol.interfaces)
            {
                pending.push_back(substituteType(parent, replacements));
            }
        }
    }

    void SemanticAnalyzer::incorporateInferenceConstraints(const ExecutableSymbol& method,
        std::vector<InferenceConstraint>& bounds)
    {
        using enum InferenceRelation;
        // Derived bounds join the same worklist so their complementary pairs are reduced as well.
        for (std::size_t i = 0; i < bounds.size(); ++i)
        {
            const InferenceConstraint current = bounds[i];
            std::vector<InferenceConstraint> derived;
            for (std::size_t j = 0; j < i; ++j)
            {
                const InferenceConstraint other = bounds[j];
                if (current.variable != other.variable)
                {
                    continue;
                }
                if (!mentionsInferenceVariable(current.type, method.typeParameters)
                    && !mentionsInferenceVariable(other.type, method.typeParameters))
                {
                    continue;
                }

                if (current.relation == Equal && other.relation == Equal)
                {
                    const std::size_t first = derived.size();
                    collectInferenceConstraints(method, current.type, other.type, Equal, derived);
                    for (std::size_t k = first; k < derived.size(); ++k)
                    {
                        derived[k].explicitLambdaParameter = derived[k].relation == Equal
                            && (current.explicitLambdaParameter || other.explicitLambdaParameter);
                    }
                }
                else if (current.relation == UpperBound && other.relation == UpperBound)
                {
                    collectSharedGenericUpperBounds(method, current.type, other.type, derived);
                }
                else if (current.relation != other.relation)
                {
                    TypeId upper = current.type;
                    TypeId lower = other.type;
                    if (other.relation == UpperBound || current.relation == LowerBound)
                    {
                        upper = other.type;
                        lower = current.type;
                    }
                    collectInferenceConstraints(method, upper, lower, LowerBound, derived);
                }
            }
            for (const InferenceConstraint& bound : derived)
            {
                const bool known = std::ranges::any_of(bounds, [&](const InferenceConstraint& existing)
                {
                    return existing.variable == bound.variable && existing.relation == bound.relation
                        && (!bound.explicitLambdaParameter || existing.explicitLambdaParameter)
                        && sameInvocationType(existing.type, bound.type);
                });
                if (!known)
                {
                    bounds.push_back(bound);
                }
            }
        }
    }

    bool SemanticAnalyzer::solveInferenceConstraints(const ExecutableSymbol& method,
        std::span<const InferenceConstraint> constraints, std::unordered_map<SymbolId, TypeId>& bindings,
        bool useCaptureDefaults)
    {
        using enum InferenceRelation;
        std::vector<InferenceConstraint> incorporated;
        std::vector<InferenceConstraint> captures;
        for (const InferenceConstraint& constraint : constraints)
        {
            if (constraint.relation == Capture)
            {
                captures.push_back(constraint);
            }
            else
            {
                incorporated.push_back(constraint);
            }
        }
        for (SymbolId variable : method.typeParameters)
        {
            for (TypeId bound : queryAsTypeParameterSymbol(variable).upperBounds)
            {
                if (mentionsInferenceVariable(bound, method.typeParameters))
                {
                    const TypeId type = addType(TypeVariable{.declaration = variable});
                    collectInferenceConstraints(method, type, bound, UpperBound, incorporated);
                }
            }
        }
        incorporateInferenceConstraints(method, incorporated);
        std::vector<InferenceConstraint> captureBounds;
        for (const InferenceConstraint& capture : captures)
        {
            const DeclaredType& source = std::get<DeclaredType>(queryType(capture.type));
            const WildcardType& wildcard = std::get<WildcardType>(queryType(source.arguments[capture.captureIndex]));
            if (wildcard.kind != WildcardKind::Super)
            {
                continue;
            }
            for (const InferenceConstraint& bound : incorporated)
            {
                if (bound.variable == capture.variable && bound.relation == LowerBound
                    && !mentionsInferenceVariable(bound.type, method.typeParameters))
                {
                    collectInferenceConstraints(method, wildcard.bound, bound.type, LowerBound, captureBounds);
                }
            }
        }
        if (!captureBounds.empty())
        {
            incorporated.insert(incorporated.end(), captureBounds.begin(), captureBounds.end());
            incorporateInferenceConstraints(method, incorporated);
        }
        std::vector<InferenceConstraint> materialized = incorporated;
        for (std::size_t step = 0; step <= captures.size(); ++step)
        {
            bool anyChanged = false;
            for (std::size_t pass = 0; pass <= method.typeParameters.size(); ++pass)
            {
                bool changed = false;
                if (!resolveInferenceBounds(method, materialized, bindings, changed))
                {
                    return false;
                }
                if (!changed)
                {
                    break;
                }
                anyChanged = true;
            }
            if (captures.empty() || (!anyChanged && step > 0) || step == captures.size())
            {
                break;
            }
            materialized = incorporated;
            resolveInferenceCaptures(method, captures, bindings, materialized, useCaptureDefaults);
            if (materialized.size() == incorporated.size())
            {
                break;
            }
            incorporateInferenceConstraints(method, materialized);
        }
        return true;
    }

    bool SemanticAnalyzer::matchesCaptureUpperBound(TypeId argument, TypeId expected)
    {
        const CapturedType* capture = std::get_if<CapturedType>(&queryType(argument));
        return capture && canInvokeWith(capture->upperBound, expected, false)
            && canInvokeWith(expected, capture->upperBound, false);
    }

    bool SemanticAnalyzer::matchesInvocationCaptureProjection(TypeId argument, TypeId expected,
        std::span<const TypeId> explicitTypes)
    {
        const DeclaredType* target = std::get_if<DeclaredType>(&queryType(expected));
        if (!target || target->arguments.empty() || explicitTypes.empty())
        {
            return false;
        }
        const TypeId projected = projectReceiver(argument, target->declaration);
        if (projected == TypeId::Invalid)
        {
            return false;
        }
        const DeclaredType& actual = std::get<DeclaredType>(queryType(projected));
        return std::ranges::equal(actual.arguments, target->arguments, [&](TypeId from, TypeId to)
        {
            return sameInvocationType(from, to) || (matchesCaptureUpperBound(from, to)
                && std::ranges::any_of(explicitTypes, [&](TypeId type) { return sameInvocationType(type, to); }));
        });
    }

    void SemanticAnalyzer::resolveInferenceCaptures(const ExecutableSymbol& method,
        std::span<const InferenceConstraint> captures, const std::unordered_map<SymbolId, TypeId>& bindings,
        std::vector<InferenceConstraint>& bounds, bool useDefaults)
    {
        const std::size_t ordinary = bounds.size();
        for (const InferenceConstraint& capture : captures)
        {
            TypeId source = substituteType(capture.type, bindings);
            if (mentionsInferenceVariable(source, method.typeParameters))
            {
                if (!useDefaults || capture.captureFallback == TypeId::Invalid
                    || mentionsInferenceVariable(capture.captureFallback, method.typeParameters))
                {
                    continue;
                }
                source = capture.captureFallback;
            }
            const TypeId converted = captureConversion(*capture.captureSite, source);
            const DeclaredType& declared = std::get<DeclaredType>(queryType(converted));
            TypeId argument = declared.arguments[capture.captureIndex];

            // An explicitly typed lambda can fix this invocation's inferred argument to the capture's upper bound.
            for (std::size_t i = 0; i < ordinary; ++i)
            {
                const InferenceConstraint& bound = bounds[i];
                if (bound.variable == capture.variable && bound.explicitLambdaParameter
                    && matchesCaptureUpperBound(argument, bound.type))
                {
                    argument = bound.type;
                    break;
                }
            }
            bounds.push_back({capture.variable, argument, InferenceRelation::Equal});
        }
    }

    bool SemanticAnalyzer::resolveInferenceBounds(const ExecutableSymbol& method,
        std::span<const InferenceConstraint> bounds, std::unordered_map<SymbolId, TypeId>& bindings, bool& changed)
    {
        using enum InferenceRelation;
        for (SymbolId variable : method.typeParameters)
        {
            TypeId equal = TypeId::Invalid;
            TypeId lower = TypeId::Invalid;
            std::vector<TypeId> upper;
            for (const InferenceConstraint& constraint : bounds)
            {
                if (constraint.variable != variable)
                {
                    continue;
                }
                const TypeId type = substituteType(constraint.type, bindings);
                if (mentionsInferenceVariable(type, method.typeParameters)
                    || (std::holds_alternative<TypeVariable>(queryType(constraint.type))
                        && mentionsInferenceVariable(constraint.type, method.typeParameters)))
                {
                    continue;
                }
                if (constraint.relation == Equal)
                {
                    if (equal != TypeId::Invalid && !sameInvocationType(equal, type))
                    {
                        return false;
                    }
                    equal = type;
                }
                else if (constraint.relation == LowerBound)
                {
                    lower = lower == TypeId::Invalid ? type : commonReferenceType(lower, type);
                }
                else
                {
                    upper.push_back(type);
                }
            }
            TypeId chosen = equal;
            if (chosen == TypeId::Invalid)
            {
                chosen = lower;
            }
            if (chosen == TypeId::Invalid && !upper.empty())
            {
                if (const auto existing = bindings.find(variable); existing != bindings.end())
                {
                    chosen = existing->second;
                }
                for (TypeId bound : queryAsTypeParameterSymbol(variable).upperBounds)
                {
                    const TypeId substituted = substituteType(bound, bindings);
                    if (substituted == TypeId::Invalid)
                    {
                        continue;
                    }
                    if (const auto* declared = std::get_if<DeclaredType>(&queryType(substituted));
                        declared && declared->arguments.empty())
                    {
                        upper.push_back(substituted);
                    }
                }
                const auto covers = [&](TypeId candidate)
                {
                    return std::ranges::all_of(upper, [&](TypeId bound)
                    {
                        return canInvokeWith(candidate, bound, false);
                    });
                };
                if (chosen == TypeId::Invalid || !covers(chosen))
                {
                    const auto narrowest = std::ranges::find_if(upper, covers);
                    if (narrowest != upper.end())
                    {
                        chosen = *narrowest;
                    }
                    else
                    {
                        for (TypeId bound : upper)
                        {
                            const DeclaredType* declared = std::get_if<DeclaredType>(&queryType(bound));
                            if (!declared || queryAsTypeSymbol(declared->declaration).kind != TypeDeclarationKind::Class)
                            {
                                continue;
                            }
                            const bool isFinal = jcutils::contains(querySymbol(declared->declaration).modifiers,
                                                                    FlagType::Final);
                            const bool incompatible = std::ranges::any_of(upper, [&](TypeId other)
                            {
                                const DeclaredType* type = std::get_if<DeclaredType>(&queryType(other));
                                if (isFinal)
                                {
                                    return !canInvokeWith(bound, other, false);
                                }
                                return type && queryAsTypeSymbol(type->declaration).kind == TypeDeclarationKind::Class
                                    && !canInvokeWith(bound, other, false) && !canInvokeWith(other, bound, false);
                            });
                            if (incompatible)
                            {
                                return false;
                            }
                        }
                        chosen = addType(IntersectionType{.bounds = upper});
                    }
                }
            }
            if (chosen == TypeId::Invalid)
            {
                continue;
            }
            if ((lower != TypeId::Invalid && !canInvokeWith(lower, chosen, false))
                || !std::ranges::all_of(upper, [&](TypeId bound) { return canInvokeWith(chosen, bound, false); }))
            {
                return false;
            }
            const auto previous = bindings.find(variable);
            if (previous == bindings.end() || !sameInvocationType(previous->second, chosen))
            {
                bindings.insert_or_assign(variable, chosen);
                changed = true;
            }
        }
        return true;
    }

    void SemanticAnalyzer::importInvocationBounds(ExecutableSymbol& method, const InvocationProbe& invocation,
        TypeId target, std::vector<InferenceConstraint>& bounds, const ast::Expr* captureSite)
    {
        std::unordered_map<SymbolId, SymbolId> variables;
        std::unordered_map<SymbolId, TypeId> replacements;
        for (SymbolId source : invocation.variables)
        {
            const SymbolId variable = addSymbol(SymbolRecord{
                .name = querySymbol(source).name,
                .data = TypeParameterSymbol{}
            });
            variables.emplace(source, variable);
            replacements.emplace(source, addType(TypeVariable{.declaration = variable}));
            method.typeParameters.push_back(variable);
        }
        for (SymbolId source : invocation.variables)
        {
            TypeParameterSymbol& variable = queryAsTypeParameterSymbol(variables.at(source));
            for (TypeId bound : queryAsTypeParameterSymbol(source).upperBounds)
            {
                const TypeId type = substituteType(bound, replacements);
                variable.upperBounds.push_back(type);
                if (const DeclaredType* declared = std::get_if<DeclaredType>(&queryType(type));
                    !declared || queryAsTypeSymbol(declared->declaration).binaryName != JAVA_LANG_OBJECT)
                {
                    collectInferenceConstraints(method, replacements.at(source), type, InferenceRelation::UpperBound,
                                                bounds);
                }
            }
        }
        for (const InferenceConstraint& bound : invocation.bounds)
        {
            InferenceConstraint imported = bound;
            imported.variable = variables.at(bound.variable);
            imported.type = substituteType(bound.type, replacements);
            imported.captureFallback = substituteType(bound.captureFallback, replacements);
            bounds.push_back(imported);
        }
        TypeId returned = substituteType(invocation.openReturn, replacements);
        const DeclaredType* declared = std::get_if<DeclaredType>(&queryType(returned));
        if (captureSite && declared)
        {
            DeclaredType converted = *declared;
            for (std::size_t i = 0; i < declared->arguments.size(); ++i)
            {
                if (!std::holds_alternative<WildcardType>(queryType(declared->arguments[i])))
                {
                    continue;
                }
                const SymbolId variable = addSymbol(SymbolRecord{.data = TypeParameterSymbol{}});
                method.typeParameters.push_back(variable);
                converted.arguments[i] = addType(TypeVariable{.declaration = variable});
                bounds.push_back({
                    .variable = variable,
                    .type = returned,
                    .relation = InferenceRelation::Capture,
                    .captureSite = captureSite,
                    .captureIndex = i,
                    .captureFallback = invocation.invocation.signature.returnType
                });
            }
            if (converted.arguments != declared->arguments)
            {
                returned = addType(smove(converted));
            }
        }
        collectInferenceConstraints(method, target, returned, InferenceRelation::LowerBound, bounds);
    }

    bool SemanticAnalyzer::completeInferenceBindings(const ExecutableSymbol& method,
        std::unordered_map<SymbolId, TypeId>& bindings, bool& defaulted)
    {
        std::vector<SymbolId> unresolved;
        for (SymbolId variable : method.typeParameters)
        {
            if (!bindings.contains(variable))
            {
                unresolved.push_back(variable);
            }
        }
        while (!unresolved.empty())
        {
            const std::size_t before = unresolved.size();
            std::vector<InferenceConstraint> upper;
            for (SymbolId variable : unresolved)
            {
                std::vector<TypeId> bounds = queryAsTypeParameterSymbol(variable).upperBounds;
                for (TypeId& bound : bounds)
                {
                    bound = substituteType(bound, bindings);
                }
                if (std::ranges::any_of(bounds, [&](TypeId bound)
                    { return mentionsInferenceVariable(bound, unresolved); }))
                {
                    continue;
                }

                const bool isThrown = std::ranges::any_of(method.thrownTypes, [&](TypeId thrown)
                {
                    const TypeVariable* type = std::get_if<TypeVariable>(&queryType(thrown));
                    return type && type->declaration == variable;
                });
                if (isThrown)
                {
                    const SymbolId runtime = resolveTypeSymbol(JAVA_LANG_RUNTIME_EXCEPTION, SourceUnitId::Invalid);
                    if (runtime != SymbolId::Invalid)
                    {
                        const TypeId unchecked = addType(DeclaredType{.declaration = runtime});
                        if (std::ranges::all_of(bounds, [&](TypeId bound)
                            { return isType(bound, JAVA_LANG_OBJECT) || isType(bound, JAVA_LANG_THROWABLE)
                                || isType(bound, JAVA_LANG_EXCEPTION); }))
                        {
                            bindings.emplace(variable, unchecked);
                            defaulted = true;
                            continue;
                        }
                    }
                }
                if (bounds.empty())
                {
                    const SymbolId object = resolveTypeSymbol(JAVA_LANG_OBJECT, SourceUnitId::Invalid);
                    if (object == SymbolId::Invalid)
                    {
                        return false;
                    }
                    bounds.push_back(addType(DeclaredType{.declaration = object}));
                }
                for (TypeId bound : bounds)
                {
                    upper.push_back({variable, bound, InferenceRelation::UpperBound});
                }
            }
            bool changed = false;
            if (!resolveInferenceBounds(method, upper, bindings, changed))
            {
                return false;
            }
            defaulted |= changed;
            std::erase_if(unresolved, [&](SymbolId variable) { return bindings.contains(variable); });
            if (unresolved.size() == before)
            {
                break;
            }
        }

        // Recursive upper bounds need all replacements before any of the bounds are substituted.
        std::vector<SymbolId> replacements;
        for (SymbolId variable : unresolved)
        {
            const SymbolId replacement = addSymbol(SymbolRecord{
                .name = querySymbol(variable).name,
                .data = TypeParameterSymbol{}
            });
            replacements.push_back(replacement);
            bindings.emplace(variable, addType(TypeVariable{.declaration = replacement}));
        }
        for (std::size_t i = 0; i < unresolved.size(); ++i)
        {
            TypeParameterSymbol& replacement = queryAsTypeParameterSymbol(replacements[i]);
            for (TypeId bound : queryAsTypeParameterSymbol(unresolved[i]).upperBounds)
            {
                replacement.upperBounds.push_back(substituteType(bound, bindings));
            }
        }
        defaulted |= !replacements.empty();
        return true;
    }

    void SemanticAnalyzer::collectFunctionalThrows(const ExecutableSymbol& method,
        const ExecutableSignature& function, const ExecutableSignature& contextual, std::span<const TypeId> thrown,
        SourceUnitId unit, std::vector<InferenceConstraint>& bounds)
    {
        if (function.thrownTypes.empty())
        {
            return;
        }
        for (TypeId exception : thrown)
        {
            if (isUncheckedException(exception, unit))
            {
                continue;
            }
            bool covered = false;
            for (std::size_t i = 0; i < std::min(function.thrownTypes.size(), contextual.thrownTypes.size()); ++i)
            {
                if (!mentionsInferenceVariable(function.thrownTypes[i], method.typeParameters)
                    && canInvokeWith(exception, contextual.thrownTypes[i], false))
                {
                    covered = true;
                    break;
                }
            }
            if (!covered)
            {
                for (TypeId allowed : function.thrownTypes)
                {
                    collectInferenceConstraints(method, allowed, exception, InferenceRelation::LowerBound, bounds);
                }
            }
        }
    }

    bool SemanticAnalyzer::deferPolyConstraint(const ExecutableSymbol& method, const ExecutableSignature& function,
        DeferredPolyConstraints& deferred, PolyConstraintKind kind, bool parameterInputs, bool returnInputs)
    {
        DeferredPolyConstraint constraint{.kind = kind};
        for (SymbolId variable : method.typeParameters)
        {
            const std::span<const SymbolId> sought(&variable, 1);
            const auto mentions = [&](TypeId type) { return mentionsInferenceVariable(type, sought); };
            const bool parameter = parameterInputs && std::ranges::any_of(function.parameterTypes, mentions);
            const bool returned = returnInputs && mentions(function.returnType);
            const bool thrown = kind == PolyConstraintKind::CheckedExceptions
                && std::ranges::any_of(function.thrownTypes, mentions);
            if (parameter || returned)
            {
                if (std::ranges::none_of(deferred.resolvedInputs, [&](const InferenceConstraint& fixed)
                    {
                        return fixed.variable == variable
                            && (!fixed.provisionalExceptionInput || (kind == PolyConstraintKind::CheckedExceptions
                                && returned && thrown && !parameter));
                    }))
                {
                    constraint.inputs.push_back(variable);
                    if (returned && thrown && !parameter)
                    {
                        constraint.provisionalInputs.push_back(variable);
                        constraint.outputs.push_back(variable);
                    }
                }
            }
            else if ((kind == PolyConstraintKind::Compatibility && mentions(function.returnType)) || thrown)
            {
                constraint.outputs.push_back(variable);
            }
        }
        if (constraint.inputs.empty())
        {
            return false;
        }
        deferred.pending.push_back(smove(constraint));
        return true;
    }

    bool SemanticAnalyzer::resolveDeferredInferenceInputs(const ExecutableSymbol& method,
        std::span<const InferenceConstraint> bounds, std::span<const DeferredPolyConstraint> deferred,
        std::unordered_map<SymbolId, TypeId>& bindings, std::vector<InferenceConstraint>& resolved, bool& defaulted)
    {
        std::vector<std::vector<std::size_t>> prerequisites(deferred.size());
        for (std::size_t i = 0; i < deferred.size(); ++i)
        {
            std::vector<SymbolId> involved = deferred[i].inputs;
            for (std::size_t next = 0; next < involved.size(); ++next)
            {
                const SymbolId variable = involved[next];
                for (const InferenceConstraint& bound : bounds)
                {
                    if (bound.variable == variable)
                    {
                        for (SymbolId related : method.typeParameters)
                        {
                            if (!jcutils::contains(involved, related)
                                && mentionsInferenceVariable(bound.type, std::span<const SymbolId>(&related, 1)))
                            {
                                involved.push_back(related);
                            }
                        }
                    }
                    else if (!jcutils::contains(involved, bound.variable)
                             && mentionsInferenceVariable(bound.type, std::span<const SymbolId>(&variable, 1)))
                    {
                        involved.push_back(bound.variable);
                    }
                }
            }
            for (std::size_t j = 0; j < deferred.size(); ++j)
            {
                if (i != j && std::ranges::any_of(deferred[j].outputs,
                    [&](SymbolId variable) { return jcutils::contains(involved, variable); }))
                {
                    prerequisites[i].push_back(j);
                }
            }
        }

        const auto reachable = [&](std::size_t start)
        {
            std::vector<bool> visited(deferred.size());
            std::vector<std::size_t> pending{start};
            visited[start] = true;
            for (std::size_t next = 0; next < pending.size(); ++next)
            {
                for (std::size_t edge : prerequisites[pending[next]])
                {
                    if (!visited[edge])
                    {
                        visited[edge] = true;
                        pending.push_back(edge);
                    }
                }
            }
            return visited;
        };
        std::size_t selected = 0;
        const auto independent = std::ranges::find_if(prerequisites, [](const std::vector<std::size_t>& dependency)
        {
            return dependency.empty();
        });
        if (independent != prerequisites.end())
        {
            selected = static_cast<std::size_t>(independent - prerequisites.begin());
        }
        else
        {
            // Prefer a compatibility constraint within a cycle that has no outside prerequisite.
            bool found = false;
            for (std::size_t i = 0; i < deferred.size(); ++i)
            {
                const std::vector<bool> dependencies = reachable(i);
                bool hasOutsideDependency = false;
                for (std::size_t j = 0; j < deferred.size(); ++j)
                {
                    if (dependencies[j] && !reachable(j)[i])
                    {
                        hasOutsideDependency = true;
                        break;
                    }
                }
                if (!hasOutsideDependency && (!found || deferred[i].kind == PolyConstraintKind::Compatibility))
                {
                    selected = i;
                    found = true;
                    if (deferred[i].kind == PolyConstraintKind::Compatibility)
                    {
                        break;
                    }
                }
            }
        }

        if (std::ranges::any_of(bounds, [](const InferenceConstraint& bound)
            { return bound.relation == InferenceRelation::Capture; }))
        {
            std::unordered_map<SymbolId, TypeId> withCaptures = bindings;
            if (!solveInferenceConstraints(method, bounds, withCaptures, true))
            {
                return false;
            }
            bindings = smove(withCaptures);
        }
        ExecutableSymbol inputs = method;
        inputs.typeParameters = deferred[selected].inputs;
        for (std::size_t next = 0; next < inputs.typeParameters.size(); ++next)
        {
            const SymbolId variable = inputs.typeParameters[next];
            for (TypeId bound : queryAsTypeParameterSymbol(variable).upperBounds)
            {
                for (SymbolId dependency : method.typeParameters)
                {
                    if (!bindings.contains(dependency) && !jcutils::contains(inputs.typeParameters, dependency)
                        && mentionsInferenceVariable(bound, std::span<const SymbolId>(&dependency, 1)))
                    {
                        inputs.typeParameters.push_back(dependency);
                    }
                }
            }
        }
        if (!completeInferenceBindings(inputs, bindings, defaulted))
        {
            return false;
        }
        for (SymbolId variable : deferred[selected].inputs)
        {
            resolved.push_back({
                .variable = variable,
                .type = bindings.at(variable),
                .relation = InferenceRelation::Equal,
                .provisionalExceptionInput = jcutils::contains(deferred[selected].provisionalInputs, variable)
            });
        }
        return true;
    }

    TypeId SemanticAnalyzer::captureConversion(const ast::Expr& expression, TypeId type)
    {
        if (type == TypeId::Invalid)
        {
            return type;
        }
        const DeclaredType* declared = std::get_if<DeclaredType>(&queryType(type));
        if (!declared || !std::ranges::any_of(declared->arguments, [&](TypeId argument)
            { return std::holds_alternative<WildcardType>(queryType(argument)); }))
        {
            return type;
        }

        auto& captures = expressionCaptures[&expression];
        for (const auto& [written, captured] : captures)
        {
            if (sameInvocationType(written, type))
            {
                return captured;
            }
        }

        DeclaredType converted = *declared;
        const std::vector<SymbolId>& parameters = queryAsTypeSymbol(declared->declaration).typeParameters;
        const std::size_t count = std::min(parameters.size(), converted.arguments.size());
        for (std::size_t i = 0; i < count; ++i)
        {
            if (const WildcardType* wildcard = std::get_if<WildcardType>(&queryType(declared->arguments[i])))
            {
                TypeId lower = TypeId::Invalid;
                if (wildcard->kind == WildcardKind::Super)
                {
                    lower = wildcard->bound;
                }
                converted.arguments[i] = addType(CapturedType{
                    .wildcard = declared->arguments[i], .lowerBound = lower
                });
            }
        }
        const TypeId convertedId = addType(smove(converted));
        const auto bindings = receiverBindings(convertedId);
        const DeclaredType& receiver = std::get<DeclaredType>(queryType(convertedId));
        for (std::size_t i = 0; i < count; ++i)
        {
            const TypeId replacement = receiver.arguments[i];
            if (replacement == declared->arguments[i])
            {
                continue;
            }
            auto& capture = std::get<CapturedType>(queryType(replacement));
            const WildcardType& wildcard = std::get<WildcardType>(queryType(capture.wildcard));
            IntersectionType upper;
            for (TypeId bound : queryAsTypeParameterSymbol(parameters[i]).upperBounds)
            {
                const TypeId substituted = substituteType(bound, bindings);
                if (substituted != TypeId::Invalid && substituted != replacement)
                {
                    upper.bounds.push_back(substituted);
                }
            }
            if (wildcard.kind == WildcardKind::Extends && wildcard.bound != TypeId::Invalid)
            {
                upper.bounds.push_back(wildcard.bound);
            }
            if (upper.bounds.empty())
            {
                const SymbolId object = resolveTypeSymbol(JAVA_LANG_OBJECT, SourceUnitId::Invalid);
                if (object != SymbolId::Invalid)
                {
                    capture.upperBound = addType(DeclaredType{.declaration = object});
                }
            }
            else if (upper.bounds.size() == 1)
            {
                capture.upperBound = upper.bounds.front();
            }
            else
            {
                capture.upperBound = addType(smove(upper));
            }
        }
        captures.emplace_back(type, convertedId);
        return convertedId;
    }
}
