#include "SemanticAnalyzer.h"

#include <algorithm>

namespace javac::semantic
{
    SymbolId SemanticAnalyzer::getOrAddModule(const ustr& name, SymbolOrigin origin)
    {
        if (const auto existing = namedModules.find(name); existing != namedModules.end())
        {
            return existing->second;
        }
        const SymbolId module = addSymbol(SymbolRecord{.name = name, .origin = smove(origin), .data = ModuleSymbol{}});
        namedModules.emplace(name, module);
        return module;
    }

    SymbolId SemanticAnalyzer::loadRuntimeModule(const ustr& name)
    {
        if (const auto existing = namedModules.find(name); existing != namedModules.end()
            && resolvedModules.contains(existing->second))
        {
            return existing->second;
        }

        const opt<Path> path = classpathReader.addModule(name);
        if (!path)
        {
            return SymbolId::Invalid;
        }
        const opt<bc::ClassFile> file = classpathReader.readModule(*path);
        const bool automatic = !file && classpathReader.automaticModulePaths().contains(name);
        const opt<bc::ClassFile::ModuleDescriptor> descriptor = file ? file->getModuleDescriptor() : std::nullopt;
        if (!automatic && (!descriptor || descriptor->name != name))
        {
            return SymbolId::Invalid;
        }

        const SymbolId id = getOrAddModule(name);
        resolvedModules.insert(id);
        moduleArchives.emplace(*path, id);
        ModuleSymbol& module = queryAsModuleSymbol(id);
        const auto registerPackage = [&](ustr_view internal)
        {
            ustr package(internal);
            std::ranges::replace(package, u'/', u'.');
            return getOrAddPackage(package, {}, id);
        };
        if (automatic)
        {
            module.automatic = true;
            for (const ustr& package : classpathReader.readModulePackages(*path))
            {
                module.exports.push_back({.package = registerPackage(package)});
            }
            for (const auto& [other, archive] : classpathReader.automaticModulePaths())
            {
                if (other != name)
                {
                    const SymbolId target = loadRuntimeModule(other);
                    if (target != SymbolId::Invalid && queryAsModuleSymbol(target).automatic)
                    {
                        module.requiresModules.push_back({.module = target, .isTransitive = true});
                    }
                }
            }
            return id;
        }
        for (ustr_view package : descriptor->packages)
        {
            registerPackage(package);
        }
        if (descriptor->packages.empty())
        {
            for (const ustr& package : classpathReader.readModulePackages(*path))
            {
                registerPackage(package);
            }
        }
        for (const bc::ClassFile::ModuleExport& exported : descriptor->exports)
        {
            ModulePackageAccess entry{.package = registerPackage(exported.package)};
            for (ustr_view target : exported.targets)
            {
                entry.toModules.push_back(getOrAddModule(ustr(target)));
            }
            module.exports.push_back(smove(entry));
        }
        for (const bc::ClassFile::ModuleRequirement& requirement : descriptor->requirements)
        {
            const SymbolId target = loadRuntimeModule(ustr(requirement.name));
            if (target != SymbolId::Invalid)
            {
                module.requiresModules.push_back({target, requirement.isStatic, requirement.isTransitive});
            }
        }
        return id;
    }

    void SemanticAnalyzer::readModules()
    {
        std::map<Path, SymbolId> roots;
        for (auto& [unitId, unit] : result.sourceUnits)
        {
            if (const opt<ast::ModuleDecl>& declaration = unit.tree->moduleDecl)
            {
                const SymbolId id = getOrAddModule(declaration->name,
                    SourceDeclaration{.unit = unitId, .node = &*declaration});
                if (!resolvedModules.insert(id).second)
                {
                    noticeError(SemanticErrorKind::DuplicateDeclaration, unitId, declaration->range, {id});
                }
                queryAsModuleSymbol(id).isOpen = declaration->isOpen;
                roots.emplace(fs::absolute(unit.file.fsPath()).lexically_normal().parent_path(), id);
                result.declarations.emplace(&*declaration, id);
            }
        }
        loadRuntimeModule(ustr(JAVA_BASE_MODULE));
        for (auto& [unitId, unit] : result.sourceUnits)
        {
            const Path file = fs::absolute(unit.file.fsPath()).lexically_normal();
            for (Path directory = file.parent_path(); !directory.empty(); directory = directory.parent_path())
            {
                if (const auto root = roots.find(directory); root != roots.end())
                {
                    unit.module = root->second;
                    break;
                }
                if (directory == directory.root_path())
                {
                    break;
                }
            }
        }
        if (std::ranges::any_of(result.sourceUnits, [](const auto& entry)
            { return entry.second.module == SymbolId::Invalid; }))
        {
            const bool hasJavaSe = loadRuntimeModule(u"java.se") != SymbolId::Invalid;
            for (const ustr& module : classpathReader.runtimeModuleNames())
            {
                if (!hasJavaSe || !module.starts_with(u"java."))
                    loadRuntimeModule(module);
            }
        }
    }

