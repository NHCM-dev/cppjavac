//
// Created by NHCM on 2026/12/12.
//

#include <algorithm>
#include "main/util/DataUtil.h"

#include "SemanticAnalyzer.h"

namespace javac::semantic
{
    TypeId SemanticAnalyzer::eraseType(TypeId type)
    {
        std::unordered_set<TypeId> visited;
        while (type != TypeId::Invalid && visited.insert(type).second)
        {
            const auto& record = queryType(type);
            if (const auto* declared = std::get_if<DeclaredType>(&record))
            {
                if (declared->arguments.empty() && declared->enclosingType == TypeId::Invalid)
                    return type;
                return addType(DeclaredType{.declaration = declared->declaration,
                    .isRaw = !queryAsTypeSymbol(declared->declaration).typeParameters.empty()});
            }
            if (const auto* array = std::get_if<ArrayType>(&record))
                return addType(ArrayType{.component = eraseType(array->component)});
            if (const auto* variable = std::get_if<TypeVariable>(&record))
            {
                const auto& bounds = queryAsTypeParameterSymbol(variable->declaration).upperBounds;
                if (bounds.empty())
                {
                    const auto object = resolveTypeSymbol(JAVA_LANG_OBJECT, SourceUnitId::Invalid);
                    return object == SymbolId::Invalid ? TypeId::Invalid : addType(DeclaredType{.declaration = object});
                }
                type = bounds.front();
            }
            else if (const auto* capture = std::get_if<CapturedType>(&record))
                type = capture->upperBound;
            else if (const auto* intersection = std::get_if<IntersectionType>(&record); intersection && !intersection->bounds.empty())
                type = intersection->bounds.front();
            else
                return type;
        }
        return TypeId::Invalid;
    }

    bool SemanticAnalyzer::sameInvocationType(TypeId left, TypeId right)
    {
        if (left == TypeId::Invalid || right == TypeId::Invalid)
        {
            return false;
        }
        if (left == right)
        {
            return true;
        }

        const TypeRecord& leftType = queryType(left);
        const TypeRecord& rightType = queryType(right);
        if (const TypeVariable* variable = std::get_if<TypeVariable>(&leftType))
        {
            const TypeVariable* other = std::get_if<TypeVariable>(&rightType);
            return other && variable->declaration == other->declaration;
        }
        if (const WildcardType* wildcard = std::get_if<WildcardType>(&leftType))
        {
            const WildcardType* other = std::get_if<WildcardType>(&rightType);
            return other && wildcard->kind == other->kind
                && (wildcard->kind == WildcardKind::Unbounded || sameInvocationType(wildcard->bound, other->bound));
        }
        if (const ArrayType* a = std::get_if<ArrayType>(&leftType))
        {
            const ArrayType* b = std::get_if<ArrayType>(&rightType);
            return b && sameInvocationType(a->component, b->component);
        }
        if (const IntersectionType* a = std::get_if<IntersectionType>(&leftType))
        {
            const IntersectionType* b = std::get_if<IntersectionType>(&rightType);
            return b && std::ranges::is_permutation(a->bounds, b->bounds,
                [&](TypeId first, TypeId second) { return sameInvocationType(first, second); });
        }
        const DeclaredType* a = std::get_if<DeclaredType>(&leftType);
        const DeclaredType* b = std::get_if<DeclaredType>(&rightType);
        return a && b && a->declaration == b->declaration && a->isRaw == b->isRaw
            && (a->enclosingType == b->enclosingType || sameInvocationType(a->enclosingType, b->enclosingType))
            && std::ranges::equal(a->arguments, b->arguments,
                                  [&](TypeId first, TypeId second)
                                  {
                                      return sameInvocationType(first, second);
                                  });
    }

    bool SemanticAnalyzer::hidesMethod(SymbolId method, SymbolId inherited)
    {
        const SymbolId owner = querySymbol(method).owner;
        const SymbolId inheritedOwner = querySymbol(inherited).owner;
        if (owner == inheritedOwner || querySymbol(method).name != querySymbol(inherited).name)
        {
            return false;
        }
        const auto isInterface = [&](SymbolId type)
        {
            const TypeDeclarationKind kind = queryAsTypeSymbol(type).kind;
            return kind == TypeDeclarationKind::Interface || kind == TypeDeclarationKind::Annotation;
        };
        if (!(isInterface(inheritedOwner) && !isInterface(owner)) && !isSubtypeOf(owner, inheritedOwner))
        {
            return false;
        }

        return isSubsignature(method, inherited);
    }

    bool SemanticAnalyzer::isSubsignature(SymbolId method, SymbolId inherited, SymbolId context)
    {
        const ExecutableSymbol& executable = queryAsExecutableSymbol(method);
        const ExecutableSymbol& inheritedExecutable = queryAsExecutableSymbol(inherited);
        const auto inheritedBindings = inheritedMethodBindings(method, inherited, context);
        const auto actualBindings = context == SymbolId::Invalid ? std::unordered_map<SymbolId, TypeId>{}
            : inheritedMethodBindings(method, method, context);
        const auto sameParameterType = [&](SymbolId left, SymbolId right)
        {
            return sameInvocationType(substituteType(queryAsVariableSymbol(left).type, actualBindings),
                                      substituteType(queryAsVariableSymbol(right).type, inheritedBindings));
        };
        const auto sameBounds = [&](SymbolId left, SymbolId right)
        {
            auto actual = queryAsTypeParameterSymbol(left).upperBounds;
            for (auto& bound : actual)
                bound = substituteType(bound, actualBindings);
            const auto& expected = queryAsTypeParameterSymbol(right).upperBounds;
            if (actual.empty())
                return expected.empty() || (expected.size() == 1 && isType(expected.front(), JAVA_LANG_OBJECT));
            if (expected.empty())
                return actual.size() == 1 && isType(actual.front(), JAVA_LANG_OBJECT);
            auto substituted = expected;
            for (TypeId& bound : substituted)
                bound = substituteType(bound, inheritedBindings);
            return std::ranges::is_permutation(actual, substituted, [&](TypeId a, TypeId b)
            {
                return sameInvocationType(a, b);
            });
        };
        if (std::ranges::equal(executable.typeParameters, inheritedExecutable.typeParameters, sameBounds)
            && std::ranges::equal(executable.parameters, inheritedExecutable.parameters, sameParameterType))
            return true;
        if (!executable.typeParameters.empty())
            return false;
        return std::ranges::equal(executable.parameters, inheritedExecutable.parameters,
            [&](SymbolId left, SymbolId right)
            {
                const TypeId actual = substituteType(queryAsVariableSymbol(left).type, actualBindings);
                const TypeId expected = substituteType(queryAsVariableSymbol(right).type, inheritedBindings);
                for (TypeId part = actual; part != TypeId::Invalid;)
                {
                    if (const auto* array = std::get_if<ArrayType>(&queryType(part)))
                        part = array->component;
                    else if (const auto* declared = std::get_if<DeclaredType>(&queryType(part)))
                    {
                        if (!declared->arguments.empty())
                            return false;
                        part = declared->enclosingType;
                    }
                    else if (std::holds_alternative<PrimitiveType>(queryType(part)))
                        break;
                    else
                        return false;
                }
                const auto erasure = erasedParameterType(actual);
                return erasure && erasure == erasedParameterType(expected);
            });
    }

    std::unordered_map<SymbolId, TypeId> SemanticAnalyzer::inheritedMethodBindings(SymbolId method, SymbolId inherited, SymbolId context)
    {
        const SymbolId owner = context == SymbolId::Invalid ? querySymbol(method).owner : context;
        const SymbolId inheritedOwner = querySymbol(inherited).owner;
        const ExecutableSymbol& executable = queryAsExecutableSymbol(method);
        const ExecutableSymbol& inheritedExecutable = queryAsExecutableSymbol(inherited);
        auto inheritedBindings = receiverBindings(projectReceiver(declarationType(owner), inheritedOwner));
        if (executable.typeParameters.size() == inheritedExecutable.typeParameters.size())
        {
            for (std::size_t i = 0; i < executable.typeParameters.size(); ++i)
            {
                inheritedBindings.try_emplace(inheritedExecutable.typeParameters[i],
                                              addType(TypeVariable{.declaration = executable.typeParameters[i]}));
            }
        }
        return inheritedBindings;
    }

