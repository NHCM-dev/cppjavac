#include "LoweringWalker.h"

#include "main/ast/astdefs/ASTVisitor.h"

namespace javac
{
    void LoweringWalker::walk(ast::CompilationUnit& unit)
    {
        for (auto& node : unit.decls)
            declaration(*node);
    }

    void LoweringWalker::arguments(const ast::ASTNode&, std::vector<uptr<ast::Expr>>& args)
    {
        for (auto& arg : args)
            expression(arg);
    }

    void LoweringWalker::parameters(const std::vector<uptr<ast::ParameterDecl>>& params)
    {
        for (const auto& parameter : params)
            expression(parameter->defaultValue);
    }

    void LoweringWalker::condition(uptr<ast::Expr>& expr)
    {
        expression(expr);
    }

    void LoweringWalker::arrayIndex(uptr<ast::Expr>& expr)
    {
        expression(expr);
    }

    void LoweringWalker::rewriteStatement(uptr<ast::Statement>& node)
    {
        statement(node.get());
    }

    void LoweringWalker::switchCases(std::vector<ast::SwitchCase>& cases)
    {
        for (auto& arm : cases)
        {
            for (auto& label : arm.labels)
            {
                for (auto& value : label.caseExprs)
                    expression(value);
                if (label.guardExpr)
                    condition(label.guardExpr);
            }
            expression(arm.ruleExpr);
            rewriteStatement(arm.ruleStatement);
            for (auto& child : arm.statements)
                rewriteStatement(child);
        }
    }

    void LoweringWalker::expression(uptr<ast::Expr>& expr)
    {
        if (!expr)
            return;
        ast::visitExpr(*expr, [this]<class T>(T& node)
        {
            if constexpr (std::is_same_v<ast::ConversionExpr, T>)
            {
                expression(node.value);
            } else if constexpr (std::is_same_v<ast::CallExpr, T>)
            {
                expression(node.callee);
                arguments(node, node.arguments);
            } else if constexpr (std::is_same_v<ast::UpdateExpr, T>)
            {
                expression(node.target);
                expression(node.value);
            } else if constexpr (std::is_same_v<ast::ParenExpr, T>)
            {
                expression(node.expression);
            } else if constexpr (std::is_base_of_v<ast::BinaryExpr, T>)
            {
                expression(node.left);
                expression(node.right);
            } else if constexpr (std::is_same_v<ast::MemberAccessExpr, T>)
            {
                expression(node.receiver);
            } else if constexpr (std::is_same_v<ast::ArrayAccessExpr, T>)
            {
                expression(node.arrayExpr);
                arrayIndex(node.indexExpr);
            } else if constexpr (std::is_same_v<ast::ConditionalExpr, T>)
            {
                condition(node.condition);
                expression(node.whenTrue);
                expression(node.whenFalse);
            } else if constexpr (std::is_same_v<ast::NewExpr, T>)
            {
                expression(node.qualifier);
                arguments(node, node.arguments);
                if (node.members)
                    for (auto& member : *node.members)
                        declaration(*member);
            } else if constexpr (std::is_same_v<ast::NewArrayExpr, T>)
            {
                for (auto& dimension : node.dimensions)
                    if (dimension.sizeExpr)
                        arrayIndex(dimension.sizeExpr);
                if (node.initializer)
                    for (auto& element : node.initializer->elements)
                        expression(element);
            } else if constexpr (std::is_same_v<ast::ArrayInitializerExpr, T>)
            {
                for (auto& element : node.elements)
                    expression(element);
            } else if constexpr (std::is_same_v<ast::CastExpr, T>)
            {
                expression(node.value);
            } else if constexpr (std::is_same_v<ast::InstanceOfExpr, T>)
            {
                expression(node.value);
            } else if constexpr (std::is_same_v<ast::UnaryExpr, T>)
            {
                expression(node.operand);
            } else if constexpr (std::is_same_v<ast::IncDecExpr, T>)
            {
                expression(node.operand);
            } else if constexpr (std::is_same_v<ast::LambdaExpr, T>)
            {
                parameters(node.parameters);
                expression(node.exprBody);
                statement(node.blockBody.get());
            } else if constexpr (std::is_same_v<ast::MethodRefExpr, T>)
            {
                expression(node.exprQualifier);
            } else if constexpr (std::is_same_v<ast::SwitchExpr, T>)
            {
                expression(node.selectorExpr);
                switchCases(node.cases);
            }
        });
    }

