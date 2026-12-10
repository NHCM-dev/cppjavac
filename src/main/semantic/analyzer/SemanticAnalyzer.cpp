//
// Created by NHCM on 2026/11/29.
//

#include "SemanticAnalyzer.h"

#include <span>
#include <stdexcept>

namespace javac::semantic
{
    SemanticAnalyzer::SemanticAnalyzer(
        const std::map<Path, ast::ParserResult>& parserResults,
        const std::vector<Path>& classPaths
        )
    : parserResults(parserResults), classPaths(classPaths)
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

    void SemanticAnalyzer::readImports(SourceUnitId sourceUnitId)
    {
        SourceUnit& sourceUnit = querySourceUnit(sourceUnitId);
        for (const auto& importDecl : sourceUnit.tree->importDecls)
        {
            SymbolId target = SymbolId::Invalid;
            switch (importDecl.importType)
            {
                case ast::ImportType::Type:
                    target = findTypeByCanonicalName(importDecl.name);
                    break;
                case ast::ImportType::TypeOnDemand:
                    target = findPackage(importDecl.name);
                    if (target == SymbolId::Invalid)
                    {
                        target = findTypeByCanonicalName(importDecl.name);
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

    SemanticResult SemanticAnalyzer::analyze()
    {
        result = {};

        readSourceUnits();

        for (const auto& [unitId, unit] : result.sourceUnits)
        {
            readTopLevelTypes(unitId);
        }
        for (const auto& [unitId, unit] : result.sourceUnits)
        {
            readImports(unitId);
        }

        return result;
    }
} // javac
