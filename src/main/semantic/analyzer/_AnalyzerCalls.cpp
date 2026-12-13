//
// Created by NHCM on 2026/12/12.
//

#include <algorithm>

#include "SemanticAnalyzer.h"

namespace javac::semantic
{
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
        if (const ArrayType* a = std::get_if<ArrayType>(&leftType))
        {
            const ArrayType* b = std::get_if<ArrayType>(&rightType);
            return b && sameInvocationType(a->component, b->component);
        }
        const DeclaredType* a = std::get_if<DeclaredType>(&leftType);
        const DeclaredType* b = std::get_if<DeclaredType>(&rightType);
        return a && b && a->declaration == b->declaration && a->isRaw == b->isRaw
               && (a->enclosingType == b->enclosingType || sameInvocationType(a->enclosingType, b->enclosingType))
               && std::ranges::equal(a->arguments, b->arguments,
                                     [&](TypeId first, TypeId second) { return sameInvocationType(first, second); });
    }

    bool SemanticAnalyzer::hidesMethod(SymbolId method, SymbolId inherited)
    {
        const SymbolId owner = querySymbol(method).owner;
        const SymbolId inheritedOwner = querySymbol(inherited).owner;
        if (owner == inheritedOwner)
        {
            return false;
        }

        const std::vector<SymbolId>& parameters = queryAsExecutableSymbol(method).parameters;
        const std::vector<SymbolId>& inheritedParameters = queryAsExecutableSymbol(inherited).parameters;
        const auto sameParameterType = [&](SymbolId left, SymbolId right)
        {
            return sameInvocationType(queryAsVariableSymbol(left).type, queryAsVariableSymbol(right).type);
        };
        if (!std::ranges::equal(parameters, inheritedParameters, sameParameterType))
        {
            return false;
        }

        const auto isInterface = [&](SymbolId type)
        {
            const TypeDeclarationKind kind = queryAsTypeSymbol(type).kind;
            return kind == TypeDeclarationKind::Interface || kind == TypeDeclarationKind::Annotation;
        };
        return (isInterface(inheritedOwner) && !isInterface(owner)) || isSubtypeOf(owner, inheritedOwner);
    }

    void SemanticAnalyzer::inferInvocationTypes(const ExecutableSymbol& method, TypeId formal, TypeId actual,
                                                std::unordered_map<SymbolId, TypeId>& bindings)
    {
        const TypeRecord& formalType = queryType(formal);
        const TypeRecord& actualType = queryType(actual);
        if (const TypeVariable* variable = std::get_if<TypeVariable>(&formalType))
        {
            const bool referenceType =
                std::holds_alternative<DeclaredType>(actualType) || std::holds_alternative<ArrayType>(actualType);
            if (!referenceType || !jcutils::contains(method.typeParameters, variable->declaration))
            {
                return;
            }

            const auto [entry, inserted] = bindings.try_emplace(variable->declaration, actual);
            if (!inserted && canInvokeWith(entry->second, actual, false))
            {
                entry->second = actual;
            }
        }
        else if (const ArrayType* array = std::get_if<ArrayType>(&formalType))
        {
            if (const ArrayType* value = std::get_if<ArrayType>(&actualType))
            {
                inferInvocationTypes(method, array->component, value->component, bindings);
            }
        }
        else if (const DeclaredType* declared = std::get_if<DeclaredType>(&formalType))
        {
            const DeclaredType* value = std::get_if<DeclaredType>(&actualType);
            if (!value || declared->declaration != value->declaration
                || declared->arguments.size() != value->arguments.size())
            {
                return;
            }

            for (std::size_t i = 0; i < value->arguments.size(); ++i)
            {
                inferInvocationTypes(method, declared->arguments[i], value->arguments[i], bindings);
            }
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
        const PrimitiveType* fromPrimitive = std::get_if<PrimitiveType>(&from);
        const PrimitiveType* toPrimitive = std::get_if<PrimitiveType>(&to);
        const DeclaredType* fromDeclared = std::get_if<DeclaredType>(&from);
        const DeclaredType* toDeclared = std::get_if<DeclaredType>(&to);
        const ArrayType* fromArray = std::get_if<ArrayType>(&from);
        const ArrayType* toArray = std::get_if<ArrayType>(&to);
        if (const SpecialType* special = std::get_if<SpecialType>(&from); special && *special == SpecialType::Null)
        {
            return toDeclared || toArray;
        }

        if (fromPrimitive && toPrimitive)
        {
            return *fromPrimitive == *toPrimitive || canWidenPrimitive(*fromPrimitive, *toPrimitive);
        }
        if (fromDeclared && toDeclared)
        {
            return fromDeclared->declaration != toDeclared->declaration && toDeclared->arguments.empty()
                   && isSubtypeOf(fromDeclared->declaration, toDeclared->declaration);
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
            return toDeclared->arguments.empty() && isSubtypeOf(boxed, toDeclared->declaration);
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

        return type;
    }

    SymbolId SemanticAnalyzer::resolveMethod(const ast::CallExpr& input, SourceUnitId sourceUnitId, ScopeId scopeId)
    {
        std::vector<SymbolId> candidates;
        TypeId receiver = TypeId::Invalid;
        bool requireStatic = false;
        bool superAccess = false;
        bool qualified = false;
        if (const ast::NameExpr* expr = dynamic_cast<const ast::NameExpr*>(input.callee.get()))
        {
            for (ScopeId current = scopeId; current != ScopeId::Invalid; current = queryScope(current).parent)
            {
                const ScopeRecord& scope = queryScope(current);
                requireStatic |= isStaticContext(scope);
                if (scope.kind == ScopeKind::Type)
                {
                    candidates = findMembers(scope.owner, expr->name, MemberKind::Method);
                    if (!candidates.empty())
                    {
                        receiver = addType(DeclaredType{.declaration = scope.owner});
                        break;
                    }
                    requireStatic |= jcutils::contains(querySymbol(scope.owner).modifiers, FlagType::Static);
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
        }
        else if (const ast::MemberAccessExpr* memberExpr =
                     dynamic_cast<const ast::MemberAccessExpr*>(input.callee.get()))
        {
            const auto [receiverType, typeQualified] =
                resolveMemberReceiver(memberExpr->receiver.get(), sourceUnitId, scopeId);
            if (receiverType == TypeId::Invalid)
            {
                return SymbolId::Invalid;
            }
            const DeclaredType* declared = std::get_if<DeclaredType>(&queryType(receiverType));
            if (!declared)
            {
                return SymbolId::Invalid;
            }
            candidates = findMembers(declared->declaration, memberExpr->name, MemberKind::Method);
            receiver = receiverType;
            qualified = true;
            superAccess = dynamic_cast<const ast::SuperExpr*>(memberExpr->receiver.get()) != nullptr;
            requireStatic = typeQualified;
        }
        if (candidates.empty())
        {
            return SymbolId::Invalid;
        }

        std::vector<TypeId> explicitTypes;
        for (const ast::TypeNode& argument : input.typeArguments)
        {
            const TypeId type = resolveType(argument, sourceUnitId, scopeId);
            if (type == TypeId::Invalid || std::holds_alternative<PrimitiveType>(queryType(type)))
            {
                return SymbolId::Invalid;
            }
            explicitTypes.push_back(type);
        }

        std::vector<TypeId> argumentTypes;
        argumentTypes.reserve(input.arguments.size());
        for (const uptr<ast::Expr>& argument : input.arguments)
        {
            const TypeId type = analyzeExpression(argument.get(), sourceUnitId, scopeId);
            if (type == TypeId::Invalid)
            {
                return SymbolId::Invalid;
            }
            argumentTypes.push_back(type);
        }

        struct ApplicableMethod
        {
            SymbolId symbol;
            std::vector<TypeId> parameters;
            std::vector<TypeId> effectiveParameters;
            TypeId returnType;
            std::vector<TypeId> thrownTypes;
        };
        enum class InvocationPhase
        {
            Strict,
            Loose,
            VariableArity
        };

        for (InvocationPhase phase : {InvocationPhase::Strict, InvocationPhase::Loose, InvocationPhase::VariableArity})
        {
            std::vector<ApplicableMethod> applicable;
            for (const SymbolId candidate : candidates)
            {
                const SymbolRecord& symbol = querySymbol(candidate);
                const ExecutableSymbol* method = std::get_if<ExecutableSymbol>(&symbol.data);
                const bool variableArity = phase == InvocationPhase::VariableArity;
                if (!method || method->kind == ExecutableKind::Constructor
                    || (!explicitTypes.empty() && method->typeParameters.size() != explicitTypes.size())
                    || !isMemberAccessible(candidate, sourceUnitId, scopeId, qualified ? receiver : TypeId::Invalid,
                                           superAccess))
                {
                    continue;
                }

                const std::size_t count = method->parameters.size();
                if (variableArity ? (!method->isVarargs || count == 0 || argumentTypes.size() < count - 1)
                                  : count != argumentTypes.size())
                {
                    continue;
                }

                std::vector<TypeId> parameters;
                for (SymbolId parameter : method->parameters)
                {
                    parameters.push_back(queryAsVariableSymbol(parameter).type);
                }
                if (std::ranges::find(parameters, TypeId::Invalid) != parameters.end())
                {
                    continue;
                }

                std::vector<TypeId> effective = parameters;
                if (variableArity)
                {
                    const ArrayType* array = std::get_if<ArrayType>(&queryType(parameters.back()));
                    if (!array)
                    {
                        continue;
                    }
                    effective.resize(argumentTypes.size(), array->component);
                    for (std::size_t i = count - 1; i < effective.size(); ++i)
                    {
                        effective[i] = array->component;
                    }
                }

                std::unordered_map<SymbolId, TypeId> bindings;
                if (receiver != TypeId::Invalid)
                {
                    if (const DeclaredType* declared = std::get_if<DeclaredType>(&queryType(receiver));
                        declared && declared->declaration == symbol.owner)
                    {
                        const std::vector<SymbolId>& variables = queryAsTypeSymbol(symbol.owner).typeParameters;
                        for (std::size_t i = 0; i < std::min(variables.size(), declared->arguments.size()); ++i)
                        {
                            bindings.emplace(variables[i], declared->arguments[i]);
                        }
                    }
                }

                for (std::size_t i = 0; i < explicitTypes.size(); ++i)
                {
                    bindings.emplace(method->typeParameters[i], explicitTypes[i]);
                }

                if (explicitTypes.empty() && !method->typeParameters.empty())
                {
                    for (std::size_t i = 0; i < argumentTypes.size(); ++i)
                    {
                        inferInvocationTypes(*method, effective[i], argumentTypes[i], bindings);
                    }
                }
                if (!std::ranges::all_of(method->typeParameters,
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
                    continue;
                }

                for (TypeId& parameter : parameters)
                {
                    parameter = substituteType(parameter, bindings);
                }

                for (TypeId& parameter : effective)
                {
                    parameter = substituteType(parameter, bindings);
                }
                if (std::ranges::equal(
                        argumentTypes, effective, [&](TypeId argument, TypeId parameter)
                        { return canInvokeWith(argument, parameter, phase != InvocationPhase::Strict); }))
                {
                    std::vector<TypeId> thrownTypes = method->thrownTypes;
                    for (TypeId& type : thrownTypes)
                    {
                        type = substituteType(type, bindings);
                    }
                    applicable.push_back({candidate, std::move(parameters), std::move(effective),
                                          substituteType(method->returnType, bindings), std::move(thrownTypes)});
                }
            }
            if (applicable.empty())
            {
                continue;
            }

            const auto moreSpecific = [&](const ApplicableMethod& left, const ApplicableMethod& right)
            {
                if (!std::ranges::equal(left.effectiveParameters, right.effectiveParameters,
                                        [&](TypeId a, TypeId b) { return canInvokeWith(a, b, false); }))
                {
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
            for (const ApplicableMethod& candidate : applicable)
            {
                if (!std::ranges::any_of(applicable,
                                         [&](const ApplicableMethod& other)
                                         {
                                             return &candidate != &other && moreSpecific(other, candidate)
                                                    && !moreSpecific(candidate, other);
                                         }))
                {
                    if (match)
                    {
                        return SymbolId::Invalid;
                    }
                    match = &candidate;
                }
            }
            if (!match || (requireStatic && !jcutils::contains(querySymbol(match->symbol).modifiers, FlagType::Static)))
            {
                return SymbolId::Invalid;
            }
            result.references.insert_or_assign(input.callee.get(), match->symbol);
            result.invocations.insert_or_assign(
                &input, InvocationInfo{.target = match->symbol,
                                       .receiverType = receiver,
                                       .signature = {.parameterTypes = match->parameters,
                                                     .returnType = match->returnType,
                                                     .thrownTypes = match->thrownTypes},
                                       .usesVariableArity = phase == InvocationPhase::VariableArity});
            return match->symbol;
        }

        return SymbolId::Invalid;
    }
} // namespace javac::semantic
