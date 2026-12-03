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

    std::vector<SourceUnitId> SemanticAnalyzer::readSourceUnits()
    {
        std::vector<SourceUnitId> unitIds;
        unitIds.reserve(parserResults.size());
        for (const auto& entry : parserResults)
        {
            SourceUnit sourceUnit{
                .file = entry.first,
                .tree = &entry.second.compilationUnit
            };
            const auto unitId = addSourceUnit(smove(sourceUnit));
            readPackages(unitId);
            auto& unit = this->sourceUnit(unitId);
            const auto& package = std::get<PackageSymbol>(querySymbol(unit.package).data);
            unit.scope = addScope(ScopeRecord{.kind = ScopeKind::CompilationUnit, .parent = package.memberScope});
            result.introducedScopes.emplace(unit.tree, unit.scope);
            unitIds.push_back(unitId);
        }
        return unitIds;
    }

    void SemanticAnalyzer::readPackages(SourceUnitId sourceUnitId)
    {
        SourceUnit& unit = sourceUnit(sourceUnitId);
        const auto& declaration = unit.tree->packageDecl;

        ustr packageName;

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
            .origin = SourceDeclaration{.unit = sourceUnitId, .node = declaration ? &*declaration : nullptr},
            .data = PackageSymbol{.qualifiedName = packageName, .memberScope = scopeId}
        });
        packageScope(unit.package).owner = unit.package;
        packages().emplace(packageName, unit.package);
    }

    void SemanticAnalyzer::readTopLevelTypes(SourceUnitId unitId)
    {
        const auto& unit = sourceUnit(unitId);
        for (const auto& declaration : unit.tree->decls)
        {
            if (const auto* type = dynamic_cast<const ast::TypeDecl*>(declaration.get()))
            {
                declareTypeInSource(*type, unitId, unit.package, unit.scope);
            }
        }
    }

    SymbolId SemanticAnalyzer::declareTypeInSource(const ast::TypeDecl& declaration, SourceUnitId unitId,
        SymbolId owner, ScopeId parentScope)
    {
        TypeSymbol type;
        std::span<const ast::GenericParameter> parameters;

        if (const auto* classDecl = dynamic_cast<const ast::ClassDecl*>(&declaration))
        {
            type.kind = TypeDeclarationKind::Class;
            parameters = classDecl->typeParameters;
        }
        else if (const auto* interfaceDecl = dynamic_cast<const ast::InterfaceDecl*>(&declaration))
        {
            type.kind = TypeDeclarationKind::Interface;
            parameters = interfaceDecl->typeParameters;
        }
        else if (dynamic_cast<const ast::AnnotationDecl*>(&declaration))
        {
            type.kind = TypeDeclarationKind::Annotation;
        }
        else if (dynamic_cast<const ast::EnumDecl*>(&declaration))
        {
            type.kind = TypeDeclarationKind::Enum;
        }
        else if (const auto* recordDecl = dynamic_cast<const ast::RecordDecl*>(&declaration))
        {
            type.kind = TypeDeclarationKind::Record;
            parameters = recordDecl->typeParameters;
        }

        const auto& package = std::get<PackageSymbol>(querySymbol(owner).data);
        ScopeNames& names = queryScope(package.memberScope).types;

        if (package.qualifiedName.empty())
        {
            type.canonicalName = declaration.name;
        } else
        {
            type.canonicalName = package.qualifiedName + u"." + declaration.name;
        }

        type.binaryName = type.canonicalName;

        ScopeId typeScope = addScope(ScopeRecord{.kind = ScopeKind::Type, .parent = parentScope});
        type.memberScope = typeScope;

        SymbolRecord symbol{
            .name = declaration.name,
            .owner = owner,
            .origin = SourceDeclaration{.unit = unitId, .node = &declaration},
            .data = smove(type)
        };

        for (const auto& modifier : declaration.modifiers)
        {
            if (modifier.flagType)
            {
                symbol.modifiers.push_back(*modifier.flagType);
            }
        }

        const auto typeId = addDeclaration(names, declaration, smove(symbol));
        queryScope(typeScope).owner = typeId;
        result.introducedScopes.emplace(&declaration, typeScope);

        const auto& entries = names.at(declaration.name);
        if (entries.size() > 1)
        {
            std::vector<SymbolId> conflicts;
            conflicts.reserve(entries.size());
            for (const auto& entry : entries)
            {
                conflicts.push_back(entry.symbol);
            }
            noticeError(SemanticErrorKind::DuplicateDeclaration, unitId, declaration.range, conflicts);
        }

        auto& declaredType = std::get<TypeSymbol>(querySymbol(typeId).data);
        auto& typeNames = queryScope(typeScope).types;
        for (const auto& parameter : parameters)
        {
            const auto parameterId = addDeclaration(typeNames, parameter, SymbolRecord{
                .name = parameter.name,
                .owner = typeId,
                .origin = SourceDeclaration{.unit = unitId, .node = &parameter},
                .data = TypeParameterSymbol{}
            });
            declaredType.typeParameters.push_back(parameterId);
        }

        // TODO: Resolve generic bounds, superclass, interfaces and permitted types.
        // TODO: Register constructors, enum constants and record components.
        return typeId;
    }

    SemanticResult SemanticAnalyzer::analyze()
    {
        result = {};

        for (const auto unitId : readSourceUnits())
        {
            readTopLevelTypes(unitId);
        }

        return result;
    }
} // javac
