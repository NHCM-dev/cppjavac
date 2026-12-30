//
// Created by NHCM on 2026/11/29.
//

#include "SemanticAnalyzer.h"
#include "main/core/def/GeneratedNames.h"

#include <functional>
#include <stdexcept>
#include <unordered_set>

namespace javac::semantic
{
    SemanticAnalyzer::SemanticAnalyzer(
        const std::map<Path, ast::ParserResult>& parserResults,
        const std::vector<Path>& classPaths, const std::vector<Path>& modulePaths, LangLevel sourceLevel,
        bool useReleasePlatform, std::function<void(std::string_view)> logVerbose, bool allowUncheckedThrows,
        bool allowImplicitNewCollection, bool allowImplicitNewArray, bool allowStructureBinding,
        bool allowImplicitNewRecord, bool allowVariableShadowing
    )
    : parserResults(parserResults),
      classpathReader(classPaths, modulePaths, static_cast<unsigned>(sourceLevel), useReleasePlatform, smove(logVerbose)),
      sourceLevel(sourceLevel), allowUncheckedThrows(allowUncheckedThrows),
      allowImplicitNewCollection(allowImplicitNewCollection), allowImplicitNewArray(allowImplicitNewArray),
      allowStructureBinding(allowStructureBinding), allowImplicitNewRecord(allowImplicitNewRecord),
      allowVariableShadowing(allowVariableShadowing)
    {
    }

    void SemanticAnalyzer::readSourceUnits()
    {
        result.sourceUnits.reserve(parserResults.size());
        for (const auto& entry : parserResults)
        {
            SourceUnit sourceUnit{
                .file = entry.first,
                .tree = &entry.second.compilationUnit,
            };
            addSourceUnit(smove(sourceUnit));
        }

        readModules();
        for (auto& [unitId, unit] : result.sourceUnits)
        {

            readPackages(unitId);

            const PackageSymbol& package = std::get<PackageSymbol>(querySymbol(unit.package).data);
            unit.scope = addScope(ScopeRecord{.kind = ScopeKind::CompilationUnit, .parent = package.memberScope});
            result.introducedScopes.emplace(unit.tree, unit.scope);
        }
    }

    void SemanticAnalyzer::readPackages(SourceUnitId sourceUnitId)
    {
        SourceUnit& unit = querySourceUnit(sourceUnitId);
        const auto& declaration = unit.tree->packageDecl;

        ustr packageName;
        if (declaration)
        {
            packageName = declaration->name;
        }

        unit.package = getOrAddPackage(packageName, SourceDeclaration{
                                           .unit = sourceUnitId,
                                           .node = declaration ? &*declaration : nullptr
                                       }, unit.module);
    }

    void SemanticAnalyzer::readTopLevelTypes(SourceUnitId unitId)
    {
        const SourceUnit& unit = querySourceUnit(unitId);
        for (const auto& declaration : unit.tree->decls)
        {
            if (const auto* type = dynamic_cast<const ast::TypeDecl*>(declaration.get()))
            {
                registerTopLevelType(type, unitId, unit.package, unit.scope);
            }
            else if (const auto* alias = dynamic_cast<const ast::TypeAliasDecl*>(declaration.get()))
            {
                registerTypeAlias(*alias, unitId, unit.scope);
            }
        }
    }

