#include "ASTDowngrader.h"
#include "TypedLoweringWalker.h"

#include <utility>

namespace javac
{
    class TryWithResourcesLowering : public TypedLoweringWalker
    {
    public:
        explicit TryWithResourcesLowering(semantic::SemanticResult& semantics) : TypedLoweringWalker(semantics) {}

    private:
        using ScopeId = semantic::ScopeId;
        using SymbolId = semantic::SymbolId;

        semantic::InvocationInfo closeMethod;
        semantic::InvocationInfo addSuppressedMethod;
        TypeId throwable = TypeId::Invalid;
        std::pair<ScopeId, ScopeId> initializerScopes{};

        void rewriteStatement(uptr<ast::Statement>& node) override;
        void expression(uptr<ast::Expr>& expr) override;
        semantic::InvocationInfo runtimeMethod(ustr_view owner, const ustr& name, std::size_t arity);
        uptr<ast::NullExpr> nullLiteral();
        uptr<ast::CompareExpr> nonNull(SymbolId symbol);
        SymbolId appendResource(ast::TryResource& resource, ast::BlockStatement& block,
            ScopeId originalScope, ScopeId scope);
        SymbolId addCatch(ast::TryStatement& attempt, ScopeId protectedScope, ScopeId parent, ustr name);
        uptr<ast::ExprStatement> closeResource(SymbolId resource);
        uptr<ast::TryStatement> protectResource(ScopeId scope, SymbolId resource, SymbolId primary);
    };

    semantic::InvocationInfo TryWithResourcesLowering::runtimeMethod(ustr_view owner, const ustr& name, std::size_t arity)
    {
        const auto ownerId = semantics.classes.at(ustr(owner));
        const auto& scope = semantics.requireScope(semantics.requireTypeSymbol(ownerId).memberScope);
        for (const auto& entry : scope.methods.at(name))
        {
            const auto& method = semantics.requireExecutable(entry.symbol);
            if (method.parameters.size() != arity)
                continue;
            semantic::ExecutableSignature signature{.returnType = method.returnType, .thrownTypes = method.thrownTypes};
            for (auto parameter : method.parameters)
                signature.parameterTypes.push_back(semantics.requireVariable(parameter).type);
            return {.target = entry.symbol, .receiverType = internType(semantic::DeclaredType{.declaration = ownerId}),
                    .signature = smove(signature)};
        }
        throw std::logic_error("Missing runtime method for try-with-resources");
    }

    uptr<ast::NullExpr> TryWithResourcesLowering::nullLiteral()
    {
        auto result = makeUniq<ast::NullExpr>();
        semantics.expressions.emplace(result.get(), semantic::ExpressionInfo{.type = internType(semantic::SpecialType::Null)});
        return result;
    }

    uptr<ast::CompareExpr> TryWithResourcesLowering::nonNull(SymbolId symbol)
    {
        auto result = makeUniq<ast::CompareExpr>();
        result->op = ast::CompareOp::NotEqual;
        result->left = local(symbol);
        result->right = nullLiteral();
        semantics.expressions.emplace(result.get(), semantic::ExpressionInfo{.type = internType(PrimitiveType::Boolean)});
        return result;
    }

    void TryWithResourcesLowering::expression(uptr<ast::Expr>& expr)
    {
        const auto [from, to] = initializerScopes;
        if (expr && from != ScopeId::Invalid && from != to)
        {
            if (const auto id = semantics.findIntroducedScopeId(*expr); id && semantics.requireScope(*id).parent == from)
                semantics.scopes.at(*id).parent = to;
        }
        LoweringWalker::expression(expr);
    }

