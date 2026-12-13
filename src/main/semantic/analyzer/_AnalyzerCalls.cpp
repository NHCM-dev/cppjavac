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
        if (owner == inheritedOwner)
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

        const ExecutableSymbol& executable = queryAsExecutableSymbol(method);
        const ExecutableSymbol& inheritedExecutable = queryAsExecutableSymbol(inherited);
        const auto inheritedBindings = inheritedMethodBindings(method, inherited);
        const auto sameParameterType = [&](SymbolId left, SymbolId right)
        {
            return sameInvocationType(queryAsVariableSymbol(left).type,
                                      substituteType(queryAsVariableSymbol(right).type, inheritedBindings));
        };
        return std::ranges::equal(executable.parameters, inheritedExecutable.parameters, sameParameterType);
    }

    std::unordered_map<SymbolId, TypeId> SemanticAnalyzer::inheritedMethodBindings(SymbolId method, SymbolId inherited)
    {
        const SymbolId owner = querySymbol(method).owner;
        const SymbolId inheritedOwner = querySymbol(inherited).owner;
        const ExecutableSymbol& executable = queryAsExecutableSymbol(method);
        const ExecutableSymbol& inheritedExecutable = queryAsExecutableSymbol(inherited);
        DeclaredType openOwner{.declaration = owner};
        for (SymbolId parameter : queryAsTypeSymbol(owner).typeParameters)
        {
            openOwner.arguments.push_back(addType(TypeVariable{.declaration = parameter}));
        }
        auto inheritedBindings = receiverBindings(projectReceiver(addType(smove(openOwner)), inheritedOwner));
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
        if (canInvokeWith(left, right, false))
        {
            return right;
        }
        if (canInvokeWith(right, left, false))
        {
            return left;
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
                if (symbol.kind == TypeDeclarationKind::Interface && canInvokeWith(right, current, false)
                    && !canInvokeWith(common, current, false))
                {
                    shared.bounds.push_back(current);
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
                                                std::unordered_map<SymbolId, TypeId>& bindings,
                                                bool targetConstraint)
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
            if (const WildcardType* wildcard = std::get_if<WildcardType>(&actualType); wildcard && targetConstraint)
            {
                inferInvocationTypes(method, formal, wildcard->bound, bindings, targetConstraint);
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
                && !std::holds_alternative<IntersectionType>(actualType))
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
                inferInvocationTypes(method, array->component, value->component, bindings, targetConstraint);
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
                inferInvocationTypes(method, declared->arguments[i], value.arguments[i], bindings, targetConstraint);
            }
        } else if (const WildcardType* wildcard = std::get_if<WildcardType>(&formalType);
            wildcard && wildcard->bound != TypeId::Invalid)
        {
            if (const WildcardType* actualWildcard = std::get_if<WildcardType>(&actualType))
            {
                actual = actualWildcard->bound;
            }
            inferInvocationTypes(method, wildcard->bound, actual, bindings, targetConstraint);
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
        if (const WildcardType* wildcard = std::get_if<WildcardType>(&record);
            wildcard && wildcard->kind != WildcardKind::Unbounded)
        {
            const TypeId bound = substituteType(wildcard->bound, bindings);
            if (bound != wildcard->bound)
                return addType(WildcardType{.kind = wildcard->kind, .bound = bound});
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
                    const auto& bounds = queryAsTypeParameterSymbol(variable).upperBounds;
                    TypeId erased = bounds.empty() ? TypeId::Invalid : bounds.front();
                    if (erased != TypeId::Invalid)
                    {
                        if (const auto* bound = std::get_if<DeclaredType>(&queryType(erased));
                            bound && !bound->arguments.empty())
                        {
                            erased = addType(DeclaredType{.declaration = bound->declaration, .isRaw = true});
                        }
                    } else if (const SymbolId object = resolveTypeSymbol(JAVA_LANG_OBJECT, SourceUnitId::Invalid);
                        object != SymbolId::Invalid)
                    {
                        erased = addType(DeclaredType{.declaration = object});
                    }
                    if (erased != TypeId::Invalid)
                        result.try_emplace(variable, erased);
                }
            }
            receiver = type->enclosingType;
        }
        return result;
    }

    TypeId SemanticAnalyzer::projectReceiver(TypeId receiver, SymbolId owner)
    {
        std::unordered_set<SymbolId> visited;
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
            if (declared->declaration == owner)
                return id;

            const TypeSymbol& type = queryAsTypeSymbol(declared->declaration);
            const auto bindings = receiverBindings(id);
            const auto follow = [&](TypeId parent)
            {
                if (parent == TypeId::Invalid)
                    return TypeId::Invalid;
                if (declared->isRaw)
                {
                    if (const auto* generic = std::get_if<DeclaredType>(&queryType(parent)))
                    {
                        parent = addType(DeclaredType{.declaration = generic->declaration, .isRaw = true});
                    }
                }
                return self(self, substituteType(parent, bindings));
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

    SymbolId SemanticAnalyzer::resolveMethod(const ast::CallExpr& input, SourceUnitId sourceUnitId, ScopeId scopeId,
                                             TypeId expected, InvocationProbe* probe)
    {
        std::vector<SymbolId> candidates;
        TypeId receiver = TypeId::Invalid;
        bool requireStatic = false;
        bool superAccess = false;
        bool qualified = false;
        ustr_view methodName;
        if (const ast::NameExpr* expr = dynamic_cast<const ast::NameExpr*>(input.callee.get()))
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
        } else if (const ast::MemberAccessExpr* memberExpr =
            dynamic_cast<const ast::MemberAccessExpr*>(input.callee.get()))
        {
            methodName = memberExpr->name;
            const auto [receiverType, typeQualified] =
                resolveMemberReceiver(memberExpr->receiver.get(), sourceUnitId, scopeId);
            if (receiverType == TypeId::Invalid)
            {
                return SymbolId::Invalid;
            }
            const TypeRecord& receiverRecord = queryType(receiverType);
            if (std::holds_alternative<DeclaredType>(receiverRecord)
                || std::holds_alternative<TypeVariable>(receiverRecord)
                || std::holds_alternative<IntersectionType>(receiverRecord)
                || std::holds_alternative<ArrayType>(receiverRecord))
            {
                candidates = findReceiverMembers(receiverType, memberExpr->name, MemberKind::Method);
            }
            else
            {
                noticeError(SemanticErrorKind::UnresolvedName, sourceUnitId, memberExpr->range,
                            {}, {receiverType}, std::nullopt, methodName);
                return SymbolId::Invalid;
            }
            receiver = receiverType;
            qualified = true;
            superAccess = dynamic_cast<const ast::SuperExpr*>(memberExpr->receiver.get()) != nullptr;
            requireStatic = typeQualified;
        }
        return resolveInvocation(input, input.callee.get(), methodName, input.typeArguments, input.arguments,
                                 std::move(candidates), receiver, sourceUnitId, scopeId, requireStatic, qualified,
                                 superAccess,
                                 nullptr, probe, expected);
    }

    SemanticAnalyzer::InvocationProbe SemanticAnalyzer::probeInvocation(const ast::CallExpr& input,
        SourceUnitId sourceUnitId, ScopeId scopeId, TypeId expected)
    {
        const std::size_t errorCount = result.errors.size();
        InvocationProbe probe;
        const SymbolId method = resolveMethod(input, sourceUnitId, scopeId, expected, &probe);
        const bool valid = method != SymbolId::Invalid && result.errors.size() == errorCount;
        result.errors.erase(result.errors.begin() + errorCount, result.errors.end());
        if (!valid)
        {
            return {};
        }
        return probe;
    }

    void SemanticAnalyzer::resolveConstructor(const ast::ASTNode& input, TypeId receiver,
                                              std::span<const ast::TypeNode> typeArguments,
                                              std::span<const uptr<ast::Expr>> arguments,
                                              SourceUnitId sourceUnitId, ScopeId scopeId, bool superAccess)
    {
        if (receiver == TypeId::Invalid)
        {
            return;
        }
        const DeclaredType* declared = std::get_if<DeclaredType>(&queryType(receiver));
        if (!declared)
        {
            return;
        }

        const SymbolId owner = declared->declaration;
        ensureConstructors(owner);
        const TypeSymbol& type = queryAsTypeSymbol(owner);
        resolveInvocation(input, nullptr, type.canonicalName, typeArguments, arguments, type.constructors, receiver,
                          sourceUnitId, scopeId, false, true, superAccess);
    }

    void SemanticAnalyzer::ensureConstructors(SymbolId owner)
    {
        loadExternalMembers(owner);
        TypeSymbol& type = queryAsTypeSymbol(owner);
        if (type.constructors.empty() && type.kind == TypeDeclarationKind::Class
            && std::holds_alternative<SourceDeclaration>(querySymbol(owner).origin))
        {
            const SymbolRecord& declaringClass = querySymbol(owner);
            type.constructors.push_back(addSymbol(SymbolRecord{
                .name = declaringClass.name,
                .owner = owner,
                .modifiers = declaringClass.modifiers,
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
                                                 InvocationProbe* probe, TypeId expectedReturn)
    {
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
            const bool deferred = dynamic_cast<const ast::CallExpr*>(expression)
                || dynamic_cast<const ast::ConditionalExpr*>(expression);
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

        struct ApplicableMethod
        {
            SymbolId symbol;
            std::vector<TypeId> parameters;
            std::vector<TypeId> effectiveParameters;
            TypeId returnType;
            std::vector<TypeId> thrownTypes;
            bool defaultedTypeArguments;
        };
        for (InvocationPhase phase : {InvocationPhase::Strict, InvocationPhase::Loose, InvocationPhase::VariableArity})
        {
            std::vector<ApplicableMethod> applicable;
            for (const SymbolId candidate : candidates)
            {
                const SymbolRecord& symbol = querySymbol(candidate);
                const ExecutableSymbol* method = std::get_if<ExecutableSymbol>(&symbol.data);
                const bool variableArity = phase == InvocationPhase::VariableArity;
                if (!method || (!explicitTypes.empty() && method->typeParameters.size() != explicitTypes.size()))
                {
                    continue;
                }

                const std::size_t count = method->parameters.size();
                if (variableArity)
                {
                    if (!method->isVarargs || count == 0 || argumentTypes.size() < count - 1)
                    {
                        continue;
                    }
                }
                else if (count != argumentTypes.size())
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

                std::unordered_map<SymbolId, TypeId> bindings = receiverBindings(
                    projectReceiver(receiver, symbol.owner));

                for (std::size_t i = 0; i < explicitTypes.size(); ++i)
                {
                    bindings.emplace(method->typeParameters[i], explicitTypes[i]);
                }

                bool defaultedTypeArguments = false;
                if (explicitTypes.empty() && !method->typeParameters.empty())
                {
                    const TypeId returnType = substituteType(method->returnType, bindings);
                    for (std::size_t i = 0; i < argumentTypes.size(); ++i)
                    {
                        if (argumentTypes[i] != TypeId::Invalid)
                        {
                            inferInvocationTypes(*method, effective[i], argumentTypes[i], bindings);
                        }
                    }
                    for (std::size_t i = 0; i < arguments.size(); ++i)
                    {
                        if (const auto* lambda = dynamic_cast<const ast::LambdaExpr*>(polyArgument(arguments[i].get())))
                        {
                            if (const opt<ExecutableSignature> signature = functionalSignature(
                                substituteType(effective[i], bindings)))
                            {
                                const TypeId hint = lambdaResultHint(*lambda, *signature, sourceUnitId, scopeId);
                                if (hint != TypeId::Invalid)
                                    inferInvocationTypes(*method, signature->returnType, hint, bindings);
                            }
                        }
                    }
                    if (expectedReturn != TypeId::Invalid)
                    {
                        TypeId returned = returnType;
                        if (const DeclaredType* target = std::get_if<DeclaredType>(&queryType(expectedReturn)))
                        {
                            const TypeId projected = projectReceiver(returned, target->declaration);
                            if (projected != TypeId::Invalid)
                            {
                                returned = projected;
                            }
                        }
                        std::unordered_map<SymbolId, TypeId> targetBindings;
                        inferInvocationTypes(*method, returned, expectedReturn, targetBindings, true);
                        for (const auto& [variable, target] : targetBindings)
                        {
                            const auto inferred = bindings.find(variable);
                            if (inferred == bindings.end())
                            {
                                bindings.emplace(variable, target);
                            }
                            else if (!canInvokeWith(substituteType(returnType, bindings), expectedReturn, false)
                                && canInvokeWith(inferred->second, target, false))
                            {
                                inferred->second = target;
                            }
                        }
                    }
                    if (!std::ranges::all_of(method->typeParameters, [&](SymbolId variable)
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
                                if (standalone[i]->defaultedTypeArguments != useDefaults)
                                {
                                    continue;
                                }

                                const TypeId parameter = substituteType(effective[i], useDefaults ? bindings : constrained);
                                const std::size_t previousCount = bindings.size();
                                inferInvocationTypes(*method, parameter, standalone[i]->type, bindings);
                                defaultedTypeArguments |= useDefaults && bindings.size() != previousCount;
                            }
                        }
                    }
                    for (std::size_t pass = 0; pass < method->typeParameters.size(); ++pass)
                    {
                        for (SymbolId variable : method->typeParameters)
                        {
                            const auto binding = bindings.find(variable);
                            if (binding == bindings.end())
                                continue;
                            const TypeId actual = binding->second;
                            for (TypeId bound : queryAsTypeParameterSymbol(variable).upperBounds)
                            {
                                if (const auto* dependent = std::get_if<TypeVariable>(&queryType(bound));
                                    dependent && !bindings.contains(dependent->declaration))
                                {
                                    inferInvocationTypes(*method, bound, actual, bindings);
                                }
                            }
                        }
                    }
                    for (SymbolId variable : method->typeParameters)
                    {
                        if (bindings.contains(variable))
                            continue;
                        const auto& bounds = queryAsTypeParameterSymbol(variable).upperBounds;
                        if (!bounds.empty())
                        {
                            const TypeId fallback = substituteType(bounds.front(), bindings);
                            if (!std::holds_alternative<TypeVariable>(queryType(fallback)))
                            {
                                bindings.emplace(variable, fallback);
                                defaultedTypeArguments = true;
                            }
                        } else if (const SymbolId object = resolveTypeSymbol(JAVA_LANG_OBJECT, SourceUnitId::Invalid);
                            object != SymbolId::Invalid)
                        {
                            bindings.emplace(variable, addType(DeclaredType{.declaration = object}));
                            defaultedTypeArguments = true;
                        }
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
                bool compatible = true;
                for (std::size_t i = 0; i < effective.size() && compatible; ++i)
                {
                    if (!suppliedArguments && deferredArguments[i])
                    {
                        const bool loose = phase != InvocationPhase::Strict;
                        const ExpressionProbe argument = probeExpression(deferredArguments[i], sourceUnitId, scopeId,
                                                                         effective[i], loose);
                        compatible = argument.type != TypeId::Invalid && canInvokeWith(argument.type, effective[i], loose);
                    }
                    else if (argumentTypes[i] == TypeId::Invalid && !suppliedArguments)
                    {
                        const ast::Expr* expression = polyArgument(arguments[i].get());
                        compatible = expression && isPotentiallyCompatible(
                            *expression, effective[i], sourceUnitId, scopeId);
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
                        returnType = substituteType(method->returnType, bindings);
                        thrownTypes = method->thrownTypes;
                        for (TypeId& type : thrownTypes)
                        {
                            type = substituteType(type, bindings);
                        }
                    }
                    applicable.push_back({
                        candidate,
                        std::move(parameters),
                        std::move(effective),
                        returnType,
                        std::move(thrownTypes),
                        defaultedTypeArguments
                    });
                }
            }
            if (applicable.empty())
            {
                continue;
            }

            const auto moreSpecific = [&](const ApplicableMethod& left, const ApplicableMethod& right)
            {
                for (std::size_t i = 0; i < left.effectiveParameters.size(); ++i)
                {
                    const TypeId a = left.effectiveParameters[i];
                    const TypeId b = right.effectiveParameters[i];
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
            InvocationInfo invocation{
                .target = match->symbol,
                .receiverType = receiver,
                .signature = {
                    .parameterTypes = match->parameters,
                    .returnType = match->returnType,
                    .thrownTypes = match->thrownTypes
                },
                .usesVariableArity = phase == InvocationPhase::VariableArity
            };
            if (probe)
            {
                probe->invocation = smove(invocation);
                probe->defaultedTypeArguments = match->defaultedTypeArguments;
                return match->symbol;
            }
            for (TypeId thrown : invocation.signature.thrownTypes)
            {
                checkThrownException(thrown, input, sourceUnitId, scopeId);
            }
            for (std::size_t i = 0; i < arguments.size(); ++i)
            {
                if (deferredArguments[i])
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
