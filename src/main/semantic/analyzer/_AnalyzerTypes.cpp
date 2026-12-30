//
// Created by NHCM on 2026/12/7.
//

#include "SemanticAnalyzer.h"

#include <algorithm>

#include "main/util/DataUtil.h"

namespace javac::semantic
{
    bool SemanticAnalyzer::isReifiable(TypeId type)
    {
        if (type == TypeId::Invalid)
        {
            return false;
        }
        const TypeRecord& record = queryType(type);
        if (const ArrayType* array = std::get_if<ArrayType>(&record))
        {
            return isReifiable(array->component);
        }
        if (const DeclaredType* declared = std::get_if<DeclaredType>(&record))
        {
            return (declared->enclosingType == TypeId::Invalid || isReifiable(declared->enclosingType))
                && std::ranges::all_of(declared->arguments, [&](TypeId argument)
                {
                    const WildcardType* wildcard = std::get_if<WildcardType>(&queryType(argument));
                    return wildcard && wildcard->kind == WildcardKind::Unbounded;
                });
        }
        return std::holds_alternative<PrimitiveType>(record);
    }

    bool SemanticAnalyzer::canCastReference(TypeId source, TypeId target)
    {
        std::set<std::pair<TypeId, TypeId>> active;
        const auto compatible = [&](auto&& self, TypeId from, TypeId to) -> bool
        {
            if (from == TypeId::Invalid || to == TypeId::Invalid)
            {
                return false;
            }
            const TypeRecord& left = queryType(from);
            const TypeRecord& right = queryType(to);
            if (std::holds_alternative<PrimitiveType>(left) || std::holds_alternative<PrimitiveType>(right)
                || from == typeVoid() || to == typeVoid())
            {
                return false;
            }
            if (canInvokeWith(from, to, false) || canInvokeWith(to, from, false))
            {
                return true;
            }
            if (!active.emplace(from, to).second)
            {
                return true;
            }
            const auto matches = [&](TypeId a, TypeId b)
            {
                if (active.contains({a, b}))
                {
                    return true;
                }
                const bool result = self(self, a, b);
                active.erase({a, b});
                return result;
            };
            if (const IntersectionType* intersection = std::get_if<IntersectionType>(&left))
            {
                return std::ranges::all_of(intersection->bounds, [&](TypeId bound) { return matches(bound, to); });
            }
            if (const IntersectionType* intersection = std::get_if<IntersectionType>(&right))
            {
                return std::ranges::all_of(intersection->bounds, [&](TypeId bound) { return matches(from, bound); });
            }
            if (const TypeVariable* variable = std::get_if<TypeVariable>(&left))
            {
                return std::ranges::all_of(queryAsTypeParameterSymbol(variable->declaration).upperBounds,
                    [&](TypeId bound) { return matches(bound, to); });
            }
            if (const TypeVariable* variable = std::get_if<TypeVariable>(&right))
            {
                return std::ranges::all_of(queryAsTypeParameterSymbol(variable->declaration).upperBounds,
                    [&](TypeId bound) { return matches(from, bound); });
            }
            if (const CapturedType* capture = std::get_if<CapturedType>(&left))
            {
                return matches(capture->upperBound, to);
            }
            if (const CapturedType* capture = std::get_if<CapturedType>(&right))
            {
                return matches(from, capture->upperBound);
            }
            const ArrayType* fromArray = std::get_if<ArrayType>(&left);
            const ArrayType* toArray = std::get_if<ArrayType>(&right);
            if (fromArray || toArray)
            {
                return fromArray && toArray && matches(fromArray->component, toArray->component);
            }

            const DeclaredType* fromClass = std::get_if<DeclaredType>(&left);
            const DeclaredType* toClass = std::get_if<DeclaredType>(&right);
            if (!fromClass || !toClass)
            {
                return false;
            }
            const auto permitsProjection = [&](TypeId candidate, const DeclaredType& constraint)
            {
                const TypeId projection = projectReceiver(candidate, constraint.declaration);
                if (projection == TypeId::Invalid)
                {
                    return true;
                }
                const DeclaredType& projected = std::get<DeclaredType>(queryType(projection));
                if (projected.arguments.size() != constraint.arguments.size())
                {
                    return true;
                }
                return std::ranges::equal(projected.arguments, constraint.arguments, [&](TypeId a, TypeId b)
                {
                    if (const CapturedType* capture = std::get_if<CapturedType>(&queryType(a)))
                    {
                        a = capture->wildcard;
                    }
                    if (const CapturedType* capture = std::get_if<CapturedType>(&queryType(b)))
                    {
                        b = capture->wildcard;
                    }
                    const auto unresolved = [&](TypeId type)
                    {
                        const TypeRecord& argument = queryType(type);
                        return std::holds_alternative<TypeVariable>(argument)
                            || std::holds_alternative<CapturedType>(argument);
                    };
                    if (sameInvocationType(a, b) || unresolved(a) || unresolved(b))
                    {
                        return true;
                    }
                    const WildcardType* aWildcard = std::get_if<WildcardType>(&queryType(a));
                    const WildcardType* bWildcard = std::get_if<WildcardType>(&queryType(b));
                    if (!aWildcard && !bWildcard)
                    {
                        return false;
                    }
                    const auto permitsArgument = [&](const WildcardType& wildcard, TypeId argument)
                    {
                        if (wildcard.kind == WildcardKind::Unbounded || unresolved(wildcard.bound))
                        {
                            return true;
                        }
                        if (wildcard.kind == WildcardKind::Extends)
                        {
                            return canInvokeWith(argument, wildcard.bound, false);
                        }
                        return canInvokeWith(wildcard.bound, argument, false);
                    };
                    if (!aWildcard)
                    {
                        return permitsArgument(*bWildcard, a);
                    }
                    if (!bWildcard)
                    {
                        return permitsArgument(*aWildcard, b);
                    }
                    if (aWildcard->kind == WildcardKind::Unbounded || bWildcard->kind == WildcardKind::Unbounded
                        || unresolved(aWildcard->bound) || unresolved(bWildcard->bound))
                    {
                        return true;
                    }
                    if (aWildcard->kind == WildcardKind::Extends && bWildcard->kind == WildcardKind::Extends)
                    {
                        return matches(aWildcard->bound, bWildcard->bound);
                    }
                    if (aWildcard->kind == WildcardKind::Super && bWildcard->kind == WildcardKind::Super)
                    {
                        return true;
                    }
                    return permitsArgument(*aWildcard, bWildcard->bound);
                });
            };
            if (!permitsProjection(from, *toClass) || !permitsProjection(to, *fromClass))
            {
                return false;
            }
            if (isSubtypeOf(fromClass->declaration, toClass->declaration)
                || isSubtypeOf(toClass->declaration, fromClass->declaration))
            {
                return true;
            }
            const auto interface = [&](SymbolId declaration)
            {
                const TypeDeclarationKind kind = queryAsTypeSymbol(declaration).kind;
                return kind == TypeDeclarationKind::Interface || kind == TypeDeclarationKind::Annotation;
            };
            const auto closed = [&](SymbolId declaration)
            {
                const SymbolRecord& symbol = querySymbol(declaration);
                return jcutils::contains(symbol.modifiers, FlagType::Final)
                    || queryAsTypeSymbol(declaration).kind == TypeDeclarationKind::Enum;
            };
            if ((!interface(fromClass->declaration) || closed(toClass->declaration))
                && (!interface(toClass->declaration) || closed(fromClass->declaration)))
            {
                return false;
            }

            std::vector<TypeId> parents{from};
            std::unordered_set<SymbolId> visited;
            for (std::size_t i = 0; i < parents.size(); ++i)
            {
                const TypeId parent = parents[i];
                if (parent == TypeId::Invalid)
                {
                    continue;
                }
                const DeclaredType* declared = std::get_if<DeclaredType>(&queryType(parent));
                if (!declared || !visited.insert(declared->declaration).second)
                {
                    continue;
                }
                if (!permitsProjection(to, *declared))
                {
                    return false;
                }
                const TypeSymbol& symbol = queryAsTypeSymbol(declared->declaration);
                const std::unordered_map<SymbolId, TypeId> bindings = receiverBindings(parent);
                parents.push_back(substituteType(symbol.superclass, bindings));
                for (TypeId base : symbol.interfaces)
                {
                    parents.push_back(substituteType(base, bindings));
                }
            }
            return true;
        };
        return compatible(compatible, source, target);
    }