    void LoweringWalker::statement(ast::Statement* node)
    {
        if (!node)
            return;
        ast::visitStatement(*node, [this]<class T>(T& node)
        {
            if constexpr (std::is_same_v<ast::BlockStatement, T>)
            {
                for (auto& child : node.statements)
                    rewriteStatement(child);
            } else if constexpr (std::is_same_v<ast::DeclStatement, T>)
            {
                declaration(*node.declaration);
            } else if constexpr (std::is_same_v<ast::ExprStatement, T>)
            {
                expression(node.expression);
            } else if constexpr (std::is_same_v<ast::ConstructorCallStatement, T>)
            {
                expression(node.qualifier);
                arguments(node, node.arguments);
            } else if constexpr (std::is_same_v<ast::ReturnStatement, T>)
            {
                expression(node.value);
            } else if constexpr (std::is_same_v<ast::YieldStatement, T>)
            {
                expression(node.value);
            } else if constexpr (std::is_same_v<ast::IfStatement, T>)
            {
                condition(node.condition);
                rewriteStatement(node.thenBranch);
                rewriteStatement(node.elseBranch);
            } else if constexpr (std::is_same_v<ast::WhileStatement, T>)
            {
                condition(node.condition);
                rewriteStatement(node.body);
            } else if constexpr (std::is_same_v<ast::DoWhileStatement, T>)
            {
                rewriteStatement(node.body);
                condition(node.condition);
            } else if constexpr (std::is_same_v<ast::ForStatement, T>)
            {
                if (node.initializerDecl)
                    declaration(*node.initializerDecl);
                for (auto& expr : node.initializerExprs)
                    expression(expr);
                if (node.condition)
                    condition(node.condition);
                for (auto& expr : node.updateExprs)
                    expression(expr);
                rewriteStatement(node.body);
            } else if constexpr (std::is_same_v<ast::EnhancedForStatement, T>)
            {
                expression(node.iterableExpr);
                rewriteStatement(node.body);
            } else if constexpr (std::is_same_v<ast::LabeledStatement, T>)
            {
                rewriteStatement(node.statement);
            } else if constexpr (std::is_same_v<ast::SwitchStatement, T>)
            {
                expression(node.selectorExpr);
                switchCases(node.cases);
            } else if constexpr (std::is_same_v<ast::TryStatement, T>)
            {
                for (auto& resource : node.resources)
                {
                    if (resource.resourceDecl)
                        declaration(*resource.resourceDecl);
                    expression(resource.referenceExpr);
                }
                statement(node.tryBlock.get());
                for (auto& handler : node.catches)
                    statement(handler.body.get());
                statement(node.finallyBlock.get());
            } else if constexpr (std::is_same_v<ast::ThrowStatement, T>)
            {
                expression(node.value);
            } else if constexpr (std::is_same_v<ast::SynchronizedStatement, T>)
            {
                expression(node.monitorExpr);
                statement(node.body.get());
            } else if constexpr (std::is_same_v<ast::AssertStatement, T>)
            {
                condition(node.condition);
                expression(node.message);
            }
        });
    }

    void LoweringWalker::declaration(ast::Decl& node)
    {
        if (auto* variable = dynamic_cast<ast::VariableDecl*>(&node))
        {
            for (auto& declarator : variable->declarators)
            {
                expression(declarator.initializer);
            }
        } else if (auto* method = dynamic_cast<ast::MethodDecl*>(&node))
        {
            parameters(method->parameters);
            statement(method->body.get());
        } else if (auto* constructor = dynamic_cast<ast::ConstructorDecl*>(&node))
        {
            parameters(constructor->parameters);
            statement(constructor->body.get());
        } else if (auto* initializer = dynamic_cast<ast::InitializerDecl*>(&node))
        {
            statement(initializer->body.get());
        } else if (auto* constant = dynamic_cast<ast::EnumConstantDecl*>(&node))
        {
            arguments(*constant, constant->constructorArgs);
            if (constant->members)
                for (auto& member : *constant->members)
                    declaration(*member);
        } else if (auto* type = dynamic_cast<ast::TypeDecl*>(&node))
        {
            if (auto* enumType = dynamic_cast<ast::EnumDecl*>(type))
                for (auto& constant : enumType->constants)
                    declaration(constant);
            for (auto& member : type->members)
                declaration(*member);
        }
    }
}