    void SemanticAnalyzer::readImports(SourceUnitId sourceUnitId)
    {
        SourceUnit& sourceUnit = querySourceUnit(sourceUnitId);
        for (const auto& importDecl : sourceUnit.tree->importDecls)
        {
            SymbolId target = SymbolId::Invalid;
            switch (importDecl.importType)
            {
                case ast::ImportType::Type:
                    target = resolveTypeSymbol(importDecl.name, sourceUnitId);
                    if (target == SymbolId::Invalid)
                    {
                        noticeError(SemanticErrorKind::UnresolvedName, sourceUnitId, importDecl.range, {}, {},
                                    std::nullopt, importDecl.name);
                    } else if (!isTypeAccessible(target, sourceUnitId, ScopeId::Invalid))
                    {
                        reportInaccessibleType(target, sourceUnitId, importDecl.range);
                        target = SymbolId::Invalid;
                    } else
                    {
                        for (const auto& declaration : sourceUnit.tree->decls)
                        {
                            const auto* type = dynamic_cast<const ast::TypeDecl*>(declaration.get());
                            if (type && type->name == querySymbol(target).name)
                            {
                                const auto declared = result.declarations.at(type);
                                if (declared != target)
                                {
                                    noticeError(SemanticErrorKind::DuplicateDeclaration, sourceUnitId,
                                                importDecl.range, {declared, target});
                                    target = SymbolId::Invalid;
                                }
                                break;
                            }
                        }
                    }
                    break;
                case ast::ImportType::TypeOnDemand:
                    target = findVisiblePackage(importDecl.name, sourceUnitId);
                    if (target == SymbolId::Invalid)
                    {
                        target = resolveTypeSymbol(importDecl.name, sourceUnitId);
                    }
                    if (target != SymbolId::Invalid && !isTypeAccessible(target, sourceUnitId, ScopeId::Invalid))
                    {
                        reportInaccessibleType(target, sourceUnitId, importDecl.range);
                        target = SymbolId::Invalid;
                    }
                    break;
                case ast::ImportType::Static:
                case ast::ImportType::StaticOnDemand:
                case ast::ImportType::Module:
                    break;
            }

            if (target != SymbolId::Invalid)
            {
                sourceUnit.imports.push_back(ImportBinding{
                    .declaration = &importDecl,
                    .typesByCanonicalName = {target}
                });
            }
        }
    }

    void SemanticAnalyzer::readTypeHeaders(SourceUnitId unitId)
    {
        const SourceUnit& unit = querySourceUnit(unitId);
        for (const auto& declaration : unit.tree->decls)
        {
            if (const auto* type = dynamic_cast<const ast::TypeDecl*>(declaration.get()))
            {
                resolveTypeHeader(*type, unitId);
            }
        }
    }

    void SemanticAnalyzer::validateStaticImports(SourceUnitId unitId)
    {
        for (const ast::ImportDecl& declaration : querySourceUnit(unitId).tree->importDecls)
        {
            using enum ast::ImportType;
            if (declaration.importType != Static && declaration.importType != StaticOnDemand)
            {
                continue;
            }
            ustr_view ownerName = declaration.name;
            ustr memberName;
            if (declaration.importType == Static)
            {
                const std::size_t separator = ownerName.rfind(u'.');
                if (separator != ustr_view::npos)
                {
                    memberName = ownerName.substr(separator + 1);
                    ownerName = ownerName.substr(0, separator);
                }
            }

            const SymbolId owner = resolveTypeSymbol(ownerName, unitId);
            if (owner == SymbolId::Invalid || std::holds_alternative<PackageSymbol>(querySymbol(owner).data)
                || ownerName.find(u'.') == ustr_view::npos)
            {
                noticeError(SemanticErrorKind::UnresolvedName, unitId, declaration.range, {}, {},
                            std::nullopt, ownerName);
                continue;
            }
            if (!isTypeAccessible(owner, unitId, ScopeId::Invalid))
            {
                reportInaccessibleType(owner, unitId, declaration.range);
                continue;
            }
            if (declaration.importType == StaticOnDemand)
            {
                continue;
            }

            const auto visibleStatic = [&](SymbolId member)
            {
                return member != SymbolId::Invalid && jcutils::contains(querySymbol(member).modifiers, FlagType::Static)
                    && isTypeAccessible(member, unitId, ScopeId::Invalid);
            };
            const SymbolId nested = resolveTypeSymbol(declaration.name, unitId);
            if (!visibleStatic(nested)
                && !std::ranges::any_of(findMembers(owner, memberName, MemberKind::Field), visibleStatic)
                && !std::ranges::any_of(findMembers(owner, memberName, MemberKind::Method), visibleStatic))
            {
                noticeError(SemanticErrorKind::UnresolvedName, unitId, declaration.range, {}, {},
                            std::nullopt, declaration.name);
            }
        }
    }