    SymbolId SemanticAnalyzer::resolveTypeSymbol(ustr_view canonicalName, SourceUnitId unit)
    {
        const SymbolId existing = findTypeByCanonicalName(canonicalName);
        if (existing != SymbolId::Invalid && (unit == SourceUnitId::Invalid
            || querySourceUnit(unit).module == SymbolId::Invalid
            || !moduleAccessError(declaringPackage(existing), unit)))
        {
            return existing;
        }

        ustr internalName(canonicalName);
        std::ranges::replace(internalName, u'.', u'/');
        while (true)
        {
            const SymbolId id = loadExternalType(internalName, unit);
            if (id != SymbolId::Invalid && queryAsTypeSymbol(id).canonicalName == canonicalName)
            {
                return id;
            }

            const auto separator = internalName.rfind(u'/');
            if (separator == ustr::npos)
            {
                return SymbolId::Invalid;
            }
            internalName[separator] = u'$';
        }
    }

    bool SemanticAnalyzer::isTypeAccessible(SymbolId id, SourceUnitId unitId, ScopeId scope)
    {
        if (moduleAccessError(declaringPackage(id), unitId))
        {
            return false;
        }
        if (std::holds_alternative<PackageSymbol>(querySymbol(id).data))
        {
            return true;
        }
        const auto topLevel = [&](SymbolId type)
        {
            while (std::holds_alternative<TypeSymbol>(querySymbol(querySymbol(type).owner).data))
            {
                type = querySymbol(type).owner;
            }
            return type;
        };
        const SymbolId top = topLevel(id);
        const bool samePackage = querySymbol(top).owner == querySourceUnit(unitId).package;
        bool sameTopLevel = false;
        for (ScopeId current = scope; current != ScopeId::Invalid; current = queryScope(current).parent)
        {
            const ScopeRecord& record = queryScope(current);
            if (record.kind == ScopeKind::Type && topLevel(record.owner) == top)
            {
                sameTopLevel = true;
                break;
            }
        }

        auto current = id;
        while (true)
        {
            const auto& symbol = querySymbol(current);
            if (jcutils::contains(symbol.modifiers, FlagType::Private))
            {
                if (!sameTopLevel)
                {
                    return false;
                }
            } else if (!samePackage && !jcutils::contains(symbol.modifiers, FlagType::Public))
            {
                const auto* owner = std::get_if<TypeSymbol>(&querySymbol(symbol.owner).data);
                bool accessible = owner && (owner->kind == TypeDeclarationKind::Interface
                    || owner->kind == TypeDeclarationKind::Annotation);
                if (owner && jcutils::contains(symbol.modifiers, FlagType::Protected))
                {
                    for (ScopeId enclosing = scope; enclosing != ScopeId::Invalid; enclosing = queryScope(enclosing).
                         parent)
                    {
                        const ScopeRecord& record = queryScope(enclosing);
                        if (record.kind == ScopeKind::Type && isSubtypeOf(record.owner, symbol.owner))
                        {
                            accessible = true;
                            break;
                        }
                    }
                }
                if (!accessible)
                {
                    return false;
                }
            }
            if (current == top)
                return true;

            current = querySymbol(current).owner;
        }
    }