    TypeId SemanticAnalyzer::commonReferenceType(TypeId left, TypeId right)
    {
        std::vector<std::pair<TypeId, TypeId>> pending;
        return commonReferenceType(left, right, pending);
    }

    TypeId SemanticAnalyzer::mergeCommonParameterization(TypeId left, TypeId right,
        std::vector<std::pair<TypeId, TypeId>>& pending)
    {
        DeclaredType merged = std::get<DeclaredType>(queryType(left));
        const DeclaredType& other = std::get<DeclaredType>(queryType(right));
        if (merged.isRaw || other.isRaw || merged.arguments.size() != other.arguments.size())
        {
            merged.arguments.clear();
            merged.isRaw = true;
            return addType(smove(merged));
        }
        for (std::size_t i = 0; i < merged.arguments.size(); ++i)
        {
            const TypeId first = merged.arguments[i];
            const TypeId second = other.arguments[i];
            if (sameInvocationType(first, second))
            {
                continue;
            }
            const WildcardType* firstWildcard = std::get_if<WildcardType>(&queryType(first));
            const WildcardType* secondWildcard = std::get_if<WildcardType>(&queryType(second));
            if ((firstWildcard && firstWildcard->kind != WildcardKind::Extends)
                || (secondWildcard && secondWildcard->kind != WildcardKind::Extends))
            {
                merged.arguments[i] = addType(WildcardType{});
                continue;
            }
            const TypeId firstUpper = firstWildcard ? firstWildcard->bound : first;
            const TypeId secondUpper = secondWildcard ? secondWildcard->bound : second;
            const bool recursive = std::ranges::any_of(pending, [&](const std::pair<TypeId, TypeId>& pair)
            {
                return (sameInvocationType(pair.first, firstUpper) && sameInvocationType(pair.second, secondUpper))
                    || (sameInvocationType(pair.first, secondUpper) && sameInvocationType(pair.second, firstUpper));
            });
            if (recursive)
            {
                merged.arguments[i] = addType(WildcardType{});
                continue;
            }
            pending.emplace_back(firstUpper, secondUpper);
            const TypeId bound = commonReferenceType(firstUpper, secondUpper, pending);
            pending.pop_back();
            if (bound == TypeId::Invalid || isType(bound, JAVA_LANG_OBJECT))
            {
                merged.arguments[i] = addType(WildcardType{});
            }
            else
            {
                merged.arguments[i] = addType(WildcardType{.kind = WildcardKind::Extends, .bound = bound});
            }
        }
        return addType(smove(merged));
    }

    TypeId SemanticAnalyzer::commonReferenceType(TypeId left, TypeId right,
        std::vector<std::pair<TypeId, TypeId>>& pending)
    {
        if (canInvokeWith(left, right, false))
        {
            return right;
        }
        if (canInvokeWith(right, left, false))
        {
            return left;
        }

        const auto capturedUpper = [&](TypeId type)
        {
            std::unordered_set<TypeId> visited;
            while (type != TypeId::Invalid)
            {
                const CapturedType* captured = std::get_if<CapturedType>(&queryType(type));
                if (!captured)
                {
                    return type;
                }
                if (!visited.insert(type).second)
                {
                    return TypeId::Invalid;
                }
                type = captured->upperBound;
            }
            return type;
        };
        const TypeId leftUpper = capturedUpper(left);
        const TypeId rightUpper = capturedUpper(right);
        if (leftUpper != TypeId::Invalid && rightUpper != TypeId::Invalid && (leftUpper != left || rightUpper != right))
        {
            return commonReferenceType(leftUpper, rightUpper, pending);
        }

        TypeId common = left;
        if (const IntersectionType* intersection = std::get_if<IntersectionType>(&queryType(common)))
        {
            common = intersection->bounds.front();
        }

        std::unordered_set<SymbolId> visited;
        while (common != TypeId::Invalid)
        {
            const DeclaredType* declared = std::get_if<DeclaredType>(&queryType(common));
            if (!declared || !visited.insert(declared->declaration).second)
            {
                common = TypeId::Invalid;
                break;
            }
            if (canInvokeWith(right, common, false))
            {
                break;
            }
            if (queryAsTypeSymbol(declared->declaration).kind != TypeDeclarationKind::Interface)
            {
                const TypeId projection = projectReceiver(right, declared->declaration);
                if (projection != TypeId::Invalid)
                {
                    common = mergeCommonParameterization(common, projection, pending);
                    break;
                }
            }
            common = substituteType(queryAsTypeSymbol(declared->declaration).superclass,
                                    receiverBindings(common));
        }
        if (common == TypeId::Invalid)
        {
            const SymbolId object = resolveTypeSymbol(JAVA_LANG_OBJECT, SourceUnitId::Invalid);
            if (object != SymbolId::Invalid)
            {
                common = addType(DeclaredType{.declaration = object});
            }
        }
        if (common != TypeId::Invalid)
        {
            IntersectionType shared{.bounds = {common}};
            std::unordered_set<SymbolId> seen;
            const auto collect = [&](auto&& self, TypeId current) -> void
            {
                if (current == TypeId::Invalid)
                {
                    return;
                }
                const TypeRecord& type = queryType(current);
                if (const IntersectionType* intersection = std::get_if<IntersectionType>(&type))
                {
                    for (TypeId bound : intersection->bounds)
                    {
                        self(self, bound);
                    }
                    return;
                }
                const DeclaredType* declared = std::get_if<DeclaredType>(&type);
                if (!declared || !seen.insert(declared->declaration).second)
                {
                    return;
                }
                const TypeSymbol& symbol = queryAsTypeSymbol(declared->declaration);
                if (symbol.kind == TypeDeclarationKind::Interface)
                {
                    const TypeId projection = projectReceiver(right, declared->declaration);
                    if (projection != TypeId::Invalid)
                    {
                        const TypeId bound = mergeCommonParameterization(current, projection, pending);
                        if (!canInvokeWith(common, bound, false))
                        {
                            shared.bounds.push_back(bound);
                        }
                    }
                }
                const auto replacements = receiverBindings(current);
                self(self, substituteType(symbol.superclass, replacements));
                for (TypeId parent : symbol.interfaces)
                {
                    self(self, substituteType(parent, replacements));
                }
            };
            collect(collect, left);
            if (shared.bounds.size() > 1)
            {
                return addType(smove(shared));
            }
        }
        return common;
    }

    void SemanticAnalyzer::inferInvocationTypes(const ExecutableSymbol& method, TypeId formal, TypeId actual,
                                                std::unordered_map<SymbolId, TypeId>& bindings)
    {
        if (formal == TypeId::Invalid || actual == TypeId::Invalid)
        {
            return;
        }
        const TypeRecord& formalType = queryType(formal);
        const TypeRecord& actualType = queryType(actual);
        if (const TypeVariable* variable = std::get_if<TypeVariable>(&formalType))
        {
            if (!jcutils::contains(method.typeParameters, variable->declaration))
            {
                return;
            }
            if (const PrimitiveType* primitive = std::get_if<PrimitiveType>(&actualType))
            {
                const SymbolId boxed = resolveTypeSymbol(boxedPrimitiveName(*primitive), SourceUnitId::Invalid);
                if (boxed == SymbolId::Invalid)
                {
                    return;
                }
                actual = addType(DeclaredType{.declaration = boxed});
            } else if (!std::holds_alternative<DeclaredType>(actualType) && !std::holds_alternative<ArrayType>(
                    actualType)
                && !std::holds_alternative<TypeVariable>(actualType)
                && !std::holds_alternative<IntersectionType>(actualType)
                && !std::holds_alternative<CapturedType>(actualType))
            {
                return;
            }

            const auto [entry, inserted] = bindings.try_emplace(variable->declaration, actual);
            if (!inserted)
            {
                const TypeId common = commonReferenceType(entry->second, actual);
                if (common != TypeId::Invalid)
                {
                    entry->second = common;
                }
            }
        } else if (const ArrayType* array = std::get_if<ArrayType>(&formalType))
        {
            if (const ArrayType* value = std::get_if<ArrayType>(&actualType))
            {
                inferInvocationTypes(method, array->component, value->component, bindings);
            }
        } else if (const DeclaredType* declared = std::get_if<DeclaredType>(&formalType))
        {
            const TypeId projected = projectReceiver(actual, declared->declaration);
            if (projected == TypeId::Invalid)
                return;
            const auto& value = std::get<DeclaredType>(queryType(projected));
            if (declared->arguments.size() != value.arguments.size())
            {
                return;
            }

            for (std::size_t i = 0; i < value.arguments.size(); ++i)
            {
                inferInvocationTypes(method, declared->arguments[i], value.arguments[i], bindings);
            }
        } else if (const WildcardType* wildcard = std::get_if<WildcardType>(&formalType);
            wildcard && wildcard->bound != TypeId::Invalid)
        {
            if (const WildcardType* actualWildcard = std::get_if<WildcardType>(&actualType))
            {
                actual = actualWildcard->bound;
            }
            inferInvocationTypes(method, wildcard->bound, actual, bindings);
        }
    }

