//
// Created by NHCM on 2026/12/12.
//

#include <algorithm>
#include <ranges>

#include "SemanticAnalyzer.h"

namespace javac::semantic
{
    bool SemanticAnalyzer::isSubtypeOf(SymbolId type, SymbolId target)
    {
        std::unordered_set<SymbolId> visited;
        const auto visit = [&](auto&& self, SymbolId id) -> bool
        {
            if (id == target)
            {
                return true;
            }
            if (!visited.insert(id).second)
            {
                return false;
            }

            const TypeSymbol& symbol = queryAsTypeSymbol(id);
            const auto follows = [&](TypeId parent)
            {
                if (parent == TypeId::Invalid)
                {
                    return false;
                }
                const DeclaredType* declared = std::get_if<DeclaredType>(&queryType(parent));
                return declared && self(self, declared->declaration);
            };
            return follows(symbol.superclass) || std::ranges::any_of(symbol.interfaces, follows);
        };
        return type != SymbolId::Invalid && target != SymbolId::Invalid && visit(visit, type);
    }

    bool SemanticAnalyzer::isMemberAccessible(SymbolId member, SourceUnitId sourceUnitId, ScopeId scopeId,
                                              TypeId receiver, bool superAccess)
    {
        if (isTypeAccessible(member, sourceUnitId, scopeId))
        {
            return true;
        }

        const SymbolRecord& symbol = querySymbol(member);
        if (!jcutils::contains(symbol.modifiers, FlagType::Protected))
        {
            return false;
        }

        for (ScopeId current = scopeId; current != ScopeId::Invalid; current = queryScope(current).parent)
        {
            const ScopeRecord& scope = queryScope(current);
            if (scope.kind != ScopeKind::Type || !isSubtypeOf(scope.owner, symbol.owner))
            {
                continue;
            }
            if (receiver == TypeId::Invalid || superAccess || jcutils::contains(symbol.modifiers, FlagType::Static))
            {
                return true;
            }
            const DeclaredType* declared = std::get_if<DeclaredType>(&queryType(receiver));
            if (declared && isSubtypeOf(declared->declaration, scope.owner))
            {
                return true;
            }
        }

        return false;
    }

    std::vector<SymbolId> SemanticAnalyzer::findMembers(SymbolId owner, const ustr& name, MemberKind memberKind)
    {
        const auto packageOf = [&](SymbolId id)
        {
            while (id != SymbolId::Invalid && !std::holds_alternative<PackageSymbol>(querySymbol(id).data))
            {
                id = querySymbol(id).owner;
            }

            return id;
        };
        const auto inherited = [&](SymbolId id, SymbolId through)
        {
            const SymbolRecord& member = querySymbol(id);
            const std::vector<FlagType>& mods = member.modifiers;
            if (jcutils::contains(mods, FlagType::Private))
            {
                return false;
            }
            const TypeDeclarationKind kind = queryAsTypeSymbol(member.owner).kind;
            if ((memberKind == MemberKind::Method)
                && (kind == TypeDeclarationKind::Interface || kind == TypeDeclarationKind::Annotation)
                && jcutils::contains(mods, FlagType::Static))
            {
                return false;
            }

            return jcutils::contains(mods, FlagType::Public) || jcutils::contains(mods, FlagType::Protected)
                || packageOf(member.owner) == packageOf(through);
        };
        std::unordered_set<SymbolId> active;
        std::unordered_map<SymbolId, std::vector<SymbolId>> cached;
        const auto collect = [&](auto&& self, SymbolId id) -> std::vector<SymbolId>
        {
            if (const auto entry = cached.find(id); entry != cached.end())
            {
                return entry->second;
            }
            if (!active.insert(id).second)
            {
                return {};
            }
            loadExternalMembers(id);
            const TypeSymbol& type = queryAsTypeSymbol(id);
            std::vector<SymbolId> found;
            if (type.memberScope != ScopeId::Invalid)
            {
                const ScopeRecord& scope = queryScope(type.memberScope);
                const ScopeNames& names = (memberKind == MemberKind::Method) ? scope.methods : scope.variables;
                if (const auto entry = names.find(name); entry != names.end())
                {
                    for (const ScopeEntry& member : entry->second)
                    {
                        if (member.symbol != SymbolId::Invalid)
                        {
                            found.push_back(member.symbol);
                        }
                    }
                }
            }
            if ((memberKind == MemberKind::Method) || found.empty())
            {
                const auto addParent = [&](TypeId parent)
                {
                    if (parent == TypeId::Invalid)
                    {
                        return;
                    }
                    const DeclaredType* declared = std::get_if<DeclaredType>(&queryType(parent));
                    if (!declared)
                    {
                        return;
                    }

                    for (SymbolId member : self(self, declared->declaration))
                    {
                        if (inherited(member, id) && !jcutils::contains(found, member))
                        {
                            found.push_back(member);
                        }
                    }
                };
                addParent(type.superclass);
                for (TypeId interface : type.interfaces)
                {
                    addParent(interface);
                }
            }
            if (memberKind == MemberKind::Method)
            {
                const std::vector<SymbolId> all = found;
                std::erase_if(
                    found, [&](SymbolId member)
                    {
                        return std::ranges::any_of(all, [&](SymbolId other)
                        {
                            return hidesMethod(other, member);
                        });
                    });
            }

            active.erase(id);
            cached.emplace(id, found);
            return found;
        };
        return collect(collect, owner);
    }