    std::vector<SymbolId> SemanticAnalyzer::findSimpleTypeSymbols(
        const ustr& name, SourceUnitId unitId, ScopeId scopeId)
    {
        std::vector<SymbolId> matches;
        const auto addMatch = [&](SymbolId id)
        {
            if (id != SymbolId::Invalid && !jcutils::contains(matches, id))
            {
                matches.push_back(id);
            }
        };
        const auto addFromScope = [&](const ScopeRecord& scope)
        {
            const auto entry = scope.types.find(name);
            if (entry != scope.types.end())
            {
                for (const auto& candidate : entry->second)
                {
                    addMatch(candidate.symbol);
                }
            }
        };

        for (; scopeId != ScopeId::Invalid; scopeId = queryScope(scopeId).parent)
        {
            const auto& scope = queryScope(scopeId);
            if (scope.kind == ScopeKind::Package)
            {
                break;
            }

            addFromScope(scope);
            if (!matches.empty())
            {
                return matches;
            }
            if (scope.kind == ScopeKind::CompilationUnit)
                break;
            if (scope.kind == ScopeKind::Type)
            {
                matches = findMemberTypes(scope.owner, name, unitId);
                if (!matches.empty())
                {
                    return matches;
                }
            }
        }

        const auto& unit = querySourceUnit(unitId);
        for (const auto& binding : unit.imports)
        {
            if (binding.declaration->importType == ast::ImportType::Type)
            {
                for (const auto id : binding.typesByCanonicalName)
                {
                    if (querySymbol(id).name == name)
                    {
                        addMatch(id);
                    }
                }
            }
        }
        for (const ast::ImportDecl& declaration : unit.tree->importDecls)
        {
            if (declaration.importType == ast::ImportType::Static && declaration.name.ends_with(u'.' + name))
            {
                const SymbolId id = resolveTypeSymbol(declaration.name, unitId);
                if (id != SymbolId::Invalid && jcutils::contains(querySymbol(id).modifiers, FlagType::Static)
                    && isTypeAccessible(id, unitId, ScopeId::Invalid))
                {
                    addMatch(id);
                }
            }
        }
        if (!matches.empty())
        {
            return matches;
        }

        addFromScope(packageScope(unit.package));
        if (matches.empty())
        {
            const auto& package = queryAsPackageSymbol(unit.package);
            const ustr qualifiedName = package.qualifiedName.empty()
                                           ? name
                                           : package.qualifiedName + u'.' + name;
            addMatch(resolveTypeSymbol(qualifiedName, unitId));
        }
        if (!matches.empty())
        {
            return matches;
        }

        const auto addOnDemandMatch = [&](SymbolId id)
        {
            if (id != SymbolId::Invalid && isTypeAccessible(id, unitId, ScopeId::Invalid))
            {
                addMatch(id);
            }
        };

        for (const auto& declaration : unit.tree->importDecls)
        {
            if (declaration.importType == ast::ImportType::TypeOnDemand)
            {
                addOnDemandMatch(resolveTypeSymbol(declaration.name + u'.' + name, unitId));
            } else if (declaration.importType == ast::ImportType::StaticOnDemand)
            {
                const SymbolId id = resolveTypeSymbol(declaration.name + u'.' + name, unitId);
                if (id != SymbolId::Invalid && jcutils::contains(querySymbol(id).modifiers, FlagType::Static))
                {
                    addOnDemandMatch(id);
                }
            }
        }

        addOnDemandMatch(resolveTypeSymbol(u"java.lang." + name, unitId));
        return matches;
    }