    bool SemanticAnalyzer::canInvokeWith(TypeId argument, TypeId parameter, bool loose)
    {
        if (sameInvocationType(argument, parameter))
        {
            return true;
        }
        if (argument == TypeId::Invalid || parameter == TypeId::Invalid)
        {
            return false;
        }

        const TypeRecord& from = queryType(argument);
        const TypeRecord& to = queryType(parameter);
        const CapturedType* fromCapture = std::get_if<CapturedType>(&from);
        const CapturedType* toCapture = std::get_if<CapturedType>(&to);
        if (fromCapture || toCapture)
        {
            const SpecialType* special = std::get_if<SpecialType>(&from);
            if (toCapture && special && *special == SpecialType::Null)
            {
                return true;
            }
            const auto key = std::pair{argument, parameter};
            if (!activeCaptureConversions.insert(key).second)
            {
                return false;
            }
            const bool convertible = fromCapture ? canInvokeWith(fromCapture->upperBound, parameter, loose)
                : canInvokeWith(argument, toCapture->lowerBound, loose);
            activeCaptureConversions.erase(key);
            return convertible;
        }
        if (const auto* intersection = std::get_if<IntersectionType>(&to))
        {
            return std::ranges::all_of(intersection->bounds, [&](TypeId bound)
            {
                return canInvokeWith(argument, bound, loose);
            });
        }
        if (const auto* intersection = std::get_if<IntersectionType>(&from))
        {
            return std::ranges::any_of(intersection->bounds, [&](TypeId bound)
            {
                return canInvokeWith(bound, parameter, loose);
            });
        }
        const PrimitiveType* fromPrimitive = std::get_if<PrimitiveType>(&from);
        const PrimitiveType* toPrimitive = std::get_if<PrimitiveType>(&to);
        const DeclaredType* fromDeclared = std::get_if<DeclaredType>(&from);
        const DeclaredType* toDeclared = std::get_if<DeclaredType>(&to);
        const ArrayType* fromArray = std::get_if<ArrayType>(&from);
        const ArrayType* toArray = std::get_if<ArrayType>(&to);
        const WildcardType* fromWildcard = std::get_if<WildcardType>(&from);
        const WildcardType* toWildcard = std::get_if<WildcardType>(&to);
        if (std::holds_alternative<TypeVariable>(from))
        {
            if (toDeclared && isType(parameter, JAVA_LANG_OBJECT))
            {
                return true;
            }
            std::unordered_set<SymbolId> visited;
            const auto matchesBound = [&](auto&& self, TypeId bound) -> bool
            {
                if (sameInvocationType(bound, parameter))
                {
                    return true;
                }
                const TypeVariable* variable = std::get_if<TypeVariable>(&queryType(bound));
                if (!variable)
                {
                    return canInvokeWith(bound, parameter, loose);
                }
                return visited.insert(variable->declaration).second && std::ranges::any_of(
                    queryAsTypeParameterSymbol(variable->declaration).upperBounds,
                    [&](TypeId next)
                    {
                        return self(self, next);
                    });
            };
            return matchesBound(matchesBound, argument);
        }
        if (const SpecialType* special = std::get_if<SpecialType>(&from); special && *special == SpecialType::Null)
        {
            return toDeclared || toArray || toWildcard || std::holds_alternative<TypeVariable>(to);
        }
        if (toWildcard)
        {
            return toWildcard->kind == WildcardKind::Super && canInvokeWith(argument, toWildcard->bound, loose);
        }
        if (fromWildcard)
        {
            if (fromWildcard->kind == WildcardKind::Extends)
            {
                return canInvokeWith(fromWildcard->bound, parameter, loose);
            }
            return toDeclared && isType(parameter, JAVA_LANG_OBJECT);
        }

        if (fromPrimitive && toPrimitive)
        {
            return *fromPrimitive == *toPrimitive || canWidenPrimitive(*fromPrimitive, *toPrimitive);
        }
        if (fromDeclared && toDeclared)
        {
            if (toDeclared->arguments.empty())
            {
                return isType(parameter, JAVA_LANG_OBJECT) || isSubtypeOf(
                    fromDeclared->declaration, toDeclared->declaration);
            }
            const TypeId projected = projectReceiver(argument, toDeclared->declaration);
            if (projected == TypeId::Invalid)
                return false;
            const auto& declared = std::get<DeclaredType>(queryType(projected));
            if (declared.isRaw)
                return true;
            return std::ranges::equal(declared.arguments, toDeclared->arguments, [&](TypeId actual, TypeId expected)
            {
                if (const auto* wildcard = std::get_if<WildcardType>(&queryType(expected)))
                {
                    if (wildcard->kind == WildcardKind::Unbounded)
                        return true;
                    if (sameInvocationType(actual, expected))
                        return true;
                    if (wildcard->kind == WildcardKind::Extends)
                    {
                        return canInvokeWith(actual, wildcard->bound, false);
                    }
                    return canInvokeWith(wildcard->bound, actual, false);
                }
                return sameInvocationType(actual, expected);
            });
        }
        if (fromArray && toArray)
        {
            return !std::holds_alternative<PrimitiveType>(queryType(fromArray->component))
                && !std::holds_alternative<PrimitiveType>(queryType(toArray->component))
                && canInvokeWith(fromArray->component, toArray->component, false);
        }
        if (fromArray && toDeclared)
        {
            const ustr& name = queryAsTypeSymbol(toDeclared->declaration).canonicalName;
            return name == JAVA_LANG_OBJECT || name == JAVA_LANG_CLONEABLE || name == JAVA_IO_SERIALIZABLE;
        }
        if (!loose)
        {
            return false;
        }

        if (fromPrimitive && toDeclared)
        {
            const ustr_view name = boxedPrimitiveName(*fromPrimitive);
            if (queryAsTypeSymbol(toDeclared->declaration).canonicalName == name)
            {
                return true;
            }

            const SymbolId boxed = resolveTypeSymbol(name, SourceUnitId::Invalid);
            return boxed != SymbolId::Invalid
                && canInvokeWith(addType(DeclaredType{.declaration = boxed}), parameter, false);
        }
        if (fromDeclared && toPrimitive)
        {
            const ustr& wrapper = queryAsTypeSymbol(fromDeclared->declaration).canonicalName;
            const opt<PrimitiveType> unboxed = unboxedPrimitiveType(wrapper);
            return unboxed && (*unboxed == *toPrimitive || canWidenPrimitive(*unboxed, *toPrimitive));
        }

        return false;
    }

