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
        const SymbolRecord& symbol = querySymbol(member);
        if (jcutils::contains(symbol.modifiers, FlagType::Public))
        {
            return true;
        }
        if (receiver != TypeId::Invalid && symbol.name == u"clone"
            && std::holds_alternative<ArrayType>(queryType(receiver))
            && std::holds_alternative<ExecutableSymbol>(symbol.data)
            && queryAsTypeSymbol(symbol.owner).canonicalName == JAVA_LANG_OBJECT)
        {
            return true;
        }
        SymbolId package = symbol.owner;
        while (package != SymbolId::Invalid && !std::holds_alternative<PackageSymbol>(querySymbol(package).data))
        {
            package = querySymbol(package).owner;
        }
        if (jcutils::contains(symbol.modifiers, FlagType::Private))
        {
            return isTypeAccessible(member, sourceUnitId, scopeId);
        }
        if (package == querySourceUnit(sourceUnitId).package)
        {
            return true;
        }
        if (!jcutils::contains(symbol.modifiers, FlagType::Protected))
        {
            return false;
        }
        if (const ExecutableSymbol* executable = std::get_if<ExecutableSymbol>(&symbol.data);
            executable && executable->kind == ExecutableKind::Constructor)
        {
            // Across packages a protected constructor is accessible via super or anonymous class creation.
            return superAccess;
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
            if (projectReceiver(receiver, scope.owner) != TypeId::Invalid)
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
                            if (hidesMethod(other, member))
                                return true;
                            const auto& candidate = querySymbol(other);
                            const auto& contract = querySymbol(member);
                            // A superclass method may implement an interface in the subclass's type context.
                            return queryAsTypeSymbol(candidate.owner).kind != TypeDeclarationKind::Interface
                                && queryAsTypeSymbol(contract.owner).kind == TypeDeclarationKind::Interface
                                && jcutils::contains(candidate.modifiers, FlagType::Public)
                                && !jcutils::contains(candidate.modifiers, FlagType::Static)
                                && !jcutils::contains(contract.modifiers, FlagType::Static)
                                && isSubsignature(other, member, id);
                        });
                    });
            }

            active.erase(id);
            cached.emplace(id, found);
            return found;
        };
        auto members = collect(collect, owner);
        const auto kind = queryAsTypeSymbol(owner).kind;
        if (memberKind == MemberKind::Method
            && (kind == TypeDeclarationKind::Interface || kind == TypeDeclarationKind::Annotation))
        {
            // Interfaces implicitly declare the public instance methods of Object (JLS 9.2).
            const auto object = resolveTypeSymbol(JAVA_LANG_OBJECT, SourceUnitId::Invalid);
            if (object != SymbolId::Invalid)
            {
                for (const auto method : collect(collect, object))
                {
                    const auto& modifiers = querySymbol(method).modifiers;
                    if (jcutils::contains(modifiers, FlagType::Public)
                        && !jcutils::contains(modifiers, FlagType::Static)
                        && !std::ranges::any_of(members, [&](SymbolId m) { return isSubsignature(m, method); }))
                        members.push_back(method);
                }
            }
        }
        return members;
    }

    static MemberVisibility methodVisibility(const SymbolRecord& method)
    {
        if (jcutils::contains(method.modifiers, FlagType::Public))
        {
            return MemberVisibility::Public;
        }
        if (jcutils::contains(method.modifiers, FlagType::Protected))
        {
            return MemberVisibility::Protected;
        }
        if (jcutils::contains(method.modifiers, FlagType::Private))
        {
            return MemberVisibility::Private;
        }
        return MemberVisibility::Package;
    }

    void SemanticAnalyzer::checkInheritedMethods(const ast::ASTNode& declaration, SymbolId owner, SourceUnitId unitId)
    {
        const TypeSymbol& type = queryAsTypeSymbol(owner);
        const bool concrete = type.kind == TypeDeclarationKind::Class
            && !jcutils::contains(querySymbol(owner).modifiers, FlagType::Abstract);
        const ScopeNames& declared = queryScope(type.memberScope).methods;
        std::unordered_set<SymbolId> visited{owner};
        std::unordered_set<ustr> inheritedNames;
        std::unordered_map<ustr, std::vector<SymbolId>> inheritedContracts;
        const auto collectNames = [&](auto&& self, TypeId parent) -> void
        {
            if (parent == TypeId::Invalid)
            {
                return;
            }
            const DeclaredType* parentType = std::get_if<DeclaredType>(&queryType(parent));
            if (!parentType || !visited.insert(parentType->declaration).second)
            {
                return;
            }

            loadExternalMembers(parentType->declaration);
            const TypeSymbol& symbol = queryAsTypeSymbol(parentType->declaration);
            if (symbol.memberScope != ScopeId::Invalid)
            {
                for (const auto& [name, methods] : queryScope(symbol.memberScope).methods)
                {
                    inheritedNames.insert(name);
                    for (const auto& entry : methods)
                    {
                        const auto& member = querySymbol(entry.symbol);
                        if (!jcutils::contains(member.modifiers, FlagType::Static)
                            && !jcutils::contains(member.modifiers, FlagType::Private)
                            && isMemberAccessible(entry.symbol, unitId, type.memberScope))
                            inheritedContracts[name].push_back(entry.symbol);
                    }
                }
            }
            self(self, symbol.superclass);
            for (TypeId interface : symbol.interfaces)
            {
                self(self, interface);
            }
        };
        collectNames(collectNames, type.superclass);
        for (TypeId interface : type.interfaces)
        {
            collectNames(collectNames, interface);
        }

        for (const ustr& name : inheritedNames)
        {
            const auto entries = declared.find(name);
            if (entries != declared.end())
            {
                std::unordered_set<SymbolId> inherited;
                const auto addInheritable = [&](TypeId parent)
                {
                    if (parent == TypeId::Invalid)
                    {
                        return;
                    }
                    for (SymbolId id : findReceiverMembers(parent, name, MemberKind::Method))
                    {
                        const SymbolRecord& member = querySymbol(id);
                        const TypeDeclarationKind kind = queryAsTypeSymbol(member.owner).kind;
                        if (jcutils::contains(member.modifiers, FlagType::Private)
                            || ((kind == TypeDeclarationKind::Interface || kind == TypeDeclarationKind::Annotation)
                                && jcutils::contains(member.modifiers, FlagType::Static)))
                        {
                            continue;
                        }
                        if (isMemberAccessible(id, unitId, type.memberScope))
                        {
                            inherited.insert(id);
                        }
                    }
                };
                addInheritable(type.superclass);
                for (TypeId interface : type.interfaces)
                {
                    addInheritable(interface);
                }

                for (const ScopeEntry& entry : entries->second)
                {
                    const SymbolRecord& method = querySymbol(entry.symbol);
                    const SourceDeclaration& source = std::get<SourceDeclaration>(method.origin);
                    if (!jcutils::contains(method.modifiers, FlagType::Static)
                        && !jcutils::contains(method.modifiers, FlagType::Private))
                    {
                        if (const auto contracts = inheritedContracts.find(name); contracts != inheritedContracts.end())
                            for (const auto contract : contracts->second)
                                if (hidesMethod(entry.symbol, contract))
                                    result.methodBridges.push_back({owner, entry.symbol, contract});
                    }
                    for (SymbolId id : inherited)
                    {
                        if (!hidesMethod(entry.symbol, id))
                        {
                            continue;
                        }
                        const SymbolRecord& base = querySymbol(id);
                        if (jcutils::contains(base.modifiers, FlagType::Final))
                        {
                            noticeError(SemanticErrorKind::FinalMethodOverride, unitId, source.node->range,
                                        {entry.symbol, id});
                        }
                        else if (jcutils::contains(method.modifiers, FlagType::Static)
                            != jcutils::contains(base.modifiers, FlagType::Static))
                        {
                            noticeError(SemanticErrorKind::StaticOverrideMismatch, unitId, source.node->range,
                                        {entry.symbol, id});
                        }
                        else if (methodVisibility(method) < methodVisibility(base))
                        {
                            noticeError(SemanticErrorKind::WeakerMethodAccess, unitId, source.node->range,
                                        {entry.symbol, id});
                        }
                        else
                        {
                            const ExecutableSymbol& override = queryAsExecutableSymbol(entry.symbol);
                            const ExecutableSymbol& overridden = queryAsExecutableSymbol(id);
                            const auto bindings = inheritedMethodBindings(entry.symbol, id);
                            const TypeId actual = override.returnType;
                            const TypeId expected = substituteType(overridden.returnType, bindings);
                            if (actual != TypeId::Invalid && expected != TypeId::Invalid
                                && !sameInvocationType(actual, expected)
                                && (std::holds_alternative<PrimitiveType>(queryType(actual))
                                    || !canInvokeWith(actual, expected, false)))
                            {
                                noticeError(SemanticErrorKind::IncompatibleOverrideReturn, unitId, source.node->range,
                                            {entry.symbol, id}, {actual, expected});
                            }
                            for (TypeId thrown : override.thrownTypes)
                            {
                                if (isUncheckedException(thrown, unitId))
                                {
                                    continue;
                                }
                                const auto covers = [&](TypeId inheritedType)
                                {
                                    TypeId allowed = substituteType(inheritedType, bindings);
                                    if (canInvokeWith(thrown, allowed, false))
                                    {
                                        return true;
                                    }
                                    // Java permits an unchecked override if the erased method bound covers the exception.
                                    const TypeVariable* variable = std::get_if<TypeVariable>(&queryType(inheritedType));
                                    if (!variable || !jcutils::contains(overridden.typeParameters, variable->declaration))
                                    {
                                        return false;
                                    }
                                    std::unordered_set<TypeId> visited;
                                    while (const TypeVariable* bound = std::get_if<TypeVariable>(&queryType(allowed)))
                                    {
                                        const auto& bounds = queryAsTypeParameterSymbol(bound->declaration).upperBounds;
                                        if (bounds.empty() || !visited.insert(allowed).second)
                                        {
                                            return false;
                                        }
                                        allowed = substituteType(bounds.front(), bindings);
                                    }
                                    return canInvokeWith(thrown, allowed, false);
                                };
                                if (!std::ranges::any_of(overridden.thrownTypes, covers))
                                {
                                    noticeError(SemanticErrorKind::IncompatibleOverrideThrows, unitId, source.node->range,
                                                {entry.symbol, id}, {thrown});
                                }
                            }
                        }
                    }
                }
            }

            // A superclass implementation can satisfy an interface newly introduced by this class.
            if (type.superclass != TypeId::Invalid && !type.interfaces.empty())
            {
                const auto inheritedClassMethods = findReceiverMembers(type.superclass, name, MemberKind::Method);
                for (const auto interface : type.interfaces)
                {
                    for (const auto contract : findReceiverMembers(interface, name, MemberKind::Method))
                    {
                        const auto& contractSymbol = querySymbol(contract);
                        if (jcutils::contains(contractSymbol.modifiers, FlagType::Static)
                            || jcutils::contains(contractSymbol.modifiers, FlagType::Private))
                            continue;
                        if (entries != declared.end() && std::ranges::any_of(entries->second, [&](const auto& entry)
                            { return hidesMethod(entry.symbol, contract); }))
                            continue;

                        for (const auto implementation : inheritedClassMethods)
                        {
                            const auto& symbol = querySymbol(implementation);
                            if (!jcutils::contains(symbol.modifiers, FlagType::Public)
                                || jcutils::contains(symbol.modifiers, FlagType::Static)
                                || jcutils::contains(symbol.modifiers, FlagType::Abstract)
                                || !isSubsignature(implementation, contract, owner))
                                continue;
                            const auto implementationBindings = inheritedMethodBindings(implementation, implementation, owner);
                            const auto contractBindings = inheritedMethodBindings(implementation, contract, owner);
                            const auto actual = substituteType(queryAsExecutableSymbol(implementation).returnType, implementationBindings);
                            const auto expected = substituteType(queryAsExecutableSymbol(contract).returnType, contractBindings);
                            if (sameInvocationType(actual, expected)
                                || (actual != TypeId::Invalid && expected != TypeId::Invalid
                                    && canInvokeWith(actual, expected, false)))
                                result.methodBridges.push_back({owner, implementation, contract});
                            break;
                        }
                    }
                }
            }

            const std::vector<SymbolId> methods = findMembers(owner, name, MemberKind::Method);
            for (std::size_t i = 0; i < methods.size(); ++i)
            {
                const SymbolRecord& method = querySymbol(methods[i]);
                if (concrete && jcutils::contains(method.modifiers, FlagType::Abstract)
                    && std::ranges::none_of(result.methodBridges, [&](const auto& bridge)
                    {
                        return bridge.owner == owner && bridge.contract == methods[i]
                            && !jcutils::contains(querySymbol(bridge.implementation).modifiers, FlagType::Abstract);
                    }))
                {
                    noticeError(SemanticErrorKind::UnimplementedAbstractMethod, unitId, declaration.range,
                                {owner, methods[i]});
                }
                if (!jcutils::contains(method.modifiers, FlagType::Default))
                {
                    continue;
                }

                const TypeId receiver = addType(DeclaredType{.declaration = owner});
                const auto methodBindings = receiverBindings(projectReceiver(receiver, method.owner));
                const ExecutableSymbol& executable = queryAsExecutableSymbol(methods[i]);
                for (std::size_t j = 0; j < methods.size(); ++j)
                {
                    const SymbolRecord& other = querySymbol(methods[j]);
                    const bool otherDefault = jcutils::contains(other.modifiers, FlagType::Default);
                    if (method.owner == other.owner || (otherDefault && j < i)
                        || (!otherDefault && !jcutils::contains(other.modifiers, FlagType::Abstract)))
                    {
                        continue;
                    }
                    const ExecutableSymbol& otherExecutable = queryAsExecutableSymbol(methods[j]);
                    auto otherBindings = receiverBindings(projectReceiver(receiver, other.owner));
                    if (executable.typeParameters.size() == otherExecutable.typeParameters.size())
                    {
                        for (std::size_t index = 0; index < executable.typeParameters.size(); ++index)
                        {
                            otherBindings.try_emplace(otherExecutable.typeParameters[index],
                                addType(TypeVariable{.declaration = executable.typeParameters[index]}));
                        }
                    }
                    const auto sameParameter = [&](SymbolId left, SymbolId right)
                    {
                        return sameInvocationType(substituteType(queryAsVariableSymbol(left).type, methodBindings),
                                                  substituteType(queryAsVariableSymbol(right).type, otherBindings));
                    };
                    if (std::ranges::equal(executable.parameters, otherExecutable.parameters, sameParameter))
                    {
                        noticeError(SemanticErrorKind::ConflictingInheritedMethods, unitId, declaration.range,
                                    {owner, methods[i], methods[j]});
                    }
                }
            }
        }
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

    bool SemanticAnalyzer::isIllegalForwardReference(const ast::NameExpr& input, SymbolId fieldId,
                                                     SourceUnitId sourceUnitId, ScopeId scopeId)
    {
        const SymbolRecord& field = querySymbol(fieldId);
        const SourceDeclaration* origin = std::get_if<SourceDeclaration>(&field.origin);
        if (!input.range || !origin || origin->unit != sourceUnitId || !origin->node || !origin->node->range)
        {
            return false;
        }

        for (ScopeId current = scopeId; current != ScopeId::Invalid; current = queryScope(current).parent)
        {
            const ScopeRecord& scope = queryScope(current);
            if (scope.kind == ScopeKind::Type || scope.kind == ScopeKind::Executable)
            {
                break;
            }
            if (scope.kind == ScopeKind::Initializer && scope.owner != SymbolId::Invalid)
            {
                const bool sameClass = scope.owner == field.owner || querySymbol(scope.owner).owner == field.owner;
                return sameClass && scope.staticContext == jcutils::contains(field.modifiers, FlagType::Static)
                    && (fieldId == scope.owner
                        || origin->node->range->begin.offsetInFile > input.range->begin.offsetInFile);
            }
        }
        return false;
    }

    SymbolId SemanticAnalyzer::resolveName(const ast::NameExpr& input, SourceUnitId sourceUnitId,
        ScopeId scopeId, bool reportErrors, bool assignmentTarget, TypeId* fieldType)
    {
        const auto fail = [&](SemanticErrorKind kind, const std::vector<SymbolId>& symbols = {})
        {
            if (reportErrors)
            {
                noticeError(kind, sourceUnitId, input.range, symbols, {}, std::nullopt, input.name);
            }
            return SymbolId::Invalid;
        };
        bool requireStatic = false;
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
                const std::vector<SymbolId> fields = findMembers(scope.owner, input.name, MemberKind::Field);
                if (!fields.empty())
                {
                    if (fields.size() != 1)
                    {
                        return fail(SemanticErrorKind::AmbiguousName, fields);
                    }
                    if (!isMemberAccessible(fields.front(), sourceUnitId, scopeId))
                    {
                        return fail(SemanticErrorKind::InaccessibleSymbol, fields);
                    }
                    if ((requireStatic || scope.owner == constructing)
                        && !jcutils::contains(querySymbol(fields.front()).modifiers, FlagType::Static))
                    {
                        return fail(SemanticErrorKind::NonStaticMember, fields);
                    }
                    if (reportErrors && !assignmentTarget
                        && isIllegalForwardReference(input, fields.front(), sourceUnitId, scopeId))
                    {
                        return fail(SemanticErrorKind::IllegalForwardReference, fields);
                    }
                    if (fieldType && querySymbol(fields.front()).owner != scope.owner)
                        *fieldType = receiverFieldType(addType(DeclaredType{.declaration = scope.owner}), fields.front(), nullptr);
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

        if (candidates.empty())
        {
            return fail(SemanticErrorKind::UnresolvedName);
        }
        return candidates.size() == 1 ? candidates.front() : fail(SemanticErrorKind::AmbiguousName, candidates);
    }

    SymbolId SemanticAnalyzer::resolveMember(const ast::MemberAccessExpr& input, SourceUnitId sourceUnitId,
                                             ScopeId scopeId, bool requireTypeReceiver)
    {
        const auto [receiverType, typeQualified] =
            resolveMemberReceiver(input.receiver.get(), sourceUnitId, scopeId, requireTypeReceiver);
        if (!requireTypeReceiver && input.name == u"length" && receiverType != TypeId::Invalid
            && std::holds_alternative<ArrayType>(queryType(receiverType)))
        {
            result.expressions[&input].type = typeInt();
            return SymbolId::Invalid;
        }
        const bool superAccess = dynamic_cast<const ast::SuperExpr*>(input.receiver.get()) != nullptr;
        const SymbolId field = lookupField(receiverType, input.name, sourceUnitId, scopeId, typeQualified, superAccess,
                                           requireTypeReceiver ? nullptr : &input);
        if (field != SymbolId::Invalid && !requireTypeReceiver)
        {
            result.expressions[&input].type = receiverFieldType(receiverType, field, input.receiver.get());
        }
        return field;
    }

    TypeId SemanticAnalyzer::receiverFieldType(TypeId receiver, SymbolId field, const ast::Expr* captureSite)
    {
        const auto projected = projectReceiver(receiver, querySymbol(field).owner, captureSite);
        const auto type = queryAsVariableSymbol(field).type;
        if (projected != TypeId::Invalid && std::get<DeclaredType>(queryType(projected)).isRaw
            && !jcutils::contains(querySymbol(field).modifiers, FlagType::Static))
            return eraseType(type);
        return substituteType(type, receiverBindings(projected));
    }

    std::pair<TypeId, bool> SemanticAnalyzer::resolveMemberReceiver(const ast::Expr* input, SourceUnitId sourceUnitId,
        ScopeId scopeId, bool requireTypeReceiver)
    {
        std::vector<const ast::MemberAccessExpr*> members;
        const ast::Expr* currentExpr = input;
        while (const auto* memberExpr = dynamic_cast<const ast::MemberAccessExpr*>(currentExpr))
        {
            members.push_back(memberExpr);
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

            return {analyzeExpression(input, sourceUnitId, scopeId), false};
        }

        ast::TypeNode prefix;
        prefix.range = input->range;
        ast::TypeNamePart& first = prefix.nameParts.emplace_back();
        first.name = nameExpr->name;
        first.range = nameExpr->range;
        const auto resolvePrefix = [&](const ast::Expr& receiver)
        {
            const TypeId resolved = resolveType(prefix, sourceUnitId, scopeId, false);
            // This synthesized type node does not belong to the source AST.
            result.writtenTypes.erase(&prefix);
            result.references.erase(&prefix);
            if (const auto* declared = resolved != TypeId::Invalid
                ? std::get_if<DeclaredType>(&queryType(resolved)) : nullptr)
            {
                result.references.insert_or_assign(&receiver, declared->declaration);
                result.expressions[&receiver].type = resolved;
            }
            return resolved;
        };

        TypeId receiverType = resolvePrefix(*nameExpr);
        bool typeQualified = true;
        for (const ast::MemberAccessExpr* member : std::views::reverse(members))
        {
            if (receiverType != TypeId::Invalid)
            {
                const DeclaredType* declared = std::get_if<DeclaredType>(&queryType(receiverType));
                if (!typeQualified || (declared
                    && !findMembers(declared->declaration, member->name, MemberKind::Field).empty()))
                {
                    if (requireTypeReceiver)
                    {
                        return {TypeId::Invalid, false};
                    }

                    const SymbolId field = lookupField(receiverType, member->name, sourceUnitId, scopeId,
                                                       typeQualified, false, member);
                    if (field == SymbolId::Invalid)
                    {
                        return {TypeId::Invalid, false};
                    }
                    receiverType = captureConversion(*member, receiverFieldType(receiverType, field,
                                                                                 member->receiver.get()));
                    result.references.insert_or_assign(member, field);
                    result.expressions[member].type = receiverType;
                    typeQualified = false;
                    continue;
                }
            }
            ast::TypeNamePart& part = prefix.nameParts.emplace_back();
            part.name = member->name;
            part.range = member->range;
            receiverType = resolvePrefix(*member);
        }

        if (receiverType == TypeId::Invalid && !requireTypeReceiver)
        {
            resolveType(prefix, sourceUnitId, scopeId);
            result.writtenTypes.erase(&prefix);
            result.references.erase(&prefix);
        }
        return {receiverType, typeQualified};
    }

    std::vector<SymbolId> SemanticAnalyzer::findReceiverMembers(TypeId receiver, const ustr& name, MemberKind kind,
                                                               bool superAccess)
    {
        std::vector<SymbolId> members;
        std::unordered_set<TypeId> visited;
        const auto collect = [&](auto&& self, TypeId type) -> void
        {
            if (type == TypeId::Invalid || !visited.insert(type).second)
            {
                return;
            }

            const TypeRecord& record = queryType(type);
            if (const DeclaredType* declared = std::get_if<DeclaredType>(&record))
            {
                for (SymbolId member : findMembers(declared->declaration, name, kind))
                {
                    if (!jcutils::contains(members, member))
                    {
                        members.push_back(member);
                    }
                }
            }
            else if (const TypeVariable* variable = std::get_if<TypeVariable>(&record))
            {
                const auto& bounds = queryAsTypeParameterSymbol(variable->declaration).upperBounds;
                if (bounds.empty())
                {
                    const auto object = resolveTypeSymbol(JAVA_LANG_OBJECT, SourceUnitId::Invalid);
                    if (object != SymbolId::Invalid)
                        self(self, addType(DeclaredType{.declaration = object}));
                }
                for (TypeId bound : bounds)
                {
                    self(self, bound);
                }
            }
            else if (const IntersectionType* intersection = std::get_if<IntersectionType>(&record))
            {
                for (TypeId bound : intersection->bounds)
                {
                    self(self, bound);
                }
            }
            else if (const CapturedType* capture = std::get_if<CapturedType>(&record))
            {
                self(self, capture->upperBound);
            }
            else if (kind == MemberKind::Method && std::holds_alternative<ArrayType>(record))
            {
                const SymbolId object = resolveTypeSymbol(JAVA_LANG_OBJECT, SourceUnitId::Invalid);
                if (object != SymbolId::Invalid)
                {
                    members = findMembers(object, name, kind);
                }
            }
        };
        collect(collect, receiver);
        if (members.empty() && superAccess && kind == MemberKind::Method && receiver != TypeId::Invalid)
        {
            const auto* declared = std::get_if<DeclaredType>(&queryType(receiver));
            if (declared && queryAsTypeSymbol(declared->declaration).kind == TypeDeclarationKind::Interface)
            {
                const SymbolId object = resolveTypeSymbol(JAVA_LANG_OBJECT, SourceUnitId::Invalid);
                if (object != SymbolId::Invalid)
                {
                    return findMembers(object, name, kind);
                }
            }
        }
        return members;
    }

    SymbolId SemanticAnalyzer::lookupField(TypeId receiverType, const ustr& name, SourceUnitId sourceUnitId,
        ScopeId scopeId, bool requireStatic, bool superAccess,
        const ast::MemberAccessExpr* use)
    {
        const auto fail = [&](SemanticErrorKind kind, const std::vector<SymbolId>& symbols = {})
        {
            if (use)
            {
                noticeError(kind, sourceUnitId, use->range, symbols, {receiverType}, std::nullopt, name);
            }
            return SymbolId::Invalid;
        };
        if (receiverType == TypeId::Invalid)
        {
            return SymbolId::Invalid;
        }
        if (superAccess)
        {
            const auto* declared = std::get_if<DeclaredType>(&queryType(receiverType));
            if (declared && queryAsTypeSymbol(declared->declaration).kind == TypeDeclarationKind::Interface)
            {
                if (use)
                {
                    noticeError(SemanticErrorKind::InvalidSuperQualifier, sourceUnitId, use->range,
                                {declared->declaration});
                }
                return SymbolId::Invalid;
            }
        }

        const std::vector<SymbolId> fields = findReceiverMembers(receiverType, name, MemberKind::Field);
        if (fields.empty())
        {
            return fail(SemanticErrorKind::UnresolvedName);
        }
        if (fields.size() != 1)
        {
            return fail(SemanticErrorKind::AmbiguousName, fields);
        }

        const SymbolId symbolId = fields.front();

        const SymbolRecord& symbol = querySymbol(symbolId);
        const VariableSymbol* variable = std::get_if<VariableSymbol>(&symbol.data);
        if (!variable || (variable->kind != VariableKind::Field && variable->kind != VariableKind::EnumConstant))
        {
            return fail(SemanticErrorKind::UnresolvedName);
        }
        if (!isMemberAccessible(symbolId, sourceUnitId, scopeId, receiverType, superAccess))
        {
            return fail(SemanticErrorKind::InaccessibleSymbol, fields);
        }
        if (requireStatic && !jcutils::contains(symbol.modifiers, FlagType::Static))
        {
            return fail(SemanticErrorKind::NonStaticMember, fields);
        }

        return symbolId;
    }
} // namespace javac::semantic
