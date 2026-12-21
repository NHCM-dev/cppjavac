//
// Created by NHCM on 2026/12/15.
//

#ifndef CPPJAVAC_ASTTRANSFORMER_H
#define CPPJAVAC_ASTTRANSFORMER_H
#include <map>

#include "main/ast/parser/Parser.h"
#include "main/bytecode/defs/ClassFileDef.h"
#include "main/semantic/semanticdefs/SemanticResult.h"

namespace javac
{
    ast::CompilationUnit generateStrConcatClass();

    struct LoweringResult
    {
        std::map<Path, ast::ParserResult> parserResults;
        semantic::SemanticResult semanticResult;
        LangLevel targetLevel;
    };

    class ASTTransformer
    {
        std::map<Path, ast::ParserResult> parserResults;
        semantic::SemanticResult semantics;
        const LangLevel targetLevel;

        void materializeLocalClasses();
        void lowerEnclosingInstances();
        void lowerPrivateAccess();
        void lowerGenericBridges();
        void lowerLambdas();
        void insertImplicitConstructor(ast::ParserResult& parserResult);
        void insertImplicitSuper(ast::ParserResult& parserResult);
        void insertImplicitVarInit(ast::ParserResult& parserResult);

        void foldConstants(ast::ParserResult& parserResult);
        void castAndBoxNumbers(ast::ParserResult& parserResult);
        void promoteOperatorOperands(ast::ParserResult& parserResult);
        void stringConcat(ast::ParserResult& parserResult);
        void enhancedFor(ast::ParserResult& parserResult);
        void tryWithResources(ast::ParserResult& parserResult);
        void lowerSwitches(ast::ParserResult& parserResult);
        void lowerAssertions(ast::ParserResult& parserResult);
        void lowerEnums(ast::ParserResult& parserResult);

        void alterVarargs();
        void lowerDefaultParameters(ast::ParserResult& parserResult);

    public:
        ASTTransformer(
            std::map<Path, ast::ParserResult> parserResults,
            semantic::SemanticResult  semanticResult,
            LangLevel targetLevel = LangLevel::Eight);

        LoweringResult lower();
    };

} // javac

#endif //CPPJAVAC_ASTTRANSFORMER_H
