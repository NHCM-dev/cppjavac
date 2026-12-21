#ifndef CPPJAVAC_LOWERINGWALKER_H
#define CPPJAVAC_LOWERINGWALKER_H

#include "main/ast/astdefs/Expressions.h"

namespace javac
{
    // Walks owned AST children. Individual passes override the nodes they rewrite.
    class LoweringWalker
    {
    protected:
        virtual ~LoweringWalker() = default;
        virtual void expression(uptr<ast::Expr>& expr);
        virtual void statement(ast::Statement* node);
        virtual void rewriteStatement(uptr<ast::Statement>& node);
        virtual void declaration(ast::Decl& node);
        virtual void arguments(const ast::ASTNode& call, std::vector<uptr<ast::Expr>>& args);
        virtual void parameters(const std::vector<uptr<ast::ParameterDecl>>& params);
        virtual void condition(uptr<ast::Expr>& expr);
        virtual void arrayIndex(uptr<ast::Expr>& expr);
        void switchCases(std::vector<ast::SwitchCase>& cases);

    public:
        void walk(ast::CompilationUnit& unit);
    };
}

#endif //CPPJAVAC_LOWERINGWALKER_H