    TypeId SemanticAnalyzer::resolveTypeAlias(SymbolId id)
    {
        auto& alias = std::get<TypeAliasSymbol>(querySymbol(id).data);
        if (alias.resolved)
            return alias.target;
        const auto& origin = std::get<SourceDeclaration>(querySymbol(id).origin);
        const auto& declaration = static_cast<const ast::TypeAliasDecl&>(*origin.node);
        if (alias.resolving)
        {
            noticeError(SemanticErrorKind::CyclicTypeAlias, origin.unit, declaration.range, {id});
            return TypeId::Invalid;
        }
        alias.resolving = true;
        alias.target = resolveType(declaration.target, origin.unit, alias.scope);
        alias.resolved = true;
        alias.resolving = false;
        return alias.target;
    }

    TypeId SemanticAnalyzer::resolveType(const ast::TypeNode& typeNode, SourceUnitId unitId,
        ScopeId scopeId, bool reportErrors, TypeId enclosingType)
    {
        if (reportErrors && !probingLambdaBody)
        {
            const auto recordAnnotations = [&](const auto& annotations)
            {
                if (!annotations.empty())
                    typeAnnotationSites.push_back({annotations, unitId, scopeId});
            };
            const auto collect = [&](const auto& self, const ast::TypeNode& type) -> void
            {
                recordAnnotations(type.annotations);
                for (const auto& dimension : type.dimensions)
                    recordAnnotations(dimension.annotations);
                if (type.elementType)
                    self(self, *type.elementType);
                for (const auto& part : type.nameParts)
                {
                    recordAnnotations(part.annotations);
                    for (const auto& argument : part.typeArguments)
                    {
                        recordAnnotations(argument.annotations);
                        if (argument.type)
                            self(self, *argument.type);
                    }
                }
            };
            // A type already resolved during overload probing may still have unchecked annotations.
            collect(collect, typeNode);
        }
        if (const auto entry = result.writtenTypes.find(&typeNode); entry != result.writtenTypes.end())
        {
            return entry->second;
        }

        const auto recordType = [&](TypeId id)
        {
            if (reportErrors || id != TypeId::Invalid)
            {
                result.writtenTypes.emplace(&typeNode, id);
            }
            return id;
        };
        const auto report = [&](SemanticErrorKind kind, opt<SourceRange> range, const std::vector<SymbolId>& ids = {},
                                ustr_view name = {})
        {
            if (reportErrors)
            {
                noticeError(kind, unitId, range, ids, {}, std::nullopt, name);
            }
        };
        switch (typeNode.objectType)
        {
            case ast::ObjectType::Void:
                return recordType(typeVoid());
            case ast::ObjectType::Primitive:
                return recordType(typePrimitive(typeNode.primitiveType.value()));
            case ast::ObjectType::Array:
            {
                TypeId element = resolveType(*typeNode.elementType, unitId, scopeId, reportErrors);
                if (element != TypeId::Invalid)
                {
                    for (std::size_t i = 0; i < typeNode.dimensions.size(); ++i)
                    {
                        element = addType(ArrayType{.component = element});
                    }
                }
                return recordType(element);
            }
            case ast::ObjectType::Inferred:
                return recordType(TypeId::Invalid);
            case ast::ObjectType::Class:
            case ast::ObjectType::GenericClass:
                break;
        }

        const auto& parts = typeNode.nameParts;
        if (parts.empty())
        {
            report(SemanticErrorKind::UnresolvedName, typeNode.range);
            return recordType(TypeId::Invalid);
        }
        ustr writtenName;
        for (const ast::TypeNamePart& part : parts)
        {
            if (!writtenName.empty())
            {
                writtenName += u'.';
            }
            writtenName += part.name;
        }

        std::vector<SymbolId> candidates;
        if (enclosingType != TypeId::Invalid)
        {
            if (const DeclaredType* enclosing = std::get_if<DeclaredType>(&queryType(enclosingType)))
            {
                candidates = findMemberTypes(enclosing->declaration, parts.front().name, unitId);
            }
        }
        else
        {
            candidates = findSimpleTypeSymbols(parts.front().name, unitId, scopeId);
        }
        std::size_t partIndex = 0;
        if (enclosingType == TypeId::Invalid && candidates.empty() && parts.size() > 1)
        {
            ustr canonicalName = parts.front().name;
            for (partIndex = 1; partIndex < parts.size(); ++partIndex)
            {
                canonicalName += u'.';
                canonicalName += parts[partIndex].name;
                const SymbolId id = resolveTypeSymbol(canonicalName, unitId);
                if (id != SymbolId::Invalid)
                {
                    candidates.push_back(id);
                    break;
                }
            }
        }

        const auto checkCandidates = [&](const auto& ids)
        {
            if (ids.empty())
            {
                report(SemanticErrorKind::UnresolvedName, typeNode.range, {}, writtenName);
            } else if (ids.size() > 1)
            {
                report(SemanticErrorKind::AmbiguousName, typeNode.range, ids, writtenName);
            }
            return ids.size() == 1;
        };
        if (!checkCandidates(candidates))
        {
            return recordType(TypeId::Invalid);
        }

        SymbolId symbol = candidates.front();
        if (std::holds_alternative<TypeParameterSymbol>(querySymbol(symbol).data))
        {
            if (parts.size() != 1 || !parts.front().typeArguments.empty())
            {
                report(SemanticErrorKind::InvalidTypeArgument, typeNode.range, {symbol});
                return recordType(TypeId::Invalid);
            }
            result.references.emplace(&typeNode, symbol);
            result.references.emplace(&parts.front(), symbol);
            return recordType(addType(TypeVariable{.declaration = symbol}));
        }

        for (; partIndex < parts.size(); ++partIndex)
        {
            const auto& part = parts[partIndex];
            if (std::holds_alternative<TypeAliasSymbol>(querySymbol(symbol).data))
            {
                if (!part.typeArguments.empty() || part.diamond)
                {
                    report(SemanticErrorKind::InvalidTypeArgument, part.range, {symbol});
                    return recordType(TypeId::Invalid);
                }
                const TypeId target = resolveTypeAlias(symbol);
                if (target == TypeId::Invalid)
                    return recordType(TypeId::Invalid);
                enclosingType = enclosingType == TypeId::Invalid ? target
                    : substituteType(target, receiverBindings(enclosingType));
                const auto* declared = std::get_if<DeclaredType>(&queryType(enclosingType));
                if (declared)
                    result.references.emplace(&part, declared->declaration);
                if (partIndex + 1 == parts.size())
                {
                    if (declared)
                        result.references.emplace(&typeNode, declared->declaration);
                    return recordType(enclosingType);
                }
                candidates = declared ? findMemberTypes(declared->declaration, parts[partIndex + 1].name, unitId)
                                      : std::vector<SymbolId>{};
                if (!checkCandidates(candidates))
                    return recordType(TypeId::Invalid);
                symbol = candidates.front();
                continue;
            }
            const auto& type = queryAsTypeSymbol(symbol);
            if (!isTypeAccessible(symbol, unitId, scopeId))
            {
                if (reportErrors)
                {
                    reportInaccessibleType(symbol, unitId, part.range);
                }
                return recordType(TypeId::Invalid);
            }
            if (!part.typeArguments.empty() && part.typeArguments.size() != type.typeParameters.size())
            {
                report(SemanticErrorKind::InvalidTypeArgument, part.range, {symbol});
                return recordType(TypeId::Invalid);
            }
            TypeId enclosingInstance = TypeId::Invalid;
            if (requiresEnclosingInstance(symbol))
            {
                const auto owner = querySymbol(symbol).owner;
                if (enclosingType != TypeId::Invalid)
                    enclosingInstance = projectReceiver(enclosingType, owner);
                else
                {
                    for (ScopeId s = scopeId; s != ScopeId::Invalid; s = queryScope(s).parent)
                    {
                        const auto& scope = queryScope(s);
                        if (scope.kind != ScopeKind::Type)
                            continue;
                        enclosingInstance = projectReceiver(declarationType(scope.owner), owner);
                        if (enclosingInstance != TypeId::Invalid)
                            break;
                    }
                }
            }
            DeclaredType declared{
                .declaration = symbol,
                .enclosingType = enclosingInstance,
                .isRaw = part.typeArguments.empty() && !part.diamond && !type.typeParameters.empty()
            };
            result.references.emplace(&part, symbol);

            for (const auto& argument : part.typeArguments)
            {
                if (argument.genericType == ast::GenericType::Unbounded)
                {
                    declared.arguments.push_back(addType(WildcardType{}));
                    continue;
                }

                const TypeId argumentType = resolveType(*argument.type, unitId, scopeId, reportErrors);
                if (argumentType == TypeId::Invalid)
                {
                    return recordType(TypeId::Invalid);
                }
                if (argument.genericType == ast::GenericType::Exact)
                {
                    declared.arguments.push_back(argumentType);
                } else
                {
                    const auto kind = argument.genericType == ast::GenericType::Extends
                                          ? WildcardKind::Extends
                                          : WildcardKind::Super;
                    declared.arguments.push_back(addType(WildcardType{.kind = kind, .bound = argumentType}));
                }
            }

            enclosingType = addType(smove(declared));
            if (!part.typeArguments.empty())
            {
                writtenTypeArguments.push_back({unitId, part.range, enclosingType});
            }
            if (partIndex + 1 == parts.size())
            {
                result.references.emplace(&typeNode, symbol);
                return recordType(enclosingType);
            }

            candidates = findMemberTypes(symbol, parts[partIndex + 1].name, unitId);
            if (!checkCandidates(candidates))
            {
                return recordType(TypeId::Invalid);
            }
            symbol = candidates.front();
        }
        return recordType(TypeId::Invalid);
    }