    void SemanticAnalyzer::resolveTypeHeader(const ast::TypeDecl& declaration, SourceUnitId unitId)
    {
        const SymbolId symbolId = result.declarations.at(&declaration);
        if (!startedTypeHeaders.insert(symbolId).second)
        {
            return;
        }
        TypeSymbol& type = queryAsTypeSymbol(symbolId);
        const ScopeId scope = type.memberScope;

        const auto resolveSupertype = [&](const ast::TypeNode& node, bool expectsInterface)
        {
            const TypeId id = resolveType(node, unitId, scope);
            if (id == TypeId::Invalid)
            {
                return id;
            }

            const auto* declared = std::get_if<DeclaredType>(&queryType(id));
            if (declared)
            {
                for (const auto argument : declared->arguments)
                {
                    if (std::holds_alternative<WildcardType>(queryType(argument)))
                    {
                        noticeError(SemanticErrorKind::InvalidTypeArgument, unitId, node.range, {symbolId}, {id});
                        return TypeId::Invalid;
                    }
                }
                const auto kind = queryAsTypeSymbol(declared->declaration).kind;
                const bool isInterface = kind == TypeDeclarationKind::Interface
                    || kind == TypeDeclarationKind::Annotation;
                if (isInterface == expectsInterface
                    && (expectsInterface || (kind == TypeDeclarationKind::Class
                        && !jcutils::contains(querySymbol(declared->declaration).modifiers, FlagType::Final))))
                {
                    return id;
                }
            }

            noticeError(SemanticErrorKind::InvalidSupertype, unitId, node.range, {symbolId}, {id});
            return TypeId::Invalid;
        };

        const auto addInterfaces = [&](const std::vector<ast::TypeNode>& interfaces)
        {
            std::unordered_set<SymbolId> seen;
            for (const auto& node : interfaces)
            {
                const TypeId id = resolveSupertype(node, true);
                if (id != TypeId::Invalid)
                {
                    const SymbolId parent = std::get<DeclaredType>(queryType(id)).declaration;
                    if (seen.insert(parent).second)
                    {
                        type.interfaces.push_back(id);
                    } else
                    {
                        noticeError(SemanticErrorKind::DuplicateSuperinterface, unitId, node.range,
                                    {symbolId, parent}, {id});
                    }
                }
            }
        };

        const auto resolveBounds = [&](const std::vector<ast::GenericParameter>& parameters)
        {
            for (const auto& parameter : parameters)
            {
                if (!parameter.annotations.empty())
                    typeAnnotationSites.push_back({parameter.annotations, unitId, scope, true});
                auto& symbol = queryAsTypeParameterSymbol(declarations().at(&parameter));
                for (const auto& bound : parameter.bounds)
                {
                    const TypeId id = resolveType(bound, unitId, scope);
                    if (id != TypeId::Invalid)
                    {
                        symbol.upperBounds.push_back(id);
                    }
                }
            }
        };

        const auto addPermitted = [&](const std::vector<ast::TypeNode>& permittedTypes)
        {
            for (const auto& node : permittedTypes)
            {
                const TypeId id = resolveType(node, unitId, scope);
                if (id == TypeId::Invalid)
                {
                    continue;
                }

                if (const auto* declared = std::get_if<DeclaredType>(&queryType(id)))
                {
                    if (jcutils::contains(type.permittedSubtypes, declared->declaration))
                    {
                        noticeError(SemanticErrorKind::InvalidPermittedSubtype, unitId, node.range,
                                    {symbolId, declared->declaration}, {id});
                    } else
                    {
                        type.permittedSubtypes.push_back(declared->declaration);
                    }
                } else
                {
                    noticeError(SemanticErrorKind::InvalidSupertype, unitId, node.range, {symbolId}, {id});
                }
            }
        };

        if (const auto* classNode = dynamic_cast<const ast::ClassDecl*>(&declaration))
        {
            resolveBounds(classNode->typeParameters);
            if (classNode->superClass)
            {
                type.superclass = resolveSupertype(*classNode->superClass, false);
            } else if (type.canonicalName != JAVA_LANG_OBJECT)
            {
                const SymbolId object = resolveTypeSymbol(JAVA_LANG_OBJECT, unitId);
                if (object != SymbolId::Invalid)
                {
                    type.superclass = addType(DeclaredType{.declaration = object});
                }
            }
            addInterfaces(classNode->interfaces);
            addPermitted(classNode->permittedTypes);
        } else if (const auto* interfaceNode = dynamic_cast<const ast::InterfaceDecl*>(&declaration))
        {
            resolveBounds(interfaceNode->typeParameters);
            addInterfaces(interfaceNode->superInterfaces);
            addPermitted(interfaceNode->permittedTypes);
        } else if (dynamic_cast<const ast::AnnotationDecl*>(&declaration))
        {
            const SymbolId annotation = resolveTypeSymbol(u"java.lang.annotation.Annotation", unitId);
            if (annotation != SymbolId::Invalid)
                type.interfaces.push_back(addType(DeclaredType{.declaration = annotation}));
        } else if (const auto* enumNode = dynamic_cast<const ast::EnumDecl*>(&declaration))
        {
            const SymbolId enumBase = resolveTypeSymbol(JAVA_LANG_ENUM, unitId);
            if (enumBase != SymbolId::Invalid)
            {
                type.superclass = addType(DeclaredType{
                    .declaration = enumBase, .arguments = {addType(DeclaredType{.declaration = symbolId})}
                });
            }
            addInterfaces(enumNode->interfaces);
        } else if (const auto* recordNode = dynamic_cast<const ast::RecordDecl*>(&declaration))
        {
            const SymbolId recordBase = resolveTypeSymbol(JAVA_LANG_RECORD, unitId);
            if (recordBase != SymbolId::Invalid)
            {
                type.superclass = addType(DeclaredType{.declaration = recordBase});
            }
            resolveBounds(recordNode->typeParameters);
            addInterfaces(recordNode->interfaces);
        }

        for (const auto& memberDecl : declaration.members)
        {
            if (const auto* member = dynamic_cast<const ast::TypeDecl*>(memberDecl.get()))
            {
                resolveTypeHeader(*member, unitId);
            }
        }
    }

