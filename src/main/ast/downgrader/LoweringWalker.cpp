#include "LoweringWalker.h"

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
        if (auto* conversion = dynamic_cast<ast::ConversionExpr*>(expr.get()))
        {
            expression(conversion->value);
        } else if (auto* call = dynamic_cast<ast::CallExpr*>(expr.get()))
        {
            expression(call->callee);
            arguments(*call, call->arguments);
        } else if (auto* update = dynamic_cast<ast::UpdateExpr*>(expr.get()))
        {
            expression(update->target);
            expression(update->value);
        } else if (auto* paren = dynamic_cast<ast::ParenExpr*>(expr.get()))
        {
            expression(paren->expression);
        } else if (auto* binary = dynamic_cast<ast::BinaryExpr*>(expr.get()))
        {
            expression(binary->left);
            expression(binary->right);
        } else if (auto* member = dynamic_cast<ast::MemberAccessExpr*>(expr.get()))
        {
            expression(member->receiver);
        } else if (auto* access = dynamic_cast<ast::ArrayAccessExpr*>(expr.get()))
        {
            expression(access->arrayExpr);
            arrayIndex(access->indexExpr);
        } else if (auto* conditional = dynamic_cast<ast::ConditionalExpr*>(expr.get()))
        {
            condition(conditional->condition);
            expression(conditional->whenTrue);
            expression(conditional->whenFalse);
        } else if (auto* creation = dynamic_cast<ast::NewExpr*>(expr.get()))
        {
            expression(creation->qualifier);
            arguments(*creation, creation->arguments);
            if (creation->members)
                for (auto& member : *creation->members)
                    declaration(*member);
        } else if (auto* array = dynamic_cast<ast::NewArrayExpr*>(expr.get()))
        {
            for (auto& dimension : array->dimensions)
                if (dimension.sizeExpr)
                    arrayIndex(dimension.sizeExpr);
            if (array->initializer)
                for (auto& element : array->initializer->elements)
                    expression(element);
        } else if (auto* initializer = dynamic_cast<ast::ArrayInitializerExpr*>(expr.get()))
        {
            for (auto& element : initializer->elements)
                expression(element);
        } else if (auto* cast = dynamic_cast<ast::CastExpr*>(expr.get()))
        {
            expression(cast->value);
        } else if (auto* instanceOf = dynamic_cast<ast::InstanceOfExpr*>(expr.get()))
        {
            expression(instanceOf->value);
        } else if (auto* unary = dynamic_cast<ast::UnaryExpr*>(expr.get()))
        {
            expression(unary->operand);
        } else if (auto* inc = dynamic_cast<ast::IncDecExpr*>(expr.get()))
        {
            expression(inc->operand);
        } else if (auto* lambda = dynamic_cast<ast::LambdaExpr*>(expr.get()))
        {
            parameters(lambda->parameters);
            expression(lambda->exprBody);
            statement(lambda->blockBody.get());
        } else if (auto* ref = dynamic_cast<ast::MethodRefExpr*>(expr.get()))
        {
            expression(ref->exprQualifier);
        } else if (auto* selection = dynamic_cast<ast::SwitchExpr*>(expr.get()))
        {
            expression(selection->selectorExpr);
            switchCases(selection->cases);
        }
    }

    void LoweringWalker::statement(ast::Statement* node)
    {
        if (auto* block = dynamic_cast<ast::BlockStatement*>(node))
        {
            for (auto& child : block->statements)
                rewriteStatement(child);
        } else if (auto* decl = dynamic_cast<ast::DeclStatement*>(node))
        {
            declaration(*decl->declaration);
        } else if (auto* expr = dynamic_cast<ast::ExprStatement*>(node))
        {
            expression(expr->expression);
        } else if (auto* call = dynamic_cast<ast::ConstructorCallStatement*>(node))
        {
            expression(call->qualifier);
            arguments(*call, call->arguments);
        } else if (auto* ret = dynamic_cast<ast::ReturnStatement*>(node))
        {
            expression(ret->value);
        } else if (auto* yield = dynamic_cast<ast::YieldStatement*>(node))
        {
            expression(yield->value);
        } else if (auto* branch = dynamic_cast<ast::IfStatement*>(node))
        {
            condition(branch->condition);
            rewriteStatement(branch->thenBranch);
            rewriteStatement(branch->elseBranch);
        } else if (auto* loop = dynamic_cast<ast::WhileStatement*>(node))
        {
            condition(loop->condition);
            rewriteStatement(loop->body);
        } else if (auto* loop = dynamic_cast<ast::DoWhileStatement*>(node))
        {
            rewriteStatement(loop->body);
            condition(loop->condition);
        } else if (auto* loop = dynamic_cast<ast::ForStatement*>(node))
        {
            if (loop->initializerDecl)
                declaration(*loop->initializerDecl);
            for (auto& expr : loop->initializerExprs)
                expression(expr);
            if (loop->condition)
                condition(loop->condition);
            for (auto& expr : loop->updateExprs)
                expression(expr);
            rewriteStatement(loop->body);
        } else if (auto* loop = dynamic_cast<ast::EnhancedForStatement*>(node))
        {
            expression(loop->iterableExpr);
            rewriteStatement(loop->body);
        } else if (auto* labeled = dynamic_cast<ast::LabeledStatement*>(node))
        {
            rewriteStatement(labeled->statement);
        } else if (auto* selection = dynamic_cast<ast::SwitchStatement*>(node))
        {
            expression(selection->selectorExpr);
            switchCases(selection->cases);
        } else if (auto* guarded = dynamic_cast<ast::TryStatement*>(node))
        {
            for (auto& resource : guarded->resources)
            {
                if (resource.resourceDecl)
                    declaration(*resource.resourceDecl);
                expression(resource.referenceExpr);
            }
            statement(guarded->tryBlock.get());
            for (auto& handler : guarded->catches)
                statement(handler.body.get());
            statement(guarded->finallyBlock.get());
        } else if (auto* thrown = dynamic_cast<ast::ThrowStatement*>(node))
        {
            expression(thrown->value);
        } else if (auto* sync = dynamic_cast<ast::SynchronizedStatement*>(node))
        {
            expression(sync->monitorExpr);
            statement(sync->body.get());
        } else if (auto* check = dynamic_cast<ast::AssertStatement*>(node))
        {
            condition(check->condition);
            expression(check->message);
        }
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
