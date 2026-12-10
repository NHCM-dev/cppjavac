//
// Created by NHCM on 2026/11/29.
//

#include "SemanticAnalyzer.h"

#include <stdexcept>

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
                const auto kind = queryAsTypeSymbol(declared->declaration).kind;
                const bool isInterface = kind == TypeDeclarationKind::Interface
                    || kind == TypeDeclarationKind::Annotation;
                if (isInterface == expectsInterface
                    && (expectsInterface || kind == TypeDeclarationKind::Class))
                {
                    return id;
                }
            }

            noticeError(SemanticErrorKind::InvalidSupertype, unitId, node.range, {symbolId}, {id});
            return TypeId::Invalid;
        };

        const auto addInterfaces = [&](const std::vector<ast::TypeNode>& interfaces)
        {
            for (const auto& node : interfaces)
            {
                const TypeId id = resolveSupertype(node, true);
                if (id != TypeId::Invalid)
                {
                    type.interfaces.push_back(id);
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
                    type.permittedSubtypes.push_back(declared->declaration);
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

    SemanticResult SemanticAnalyzer::analyze()
    {
        result = {};
        sourceTypesByBinaryName.clear();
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

        return result;
    }
} // javac