    std::vector<SymbolId> SemanticAnalyzer::findStaticImports(const ustr& name, SourceUnitId sourceUnitId,
                                                              MemberKind memberKind, bool onDemand)
    {
        std::vector<SymbolId> found;
        if (sourceUnitId == SourceUnitId::Invalid)
        {
            return found;
        }

        for (const ast::ImportDecl& declaration : querySourceUnit(sourceUnitId).tree->importDecls)
        {
            if (declaration.importType != (onDemand ? ast::ImportType::StaticOnDemand : ast::ImportType::Static))
            {
                continue;
            }
            ustr_view ownerName = declaration.name;
            if (!onDemand)
            {
                const std::size_t dot = ownerName.rfind(u'.');
                if (dot == ustr_view::npos || ownerName.substr(dot + 1) != name)
                {
                    continue;
                }
                ownerName = ownerName.substr(0, dot);
            }

            const SymbolId owner = resolveTypeSymbol(ownerName, sourceUnitId);
            if (owner == SymbolId::Invalid || !isTypeAccessible(owner, sourceUnitId, ScopeId::Invalid))
            {
                continue;
            }

            for (SymbolId member : findMembers(owner, name, memberKind))
            {
                if (jcutils::contains(querySymbol(member).modifiers, FlagType::Static)
                    && isTypeAccessible(member, sourceUnitId, ScopeId::Invalid) && !jcutils::contains(found, member))
                {
                    found.push_back(member);
                }
            }
        }

        return found;
    }

    SymbolId SemanticAnalyzer::resolveName(const ast::NameExpr& input, SourceUnitId sourceUnitId, ScopeId scopeId)
    {
        bool requireStatic = false;
        for (ScopeId current = scopeId; current != ScopeId::Invalid; current = queryScope(current).parent)
        {
            const ScopeRecord& scope = queryScope(current);
            requireStatic |= isStaticContext(scope);
            if (scope.kind == ScopeKind::Type)
            {
                const std::vector<SymbolId> fields = findMembers(scope.owner, input.name, MemberKind::Field);
                if (!fields.empty())
                {
                    if (fields.size() != 1 || !isMemberAccessible(fields.front(), sourceUnitId, scopeId)
                        || (requireStatic
                            && !jcutils::contains(querySymbol(fields.front()).modifiers, FlagType::Static)))
                    {
                        return SymbolId::Invalid;
                    }

                    return fields.front();
                }
                requireStatic |= jcutils::contains(querySymbol(scope.owner).modifiers, FlagType::Static);
                continue;
            }
            const auto entry = scope.variables.find(input.name);
            if (entry == scope.variables.end())
            {
                continue;
            }

            for (const ScopeEntry& scopeEntry : entry->second)
            {
                if (scopeEntry.symbol == SymbolId::Invalid)
                {
                    continue;
                }
                if (scopeEntry.visibleFrom
                    && (!input.range || input.range->begin.offsetInFile < scopeEntry.visibleFrom->offsetInFile))
                {
                    continue;
                }

                return scopeEntry.symbol;
            }
        }

        std::vector<SymbolId> candidates = findStaticImports(input.name, sourceUnitId, MemberKind::Field, false);
        if (candidates.empty())
        {
            candidates = findStaticImports(input.name, sourceUnitId, MemberKind::Field, true);
        }

        return candidates.size() == 1 ? candidates.front() : SymbolId::Invalid;
    }

    SymbolId SemanticAnalyzer::resolveMember(const ast::MemberAccessExpr& input, SourceUnitId sourceUnitId,
                                             ScopeId scopeId, bool requireTypeReceiver)
    {
        const auto [receiverType, typeQualified] =
            resolveMemberReceiver(input.receiver.get(), sourceUnitId, scopeId, requireTypeReceiver);
        const bool superAccess = dynamic_cast<const ast::SuperExpr*>(input.receiver.get()) != nullptr;
        return lookupField(receiverType, input.name, sourceUnitId, scopeId, typeQualified, superAccess);
    }