    void SemanticAnalyzer::checkWrittenTypeArguments()
    {
        for (const WrittenTypeArguments& use : writtenTypeArguments)
        {
            const DeclaredType& declared = std::get<DeclaredType>(queryType(use.type));
            const std::vector<SymbolId>& variables = queryAsTypeSymbol(declared.declaration).typeParameters;
            const auto bindings = receiverBindings(use.type);
            for (std::size_t i = 0; i < variables.size(); ++i)
            {
                const TypeId argument = declared.arguments[i];
                if (std::holds_alternative<WildcardType>(queryType(argument)))
                {
                    continue;
                }
                for (TypeId bound : queryAsTypeParameterSymbol(variables[i]).upperBounds)
                {
                    const TypeId required = substituteType(bound, bindings);
                    if (!canInvokeWith(argument, required, false))
                    {
                        noticeError(SemanticErrorKind::TypeArgumentOutsideBound, use.source, use.range,
                                    {variables[i]}, {argument, required});
                    }
                }
            }
        }
    }

    TypeId SemanticAnalyzer::declarationType(SymbolId type)
    {
        DeclaredType open{.declaration = type};
        if (requiresEnclosingInstance(type))
            open.enclosingType = declarationType(querySymbol(type).owner);
        for (const auto parameter : queryAsTypeSymbol(type).typeParameters)
            open.arguments.push_back(addType(TypeVariable{.declaration = parameter}));
        return addType(smove(open));
    }

