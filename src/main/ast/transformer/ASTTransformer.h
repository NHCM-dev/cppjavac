//
// Created by NHCM on 2026/12/15.
//

#ifndef CPPJAVAC_ASTTRANSFORMER_H
#define CPPJAVAC_ASTTRANSFORMER_H
#include <map>
#include <set>

#include "main/ast/parser/Parser.h"
#include "main/bytecode/defs/ClassFileDef.h"
#include "main/core/def/Optimization.h"
#include "main/semantic/semanticdefs/SemanticResult.h"

namespace javac
{
    namespace transformer_detail
    {
        struct Owner
        {
            semantic::SymbolId type;
            semantic::SymbolId topLevel;
            semantic::SymbolId disabled = semantic::SymbolId::Invalid;
            uptr<ast::FieldDecl> field;
        };

        struct InlineBinding
        {
            const ast::Expr* clone;
            semantic::ExpressionInfo expression;
            opt<semantic::InvocationInfo> invocation;
            semantic::SymbolId reference = semantic::SymbolId::Invalid;
        };

        struct ClassTemplates
        {
            semantic::ScopeId scope;
            std::vector<uptr<ast::Decl>> fields;
        };

        struct ArrayShape
        {
            semantic::TypeId type;
            const ast::ArrayInitializerExpr* initializer;
            std::vector<opt<ArrayShape>> nested;
            bool hasNestedArrays = false;
        };

        struct Capture
        {
            semantic::SymbolId variable;
            semantic::SymbolId field = semantic::SymbolId::Invalid;
        };

        struct Class
        {
            ast::ClassDecl* node;
            semantic::SymbolId outer;
            semantic::SymbolId outerField = semantic::SymbolId::Invalid;
            std::vector<Capture> captures;
        };

        struct Constructor
        {
            semantic::SymbolId outer = semantic::SymbolId::Invalid;
            std::vector<semantic::SymbolId> captures;
        };

        struct Function
        {
            semantic::SymbolId implementation = semantic::SymbolId::Invalid;
            std::vector<uptr<ast::Expr>> captured;
            uptr<ast::Expr> instance;
            bool needsInstance = false;
        };

        struct Match
        {
            ustr value;
            jint branch;
        };
    }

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
        const std::set<JavacOptimization> optimizations;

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
        void inlineArrays(ast::ParserResult& parserResult);
        void lowerDefaultParameters();

    public:
        ASTTransformer(
            std::map<Path, ast::ParserResult> parserResults,
            semantic::SemanticResult  semanticResult,
            LangLevel targetLevel = LangLevel::Eight,
            std::set<JavacOptimization> optimizations = {});

        LoweringResult lower();
    };

} // javac

#endif //CPPJAVAC_ASTTRANSFORMER_H