    TryWithResourcesLowering::SymbolId TryWithResourcesLowering::appendResource(ast::TryResource& resource,
        ast::BlockStatement& block, ScopeId originalScope, ScopeId scope)
    {
        auto declaration = makeUniq<ast::DeclStatement>();
        declaration->range = resource.range;
        SymbolId symbol;
        const auto saved = std::exchange(initializerScopes, std::pair{originalScope, scope});
        if (resource.resourceDecl)
        {
            auto variable = moveVariableDecl(*resource.resourceDecl);
            auto& declarator = variable->declarators.front();
            symbol = semantics.requireDeclarationId(declarator);
            if (originalScope != scope)
            {
                auto binding = semantics.scopes.at(originalScope).variables.extract(declarator.name);
                semantics.scopes.at(scope).variables.insert(smove(binding));
            }
            expression(declarator.initializer);
            declaration->declaration = smove(variable);
        } else
        {
            // Read the Java 9 resource reference once, even when it is a qualified field access.
            expression(resource.referenceExpr);
            const TypeId type = semantics.requireExpressionType(*resource.referenceExpr);
            auto alias = makeUniq<ast::VariableDecl>();
            symbol = declareLocal(*alias, scope, u"-resource", type, smove(resource.referenceExpr), {FlagType::Final});
            declaration->declaration = smove(alias);
        }
        initializerScopes = saved;
        block.statements.push_back(smove(declaration));
        return symbol;
    }

    TryWithResourcesLowering::SymbolId TryWithResourcesLowering::addCatch(ast::TryStatement& attempt,
        ScopeId protectedScope, ScopeId parent, ustr name)
    {
        auto& handler = attempt.catches.emplace_back();
        handler.name = smove(name);
        auto& writtenType = handler.exceptionTypes.emplace_back();
        for (ustr_view part : {u"java", u"lang", u"Throwable"})
            writtenType.nameParts.emplace_back().name = part;
        semantics.writtenTypes.emplace(&writtenType, throwable);
        semantics.scopes.at(protectedScope).caughtExceptions.push_back(throwable);

        const ScopeId catchScope = addScope(handler, semantic::ScopeKind::Catch, parent);
        handler.body = makeUniq<ast::BlockStatement>();
        addScope(*handler.body, semantic::ScopeKind::Block, catchScope);
        return bindVariable(handler, catchScope, handler.name, semantic::VariableSymbol{
            .kind = semantic::VariableKind::CatchParameter, .type = throwable, .catchAlternatives = {throwable}
        });
    }

    uptr<ast::ExprStatement> TryWithResourcesLowering::closeResource(SymbolId resource)
    {
        auto result = makeUniq<ast::ExprStatement>();
        result->expression = call(closeMethod, local(resource), closeMethod.signature.returnType);
        return result;
    }

    uptr<ast::TryStatement> TryWithResourcesLowering::protectResource(ScopeId scope, SymbolId resource, SymbolId primary)
    {
        auto attempt = makeUniq<ast::TryStatement>();
        const ScopeId protectedScope = addScope(*attempt, semantic::ScopeKind::TryResources, scope);
        const SymbolId thrown = addCatch(*attempt, protectedScope, scope, u"-thrown");
        auto& handler = attempt->catches.front().body->statements;

        auto assignment = makeUniq<ast::AssignExpr>();
        assignment->op = ast::AssignOp::Assign;
        assignment->left = local(primary);
        assignment->right = local(thrown);
        semantics.expressions.emplace(assignment.get(), semantic::ExpressionInfo{.type = throwable});
        auto savePrimary = makeUniq<ast::ExprStatement>();
        savePrimary->expression = smove(assignment);
        handler.push_back(smove(savePrimary));

        auto rethrow = makeUniq<ast::ThrowStatement>();
        rethrow->value = local(thrown);
        handler.push_back(smove(rethrow));

        auto finally = makeUniq<ast::BlockStatement>();
        const ScopeId finallyScope = addScope(*finally, semantic::ScopeKind::Block, scope);
        auto ifResource = makeUniq<ast::IfStatement>();
        ifResource->condition = nonNull(resource);
        auto ifPrimary = makeUniq<ast::IfStatement>();
        ifPrimary->condition = nonNull(primary);

        auto suppress = makeUniq<ast::TryStatement>();
        const ScopeId closeScope = addScope(*suppress, semantic::ScopeKind::TryResources, finallyScope);
        suppress->tryBlock = makeUniq<ast::BlockStatement>();
        addScope(*suppress->tryBlock, semantic::ScopeKind::Block, closeScope);
        suppress->tryBlock->statements.push_back(closeResource(resource));

        const SymbolId secondary = addCatch(*suppress, closeScope, finallyScope, u"-secondary");
        auto addSuppressed = call(addSuppressedMethod, local(primary), addSuppressedMethod.signature.returnType);
        addSuppressed->arguments.push_back(local(secondary));
        auto suppressFailure = makeUniq<ast::ExprStatement>();
        suppressFailure->expression = smove(addSuppressed);
        suppress->catches.front().body->statements.push_back(smove(suppressFailure));

        ifPrimary->thenBranch = smove(suppress);
        ifPrimary->elseBranch = closeResource(resource);
        ifResource->thenBranch = smove(ifPrimary);
        finally->statements.push_back(smove(ifResource));
        attempt->finallyBlock = smove(finally);
        return attempt;
    }