    void SemanticAnalyzer::scanTypeHierarchy(SourceUnitId sourceUnitId, std::unordered_map<SymbolId, DfsState>& visits)
    {
        const SourceUnit& unit = querySourceUnit(sourceUnitId);

        const auto readMembers = [&](auto&& self, const ast::Decl* decl) -> void
        {
            if (const auto* typeDecl = dynamic_cast<const ast::TypeDecl*>(decl))
            {
                SymbolId typeSymbolId = result.declarations.at(typeDecl);
                dfsCyclicInheritance(typeSymbolId, visits, sourceUnitId, typeDecl->range);
                for (const auto& memberDecl : typeDecl->members)
                {
                    self(self, memberDecl.get());
                }
            }
        };

        for (const auto& declaration : unit.tree->decls)
        {
            readMembers(readMembers, declaration.get());
        }
    }

    void SemanticAnalyzer::dfsCyclicInheritance(SymbolId symbolId,
        std::unordered_map<SymbolId, DfsState>& visits,
        SourceUnitId unitId, opt<SourceRange> range)
    {
        const auto [entry, inserted] = visits.try_emplace(symbolId, DfsState::Visiting);
        if (!inserted)
        {
            if (entry->second == DfsState::Visiting)
            {
                noticeError(SemanticErrorKind::CyclicInheritance, unitId, range, {symbolId});
            }
            return;
        }

        const auto* external = std::get_if<ClassFileDeclaration>(&querySymbol(symbolId).origin);
        if (external)
        {
            for (const auto& missing : external->missingSupertypeNames)
            {
                noticeError(SemanticErrorKind::MissingSupertype, unitId, range, {symbolId}, {}, missing);
            }
        }

        const auto visitParent = [&](TypeId parent)
        {
            if (parent == TypeId::Invalid)
            {
                return;
            }

            if (const auto* declared = std::get_if<DeclaredType>(&queryType(parent)))
            {
                const auto& parentSymbol = querySymbol(declared->declaration);
                if (external && jcutils::contains(parentSymbol.modifiers, FlagType::Final))
                {
                    noticeError(SemanticErrorKind::InvalidSupertype, unitId, range,
                                {symbolId, declared->declaration}, {parent});
                }
                dfsCyclicInheritance(declared->declaration, visits, unitId, range);
                for (auto qualifier = declared->enclosingType; qualifier != TypeId::Invalid;)
                {
                    const auto& enclosing = std::get<DeclaredType>(queryType(qualifier));
                    dfsCyclicInheritance(enclosing.declaration, visits, unitId, range);
                    qualifier = enclosing.enclosingType;
                }
            }
        };

        const TypeSymbol& type = queryAsTypeSymbol(symbolId);

        visitParent(type.superclass);
        for (const TypeId interfaceId : type.interfaces)
        {
            visitParent(interfaceId);
        }

        visits.at(symbolId) = DfsState::Done;
    }