    TypeId SemanticAnalyzer::substituteType(TypeId type, const std::unordered_map<SymbolId, TypeId>& bindings)
    {
        if (type == TypeId::Invalid || bindings.empty())
        {
            return type;
        }
        const TypeRecord& record = queryType(type);
        if (const TypeVariable* variable = std::get_if<TypeVariable>(&record))
        {
            const auto entry = bindings.find(variable->declaration);
            return entry == bindings.end() ? type : entry->second;
        }
        if (const ArrayType* array = std::get_if<ArrayType>(&record))
        {
            const TypeId component = substituteType(array->component, bindings);
            return component == array->component ? type : addType(ArrayType{.component = component});
        }
        if (const DeclaredType* declared = std::get_if<DeclaredType>(&record))
        {
            DeclaredType replaced = *declared;
            replaced.enclosingType = substituteType(replaced.enclosingType, bindings);
            for (TypeId& argument : replaced.arguments)
            {
                argument = substituteType(argument, bindings);
            }
            if (replaced.enclosingType != declared->enclosingType || replaced.arguments != declared->arguments)
            {
                return addType(std::move(replaced));
            }
        }
        if (const WildcardType* wildcard = std::get_if<WildcardType>(&record);
            wildcard && wildcard->kind != WildcardKind::Unbounded)
        {
            const TypeId bound = substituteType(wildcard->bound, bindings);
            if (bound != wildcard->bound)
                return addType(WildcardType{.kind = wildcard->kind, .bound = bound});
        }
        if (const IntersectionType* intersection = std::get_if<IntersectionType>(&record))
        {
            IntersectionType replaced = *intersection;
            for (TypeId& bound : replaced.bounds)
            {
                bound = substituteType(bound, bindings);
            }
            if (replaced.bounds != intersection->bounds)
            {
                return addType(smove(replaced));
            }
        }

        return type;
    }

    std::unordered_map<SymbolId, TypeId> SemanticAnalyzer::receiverBindings(TypeId receiver)
    {
        std::unordered_map<SymbolId, TypeId> result;
        while (receiver != TypeId::Invalid)
        {
            const auto* type = std::get_if<DeclaredType>(&queryType(receiver));
            if (!type)
                break;
            const std::vector<SymbolId>& variables = queryAsTypeSymbol(type->declaration).typeParameters;
            for (std::size_t i = 0; i < std::min(variables.size(), type->arguments.size()); ++i)
            {
                result.try_emplace(variables[i], type->arguments[i]);
            }
            if (type->isRaw)
            {
                for (SymbolId variable : variables)
                {
                    const auto erased = eraseType(addType(TypeVariable{.declaration = variable}));
                    if (erased != TypeId::Invalid)
                        result.try_emplace(variable, erased);
                }
            }
            receiver = type->enclosingType;
        }
        return result;
    }

    TypeId SemanticAnalyzer::projectReceiver(TypeId receiver, SymbolId owner, const ast::Expr* captureSite)
    {
        std::unordered_set<SymbolId> visited;
        std::unordered_set<TypeId> captures;
        const auto visit = [&](auto&& self, TypeId id) -> TypeId
        {
            if (id == TypeId::Invalid)
                return TypeId::Invalid;
            const TypeRecord& record = queryType(id);
            const std::vector<TypeId>* bounds = nullptr;
            if (const auto* intersection = std::get_if<IntersectionType>(&record))
            {
                bounds = &intersection->bounds;
            }
            else if (const auto* variable = std::get_if<TypeVariable>(&record))
            {
                if (!visited.insert(variable->declaration).second) return TypeId::Invalid;
                bounds = &queryAsTypeParameterSymbol(variable->declaration).upperBounds;
            }
            else if (const CapturedType* capture = std::get_if<CapturedType>(&record))
            {
                if (!captures.insert(id).second)
                {
                    return TypeId::Invalid;
                }
                return self(self, capture->upperBound);
            }
            if (bounds)
            {
                for (TypeId bound : *bounds)
                {
                    if (const TypeId base = self(self, bound); base != TypeId::Invalid) return base;
                }
                return TypeId::Invalid;
            }
            const auto* declared = std::get_if<DeclaredType>(&record);
            if (!declared || !visited.insert(declared->declaration).second)
                return TypeId::Invalid;
            if (captureSite)
            {
                // A receiver's type-variable bound can still contain wildcards.
                id = captureConversion(*captureSite, id);
                declared = &std::get<DeclaredType>(queryType(id));
            }
            if (declared->declaration == owner)
                return id;

            const TypeSymbol& type = queryAsTypeSymbol(declared->declaration);
            const auto bindings = receiverBindings(id);
            const auto follow = [&](TypeId parent)
            {
                if (parent == TypeId::Invalid)
                    return TypeId::Invalid;
                return self(self, declared->isRaw ? eraseType(parent) : substituteType(parent, bindings));
            };
            if (const TypeId base = follow(type.superclass); base != TypeId::Invalid)
                return base;
            for (TypeId interface : type.interfaces)
            {
                if (const TypeId base = follow(interface); base != TypeId::Invalid)
                    return base;
            }
            return TypeId::Invalid;
        };
        return visit(visit, receiver);
    }

    bool SemanticAnalyzer::canCallSuperMethod(SymbolId method, TypeId receiver, ScopeId scope)
    {
        const SymbolRecord& selected = querySymbol(method);
        if (jcutils::contains(selected.modifiers, FlagType::Abstract))
        {
            return false;
        }
        const auto* declared = receiver == TypeId::Invalid ? nullptr : std::get_if<DeclaredType>(&queryType(receiver));
        if (!declared || queryAsTypeSymbol(declared->declaration).kind != TypeDeclarationKind::Interface)
        {
            return true;
        }
        if (jcutils::contains(selected.modifiers, FlagType::Private))
        {
            return false;
        }

        const TypeSymbol& owner = queryAsTypeSymbol(enclosingType(scope));
        const auto overridesIn = [&](TypeId parent)
        {
            if (parent == TypeId::Invalid)
            {
                return false;
            }
            const SymbolId type = std::get<DeclaredType>(queryType(parent)).declaration;
            return type != declared->declaration && std::ranges::any_of(findMembers(type, selected.name,
                MemberKind::Method), [&](SymbolId other)
            {
                const SymbolRecord& candidate = querySymbol(other);
                return other != method && !jcutils::contains(candidate.modifiers, FlagType::Static)
                    && !jcutils::contains(candidate.modifiers, FlagType::Private)
                    && isSubtypeOf(candidate.owner, selected.owner) && hidesMethod(other, method);
            });
        };
        return !overridesIn(owner.superclass) && std::ranges::none_of(owner.interfaces, overridesIn);
    }

    SymbolId SemanticAnalyzer::resolveMethod(const ast::CallExpr& input, SourceUnitId sourceUnitId, ScopeId scopeId,
                                             TypeId expected, InvocationProbe* probe)
    {
        std::vector<SymbolId> candidates;
        TypeId receiver = TypeId::Invalid;
        bool requireStatic = false;
        bool superAccess = false;
        bool qualified = false;
        ustr_view methodName;
        if (const auto* expr = dynamic_cast<const ast::NameExpr*>(input.callee.get()))
        {
            methodName = expr->name;
            SymbolId constructing = SymbolId::Invalid;
            for (ScopeId current = scopeId; current != ScopeId::Invalid; current = queryScope(current).parent)
            {
                const ScopeRecord& scope = queryScope(current);
                requireStatic |= isStaticContext(scope);
                if (scope.kind == ScopeKind::ConstructorArguments)
                {
                    constructing = querySymbol(scope.owner).owner;
                }
                if (scope.kind == ScopeKind::Type)
                {
                    candidates = findMembers(scope.owner, expr->name, MemberKind::Method);
                    if (!candidates.empty())
                    {
                        requireStatic |= scope.owner == constructing;
                        receiver = declarationType(scope.owner);
                        break;
                    }
                    requireStatic |= jcutils::contains(querySymbol(scope.owner).modifiers, FlagType::Static);
                }
                else if (const auto local = scope.methods.find(expr->name); local != scope.methods.end())
                {
                    for (const auto& entry : local->second)
                        candidates.push_back(entry.symbol);
                    receiver = addType(DeclaredType{.declaration = querySymbol(candidates.front()).owner});
                    break;
                }
            }
            if (candidates.empty())
            {
                candidates = findStaticImports(expr->name, sourceUnitId, MemberKind::Method, false);
                if (candidates.empty())
                {
                    candidates = findStaticImports(expr->name, sourceUnitId, MemberKind::Method, true);
                }
                requireStatic = true;
            }
        } else if (const auto* memberExpr =
            dynamic_cast<const ast::MemberAccessExpr*>(input.callee.get()))
        {
            methodName = memberExpr->name;
            const auto [receiverType, typeQualified] =
                resolveMemberReceiver(memberExpr->receiver.get(), sourceUnitId, scopeId);
            if (receiverType == TypeId::Invalid)
            {
                return SymbolId::Invalid;
            }
            superAccess = dynamic_cast<const ast::SuperExpr*>(memberExpr->receiver.get()) != nullptr;
            const TypeRecord& receiverRecord = queryType(receiverType);
            if (std::holds_alternative<DeclaredType>(receiverRecord)
                || std::holds_alternative<TypeVariable>(receiverRecord)
                || std::holds_alternative<CapturedType>(receiverRecord)
                || std::holds_alternative<IntersectionType>(receiverRecord)
                || std::holds_alternative<ArrayType>(receiverRecord))
            {
                candidates = findReceiverMembers(receiverType, memberExpr->name, MemberKind::Method, superAccess);
            }
            else
            {
                noticeError(SemanticErrorKind::UnresolvedName, sourceUnitId, memberExpr->range,
                            {}, {receiverType}, std::nullopt, methodName);
                return SymbolId::Invalid;
            }
            receiver = receiverType;
            qualified = true;
            requireStatic = typeQualified;
        }
        return resolveInvocation(input, input.callee.get(), methodName, input.typeArguments, input.arguments,
                                 std::move(candidates), receiver, sourceUnitId, scopeId, requireStatic, qualified,
                                 superAccess,
                                 nullptr, probe, expected);
    }

