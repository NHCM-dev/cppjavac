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
            opt<SourceRange> range,
            const std::vector<SymbolId>& involvedSymbols,
            const std::vector<TypeId>& involvedTypes)
    {
        result.errors.emplace_back(kind, sourceUnitId, range, involvedSymbols, involvedTypes);
    }

    SourceUnitId SemanticAnalyzer::addSourceUnit(SourceUnit unit)
    {
        const auto id = nextSourceUnitId();
        sourceUnits().emplace(id, smove(unit));
        return id;
    }

    SymbolId SemanticAnalyzer::addSymbol(SymbolRecord symbol)
    {
        const auto id = nextSymbolId();
        symbols().emplace(id, smove(symbol));
        return id;
    }

    ScopeId SemanticAnalyzer::addScope(ScopeRecord scope)
    {
        const auto id = nextScopeId();
        scopes().emplace(id, smove(scope));
        return id;
    }

    SourceUnit& SemanticAnalyzer::sourceUnit(SourceUnitId id)
    {
        return sourceUnits().at(id);
    }

    SymbolId SemanticAnalyzer::findPackage(const ustr& name) const
    {
        const auto entry = result.packages.find(name);
        return entry == result.packages.end() ? SymbolId::Invalid : entry->second;
    }

    ScopeRecord& SemanticAnalyzer::packageScope(SymbolId packageId)
    {
        const auto& package = std::get<PackageSymbol>(querySymbol(packageId).data);
        return queryScope(package.memberScope);
    }

    SymbolId SemanticAnalyzer::addDeclaration(ScopeNames& names, const ast::ASTNode& declaration, SymbolRecord symbol)
    {
        auto& entries = names[symbol.name];
        const auto id = addSymbol(smove(symbol));
        entries.push_back({id});
        declarations().emplace(&declaration, id);
        return id;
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

    SymbolRecord& SemanticAnalyzer::querySymbol(SymbolId id)
    {
        return symbols().at(id);
    }

    ScopeRecord& SemanticAnalyzer::queryScope(ScopeId id)
    {
        return scopes().at(id);
    }

    TypeRecord& SemanticAnalyzer::queryType(TypeId id)
    {
        return types().at(id);
    }

    std::unordered_map<SourceUnitId, SourceUnit>& SemanticAnalyzer::sourceUnits()
    {
        return result.sourceUnits;
    }
    std::unordered_map<ustr, SymbolId>& SemanticAnalyzer::packages()
    {
        return result.packages;
    }
    std::unordered_map<const ast::ASTNode*, SymbolId>& SemanticAnalyzer::declarations()
    {
        return result.declarations;
    }
}