    void SemanticAnalyzer::checkSealedHierarchy()
    {
        std::unordered_map<SymbolId, std::vector<SymbolId>> directChildren;
        for (const auto& [id, symbol] : result.symbols)
        {
            const auto* type = std::get_if<TypeSymbol>(&symbol.data);
            if (!type)
            {
                continue;
            }

            const auto addChild = [&](TypeId parent)
            {
                if (parent != TypeId::Invalid)
                {
                    if (const auto* declared = std::get_if<DeclaredType>(&queryType(parent)))
                    {
                        directChildren[declared->declaration].push_back(id);
                    }
                }
            };
            addChild(type->superclass);
            for (const TypeId interfaceId : type->interfaces)
            {
                addChild(interfaceId);
            }
        }

        const auto packageOf = [&](SymbolId id)
        {
            while (!std::holds_alternative<PackageSymbol>(querySymbol(id).data))
            {
                id = querySymbol(id).owner;
            }
            return id;
        };

        std::unordered_set<SymbolId> childrenOfSealedTypes;
        for (auto& [id, symbol] : result.symbols)
        {
            auto* type = std::get_if<TypeSymbol>(&symbol.data);
            if (!type)
            {
                continue;
            }

            const auto* source = std::get_if<SourceDeclaration>(&symbol.origin);
            const auto* external = std::get_if<ClassFileDeclaration>(&symbol.origin);
            const auto children = directChildren.find(id);
            if (source && jcutils::contains(symbol.modifiers, FlagType::Sealed))
            {
                const auto* classDecl = dynamic_cast<const ast::ClassDecl*>(source->node);
                const auto* interfaceDecl = dynamic_cast<const ast::InterfaceDecl*>(source->node);
                const bool hasPermits = (classDecl && !classDecl->permittedTypes.empty())
                    || (interfaceDecl && !interfaceDecl->permittedTypes.empty());
                if (!hasPermits)
                {
                    if (children != directChildren.end())
                    {
                        for (const SymbolId child : children->second)
                        {
                            const auto* origin = std::get_if<SourceDeclaration>(&querySymbol(child).origin);
                            if (origin && origin->unit == source->unit)
                            {
                                type->permittedSubtypes.push_back(child);
                            }
                        }
                    }
                    if (type->permittedSubtypes.empty())
                    {
                        noticeError(SemanticErrorKind::InvalidPermittedSubtype, source->unit,
                                    source->node->range, {id});
                    }
                }

                const SymbolId module = querySourceUnit(source->unit).module;
                for (const SymbolId child : type->permittedSubtypes)
                {
                    const auto* childSource = std::get_if<SourceDeclaration>(&querySymbol(child).origin);
                    bool sameLocation;
                    if (module == SymbolId::Invalid)
                    {
                        sameLocation = packageOf(id) == packageOf(child);
                    }
                    else
                    {
                        sameLocation = childSource && querySourceUnit(childSource->unit).module == module;
                    }
                    if (!sameLocation || children == directChildren.end()
                        || !jcutils::contains(children->second, child))
                    {
                        noticeError(SemanticErrorKind::InvalidPermittedSubtype, source->unit,
                                    source->node->range, {id, child});
                    }
                }
            } else if (!external || !external->permittedBinaryNames)
            {
                if (source && !type->permittedSubtypes.empty())
                {
                    noticeError(SemanticErrorKind::InvalidPermittedSubtype, source->unit,
                                source->node->range, {id});
                }
                continue;
            }

            if (children == directChildren.end())
            {
                continue;
            }
            for (const SymbolId child : children->second)
            {
                childrenOfSealedTypes.insert(child);
                const auto& childSymbol = querySymbol(child);
                const auto* childSource = std::get_if<SourceDeclaration>(&childSymbol.origin);
                if (!childSource)
                {
                    continue;
                }

                const auto& childType = queryAsTypeSymbol(child);
                bool permitted;
                if (external)
                {
                    permitted = jcutils::contains(*external->permittedBinaryNames, childType.binaryName);
                }
                else
                {
                    permitted = jcutils::contains(type->permittedSubtypes, child);
                }
                if (!permitted)
                {
                    noticeError(SemanticErrorKind::InvalidPermittedSubtype, childSource->unit,
                                childSource->node->range, {child, id});
                }
            }
        }

        for (const auto& [id, symbol] : result.symbols)
        {
            const auto* type = std::get_if<TypeSymbol>(&symbol.data);
            const auto* source = std::get_if<SourceDeclaration>(&symbol.origin);
            if (!type || !source)
            {
                continue;
            }

            const bool hasSealedParent = childrenOfSealedTypes.contains(id);
            const bool isNonSealed = jcutils::contains(symbol.modifiers, FlagType::NonSealed);
            const bool isSealed = jcutils::contains(symbol.modifiers, FlagType::Sealed);
            const bool isFinal = jcutils::contains(symbol.modifiers, FlagType::Final);
            const bool needsModifier = hasSealedParent && type->kind != TypeDeclarationKind::Enum
                && type->kind != TypeDeclarationKind::Record;
            const int modifierCount = isNonSealed + isSealed + isFinal;
            if ((isNonSealed && !hasSealedParent) || (needsModifier && modifierCount == 0)
                || modifierCount > 1)
            {
                noticeError(SemanticErrorKind::InvalidSealedModifier, source->unit, source->node->range, {id});
            }
        }
    }