    InvocationProbe SemanticAnalyzer::probeInvocation(const ast::CallExpr& input,
        SourceUnitId sourceUnitId, ScopeId scopeId, TypeId expected, bool retainBounds, bool applicabilityOnly)
    {
        const std::size_t errorCount = result.errors.size();
        InvocationProbe probe{.retainBounds = retainBounds, .applicabilityOnly = applicabilityOnly};
        const SymbolId method = resolveMethod(input, sourceUnitId, scopeId, expected, &probe);
        const bool valid = method != SymbolId::Invalid && result.errors.size() == errorCount;
        result.errors.erase(result.errors.begin() + errorCount, result.errors.end());
        if (!valid)
        {
            return {};
        }
        return probe;
    }

    TypeId SemanticAnalyzer::resolveConstructor(const ast::ASTNode& input, TypeId receiver,
                                              std::span<const ast::TypeNode> typeArguments,
                                              std::span<const uptr<ast::Expr>> arguments,
                                              SourceUnitId sourceUnitId, ScopeId scopeId, bool superAccess,
                                              TypeId expected, bool inferReceiver, InvocationProbe* probe)
    {
        if (receiver == TypeId::Invalid)
        {
            return TypeId::Invalid;
        }
        const DeclaredType* declared = std::get_if<DeclaredType>(&queryType(receiver));
        if (!declared)
        {
            return TypeId::Invalid;
        }

        const SymbolId owner = declared->declaration;
        ensureConstructors(owner);
        const TypeSymbol& type = queryAsTypeSymbol(owner);
        if (resolveInvocation(input, nullptr, type.canonicalName, typeArguments, arguments, type.constructors, receiver,
                              sourceUnitId, scopeId, false, true, superAccess, nullptr, probe, expected, inferReceiver)
            == SymbolId::Invalid)
        {
            return TypeId::Invalid;
        }
        return probe ? probe->invocation.receiverType : result.invocations.at(&input).receiverType;
    }

    void SemanticAnalyzer::ensureConstructors(SymbolId owner)
    {
        loadExternalMembers(owner);
        TypeSymbol& type = queryAsTypeSymbol(owner);
        if (type.constructors.empty()
            && (type.kind == TypeDeclarationKind::Class || type.kind == TypeDeclarationKind::Enum)
            && std::holds_alternative<SourceDeclaration>(querySymbol(owner).origin))
        {
            const SymbolRecord& declaringClass = querySymbol(owner);
            type.constructors.push_back(addSymbol(SymbolRecord{
                .name = declaringClass.name,
                .owner = owner,
                .modifiers = type.kind == TypeDeclarationKind::Enum
                    ? std::vector{FlagType::Private} : declaringClass.modifiers,
                .data = ExecutableSymbol{.kind = ExecutableKind::Constructor, .returnType = typeVoid()}
            }));
        }

    }

