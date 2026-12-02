//
// Created by NHCM on 2026/11/29.
//

#include "SemanticAnalyzer.h"

#include <utility>

namespace javac::semantic
{
    SemanticAnalyzer::SemanticAnalyzer(const std::map<Path, ast::ParserResult>& parserResults)
    : parserResults(parserResults)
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
        for (const auto& entry : parserResults)
        {
            SourceUnit sourceUnit{
                .file = entry.first,
                .tree = &entry.second.compilationUnit
            };
            readPackages(addSourceUnit(std::move(sourceUnit)));
        }
    }

    void SemanticAnalyzer::readPackages(SourceUnitId sourceUnitId)
    {
        SourceUnit& unit = sourceUnit(sourceUnitId);
        const auto& declaration = unit.tree->packageDecl;

        std::u16string packageName;

        if (declaration)
        {
            packageName = declaration->name;
        }

        unit.package = findPackage(packageName);
        if (unit.package != SymbolId::Invalid)
        {
            return;
        }

        const auto scopeId = addScope(ScopeRecord{.kind = ScopeKind::Package});
        unit.package = addSymbol(SymbolRecord{
            .name = packageName,
            .origin = SourceDeclaration{.unit = sourceUnitId, .node = &*declaration},
            .data = PackageSymbol{.qualifiedName = packageName, .memberScope = scopeId}
        });
        packageScope(unit.package).owner = unit.package;
        packages().emplace(packageName, unit.package);
    }

    void SemanticAnalyzer::readTopLevelTypes(SourceUnitId sourceUnitId)
    {
        const auto& unit = sourceUnit(sourceUnitId);
        const auto packageId = unit.package;
        auto& names = packageScope(packageId).types;

        for (const auto& decl : unit.tree->decls)
        {
            if (const auto* typeDecl = dynamic_cast<const ast::TypeDecl*>(decl.get()))
            {
                const auto* isClassDecl = dynamic_cast<const ast::ClassDecl*>(typeDecl);
                const auto* isInterfaceDecl = dynamic_cast<const ast::InterfaceDecl*>(typeDecl);
                const auto* isAnnotationDecl = dynamic_cast<const ast::AnnotationDecl*>(typeDecl);
                const auto* isEnumDecl = dynamic_cast<const ast::EnumDecl*>(typeDecl);
                const auto* isRecordDecl = dynamic_cast<const ast::RecordDecl*>(typeDecl);

                TypeSymbol typeSymbol;

                //TODO: readTypeSymbol
                TypeDeclarationKind kind = TypeDeclarationKind::Class;
                if (isClassDecl)
                {
                    kind = TypeDeclarationKind::Class;
                } else if (isInterfaceDecl)
                {
                    kind = TypeDeclarationKind::Interface;
                } else if (isAnnotationDecl)
                {
                    kind = TypeDeclarationKind::Annotation;
                } else if (isEnumDecl)
                {
                    kind = TypeDeclarationKind::Enum;
                } else if (isRecordDecl)
                {
                    kind = TypeDeclarationKind::Record;
                }

                typeSymbol.kind = kind;

                SymbolRecord typeSymbolRecord = {
                    .name = typeDecl->name,
                    .owner = packageId,
                    .data = typeSymbol
                };

                addDeclaration(names, *typeDecl, std::move(typeSymbolRecord));
            }
        }
    }

    SemanticResult SemanticAnalyzer::analyze()
    {
        result = {};

        readSourceUnits();

        return result;
    }
} // javac