    void SemanticAnalyzer::readModuleDirectives()
    {
        for (const auto& [unitId, unit] : result.sourceUnits)
        {
            if (unit.module == SymbolId::Invalid || !unit.tree->moduleDecl)
            {
                continue;
            }
            ModuleSymbol& module = queryAsModuleSymbol(unit.module);
            std::set<std::pair<ast::ModuleDirectiveType, ustr>> seen;
            for (const ast::ModuleDirective& directive : unit.tree->moduleDecl->directives)
            {
                using enum ast::ModuleDirectiveType;
                if (!seen.emplace(directive.directiveType, directive.name).second)
                {
                    noticeError(SemanticErrorKind::DuplicateModuleDirective, unitId, directive.range,
                                {}, {}, std::nullopt, directive.name);
                    continue;
                }
                if (directive.directiveType == Requires)
                {
                    const SymbolId target = loadRuntimeModule(directive.name);
                    if (target == SymbolId::Invalid)
                    {
                        noticeError(SemanticErrorKind::MissingModule, unitId, directive.range, {}, {},
                                    std::nullopt, directive.name);
                    }
                    else
                    {
                        module.requiresModules.push_back({target, directive.isStatic, directive.isTransitive});
                    }
                }
                else if (directive.directiveType == Exports || directive.directiveType == Opens)
                {
                    const bool opens = directive.directiveType == Opens;
                    if (opens && module.isOpen)
                    {
                        noticeError(SemanticErrorKind::InvalidModuleDirective, unitId, directive.range,
                                    {}, {}, std::nullopt, u"opens in an open module");
                    }
                    const auto package = modulePackages.find({unit.module, directive.name});
                    if (!opens && package == modulePackages.end())
                    {
                        noticeError(SemanticErrorKind::MissingModulePackage, unitId, directive.range, {}, {},
                                    std::nullopt, directive.name);
                        continue;
                    }
                    ModulePackageAccess entry;
                    if (package != modulePackages.end())
                    {
                        entry.package = package->second;
                    }
                    std::unordered_set<ustr> targets;
                    for (const ustr& target : directive.targetNames)
                    {
                        if (targets.insert(target).second)
                        {
                            entry.toModules.push_back(getOrAddModule(target));
                        }
                        else
                        {
                            noticeError(SemanticErrorKind::DuplicateModuleDirective, unitId, directive.range,
                                        {}, {}, std::nullopt, target);
                        }
                    }
                    if (entry.package != SymbolId::Invalid)
                    {
                        std::vector<ModulePackageAccess>& directives = opens ? module.opens : module.exports;
                        directives.push_back(smove(entry));
                    }
                }
            }
        }

        std::unordered_map<SymbolId, DfsState> visits;
        const auto visit = [&](auto&& self, SymbolId id) -> void
        {
            const auto [entry, inserted] = visits.try_emplace(id, DfsState::Visiting);
            if (!inserted)
            {
                if (entry->second == DfsState::Visiting)
                {
                    if (const SourceDeclaration* source = std::get_if<SourceDeclaration>(&querySymbol(id).origin))
                    {
                        noticeError(SemanticErrorKind::CyclicModuleDependency, source->unit, source->node->range, {id});
                    }
                }
                return;
            }
            for (const ModuleRequirement& requirement : queryAsModuleSymbol(id).requiresModules)
            {
                if (!queryAsModuleSymbol(id).automatic)
                {
                    self(self, requirement.module);
                }
            }
            visits.at(id) = DfsState::Done;
        };
        for (const auto& [name, id] : namedModules)
        {
            visit(visit, id);
        }
    }

