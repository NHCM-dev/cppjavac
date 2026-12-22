//
// Created by NHCM on 2026/11/23.
//

#ifndef JAVACOMPILER_STATEMENTS_H
#define JAVACOMPILER_STATEMENTS_H
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "ASTDef.h"

namespace javac::ast
{
    // An empty statement: ;
    struct EmptyStatement : Statement {};

    // A block containing statements in source order: { ... }.
    struct BlockStatement : Statement
    {
        std::vector<uptr<Statement>> statements; // Statements in execution/source order.
    };

    // Lowered constructor step. The owning class keeps the shared initializer block.
    struct InstanceInitStatement : Statement
    {
        const BlockStatement* body = nullptr;
    };

    // Wrap a local variable or local type declaration as a statement.
    struct DeclStatement : Statement
    {
        uptr<Decl> declaration; // Local declaration wrapped by this statement.
    };

    // An expression used as a statement: foo(); or x++;
    struct ExprStatement : Statement
    {
        uptr<Expr> expression; // Wrapped expression.
    };

    // Explicit constructor invocation: this(...) or super(...).
    struct ConstructorCallStatement : Statement
    {
        bool isSuper = false; // True for super(...); false for this(...).
        uptr<Expr> qualifier; // Enclosing instance in outer.super(...); null when unqualified.
        std::vector<TypeNode> typeArguments; // Explicit type arguments at this use site.
        std::vector<uptr<Expr>> arguments; // Arguments in source order.
    };

    // Return from a method or lambda: return [value];
    struct ReturnStatement : Statement
    {
        uptr<Expr> value; // Optional return expression; null for return;
    };

    // if (condition) thenBranch [else elseBranch].
    struct IfStatement : Statement
    {
        uptr<Expr> condition; // Condition expression.

        uptr<Statement> thenBranch; // Statement executed when condition is true.
        uptr<Statement> elseBranch; // Optional else statement; null when absent.
    };

    // while (condition) body.
    struct WhileStatement : Statement
    {
        uptr<Expr> condition; // Condition expression.
        uptr<Statement> body; // Body of this construct.
    };

    // do body while (condition);
    struct DoWhileStatement : Statement
    {
        uptr<Statement> body; // Body of this construct.
        uptr<Expr> condition; // Condition expression.
    };

    // for (initializers; condition; updates) body.
    struct ForStatement : Statement
    {
        opt<VariableDecl> initializerDecl; // Variable initializer; mutually exclusive with initializerExprs.
        std::vector<uptr<Expr>> initializerExprs; // Expression initializers; empty when initializerDecl is set.
        uptr<Expr> condition; // Loop condition; null means omitted, as in for (;;).
        std::vector<uptr<Expr>> updateExprs; // Expressions executed after each iteration.
        uptr<Statement> body; // Body of this construct.
    };

    // for (Type name : iterableExpr) body.
    struct EnhancedForStatement : Statement
    {
        VariableDecl variableDecl; // Iteration variable; must contain exactly one declarator.
        uptr<Expr> iterableExpr; // Array or Iterable expression being iterated.
        uptr<Statement> body; // Body of this construct.
    };

    // A labeled statement: label: statement.
    struct LabeledStatement : Statement
    {
        ustr label; // Target or declared label.
        uptr<Statement> statement; // Statement associated with the label.
    };

    // Labels reached through blocks and labels alone require no structured entry setup.
    template<class Visitor>
    void visitPlainLabels(const Statement& statement, const Visitor& visit)
    {
        if (const auto* block = dynamic_cast<const BlockStatement*>(&statement))
        {
            for (const auto& child : block->statements)
                visitPlainLabels(*child, visit);
        }
        else if (const auto* label = dynamic_cast<const LabeledStatement*>(&statement))
        {
            visit(*label);
            if (label->statement)
                visitPlainLabels(*label->statement, visit);
        }
    }

    // break; or break label;
    struct BreakStatement : Statement
    {
        opt<ustr> label; // Optional target label; absent for an unlabeled jump.
    };

    // continue; or continue label;
    struct ContinueStatement : Statement
    {
        opt<ustr> label; // Optional target label; absent for an unlabeled jump.
    };

    // Extension AllowGoto: goto label;
    struct GotoStatement : Statement
    {
        ustr label; // Target or declared label.
    };

    // assert condition [: message];
    struct AssertStatement : Statement
    {
        uptr<Expr> condition; // Condition expression.
        uptr<Expr> message; // Optional assertion message after :.
    };

    // synchronized (monitorExpr) { ... }.
    struct SynchronizedStatement : Statement
    {
        uptr<Expr> monitorExpr; // Object whose monitor is acquired.
        uptr<BlockStatement> body; // Body of this construct.
    };

    // One try resource; set either resourceDecl or referenceExpr.
    struct TryResource : ASTNode
    {
        opt<VariableDecl> resourceDecl; // New resource variable; absent when referenceExpr is set.
        uptr<Expr> referenceExpr; // Existing resource reference; null when resourceDecl is set.
    };

    // catch (A | B name) { ... }.
    struct CatchClause : ASTNode
    {
        std::vector<ModifierFlag> modifiers; // Keyword modifiers and annotations in source order.
        std::vector<TypeNode> exceptionTypes; // Caught types: A and B in catch (A | B e).
        ustr name; // Declared or referenced name.
        uptr<BlockStatement> body; // Body of this construct.
    };

    // try [(resources)] { ... } [catch ...] [finally ...].
    struct TryStatement : Statement
    {
        std::vector<TryResource> resources; // Try-with-resources entries in source order.
        uptr<BlockStatement> tryBlock; // Main try body.
        std::vector<CatchClause> catches; // Catch clauses in source order.
        uptr<BlockStatement> finallyBlock; // Optional finally body.
    };

    // Throw an exception: throw value;
    struct ThrowStatement : Statement
    {
        uptr<Expr> value; // Exception expression to throw.
    };

    // A case/default label, optionally with a pattern and when guard.
    struct SwitchLabel : ASTNode
    {
        std::vector<uptr<Expr>> caseExprs; // Case values, including NullExpr for case null.
        std::vector<uptr<Pattern>> patterns; // Case matching patterns.
        bool hasDefault = false; // True for default, including case null, default.
        uptr<Expr> guardExpr; // Optional condition after when.
    };

    // A colon statement group or an arrow rule; use only the matching body fields.
    struct SwitchCase : ASTNode
    {
        std::vector<SwitchLabel> labels; // Labels sharing this branch body.

        std::vector<uptr<Statement>> statements; // Colon-group body; empty for arrow rules.
        uptr<Expr> ruleExpr; // Expression after ->; null for colon groups and statement rules.
        uptr<Statement> ruleStatement; // Block or throw after ->; null for expression rules and colon groups.
    };

    // A switch used as a statement: switch (selectorExpr) { ... }.
    struct SwitchStatement : Statement
    {
        uptr<Expr> selectorExpr; // Expression inside switch (...).
        std::vector<SwitchCase> cases; // Switch branches in source order.
    };

    // Produce the value of a switch expression: yield value;
    struct YieldStatement : Statement
    {
        uptr<Expr> value; // Value produced by the enclosing switch expression.
    };

} // javac::ast

#endif //JAVACOMPILER_STATEMENTS_H