    bool SemanticAnalyzer::requiresEnclosingInstance(SymbolId type)
    {
        const TypeSymbol& symbol = queryAsTypeSymbol(type);
        const ScopeId parent = queryScope(symbol.memberScope).parent;
        if (parent == ScopeId::Invalid || symbol.kind != TypeDeclarationKind::Class
            || jcutils::contains(querySymbol(type).modifiers, FlagType::Static))
        {
            return false;
        }

        const ScopeRecord& declaringScope = queryScope(parent);
        if (declaringScope.kind != ScopeKind::Type)
        {
            return false;
        }
        const TypeDeclarationKind ownerKind = queryAsTypeSymbol(declaringScope.owner).kind;
        return ownerKind != TypeDeclarationKind::Interface && ownerKind != TypeDeclarationKind::Annotation;
    }

    std::vector<SymbolId> SemanticAnalyzer::findMemberTypes(SymbolId owner, const ustr& name, SourceUnitId unitId)
    {
        const auto packageOf = [&](SymbolId symbol)
        {
            while (symbol != SymbolId::Invalid && !std::holds_alternative<PackageSymbol>(querySymbol(symbol).data))
            {
                symbol = querySymbol(symbol).owner;
            }
            return symbol;
        };

        // This is the current ancestry, not a visited set. Reuse its storage across sibling interfaces.
        std::vector<SymbolId> path;
        const auto lookup = [&](auto&& self, SymbolId current) -> std::vector<SymbolId>
        {
            if (jcutils::contains(path, current))
                return {};
            path.push_back(current);

            const TypeSymbol& type = queryAsTypeSymbol(current);
            const ScopeNames& names = queryScope(type.memberScope).types;
            std::vector<SymbolId> found;
            if (const auto entry = names.find(name); entry != names.end())
            {
                for (const ScopeEntry& candidate : entry->second)
                {
                    const auto& data = querySymbol(candidate.symbol).data;
                    if (std::holds_alternative<TypeSymbol>(data) || std::holds_alternative<TypeAliasSymbol>(data))
                    {
                        found.push_back(candidate.symbol);
                    }
                }
            }
            if (found.empty() && std::holds_alternative<ClassFileDeclaration>(querySymbol(current).origin))
            {
                // The declaring type already fixes the package and every enclosing class.
                ustr internalName = type.binaryName;
                std::ranges::replace(internalName, u'.', u'/');
                internalName += u'$';
                internalName += name;
                const SymbolId direct = loadExternalType(internalName, unitId);
                if (direct != SymbolId::Invalid && querySymbol(direct).owner == current && querySymbol(direct).name == name)
                {
                    found.push_back(direct);
                }
            }
            if (found.empty())
            {
                if (const auto* source = std::get_if<SourceDeclaration>(&querySymbol(current).origin))
                {
                    if (const auto* declaration = dynamic_cast<const ast::TypeDecl*>(source->node))
                    {
                        resolveTypeHeader(*declaration, source->unit);
                    }
                }
                const auto visitParent = [&](TypeId parent)
                {
                    if (parent == TypeId::Invalid)
                    {
                        return;
                    }
                    const auto* declared = std::get_if<DeclaredType>(&queryType(parent));
                    if (!declared)
                    {
                        return;
                    }
                    for (SymbolId member : self(self, declared->declaration))
                    {
                        const SymbolRecord& record = querySymbol(member);
                        const bool inherited = !jcutils::contains(record.modifiers, FlagType::Private)
                            && (jcutils::contains(record.modifiers, FlagType::Public)
                                || jcutils::contains(record.modifiers, FlagType::Protected)
                                || packageOf(member) == packageOf(current));
                        if (inherited && !jcutils::contains(found, member))
                        {
                            found.push_back(member);
                        }
                    }
                };
                visitParent(type.superclass);
                for (TypeId interface : type.interfaces)
                {
                    visitParent(interface);
                }
            }
            path.pop_back();
            return found;
        };
        return lookup(lookup, owner);
    }

    opt<TypeId> SemanticAnalyzer::constantValueType(const ast::TypeNode& typeNode,
        SourceUnitId sourceUnit, ScopeId scopeId)
    {
        if (typeNode.objectType == ast::ObjectType::Primitive)
        {
            return typePrimitive(typeNode.primitiveType.value());
        }
        TypeId typeId = resolveType(typeNode, sourceUnit, scopeId);
        return isType(typeId, JAVA_LANG_STRING) ? makeOpt(typeId) : std::nullopt;
    }

    bool SemanticAnalyzer::isType(TypeId typeId, ustr_view binaryName)
    {
        if (typeId == TypeId::Invalid)
        {
            return false;
        }
        TypeRecord& typeRecord = queryType(typeId);
        if (const auto* type = std::get_if<DeclaredType>(&typeRecord))
        {
            TypeSymbol& typeSymbol = queryAsTypeSymbol(type->declaration);
            if (typeSymbol.binaryName == binaryName)
            {
                return true;
            }
        }
        return false;
    }
}