    void SemanticAnalyzer::readFields(SourceUnitId unitId)
    {
        for (const uptr<ast::Decl>& declaration : querySourceUnit(unitId).tree->decls)
        {
            if (const auto* type = dynamic_cast<const ast::TypeDecl*>(declaration.get()))
            {
                readTypeFields(*type, type->members, result.declarations.at(type), unitId);
            }
        }
    }

    void SemanticAnalyzer::readTypeFields(const ast::ASTNode& declaration,
        std::span<const uptr<ast::Decl>> members, SymbolId owner, SourceUnitId unitId)
    {
        if (const auto* enumeration = dynamic_cast<const ast::EnumDecl*>(&declaration))
        {
            TypeSymbol& type = queryAsTypeSymbol(owner);
            ScopeNames& names = queryScope(type.memberScope).variables;
            const TypeId enumType = addType(DeclaredType{.declaration = owner});
            for (const ast::EnumConstantDecl& constant : enumeration->constants)
            {
                const SymbolId id = addDeclaration(names, constant, SymbolRecord{
                    .name = constant.name,
                    .owner = owner,
                    .origin = SourceDeclaration{
                        .unit = unitId,
                        .node = &constant
                    },
                    .modifiers = {
                        FlagType::Public,
                        FlagType::Static,
                        FlagType::Final
                    },
                    .data = VariableSymbol{
                        .kind = VariableKind::EnumConstant,
                        .type = enumType
                    }
                });
                type.enumConstants.push_back(id);
                checkDuplicateDeclaration(names.at(constant.name), unitId, constant.range);
            }
        }
        for (const auto& member : members)
        {
            if (const auto* field = dynamic_cast<const ast::FieldDecl*>(member.get()))
            {
                registerField(field, unitId, owner);
            } else if (const auto* nested = dynamic_cast<const ast::TypeDecl*>(member.get()))
            {
                readTypeFields(*nested, nested->members, result.declarations.at(nested), unitId);
            }
        }
    }

    void SemanticAnalyzer::readMethods(SourceUnitId unitId)
    {
        for (const uptr<ast::Decl>& declaration : querySourceUnit(unitId).tree->decls)
        {
            if (const auto* type = dynamic_cast<const ast::TypeDecl*>(declaration.get()))
            {
                readTypeMethods(type->members, result.declarations.at(type), unitId);
            }
        }
    }