    bool SemanticAnalyzer::isServiceProvider(SymbolId provider, SymbolId service, SourceUnitId unit)
    {
        const SymbolId package = declaringPackage(provider);
        const SymbolRecord& declaration = querySymbol(provider);
        const TypeSymbol& type = queryAsTypeSymbol(provider);
        if (package == SymbolId::Invalid || querySymbol(package).owner != querySourceUnit(unit).module
            || !jcutils::contains(declaration.modifiers, FlagType::Public) || requiresEnclosingInstance(provider)
            || type.kind == TypeDeclarationKind::Annotation)
        {
            return false;
        }
        const TypeId serviceType = addType(DeclaredType{.declaration = service});
        for (SymbolId method : findMembers(provider, u"provider", MemberKind::Method))
        {
            const SymbolRecord& member = querySymbol(method);
            const ExecutableSymbol& executable = queryAsExecutableSymbol(method);
            if (member.owner != provider || !executable.parameters.empty()
                || !jcutils::contains(member.modifiers, FlagType::Public)
                || !jcutils::contains(member.modifiers, FlagType::Static))
            {
                continue;
            }
            if (!canInvokeWith(executable.returnType, serviceType, false))
            {
                return false;
            }
            if (const DeclaredType* returned = std::get_if<DeclaredType>(&queryType(executable.returnType)))
            {
                const SymbolId returnPackage = declaringPackage(returned->declaration);
                return returnPackage != SymbolId::Invalid
                    && (querySymbol(returnPackage).owner == querySourceUnit(unit).module
                        || isTypeAccessible(returned->declaration, unit, ScopeId::Invalid));
            }
            return true;
        }

        if (type.kind != TypeDeclarationKind::Class || jcutils::contains(declaration.modifiers, FlagType::Abstract)
            || !isSubtypeOf(provider, service))
        {
            return false;
        }
        ensureConstructors(provider);
        return std::ranges::any_of(type.constructors, [&](SymbolId constructor)
        {
            return queryAsExecutableSymbol(constructor).parameters.empty()
                && jcutils::contains(querySymbol(constructor).modifiers, FlagType::Public);
        });
    }

    void SemanticAnalyzer::checkModuleServices()
    {
        using enum ast::ModuleDirectiveType;
        for (const auto& [unitId, unit] : result.sourceUnits)
        {
            if (unit.module == SymbolId::Invalid || !unit.tree->moduleDecl)
            {
                continue;
            }
            ModuleSymbol& module = queryAsModuleSymbol(unit.module);
            std::set<std::pair<ast::ModuleDirectiveType, ustr>> seen;
            for (const ast::ModuleDirective& directive : unit.tree->moduleDecl->directives)
            {
                if ((directive.directiveType != Uses && directive.directiveType != Provides)
                    || !seen.emplace(directive.directiveType, directive.name).second)
                {
                    continue;
                }
                const auto resolve = [&](const ustr& name)
                {
                    const SymbolId type = resolveTypeSymbol(name, unitId);
                    if (type == SymbolId::Invalid)
                    {
                        noticeError(SemanticErrorKind::UnresolvedName, unitId, directive.range,
                                    {}, {}, std::nullopt, name);
                    }
                    return type;
                };
                const SymbolId service = resolve(directive.name);
                if (service == SymbolId::Invalid)
                {
                    continue;
                }
                const SymbolId package = declaringPackage(service);
                if (queryAsTypeSymbol(service).kind == TypeDeclarationKind::Enum
                    || package == SymbolId::Invalid
                    || (querySymbol(package).owner != unit.module && !isTypeAccessible(service, unitId, unit.scope)))
                {
                    noticeError(SemanticErrorKind::InvalidServiceType, unitId, directive.range,
                                {}, {}, std::nullopt, directive.name);
                    continue;
                }
                if (directive.directiveType == Uses)
                {
                    module.uses.push_back(service);
                    continue;
                }

                ModuleServiceProvider entry{.service = service};
                std::unordered_set<ustr> implementations;
                for (const ustr& name : directive.targetNames)
                {
                    if (!implementations.insert(name).second)
                    {
                        noticeError(SemanticErrorKind::DuplicateModuleDirective, unitId, directive.range,
                                    {}, {}, std::nullopt, name);
                        continue;
                    }
                    const SymbolId provider = resolve(name);
                    if (provider == SymbolId::Invalid)
                    {
                        continue;
                    }
                    if (isServiceProvider(provider, service, unitId))
                    {
                        entry.implementations.push_back(provider);
                    }
                    else
                    {
                        noticeError(SemanticErrorKind::InvalidServiceProvider, unitId, directive.range,
                                    {provider, service});
                    }
                }
                module.provides.push_back(smove(entry));
            }
        }
    }

    SymbolId SemanticAnalyzer::findVisiblePackage(const ustr& name, SourceUnitId unit)
    {
        for (const auto& [key, package] : modulePackages)
        {
            if (key.second == name && !moduleAccessError(package, unit))
            {
                return package;
            }
        }
        return findPackage(name);
    }

