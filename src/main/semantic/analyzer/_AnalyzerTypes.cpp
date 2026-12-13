//
// Created by NHCM on 2026/12/7.
//

#include "SemanticAnalyzer.h"

#include <algorithm>

#include "main/util/DataUtil.h"

namespace javac::semantic
{
    SymbolId SemanticAnalyzer::resolveTypeSymbol(ustr_view canonicalName, SourceUnitId)
    {
        const SymbolId existing = findTypeByCanonicalName(canonicalName);
        if (existing != SymbolId::Invalid)
        {
            return existing;
        }

        ustr binaryName(canonicalName);
        while (true)
        {
            ustr internalName = binaryName;
            std::ranges::replace(internalName, u'.', u'/');
            const SymbolId id = loadExternalType(internalName);
            if (id != SymbolId::Invalid && queryAsTypeSymbol(id).canonicalName == canonicalName)
            {
                return id;
            }

            const auto separator = binaryName.rfind(u'.');
            if (separator == ustr::npos)
            {
                return SymbolId::Invalid;
            }
            binaryName[separator] = u'$';
        }
    }

    bool SemanticAnalyzer::isTypeAccessible(SymbolId id, SourceUnitId unitId, ScopeId scope)
    {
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
        while (scope != ScopeId::Invalid)
        {
            const auto& record = queryScope(scope);
            if (record.kind == ScopeKind::Type && topLevel(record.owner) == top)
            {
                sameTopLevel = true;
                break;
            }
            scope = queryScope(scope).parent;
        }

        auto current = id;
        while (true)
        {
            const auto& symbol = querySymbol(current);
            if (jcutils::contains(symbol.modifiers, FlagType::Private))
            {
                if (!sameTopLevel)
                    return false;
            } else if (!samePackage && !jcutils::contains(symbol.modifiers, FlagType::Public))
            {
                const auto* owner = std::get_if<TypeSymbol>(&querySymbol(symbol.owner).data);
                if (!owner || (owner->kind != TypeDeclarationKind::Interface
                    && owner->kind != TypeDeclarationKind::Annotation))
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
            if (scope.kind == ScopeKind::CompilationUnit || scope.kind == ScopeKind::Package)
            {
                break;
            }

            addFromScope(scope);
            if (!matches.empty())
            {
                return matches;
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
            }
        }

        addOnDemandMatch(resolveTypeSymbol(u"java.lang." + name, unitId));
        return matches;
    }

    TypeId SemanticAnalyzer::resolveType(const ast::TypeNode& typeNode, SourceUnitId unitId, ScopeId scopeId,
                                         bool reportErrors)
    {
        if (const auto entry = result.writtenTypes.find(&typeNode); entry != result.writtenTypes.end())
        {
            return entry->second;
        }

        const auto recordType = [&](TypeId id)
        {
            result.writtenTypes.emplace(&typeNode, id);
            return id;
        };
        const auto report = [&](SemanticErrorKind kind, opt<SourceRange> range, const std::vector<SymbolId>& ids = {})
        {
            if (reportErrors)
                noticeError(kind, unitId, range, ids);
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

        auto candidates = findSimpleTypeSymbols(parts.front().name, unitId, scopeId);
        std::size_t partIndex = 0;
        if (candidates.empty() && parts.size() > 1)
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
                report(SemanticErrorKind::UnresolvedName, typeNode.range);
            } else if (ids.size() > 1)
            {
                report(SemanticErrorKind::AmbiguousName, typeNode.range, ids);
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
            return recordType(addType(TypeVariable{.declaration = symbol}));
        }

        TypeId enclosingType = TypeId::Invalid;
        for (; partIndex < parts.size(); ++partIndex)
        {
            const auto& part = parts[partIndex];
            const auto& type = queryAsTypeSymbol(symbol);
            if (!isTypeAccessible(symbol, unitId, scopeId))
            {
                report(SemanticErrorKind::InaccessibleSymbol, part.range, {symbol});
                return recordType(TypeId::Invalid);
            }
            if (!part.typeArguments.empty() && std::holds_alternative<SourceDeclaration>(querySymbol(symbol).origin)
                && part.typeArguments.size() != type.typeParameters.size())
            {
                report(SemanticErrorKind::InvalidTypeArgument, part.range, {symbol});
                return recordType(TypeId::Invalid);
            }
            DeclaredType declared{
                .declaration = symbol,
                .enclosingType = enclosingType,
                .isRaw = part.typeArguments.empty() && !part.diamond && !type.typeParameters.empty()
            };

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
            if (partIndex + 1 == parts.size())
            {
                result.references.emplace(&typeNode, symbol);
                return recordType(enclosingType);
            }

            candidates.clear();
            std::unordered_set<SymbolId> visited;
            const auto findMember = [&](auto&& self, SymbolId owner) -> void
            {
                if (!visited.insert(owner).second)
                {
                    return;
                }
                TypeSymbol& ownerType = queryAsTypeSymbol(owner);
                const ustr& name = parts[partIndex + 1].name;
                ScopeNames& names = queryScope(ownerType.memberScope).types;
                size_t before = candidates.size();
                if (const auto entry = names.find(name); entry != names.end())
                {
                    for (const auto& candidate : entry->second)
                    {
                        if (std::holds_alternative<TypeSymbol>(querySymbol(candidate.symbol).data))
                        {
                            candidates.push_back(candidate.symbol);
                        }
                    }
                }
                if (candidates.size() != before)
                {
                    return;
                }
                const SymbolId direct = resolveTypeSymbol(ownerType.canonicalName + u'.' + name, unitId);
                if (direct != SymbolId::Invalid && querySymbol(direct).owner == owner)
                {
                    candidates.push_back(direct);
                    return;
                }

                if (const auto* source = std::get_if<SourceDeclaration>(&querySymbol(owner).origin))
                {
                    if (const auto* declaration = dynamic_cast<const ast::TypeDecl*>(source->node))
                    {
                        resolveTypeHeader(*declaration, source->unit);
                    }
                }
                const auto visitParent = [&](TypeId parent)
                {
                    if (parent != TypeId::Invalid)
                    {
                        const auto& parentType = std::get<DeclaredType>(queryType(parent));
                        self(self, parentType.declaration);
                    }
                };
                visitParent(ownerType.superclass);
                for (const TypeId interface : ownerType.interfaces)
                {
                    visitParent(interface);
                }
            };
            findMember(findMember, symbol);
            if (!checkCandidates(candidates))
            {
                return recordType(TypeId::Invalid);
            }
            symbol = candidates.front();
        }
        return recordType(TypeId::Invalid);
    }

    opt<TypeId> SemanticAnalyzer::constantValueType(const ast::TypeNode& typeNode, SourceUnitId sourceUnit,
                                                    ScopeId scopeId)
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