    void SemanticAnalyzer::readTypeMethods(std::span<const uptr<ast::Decl>> members, SymbolId owner, SourceUnitId unitId)
    {
        auto& type = queryAsTypeSymbol(owner);
        if (type.kind == TypeDeclarationKind::Enum && type.enumValuesMethod == SymbolId::Invalid)
        {
            const auto text = resolveTypeSymbol(JAVA_LANG_STRING, unitId);
            const TypeId enumType = addType(DeclaredType{.declaration = owner});
            const TypeId array = addType(ArrayType{.component = enumType});
            const TypeId stringType = text == SymbolId::Invalid ? TypeId::Invalid
                : addType(DeclaredType{.declaration = text});
            auto& names = queryScope(type.memberScope).methods;
            const auto method = [&](ustr name, TypeId returns)
            {
                const auto id = addSymbol(SymbolRecord{.name = name, .owner = owner,
                    .origin = querySymbol(owner).origin, .modifiers = {FlagType::Public, FlagType::Static},
                    .data = ExecutableSymbol{.returnType = returns}});
                names[name].push_back(ScopeEntry{.symbol = id});
                return id;
            };
            type.enumValuesMethod = method(u"values", array);
            type.enumValueOfMethod = method(u"valueOf", enumType);
            queryAsExecutableSymbol(type.enumValueOfMethod).parameters.push_back(addSymbol(SymbolRecord{
                .name = generated::ENUM_VALUE_OF_NAME, .owner = type.enumValueOfMethod,
                .data = VariableSymbol{.kind = VariableKind::Parameter, .type = stringType}
            }));

            const auto runtime = resolveTypeSymbol(JAVA_LANG_SYSTEM, unitId);
            if (runtime != SymbolId::Invalid)
                loadExternalMembers(runtime);
            const auto base = resolveTypeSymbol(JAVA_LANG_ENUM, unitId);
            if (base != SymbolId::Invalid)
                loadExternalMembers(base);
        }
        for (const auto& member : members)
        {
            if (const auto* method = dynamic_cast<const ast::MethodDecl*>(member.get()))
            {
                registerMethod(method, unitId, owner);
                continue;
            }
            if (const auto* constructor = dynamic_cast<const ast::ConstructorDecl*>(member.get()))
            {
                registerMethod(constructor, unitId, owner);
                continue;
            }
            if (const auto* initializer = dynamic_cast<const ast::InitializerDecl*>(member.get()))
            {
                registerMethod(initializer, unitId, owner);
                continue;
            }

            if (const auto* nested = dynamic_cast<const ast::TypeDecl*>(member.get()))
            {
                readTypeMethods(nested->members, result.declarations.at(nested), unitId);
            }
        }
    }

    void SemanticAnalyzer::readConstantFields(SourceUnitId unitId)
    {
        const SourceUnit& unit = querySourceUnit(unitId);
        const auto readMembers = [&](auto&& self, const ast::TypeDecl& declaration) -> void
        {
            for (const auto& member : declaration.members)
            {
                if (const auto* field = dynamic_cast<const ast::FieldDecl*>(member.get()))
                {
                    for (const auto& declarator : field->declarators)
                    {
                        evalConstantVariable(result.declarations.at(&declarator));
                    }

                    continue;
                }
                if (const auto* nested = dynamic_cast<const ast::TypeDecl*>(member.get()))
                {
                    self(self, *nested);
                }
            }
        };

        for (const auto& declaration : unit.tree->decls)
        {
            if (const auto* type = dynamic_cast<const ast::TypeDecl*>(declaration.get()))
            {
                readMembers(readMembers, *type);
            }
        }
    }

    void SemanticAnalyzer::prepareStringBuilders()
    {
        for (const auto& [module, origin] : stringConcatUnits)
        {
            const auto builder = resolveTypeSymbol(u"java.lang.StringBuilder", origin);
            if (builder == SymbolId::Invalid)
            {
                noticeError(SemanticErrorKind::UnresolvedName, origin, std::nullopt, {}, {},
                    std::nullopt, u"java.lang.StringBuilder");
                continue;
            }
            ensureConstructors(builder);
            const auto string = resolveTypeSymbol(JAVA_LANG_STRING, origin);
            if (string != SymbolId::Invalid)
                loadExternalMembers(string);
            result.stringBuilders.emplace(module, builder);
        }
    }

