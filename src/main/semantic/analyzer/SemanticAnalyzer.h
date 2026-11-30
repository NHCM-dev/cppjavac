//
// Created by NHCM on 2026/11/29.
//

#ifndef CPPJAVAC_SEMANTICANALYZER_H
#define CPPJAVAC_SEMANTICANALYZER_H

#include "main/ast/astdefs/Declarations.h"
#include "main/ast/parser/Parser.h"
#include "main/semantic/semanticdefs/SemanticResult.h"

namespace javac::semantic
{
    class SemanticAnalyzer
    {
        const std::map<Path, ast::ParserResult>& parserResults;

        SemanticResult result = {};

        uint32_t sourceUnitIdCounter = 0;
        SourceUnitId nextSourceUnitId();
        uint32_t typeIdCounter = 0;
        TypeId nextTypeId();
        uint32_t scopeIdCounter = 0;
        ScopeId nextScopeId();
        uint32_t symbolIdCounter = 0;
        SymbolId nextSymbolId();

        // === Basic tools ===

        void noticeError(
            SemanticErrorKind kind, SourceUnitId sourceUnitId,
            std::optional<SourceRange> range = std::nullopt,
            const std::vector<SymbolId>& involvedSymbols = {},
            const std::vector<TypeId>& involvedTypes = {});

        SourceUnitId addSourceUnit(SourceUnit unit);
        SymbolId addSymbol(SymbolRecord symbol);
        ScopeId addScope(ScopeRecord scope);

        SourceUnit& sourceUnit(SourceUnitId id);
        // Return Invalid if this package has not been registered.
        [[nodiscard]]
        SymbolId findPackage(const std::u16string& name) const;
        ScopeRecord& packageScope(SymbolId packageId);
        void addDeclaration(ScopeNames& names, const ast::ASTNode& declaration, SymbolRecord symbol);

        SymbolTable& symbols();
        ScopeTable& scopes();
        TypeTable& types();
        std::unordered_map<SourceUnitId, SourceUnit>& sourceUnits();
        std::unordered_map<std::u16string, SymbolId>& packages();
        std::unordered_map<const ast::ASTNode*, SymbolId>& declarations();

        // ======



        void readSourceUnits();
        void readPackages(SourceUnitId sourceUnitId);
        void readTopLevelTypes(SourceUnitId sourceUnitId);



    public:
        SemanticAnalyzer(const std::map<Path, ast::ParserResult>& results);

        SemanticResult analyze();
    };
} // javac

#endif //CPPJAVAC_SEMANTICANALYZER_H
