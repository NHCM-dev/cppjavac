//
// Created by NHCM on 2026/11/29.
//

#include "SemanticAnalyzer.h"

#include <utility>

namespace javac::semantic
{
    SourceUnitId SemanticAnalyzer::nextSourceUnitId()
    {
        return SourceUnitId{++sourceUnitIdCounter};
    }
    TypeId SemanticAnalyzer::nextTypeId()
    {
        return TypeId{++typeIdCounter};
    }
    ScopeId SemanticAnalyzer::nextScopeId()
    {
        return ScopeId{++scopeIdCounter};
    }
    SymbolId SemanticAnalyzer::nextSymbolId()
    {
        return SymbolId{++symbolIdCounter};
    }

    void SemanticAnalyzer::noticeError(
            SemanticErrorKind kind, SourceUnitId sourceUnitId,
            std::optional<SourceRange> range,
            const std::vector<SymbolId>& involvedSymbols,
            const std::vector<TypeId>& involvedTypes)
    {
        result.errors.emplace_back(kind, sourceUnitId, range, involvedSymbols, involvedTypes);
    }

    SourceUnitId SemanticAnalyzer::addSourceUnit(SourceUnit unit)
    {
        const auto id = nextSourceUnitId();
        sourceUnits().emplace(id, std::move(unit));
        return id;
    }

    SymbolId SemanticAnalyzer::addSymbol(SymbolRecord symbol)
    {
        const auto id = nextSymbolId();
        symbols().emplace(id, std::move(symbol));
        return id;
    }

    ScopeId SemanticAnalyzer::addScope(ScopeRecord scope)
    {
        const auto id = nextScopeId();
        scopes().emplace(id, std::move(scope));
        return id;
    }

    SourceUnit& SemanticAnalyzer::sourceUnit(SourceUnitId id)
    {
        return sourceUnits().at(id);
    }

    SymbolId SemanticAnalyzer::findPackage(const std::u16string& name) const
    {
        const auto entry = result.packages.find(name);
        return entry == result.packages.end() ? SymbolId::Invalid : entry->second;
    }

    ScopeRecord& SemanticAnalyzer::packageScope(SymbolId packageId)
    {
        const auto& package = std::get<PackageSymbol>(symbols().at(packageId).data);
        return scopes().at(package.memberScope);
    }

    void SemanticAnalyzer::addDeclaration(ScopeNames& names, const ast::ASTNode& declaration, SymbolRecord symbol)
    {
        auto& entries = names[symbol.name];
        const auto id = addSymbol(std::move(symbol));
        entries.push_back({id});
        declarations().emplace(&declaration, id);
    }

    SymbolTable& SemanticAnalyzer::symbols()
    {
        return result.symbols;
    }
    ScopeTable& SemanticAnalyzer::scopes()
    {
        return result.scopes;
    }
    TypeTable& SemanticAnalyzer::types()
    {
        return result.types;
    }
    std::unordered_map<SourceUnitId, SourceUnit>& SemanticAnalyzer::sourceUnits()
    {
        return result.sourceUnits;
    }
    std::unordered_map<std::u16string, SymbolId>& SemanticAnalyzer::packages()
    {
        return result.packages;
    }
    std::unordered_map<const ast::ASTNode*, SymbolId>& SemanticAnalyzer::declarations()
    {
        return result.declarations;
    }
}