    SymbolId SemanticAnalyzer::resolveInvocation(const ast::ASTNode& input, const ast::Expr* callee,
        ustr_view methodName,
        std::span<const ast::TypeNode> typeArguments,
        std::span<const uptr<ast::Expr>> arguments,
        std::vector<SymbolId> candidates, TypeId receiver,
        SourceUnitId sourceUnitId, ScopeId scopeId,
        bool requireStatic, bool qualified, bool superAccess,
        const std::vector<TypeId>* suppliedArguments,
        InvocationProbe* probe, TypeId expectedReturn, bool inferReceiver)
    {
        const ast::Expr* captureSite = nullptr;
        if (const auto* member = dynamic_cast<const ast::MemberAccessExpr*>(callee))
        {
            captureSite = member->receiver.get();
        }
        else if (const auto* reference = dynamic_cast<const ast::MethodRefExpr*>(&input))
        {
            captureSite = reference->exprQualifier.get();
        }
        const auto report = [&](SemanticErrorKind kind, opt<SourceRange> range,
                                const std::vector<SymbolId>& symbols, const std::vector<TypeId>& types)
        {
            if (!probe)
            {
                noticeError(kind, sourceUnitId, range, symbols, types, std::nullopt, methodName);
            }
        };
        std::vector<TypeId> explicitTypes;
        for (const ast::TypeNode& argument : typeArguments)
        {
            const TypeId type = resolveType(argument, sourceUnitId, scopeId, !probe);
            if (type == TypeId::Invalid || std::holds_alternative<PrimitiveType>(queryType(type)))
            {
                if (type != TypeId::Invalid)
                {
                    report(SemanticErrorKind::InvalidTypeArgument, argument.range, {}, {type});
                }
                return SymbolId::Invalid;
            }
            explicitTypes.push_back(type);
        }

        std::vector<TypeId> argumentTypes = suppliedArguments ? *suppliedArguments : std::vector<TypeId>{};
        std::vector<const ast::Expr*> deferredArguments;
        std::vector<opt<ExpressionProbe>> standalone(arguments.size());
        argumentTypes.reserve(arguments.size());
        deferredArguments.reserve(arguments.size());
        for (const uptr<ast::Expr>& argument : arguments)
        {
            const ast::Expr* expression = ast::unparenthesizedExpr(argument.get());
            const ast::NewExpr* creation = dynamic_cast<const ast::NewExpr*>(expression);
            const bool deferred = dynamic_cast<const ast::CallExpr*>(expression)
                || dynamic_cast<const ast::ArrayInitializerExpr*>(expression)
                || dynamic_cast<const ast::ConditionalExpr*>(expression) || (creation && usesDiamond(*creation));
            deferredArguments.push_back(deferred ? expression : nullptr);
            if (deferred || polyArgument(expression))
            {
                argumentTypes.push_back(TypeId::Invalid);
                continue;
            }
            const TypeId type = analyzeExpression(argument.get(), sourceUnitId, scopeId);
            if (type == TypeId::Invalid)
            {
                return SymbolId::Invalid;
            }
            argumentTypes.push_back(type);
        }

        if (methodName.empty())
        {
            return SymbolId::Invalid;
        }
        if (candidates.empty())
        {
            report(SemanticErrorKind::NoApplicableOverload, input.range, {}, argumentTypes);
            return SymbolId::Invalid;
        }
        std::vector<SymbolId> inaccessible;
        const bool arrayReceiver = receiver != TypeId::Invalid && std::holds_alternative<ArrayType>(queryType(receiver));
        const auto isArrayClone = [&](SymbolId member)
        {
            return arrayReceiver && querySymbol(member).name == u"clone";
        };
        std::erase_if(candidates, [&](SymbolId candidate)
        {
            if (isMemberAccessible(candidate, sourceUnitId, scopeId, qualified ? receiver : TypeId::Invalid,
                                   superAccess))
            {
                return false;
            }
            inaccessible.push_back(candidate);
            return true;
        });
        if (candidates.empty())
        {
            report(SemanticErrorKind::InaccessibleSymbol, input.range, inaccessible, argumentTypes);
            return SymbolId::Invalid;
        }

        TypeId openReceiver = receiver;
        std::span<const SymbolId> receiverParameters;
        if (inferReceiver)
        {
            DeclaredType open = std::get<DeclaredType>(queryType(receiver));
            receiverParameters = queryAsTypeSymbol(open.declaration).typeParameters;
            for (SymbolId variable : receiverParameters)
            {
                open.arguments.push_back(addType(TypeVariable{.declaration = variable}));
            }
            openReceiver = addType(smove(open));
        }

        using analyzer_detail::ApplicableMethod;
        const auto inferCandidate = [&](SymbolId candidate, InvocationPhase phase, TypeId targetReturn,
                                        bool applicability) -> opt<ApplicableMethod>
        {
            const SymbolRecord& symbol = querySymbol(candidate);
            const ExecutableSymbol* method = std::get_if<ExecutableSymbol>(&symbol.data);
            const bool variableArity = phase == InvocationPhase::VariableArity;
            if (!method || (!explicitTypes.empty() && method->typeParameters.size() != explicitTypes.size()))
            {
                return std::nullopt;
            }

            const std::size_t count = method->parameters.size();
            if (variableArity)
            {
                if (!method->isVarargs || count == 0 || argumentTypes.size() < count - 1)
                {
                    return std::nullopt;
                }
            }
            else if (phase == InvocationPhase::DefaultArguments)
            {
                const auto defaults = parameterDefaults.find(candidate);
                if (suppliedArguments || !callee || superAccess || argumentTypes.size() >= count || defaults == parameterDefaults.end()
                    || count - argumentTypes.size() > defaults->second)
                    return std::nullopt;
            }
            else if (count != argumentTypes.size())
            {
                return std::nullopt;
            }

            std::vector<TypeId> parameters;
            for (SymbolId parameter : method->parameters)
            {
                parameters.push_back(queryAsVariableSymbol(parameter).type);
            }
            if (jcutils::contains(parameters, TypeId::Invalid))
            {
                return std::nullopt;
            }

            std::vector<TypeId> effective = parameters;
            if (phase == InvocationPhase::DefaultArguments)
                effective.resize(argumentTypes.size());
            if (variableArity)
            {
                const ArrayType* array = std::get_if<ArrayType>(&queryType(parameters.back()));
                if (!array)
                {
                    return std::nullopt;
                }
                effective.resize(argumentTypes.size(), array->component);
                for (std::size_t i = count - 1; i < effective.size(); ++i)
                {
                    effective[i] = array->component;
                }
            }

            const TypeId projected = projectReceiver(receiver, symbol.owner, captureSite);
            auto bindings = receiverBindings(projected);
            // For raw receivers erase the whole instance member signature, not individual arguments (JLS 4.8).
            const bool rawMember = projected != TypeId::Invalid && std::get<DeclaredType>(queryType(projected)).isRaw
                && !jcutils::contains(symbol.modifiers, FlagType::Static);
            const auto memberType = [&](TypeId type)
            {
                return rawMember ? eraseType(type) : substituteType(type, bindings);
            };

            for (std::size_t i = 0; i < explicitTypes.size(); ++i)
            {
                bindings.emplace(method->typeParameters[i], explicitTypes[i]);
            }

            bool defaultedTypeArguments = false;
            TypeId openReturn = TypeId::Invalid;
            std::vector<SymbolId> variables;
            std::vector<InferenceConstraint> invocationBounds;
            std::vector<TypeId> explicitLambdaTypes;
            ExecutableSymbol inferred;
            const ExecutableSymbol* signature = method;
            if (inferReceiver)
            {
                inferred = *method;
                inferred.typeParameters.insert(inferred.typeParameters.end(), receiverParameters.begin(),
                                               receiverParameters.end());
                inferred.returnType = openReceiver;
                signature = &inferred;
            }
            if (explicitTypes.empty() && !signature->typeParameters.empty())
            {
                // Inside a generic declaration the caller's T is a proper type, even when
                // the callee is the same method or a diamond constructor of the same class.
                std::unordered_map<SymbolId, TypeId> fresh;
                for (ScopeId scope = scopeId; scope != ScopeId::Invalid; scope = queryScope(scope).parent)
                {
                    const auto owner = queryScope(scope).owner;
                    if (owner != candidate && !(inferReceiver && owner == symbol.owner))
                        continue;
                    if (signature == method)
                        inferred = *method;
                    for (auto& parameter : inferred.typeParameters)
                    {
                        const auto original = parameter;
                        parameter = addSymbol(SymbolRecord{.name = querySymbol(original).name, .data = TypeParameterSymbol{}});
                        fresh.emplace(original, addType(TypeVariable{.declaration = parameter}));
                    }
                    for (const auto& [original, replacement] : fresh)
                    {
                        const auto parameter = std::get<TypeVariable>(queryType(replacement)).declaration;
                        for (const auto bound : queryAsTypeParameterSymbol(original).upperBounds)
                            queryAsTypeParameterSymbol(parameter).upperBounds.push_back(substituteType(bound, fresh));
                    }
                    for (auto& parameter : effective)
                        parameter = substituteType(parameter, fresh);
                    inferred.returnType = substituteType(inferred.returnType, fresh);
                    for (auto& thrown : inferred.thrownTypes)
                        thrown = substituteType(thrown, fresh);
                    signature = &inferred;
                    break;
                }
                const auto receiverTypes = bindings;
                std::vector<InferenceConstraint> constraints;
                const TypeId returnType = substituteType(signature->returnType, bindings);
                for (std::size_t i = 0; i < argumentTypes.size(); ++i)
                {
                    TypeId actual = argumentTypes[i];
                    if (!suppliedArguments && deferredArguments[i])
                    {
                        if (!standalone[i])
                        {
                            standalone[i] = probeExpression(deferredArguments[i], sourceUnitId, scopeId);
                        }
                        if (standalone[i]->targetIndependent)
                        {
                            actual = standalone[i]->type;
                        }
                    }
                    if (actual != TypeId::Invalid)
                    {
                        collectInferenceConstraints(*signature, substituteType(effective[i], receiverTypes),
                            actual, InferenceRelation::LowerBound, constraints);
                    }
                }
                if (!solveInferenceConstraints(*signature, constraints, bindings))
                {
                    return std::nullopt;
                }
                bool consistent = true;
                if (targetReturn != TypeId::Invalid)
                {
                    std::vector<InferenceConstraint> targeted = constraints;
                    collectInferenceConstraints(*signature, returnType, targetReturn, InferenceRelation::UpperBound,
                                                targeted);
                    std::unordered_map<SymbolId, TypeId> contextual = bindings;
                    if (solveInferenceConstraints(*signature, targeted, contextual))
                    {
                        bindings = smove(contextual);
                    }
                }
                const std::vector<InferenceConstraint> argumentConstraints = constraints;
                ExecutableSymbol contextualSignature = *signature;
                std::vector<InferenceConstraint> resolvedInputs;
                for (std::size_t pass = 0; pass <= 2 * signature->typeParameters.size() + 1; ++pass)
                {
                    constraints = argumentConstraints;
                    for (const InferenceConstraint& fixed : resolvedInputs)
                    {
                        if (!fixed.provisionalExceptionInput)
                        {
                            constraints.push_back(fixed);
                        }
                    }
                    contextualSignature.typeParameters = signature->typeParameters;
                    DeferredPolyConstraints deferred{.resolvedInputs = resolvedInputs, .applicability = applicability};
                    for (std::size_t i = 0; i < arguments.size(); ++i)
                    {
                        collectPolyConstraints(contextualSignature, arguments[i].get(),
                            substituteType(effective[i], receiverTypes), sourceUnitId, scopeId, bindings, constraints,
                            deferred);
                    }
                    std::unordered_map<SymbolId, TypeId> updated = receiverTypes;
                    consistent = solveInferenceConstraints(contextualSignature, constraints, updated);
                    if (!consistent)
                    {
                        break;
                    }
                    if (probe && probe->retainBounds && resolvedInputs.empty())
                    {
                        openReturn = returnType;
                        variables = contextualSignature.typeParameters;
                        invocationBounds = constraints;
                    }
                    if (targetReturn != TypeId::Invalid)
                    {
                        std::vector<InferenceConstraint> targeted = constraints;
                        collectInferenceConstraints(contextualSignature, returnType, targetReturn,
                                                    InferenceRelation::UpperBound, targeted);
                        std::unordered_map<SymbolId, TypeId> contextual = updated;
                        if (solveInferenceConstraints(contextualSignature, targeted, contextual))
                        {
                            updated = smove(contextual);
                        }
                    }
                    std::erase_if(updated, [&](const auto& entry)
                    {
                        return !receiverTypes.contains(entry.first)
                            && !jcutils::contains(signature->typeParameters, entry.first);
                    });
                    const bool changed = updated.size() != bindings.size()
                        || std::ranges::any_of(updated, [&](const auto& entry)
                        {
                            const auto previous = bindings.find(entry.first);
                            return previous == bindings.end() || !sameInvocationType(entry.second, previous->second);
                        });
                    bindings = smove(updated);
                    if (!changed)
                    {
                        if (deferred.pending.empty())
                        {
                            break;
                        }
                        if (!resolveDeferredInferenceInputs(contextualSignature, constraints, deferred.pending,
                                                            bindings, resolvedInputs, defaultedTypeArguments))
                        {
                            consistent = false;
                            break;
                        }
                    }
                }
                if (!consistent)
                {
                    return std::nullopt;
                }
                if (!std::ranges::all_of(signature->typeParameters, [&](SymbolId variable)
                    {
                        return bindings.contains(variable);
                    }))
                {
                    const std::unordered_map<SymbolId, TypeId> constrained = bindings;
                    // A standalone default must not override a type inferred from another argument.
                    for (bool useDefaults : {false, true})
                    {
                        for (std::size_t i = 0; i < deferredArguments.size(); ++i)
                        {
                            if (!deferredArguments[i])
                            {
                                continue;
                            }
                            if (!standalone[i])
                            {
                                standalone[i] = probeExpression(deferredArguments[i], sourceUnitId, scopeId);
                            }
                            if (standalone[i]->targetIndependent || standalone[i]->defaultedTypeArguments != useDefaults)
                            {
                                continue;
                            }

                            const TypeId parameter = substituteType(effective[i], useDefaults ? bindings : constrained);
                            const std::size_t previousCount = bindings.size();
                            inferInvocationTypes(*signature, parameter, standalone[i]->type, bindings);
                            defaultedTypeArguments |= useDefaults && bindings.size() != previousCount;
                        }
                    }
                }
                for (std::size_t pass = 0; pass < signature->typeParameters.size(); ++pass)
                {
                    std::vector<InferenceConstraint> dependent;
                    for (SymbolId variable : signature->typeParameters)
                    {
                        const auto binding = bindings.find(variable);
                        if (binding == bindings.end())
                            continue;
                        const TypeId actual = binding->second;
                        for (TypeId bound : queryAsTypeParameterSymbol(variable).upperBounds)
                        {
                            collectInferenceConstraints(*signature, substituteType(bound, receiverTypes), actual,
                                InferenceRelation::LowerBound, dependent);
                        }
                    }
                    std::erase_if(dependent, [&](const InferenceConstraint& constraint)
                    {
                        return bindings.contains(constraint.variable);
                    });
                    if (dependent.empty())
                    {
                        break;
                    }
                    constraints.insert(constraints.end(), dependent.begin(), dependent.end());
                    if (!solveInferenceConstraints(contextualSignature, constraints, bindings))
                    {
                        bindings = receiverTypes;
                        break;
                    }
                }
                if (!completeInferenceBindings(*signature, bindings, defaultedTypeArguments))
                {
                    return std::nullopt;
                }
                for (const auto& [original, replacement] : fresh)
                    bindings.insert_or_assign(original, substituteType(replacement, bindings));
                for (const InferenceConstraint& constraint : constraints)
                {
                    if (constraint.explicitLambdaParameter)
                    {
                        explicitLambdaTypes.push_back(substituteType(constraint.type, bindings));
                    }
                }
            }
            if (!std::ranges::all_of(signature->typeParameters,
                                     [&](SymbolId variable)
                                     {
                                         const auto binding = bindings.find(variable);
                                         return binding != bindings.end()
                                             && std::ranges::all_of(
                                                 queryAsTypeParameterSymbol(variable).upperBounds,
                                                 [&](TypeId bound)
                                                 {
                                                     return canInvokeWith(binding->second,
                                                                          substituteType(bound, bindings),
                                                                          false);
                                                 });
                                     }))
            {
                return std::nullopt;
            }

            for (TypeId& parameter : parameters)
            {
                parameter = memberType(parameter);
            }

            const std::vector<TypeId> openParameters = effective;
            for (TypeId& parameter : effective)
            {
                parameter = memberType(parameter);
            }
            bool compatible = true;
            std::vector<bool> projectedArguments(effective.size());
            for (std::size_t i = 0; i < effective.size() && compatible; ++i)
            {
                if (!suppliedArguments && deferredArguments[i])
                {
                    const bool loose = phase != InvocationPhase::Strict;
                    const ExpressionProbe argument = probeExpression(deferredArguments[i], sourceUnitId, scopeId,
                                                                     effective[i], loose, applicability);
                    compatible = argument.type != TypeId::Invalid && canInvokeWith(argument.type, effective[i], loose);
                    if (!compatible && canProjectInvocationArgument(deferredArguments[i], effective[i],
                        sourceUnitId, scopeId, loose, explicitLambdaTypes))
                    {
                        projectedArguments[i] = true;
                        compatible = true;
                    }
                }
                else if (argumentTypes[i] == TypeId::Invalid && !suppliedArguments)
                {
                    const ast::Expr* expression = polyArgument(arguments[i].get());
                    const TypeVariable* variable = std::get_if<TypeVariable>(&queryType(openParameters[i]));
                    compatible = expression && ((applicability && variable
                        && jcutils::contains(signature->typeParameters, variable->declaration))
                        || isPotentiallyCompatible(*expression, effective[i], sourceUnitId, scopeId));
                } else
                {
                    compatible = canInvokeWith(argumentTypes[i], effective[i], phase != InvocationPhase::Strict);
                }
            }
            if (compatible)
            {
                TypeId returnType;
                std::vector<TypeId> thrownTypes;
                if (isArrayClone(candidate))
                {
                    returnType = receiver;
                }
                else
                {
                    returnType = memberType(method->returnType);
                    if (receiver != TypeId::Invalid && symbol.name == u"getClass" && parameters.empty()
                        && queryAsTypeSymbol(symbol.owner).canonicalName == JAVA_LANG_OBJECT
                        && returnType != TypeId::Invalid && isType(returnType, JAVA_LANG_CLASS))
                    {
                        auto resultClass = std::get<DeclaredType>(queryType(returnType));
                        resultClass.arguments = {addType(WildcardType{.kind = WildcardKind::Extends,
                            .bound = eraseType(receiver)})};
                        returnType = addType(smove(resultClass));
                    }
                    thrownTypes = method->thrownTypes;
                    for (TypeId& type : thrownTypes)
                    {
                        type = memberType(type);
                    }
                }
                return ApplicableMethod{
                    candidate,
                    std::move(parameters),
                    std::move(effective),
                    returnType,
                    substituteType(openReceiver, bindings),
                    std::move(thrownTypes),
                    defaultedTypeArguments,
                    openReturn,
                    smove(variables),
                    smove(invocationBounds),
                    smove(projectedArguments)
                };
            }
            return std::nullopt;
        };

        for (InvocationPhase phase : {InvocationPhase::Strict, InvocationPhase::Loose,
            InvocationPhase::VariableArity, InvocationPhase::DefaultArguments})
        {
            std::vector<ApplicableMethod> applicable;
            for (SymbolId candidate : candidates)
            {
                if (opt<ApplicableMethod> match = inferCandidate(candidate, phase, TypeId::Invalid, true))
                {
                    applicable.push_back(smove(*match));
                }
            }
            if (applicable.empty())
            {
                continue;
            }

            const auto moreSpecific = [&](const ApplicableMethod& left, const ApplicableMethod& right)
            {
                const auto& first = queryAsExecutableSymbol(left.symbol);
                const auto& second = queryAsExecutableSymbol(right.symbol);
                // A generic formal T does not become as specific as an overload's
                // concrete parameter merely because this call inferred that type.
                const auto genericFormal = [&](const ExecutableSymbol& method, std::size_t i)
                {
                    if (method.typeParameters.empty() || !explicitTypes.empty())
                        return TypeId::Invalid;
                    const auto index = std::min(i, method.parameters.size() - 1);
                    TypeId type = queryAsVariableSymbol(method.parameters[index]).type;
                    if (phase == InvocationPhase::VariableArity && index + 1 == method.parameters.size())
                        type = std::get<ArrayType>(queryType(type)).component;
                    const auto* variable = std::get_if<TypeVariable>(&queryType(type));
                    return variable && jcutils::contains(method.typeParameters, variable->declaration)
                        ? type : TypeId::Invalid;
                };
                for (std::size_t i = 0; i < left.effectiveParameters.size(); ++i)
                {
                    const TypeId firstVariable = genericFormal(first, i);
                    const TypeId secondVariable = genericFormal(second, i);
                    const TypeId a = firstVariable == TypeId::Invalid ? left.effectiveParameters[i] : firstVariable;
                    const TypeId b = right.effectiveParameters[i];
                    if (secondVariable != TypeId::Invalid)
                    {
                        const auto variable = std::get<TypeVariable>(queryType(secondVariable)).declaration;
                        const auto& bounds = queryAsTypeParameterSymbol(variable).upperBounds;
                        if (std::ranges::all_of(bounds, [&](TypeId bound)
                            { return canInvokeWith(a, substituteType(bound, {{variable, a}}), false); }))
                            continue;
                    }
                    if (canInvokeWith(a, b, false))
                        continue;
                    const ast::Expr* expression = i < arguments.size() ? polyArgument(arguments[i].get()) : nullptr;
                    if (!expression || !isMoreSpecificPolyTarget(*expression, a, b, sourceUnitId, scopeId))
                        return false;
                }
                if (phase == InvocationPhase::VariableArity)
                {
                    const TypeId a = std::get<ArrayType>(queryType(left.parameters.back())).component;
                    const TypeId b = std::get<ArrayType>(queryType(right.parameters.back())).component;
                    return canInvokeWith(a, b, false);
                }

                return true;
            };
            const ApplicableMethod* match = nullptr;
            std::vector<SymbolId> mostSpecific;
            for (const ApplicableMethod& candidate : applicable)
            {
                if (!std::ranges::any_of(applicable,
                                         [&](const ApplicableMethod& other)
                                         {
                                             return &candidate != &other && moreSpecific(other, candidate)
                                                 && !moreSpecific(candidate, other);
                                         }))
                {
                    mostSpecific.push_back(candidate.symbol);
                    match = &candidate;
                }
            }
            // Override-equivalent abstract methods inherited through unrelated interfaces (JLS 15.12.2.5).
            if (mostSpecific.size() > 1 && receiver != TypeId::Invalid)
            {
                const auto* declared = std::get_if<DeclaredType>(&queryType(receiver));
                const auto context = declared ? declared->declaration : SymbolId::Invalid;
                for (const auto& candidate : applicable)
                {
                    if (!jcutils::contains(mostSpecific, candidate.symbol))
                        continue;
                    if (std::ranges::all_of(applicable, [&](const ApplicableMethod& other)
                    {
                        return !jcutils::contains(mostSpecific, other.symbol)
                            || (jcutils::contains(querySymbol(other.symbol).modifiers, FlagType::Abstract)
                                && isSubsignature(candidate.symbol, other.symbol, context)
                                && canInvokeWith(candidate.returnType, other.returnType, false));
                    }))
                    {
                        match = &candidate;
                        mostSpecific = {candidate.symbol};
                        break;
                    }
                }
            }
            if (mostSpecific.size() != 1)
            {
                report(SemanticErrorKind::AmbiguousOverload, input.range, mostSpecific, argumentTypes);
                return SymbolId::Invalid;
            }
            const SymbolRecord& selected = querySymbol(match->symbol);
            const bool isStatic = jcutils::contains(selected.modifiers, FlagType::Static);
            if (requireStatic && !isStatic)
            {
                report(SemanticErrorKind::NonStaticMember, input.range, {match->symbol}, argumentTypes);
                return SymbolId::Invalid;
            }
            if (callee && qualified && !requireStatic && isStatic
                && queryAsTypeSymbol(selected.owner).kind == TypeDeclarationKind::Interface)
            {
                report(SemanticErrorKind::StaticInterfaceMethodQualifier, input.range, {match->symbol}, argumentTypes);
                return SymbolId::Invalid;
            }
            if (superAccess && captureSite && !canCallSuperMethod(match->symbol, receiver, scopeId))
            {
                report(SemanticErrorKind::InvalidSuperMethod, input.range, {match->symbol}, argumentTypes);
                return SymbolId::Invalid;
            }
            opt<ApplicableMethod> invocationType;
            const bool needsInference = inferReceiver
                || (explicitTypes.empty() && !queryAsExecutableSymbol(match->symbol).typeParameters.empty());
            if (needsInference && ((!probe || !probe->applicabilityOnly) || expectedReturn != TypeId::Invalid))
            {
                invocationType = inferCandidate(match->symbol, phase, expectedReturn, probe && probe->applicabilityOnly);
                if (!invocationType)
                {
                    report(SemanticErrorKind::NoApplicableOverload, input.range, {match->symbol}, argumentTypes);
                    return SymbolId::Invalid;
                }
                match = &*invocationType;
            }

            InvocationInfo invocation{
                .target = match->symbol,
                .receiverType = match->receiverType,
                .signature = {
                    .parameterTypes = match->parameters,
                    .returnType = match->returnType,
                    .thrownTypes = match->thrownTypes
                },
                .usesVariableArity = phase == InvocationPhase::VariableArity
            };
            invocation.usesDefaultArguments = phase == InvocationPhase::DefaultArguments;
            if (probe)
            {
                probe->invocation = smove(invocation);
                probe->defaultedTypeArguments = match->defaultedTypeArguments;
                probe->openReturn = match->openReturn;
                probe->variables = smove(match->variables);
                probe->bounds = smove(match->bounds);
                return match->symbol;
            }
            for (TypeId thrown : invocation.signature.thrownTypes)
            {
                checkThrownException(thrown, input, sourceUnitId, scopeId);
            }
            for (std::size_t i = 0; i < arguments.size(); ++i)
            {
                if (match->projectedArguments[i])
                {
                    analyzeProjectedInvocationArgument(arguments[i].get(), match->effectiveParameters[i],
                                                       sourceUnitId, scopeId);
                }
                else if (deferredArguments[i])
                {
                    analyzeExpression(arguments[i].get(), sourceUnitId, scopeId, match->effectiveParameters[i]);
                }
                else if (const ast::Expr* expression = polyArgument(arguments[i].get()))
                {
                    analyzeInitializer(expression, match->effectiveParameters[i], sourceUnitId, scopeId);
                }
            }
            result.references.insert_or_assign(callee ? static_cast<const ast::ASTNode*>(callee) : &input,
                                               match->symbol);
            result.invocations.insert_or_assign(&input, smove(invocation));
            return match->symbol;
        }

        if (!probe)
        {
            for (std::size_t i = 0; i < deferredArguments.size(); ++i)
            {
                if (!deferredArguments[i])
                {
                    continue;
                }
                if (!standalone[i])
                {
                    standalone[i] = probeExpression(deferredArguments[i], sourceUnitId, scopeId);
                }

                argumentTypes[i] = standalone[i]->type;
                if (argumentTypes[i] == TypeId::Invalid)
                {
                    const std::size_t errorCount = result.errors.size();
                    analyzeExpression(arguments[i].get(), sourceUnitId, scopeId);
                    if (result.errors.size() != errorCount)
                    {
                        return SymbolId::Invalid;
                    }
                }
            }
        }
        report(SemanticErrorKind::NoApplicableOverload, input.range, candidates, argumentTypes);
        return SymbolId::Invalid;
    }
} // namespace javac::semantic