    SemanticResult SemanticAnalyzer::analyze(std::function<void(SemanticError& error, SemanticResult& result)>* errorCallback)
    {
        result = {};
        parameterDefaults.clear();
        methodsWithDefaults.clear();
        sourceTypesByBinaryName.clear();
        stringConcatUnits.clear();
        externalTypes.clear();
        startedTypeHeaders.clear();
        loadedExternalMembers.clear();
        namedModules.clear();
        resolvedModules.clear();
        moduleArchives.clear();
        modulePackages.clear();
        expressionCaptures.clear();
        activeCaptureConversions.clear();
        constantVariableVisits.clear();
        anonymousClassErrors.clear();
        typeAnnotationSites.clear();
        writtenTypeArguments.clear();
        catchRethrows.clear();
        statementCompletion.clear();
        reachableBreaks.clear();
        reachableContinues.clear();
        voidTypeId = booleanTypeId = charTypeId = byteTypeId = shortTypeId = TypeId::Invalid;
        intTypeId = longTypeId = floatTypeId = doubleTypeId = TypeId::Invalid;

        std::size_t reportedErrors = 0;
        const auto reportErrors = [&]
        {
            if (errorCallback != nullptr)
            {
                while (reportedErrors < result.errors.size())
                {
                    (*errorCallback)(result.errors[reportedErrors++], result);
                }
            }
        };

        readSourceUnits();
        readModuleDirectives();
        checkSplitPackages();
        reportErrors();

        for (const auto& [unitId, unit] : result.sourceUnits)
        {
            readTopLevelTypes(unitId);
            reportErrors();
        }
        for (const auto& [unitId, unit] : result.sourceUnits)
        {
            readImports(unitId);
            reportErrors();
        }
        for (const auto& [unitId, unit] : result.sourceUnits)
        {
            readTypeHeaders(unitId);
            reportErrors();
        }

        std::unordered_map<SymbolId, DfsState> visits;
        for (const auto& [unitId, unit] : result.sourceUnits)
        {
            scanTypeHierarchy(unitId, visits);
            reportErrors();
        }
        checkSealedHierarchy();
        reportErrors();

        for (const auto& [unitId, unit] : result.sourceUnits)
        {
            readFields(unitId);
            reportErrors();
        }
        for (const auto& [unitId, unit] : result.sourceUnits)
        {
            readMethods(unitId);
            reportErrors();
        }
        checkModuleServices();
        reportErrors();
        for (const auto& [unitId, unit] : result.sourceUnits)
        {
            validateStaticImports(unitId);
            reportErrors();
        }

        for (const auto& [unitId, unit] : result.sourceUnits)
        {
            readConstantFields(unitId);
            reportErrors();
        }
        for (const auto& [unitId, unit] : result.sourceUnits)
        {
            analyzeBodies(unitId);
            reportErrors();
        }
        analyzeDefaultParameters();
        reportErrors();
        for (const auto& [unitId, unit] : result.sourceUnits)
        {
            checkDefiniteAssignment(unitId);
            reportErrors();
        }
        std::vector<SymbolId> aliases;
        for (const auto& [id, symbol] : result.symbols)
        {
            if (std::holds_alternative<TypeAliasSymbol>(symbol.data))
            {
                const auto& origin = std::get<SourceDeclaration>(symbol.origin);
                const auto current = result.declarations.find(origin.node);
                if (current == result.declarations.end() || current->second != id)
                    continue;
                aliases.push_back(id);
            }
        }
        std::ranges::sort(aliases);
        for (const SymbolId alias : aliases)
            resolveTypeAlias(alias);
        reportErrors();
        if (result.errors.empty())
        {
            if (!result.functionalTargets.empty() || std::ranges::any_of(result.expressions, [](const auto& entry)
            {
                return dynamic_cast<const ast::ArrayInitializerExpr*>(entry.first) != nullptr;
            }))
            {
                const auto object = resolveTypeSymbol(JAVA_LANG_OBJECT, SourceUnitId::Invalid);
                if (object != SymbolId::Invalid)
                    ensureConstructors(object);
            }
            prepareStringBuilders();
        }
        checkTypeAnnotations();
        checkWrittenTypeArguments();

        reportErrors();

        return smove(result);
    }
} // javac