    std::pair<TypeId, bool> SemanticAnalyzer::resolveMemberReceiver(const ast::Expr* input, SourceUnitId sourceUnitId,
                                                                    ScopeId scopeId, bool requireTypeReceiver)
    {
        ast::TypeNode ownerType;
        const ast::Expr* currentExpr = input;
        while (const auto* memberExpr = dynamic_cast<const ast::MemberAccessExpr*>(currentExpr))
        {
            ast::TypeNamePart& part = ownerType.nameParts.emplace_back();
            part.name = memberExpr->name;
            part.range = memberExpr->range;
            currentExpr = memberExpr->receiver.get();
        }
        const auto* nameExpr = dynamic_cast<const ast::NameExpr*>(currentExpr);
        const SymbolId receiverId = nameExpr ? resolveName(*nameExpr, sourceUnitId, scopeId) : SymbolId::Invalid;
        if (!nameExpr || receiverId != SymbolId::Invalid)
        {
            if (requireTypeReceiver || !currentExpr)
            {
                return {TypeId::Invalid, false};
            }

            TypeId receiverType = nameExpr
                                      ? queryAsVariableSymbol(receiverId).type
                                      : resolveExpressionType(*currentExpr, sourceUnitId, scopeId);
            for (ast::TypeNamePart& namePart : std::views::reverse(ownerType.nameParts))
            {
                const SymbolId fieldId = lookupField(receiverType, namePart.name, sourceUnitId, scopeId, false);
                if (fieldId == SymbolId::Invalid)
                {
                    return {TypeId::Invalid, false};
                }
                receiverType = queryAsVariableSymbol(fieldId).type;
            }

            return {receiverType, false};
        }

        ast::TypeNamePart& part = ownerType.nameParts.emplace_back();
        part.name = nameExpr->name;
        part.range = nameExpr->range;
        ownerType.range = input->range;
        std::ranges::reverse(ownerType.nameParts);

        ast::TypeNode prefix;
        prefix.range = ownerType.range;
        TypeId receiverType = TypeId::Invalid;
        bool typeQualified = true;
        for (ast::TypeNamePart& namePart : ownerType.nameParts)
        {
            if (receiverType != TypeId::Invalid)
            {
                const DeclaredType* declared = std::get_if<DeclaredType>(&queryType(receiverType));
                if (!declared)
                {
                    return {TypeId::Invalid, false};
                }
                if (!typeQualified || !findMembers(declared->declaration, namePart.name, MemberKind::Field).empty())
                {
                    if (requireTypeReceiver)
                    {
                        return {TypeId::Invalid, false};
                    }

                    const SymbolId field =
                        lookupField(receiverType, namePart.name, sourceUnitId, scopeId, typeQualified);
                    if (field == SymbolId::Invalid)
                    {
                        return {TypeId::Invalid, false};
                    }
                    receiverType = queryAsVariableSymbol(field).type;
                    typeQualified = false;
                    continue;
                }
            }
            prefix.nameParts.push_back(std::move(namePart));
            receiverType = resolveType(prefix, sourceUnitId, scopeId, false);
            // This synthesized type node does not belong to the source AST.
            result.writtenTypes.erase(&prefix);
            result.references.erase(&prefix);
        }

        return {receiverType, typeQualified};
    }

    SymbolId SemanticAnalyzer::lookupField(TypeId receiverType, const ustr& name, SourceUnitId sourceUnitId,
                                           ScopeId scopeId, bool requireStatic, bool superAccess)
    {
        if (receiverType == TypeId::Invalid)
        {
            return SymbolId::Invalid;
        }

        const DeclaredType* declaredType = std::get_if<DeclaredType>(&queryType(receiverType));
        if (!declaredType)
        {
            return SymbolId::Invalid;
        }
        const std::vector<SymbolId> fields = findMembers(declaredType->declaration, name, MemberKind::Field);
        if (fields.size() != 1)
        {
            return SymbolId::Invalid;
        }

        const SymbolId symbolId = fields.front();

        const SymbolRecord& symbol = querySymbol(symbolId);
        const VariableSymbol* variable = std::get_if<VariableSymbol>(&symbol.data);
        if (!variable || variable->kind != VariableKind::Field
            || (requireStatic && !jcutils::contains(symbol.modifiers, FlagType::Static))
            || !isMemberAccessible(symbolId, sourceUnitId, scopeId, receiverType, superAccess))
        {
            return SymbolId::Invalid;
        }

        return symbolId;
    }
} // namespace javac::semantic