    void TryWithResourcesLowering::rewriteStatement(uptr<ast::Statement>& node)
    {
        auto* source = dynamic_cast<ast::TryStatement*>(node.get());
        if (!source || source->resources.empty())
        {
            LoweringWalker::rewriteStatement(node);
            return;
        }

        if (throwable == TypeId::Invalid)
        {
            closeMethod = runtimeMethod(JAVA_LANG_AUTO_CLOSEABLE, u"close", 0);
            addSuppressedMethod = runtimeMethod(JAVA_LANG_THROWABLE, u"addSuppressed", 1);
            throwable = addSuppressedMethod.receiverType;
        }

        const ScopeId originalScope = semantics.requireIntroducedScopeId(*source);
        const bool hasHandlers = !source->catches.empty() || source->finallyBlock;
        auto body = smove(source->tryBlock);
        uptr<ast::BlockStatement> lowered;
        auto* slot = &lowered;
        ScopeId parent = originalScope;
        for (auto& resource : source->resources)
        {
            auto block = makeUniq<ast::BlockStatement>();
            block->range = resource.range;
            ScopeId scope;
            if (!hasHandlers && slot == &lowered)
            {
                auto& original = semantics.scopes.at(originalScope);
                original.kind = semantic::ScopeKind::Block;
                original.thrownExceptions.clear();
                semantics.introducedScopes.erase(source);
                semantics.introducedScopes.emplace(block.get(), originalScope);
                scope = originalScope;
            } else
            {
                scope = addScope(*block, semantic::ScopeKind::Block, parent);
            }
            const SymbolId savedResource = appendResource(resource, *block, originalScope, scope);

            auto primary = makeUniq<ast::VariableDecl>();
            const SymbolId primaryId = declareLocal(*primary, scope, u"-primary", throwable, nullLiteral());
            auto declaration = makeUniq<ast::DeclStatement>();
            declaration->declaration = smove(primary);
            block->statements.push_back(smove(declaration));

            // Put the next initializer inside this try so failures close all previously acquired resources.
            auto protectedResource = protectResource(scope, savedResource, primaryId);
            parent = semantics.requireIntroducedScopeId(*protectedResource);
            auto* next = &protectedResource->tryBlock;
            block->statements.push_back(smove(protectedResource));
            *slot = smove(block);
            slot = next;
        }
        semantics.scopes.at(semantics.requireIntroducedScopeId(*body)).parent = parent;
        statement(body.get());
        *slot = smove(body);

        lowered->range = source->range;
        if (hasHandlers)
        {
            source->resources.clear();
            source->tryBlock = smove(lowered);
            for (auto& handler : source->catches)
                statement(handler.body.get());
            statement(source->finallyBlock.get());
        } else
        {
            node = smove(lowered);
        }
    }

    void ASTDowngrader::tryWithResources(ast::ParserResult& parserResult)
    {
        TryWithResourcesLowering lowering(semantics);
        lowering.walk(parserResult.compilationUnit);
    }
}