    Path SemanticAnalyzer::moduleArchiveFor(ustr_view internalName, SymbolId from)
    {
        if (from == SymbolId::Invalid)
        {
            return {};
        }
        const std::size_t separator = internalName.rfind(u'/');
        if (separator == ustr_view::npos)
        {
            return {};
        }
        ustr name(internalName.substr(0, separator));
        std::ranges::replace(name, u'/', u'.');
        for (const auto& [path, module] : moduleArchives)
        {
            const auto package = modulePackages.find({module, name});
            if (package == modulePackages.end())
            {
                continue;
            }
            const auto canUse = [&](const ModulePackageAccess& exported)
            {
                return exported.package == package->second
                    && (exported.toModules.empty() || jcutils::contains(exported.toModules, from));
            };
            if (module == from || (readsModule(from, module) && std::ranges::any_of(queryAsModuleSymbol(module).exports, canUse)))
            {
                return path;
            }
        }
        return {};
    }

    void SemanticAnalyzer::checkSplitPackages()
    {
        for (const auto& [unitId, unit] : result.sourceUnits)
        {
            if (unit.module == SymbolId::Invalid || !unit.tree->moduleDecl)
            {
                continue;
            }
            std::unordered_map<ustr, SymbolId> visible;
            for (const auto& [key, package] : modulePackages)
            {
                const auto& [owner, name] = key;
                if (name.empty() || moduleAccessError(package, unitId))
                {
                    continue;
                }
                const auto [previous, inserted] = visible.try_emplace(name, owner);
                if (!inserted && previous->second != owner)
                {
                    noticeError(SemanticErrorKind::SplitModulePackage, unitId, unit.tree->moduleDecl->range,
                                {unit.module, package, previous->second, owner});
                }
            }
        }
    }

    bool SemanticAnalyzer::readsModule(SymbolId from, SymbolId target)
    {
        if (from == SymbolId::Invalid || from == target)
        {
            return true;
        }
        if (queryAsModuleSymbol(from).automatic)
        {
            return true;
        }
        if (target == SymbolId::Invalid)
        {
            return false;
        }
        if (querySymbol(target).name == JAVA_BASE_MODULE)
        {
            return true;
        }
        std::unordered_set<SymbolId> visited;
        const auto reads = [&](auto&& self, SymbolId current) -> bool
        {
            if (current == target)
            {
                return true;
            }
            if (!visited.insert(current).second)
            {
                return false;
            }
            return std::ranges::any_of(queryAsModuleSymbol(current).requiresModules, [&](const ModuleRequirement& edge)
            {
                return (current == from || edge.isTransitive) && self(self, edge.module);
            });
        };
        return reads(reads, from);
    }

    SymbolId SemanticAnalyzer::declaringPackage(SymbolId symbol)
    {
        for (; symbol != SymbolId::Invalid; symbol = querySymbol(symbol).owner)
        {
            if (std::holds_alternative<PackageSymbol>(querySymbol(symbol).data))
            {
                return symbol;
            }
        }
        return SymbolId::Invalid;
    }

    opt<SemanticErrorKind> SemanticAnalyzer::moduleAccessError(SymbolId package, SourceUnitId unitId)
    {
        if (package == SymbolId::Invalid || unitId == SourceUnitId::Invalid)
        {
            return std::nullopt;
        }
        const SymbolId from = querySourceUnit(unitId).module;
        const SymbolId target = querySymbol(package).owner;
        if (from == target)
        {
            return std::nullopt;
        }
        if (!readsModule(from, target))
        {
            return SemanticErrorKind::UnreadableModule;
        }
        const auto& exports = queryAsModuleSymbol(target).exports;
        const bool visible = std::ranges::any_of(exports, [&](const ModulePackageAccess& exported)
        {
            return exported.package == package
                && (exported.toModules.empty() || jcutils::contains(exported.toModules, from));
        });
        if (!visible)
        {
            return SemanticErrorKind::UnexportedPackage;
        }
        return std::nullopt;
    }

    void SemanticAnalyzer::reportInaccessibleType(SymbolId type, SourceUnitId unitId, opt<SourceRange> range)
    {
        const SymbolId package = declaringPackage(type);
        if (const auto error = moduleAccessError(package, unitId))
        {
            noticeError(*error, unitId, range, {package, querySymbol(package).owner});
        }
        else
        {
            noticeError(SemanticErrorKind::InaccessibleSymbol, unitId, range, {type});
        }
    }
}
