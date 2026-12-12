//
// Created by NHCM on 2026/11/29.
//

#include "SemanticAnalyzer.h"

#include <functional>
#include <stdexcept>
#include <unordered_set>

namespace javac::semantic
{
    SemanticAnalyzer::SemanticAnalyzer(
        const std::map<Path, ast::ParserResult>& parserResults,
        const std::vector<Path>& classPaths
        )
    : parserResults(parserResults), classpathReader(classPaths)
    {
        for (const auto& entry : parserResults)
        {
            if (!entry.second.errors.empty())
            {
                throw std::invalid_argument("Compilation unit of file \"" + entry.first.string() + "\" contains invalid AST tree");
            }
        }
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
            const auto unitId = addSourceUnit(smove(sourceUnit));

            readPackages(unitId);

            SourceUnit& unit = this->querySourceUnit(unitId);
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
        });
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
                        noticeError(SemanticErrorKind::UnresolvedName, sourceUnitId, importDecl.range);
                    }
                    else if (!isTypeAccessible(target, sourceUnitId, ScopeId::Invalid))
                    {
                        noticeError(SemanticErrorKind::InaccessibleSymbol, sourceUnitId, importDecl.range, {target});
                        target = SymbolId::Invalid;
                    }
                    else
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
                    target = findPackage(importDecl.name);
                    if (target == SymbolId::Invalid)
                    {
                        target = resolveTypeSymbol(importDecl.name, sourceUnitId);
                    }
                    break;
                case ast::ImportType::Static:
                case ast::ImportType::StaticOnDemand:
                case ast::ImportType::Module:
                    //TODO: implement these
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
                    }
                    else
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
                    }
                    else
                    {
                        type.permittedSubtypes.push_back(declared->declaration);
                    }
                }
                else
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
            }
            addInterfaces(classNode->interfaces);
            addPermitted(classNode->permittedTypes);
        }
        else if (const auto* interfaceNode = dynamic_cast<const ast::InterfaceDecl*>(&declaration))
        {
            resolveBounds(interfaceNode->typeParameters);
            addInterfaces(interfaceNode->superInterfaces);
            addPermitted(interfaceNode->permittedTypes);
        }
        else if (const auto* enumNode = dynamic_cast<const ast::EnumDecl*>(&declaration))
        {
            addInterfaces(enumNode->interfaces);
        }
        else if (const auto* recordNode = dynamic_cast<const ast::RecordDecl*>(&declaration))
        {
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
                    const bool sameLocation = module == SymbolId::Invalid
                        ? packageOf(id) == packageOf(child)
                        : childSource && querySourceUnit(childSource->unit).module == module;
                    if (!sameLocation || children == directChildren.end()
                        || !jcutils::contains(children->second, child))
                    {
                        noticeError(SemanticErrorKind::InvalidPermittedSubtype, source->unit,
                            source->node->range, {id, child});
                    }
                }
            }
            else if (!external || !external->permittedBinaryNames)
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
                const bool permitted = external
                    ? jcutils::contains(*external->permittedBinaryNames, childType.binaryName)
                    : jcutils::contains(type->permittedSubtypes, child);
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
        const SourceUnit& unit = querySourceUnit(unitId);
        const auto readMembers = [&](auto&& self, const ast::TypeDecl& declaration) -> void
        {
            const SymbolId owner = result.declarations.at(&declaration);
            for (const auto& member : declaration.members)
            {
                if (const auto* field = dynamic_cast<const ast::FieldDecl*>(member.get()))
                {
                    registerField(field, unitId, owner);
                }
                else if (const auto* nested = dynamic_cast<const ast::TypeDecl*>(member.get()))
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

    void SemanticAnalyzer::readMethods(SourceUnitId unitId)
    {
        const SourceUnit& unit = querySourceUnit(unitId);
        const auto readMembers = [&](auto&& self, const ast::TypeDecl& declaration) -> void
        {
            const SymbolId owner = result.declarations.at(&declaration);
            for (const auto& member : declaration.members)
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

    void SemanticAnalyzer::readConstantFields(SourceUnitId unitId)
    {
        const SourceUnit& unit = querySourceUnit(unitId);
        const auto readMembers = [&](auto&& self, const ast::TypeDecl& declaration) -> void
        {
            const SymbolId owner = result.declarations.at(&declaration);
            const ScopeId memberScope = queryAsTypeSymbol(owner).memberScope;
            for (const auto& member : declaration.members)
            {
                if (const auto* field = dynamic_cast<const ast::FieldDecl*>(member.get()))
                {
                    for (const auto& declarator : field->declarators)
                    {
                        if (!declarator.dimensions.empty() || declarator.initializer == nullptr)
                        {
                            continue;
                        }

                        const SymbolId symbolId = result.declarations.at(&declarator);
                        const std::vector<FlagType>& modifiers = querySymbol(symbolId).modifiers;
                        if (!jcutils::contains(modifiers, FlagType::Final))
                        {
                            continue;
                        }

                        const TypeId fieldType = queryAsVariableSymbol(symbolId).type;
                        if (fieldType == TypeId::Invalid)
                        {
                            continue;
                        }

                        const PrimitiveType* primitive = std::get_if<PrimitiveType>(&queryType(fieldType));
                        const opt<PrimitiveType> target = primitive ? opt{*primitive} : std::nullopt;

                        if (!target && !isType(fieldType, STRING))
                        {
                            continue;
                        }

                        opt<ConstantValue> constantValue = evalConstantValue(declarator.initializer.get(), unitId, memberScope);
                        if (!constantValue)
                        {
                            continue;
                        }
                        if (target)
                        {
                            opt<ConstantValue> newVal = implicitPrimitiveConvert(*constantValue, *target);
                            if (!newVal)
                            {
                                continue;
                            }
                            constantValue = std::move(newVal);
                        }
                        else if (!std::holds_alternative<ustr>(*constantValue))
                        {
                            continue;
                        }

                        queryAsVariableSymbol(symbolId).constantValue = std::move(constantValue);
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

    SemanticResult SemanticAnalyzer::analyze()
    {
        result = {};
        sourceTypesByBinaryName.clear();
        externalTypes.clear();
        startedTypeHeaders.clear();
        voidTypeId = booleanTypeId = charTypeId = byteTypeId = shortTypeId = TypeId::Invalid;
        intTypeId = longTypeId = floatTypeId = doubleTypeId = TypeId::Invalid;

        readSourceUnits();

        for (const auto& [unitId, unit] : result.sourceUnits)
        {
            readTopLevelTypes(unitId);
        }
        for (const auto& [unitId, unit] : result.sourceUnits)
        {
            readImports(unitId);
        }
        for (const auto& [unitId, unit] : result.sourceUnits)
        {
            readTypeHeaders(unitId);
        }

        std::unordered_map<SymbolId, DfsState> visits;
        for (const auto& [unitId, unit] : result.sourceUnits)
        {
            scanTypeHierarchy(unitId, visits);
        }
        checkSealedHierarchy();

        for (const auto& [unitId, unit] : result.sourceUnits)
        {
            readFields(unitId);
        }
        for (const auto& [unitId, unit] : result.sourceUnits)
        {
            readMethods(unitId);
        }

        for (const auto& [unitId, unit] : result.sourceUnits)
        {
            readConstantFields(unitId);
        }

        return result;
    }
} // javac
