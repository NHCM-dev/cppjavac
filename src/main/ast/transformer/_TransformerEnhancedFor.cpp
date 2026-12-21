#include "ASTTransformer.h"
#include "main/core/def/GeneratedNames.h"
#include "TypedLoweringWalker.h"

#include <utility>

namespace javac
{
    class EnhancedForLowering : public TypedLoweringWalker
    {
    public:
        explicit EnhancedForLowering(semantic::SemanticResult& semantics) : TypedLoweringWalker(semantics) {}

    protected:
        void rewriteStatement(uptr<ast::Statement>& node) override;
        uptr<ast::Expr> arrayLoop(ast::ForStatement& loop, semantic::ScopeId scope, semantic::SymbolId array,
            semantic::SymbolId length, TypeId element);
        uptr<ast::Expr> iterableLoop(ast::ForStatement& loop, semantic::ScopeId scope,
            ast::EnhancedForStatement& source, TypeId target);
    };

    uptr<ast::Expr> EnhancedForLowering::arrayLoop(ast::ForStatement& loop, semantic::ScopeId scope,
        semantic::SymbolId array, semantic::SymbolId length, TypeId element)
    {
        const TypeId intType = internType(PrimitiveType::Int);
        auto zero = makeUniq<ast::IntExpr>();
        semantics.expressions.emplace(zero.get(), semantic::ExpressionInfo{.type = intType, .constantValue = jint{0}});
        const semantic::SymbolId index = declareLocal(loop.initializerDecl.emplace(), scope, generated::INDEX, intType, smove(zero));

        auto condition = makeUniq<ast::CompareExpr>();
        condition->op = ast::CompareOp::Less;
        condition->left = local(index);
        condition->right = local(length);
        semantics.expressions.emplace(condition.get(), semantic::ExpressionInfo{.type = internType(PrimitiveType::Boolean)});
        loop.condition = smove(condition);

        auto increment = makeUniq<ast::IncDecExpr>();
        increment->op = ast::IncDecOp::PlusPlus;
        increment->operand = local(index);
        semantics.expressions.emplace(increment.get(), semantic::ExpressionInfo{.type = intType});
        loop.updateExprs.push_back(smove(increment));

        auto access = makeUniq<ast::ArrayAccessExpr>();
        access->arrayExpr = local(array);
        access->indexExpr = local(index);
        semantics.expressions.emplace(access.get(), semantic::ExpressionInfo{.type = element});
        return access;
    }

    uptr<ast::Expr> EnhancedForLowering::iterableLoop(ast::ForStatement& loop, semantic::ScopeId scope,
        ast::EnhancedForStatement& source, TypeId target)
    {
        auto bindings = semantics.enhancedForInvocations.extract(&source);
        if (bindings.empty())
            throw std::logic_error("Missing enhanced for iterator bindings");
        auto& [iterator, hasNext, next] = bindings.mapped();

        const TypeId iteratorType = iterator.signature.returnType;
        const TypeId booleanType = hasNext.signature.returnType;
        const semantic::SymbolId cursor = declareLocal(loop.initializerDecl.emplace(), scope, generated::ITERATOR, iteratorType,
            call(smove(iterator), smove(source.iterableExpr), iteratorType));
        loop.condition = call(smove(hasNext), local(cursor), booleanType);

        // next() casts to the loop variable's reference type, or to the element type before unboxing.
        TypeId resultType = target;
        if (std::holds_alternative<PrimitiveType>(semantics.requireType(target)))
        {
            resultType = next.signature.returnType;
            if (const auto* capture = std::get_if<semantic::CapturedType>(&semantics.requireType(resultType)))
            {
                // The extends bound supplies the wrapper even if the capture's intersection starts at Object.
                const auto& wildcard = std::get<semantic::WildcardType>(semantics.requireType(capture->wildcard));
                if (wildcard.kind == semantic::WildcardKind::Extends)
                    resultType = wildcard.bound;
            }
        }
        return call(smove(next), local(cursor), resultType);
    }

    void EnhancedForLowering::rewriteStatement(uptr<ast::Statement>& node)
    {
        auto* slot = &node;
        while (auto* labeled = dynamic_cast<ast::LabeledStatement*>(slot->get()))
            slot = &labeled->statement;

        auto* source = dynamic_cast<ast::EnhancedForStatement*>(slot->get());
        if (!source)
        {
            LoweringWalker::rewriteStatement(node);
            return;
        }

        const TypeId type = semantics.requireExpressionType(*source->iterableExpr);
        const auto* array = std::get_if<semantic::ArrayType>(&semantics.requireType(type));
        const semantic::ScopeId bodyScope = semantics.requireIntroducedScopeId(*source);
        semantic::ScopeId loopParent = semantics.requireScope(bodyScope).parent;
        auto loop = makeUniq<ast::ForStatement>();
        loop->range = source->range;
        uptr<ast::BlockStatement> enclosing;
        semantic::SymbolId arrayLocal = semantic::SymbolId::Invalid;
        semantic::SymbolId lengthLocal = semantic::SymbolId::Invalid;
        if (array)
        {
            // Keep directly attached labels on the loop so continue still reaches its update.
            enclosing = makeUniq<ast::BlockStatement>();
            enclosing->range = source->range;
            const semantic::ScopeId outer = semantics.requireIntroducedScopeId(*node);
            const semantic::ScopeId enclosingScope = addScope(*enclosing, semantic::ScopeKind::Block, semantics.requireScope(outer).parent);
            if (slot == &node)
                loopParent = enclosingScope;
            else
                semantics.scopes.at(outer).parent = enclosingScope;

            auto temporary = makeUniq<ast::VariableDecl>();
            arrayLocal = declareLocal(*temporary, enclosingScope, generated::ARRAY, type, smove(source->iterableExpr));
            auto declaration = makeUniq<ast::DeclStatement>();
            declaration->declaration = smove(temporary);
            enclosing->statements.push_back(smove(declaration));

            const TypeId intType = internType(PrimitiveType::Int);
            auto length = makeUniq<ast::MemberAccessExpr>();
            length->receiver = local(arrayLocal);
            length->name = u"length";
            semantics.expressions.emplace(length.get(), semantic::ExpressionInfo{.type = intType});

            auto cachedLength = makeUniq<ast::VariableDecl>();
            lengthLocal = declareLocal(*cachedLength, enclosingScope, generated::LENGTH, intType, smove(length), {FlagType::Final});
            auto lengthDeclaration = makeUniq<ast::DeclStatement>();
            lengthDeclaration->declaration = smove(cachedLength);
            enclosing->statements.push_back(smove(lengthDeclaration));
        }

        const semantic::ScopeId loopScope = addScope(*loop, semantic::ScopeKind::For, loopParent, loop.get());
        auto variable = moveVariableDecl(source->variableDecl);
        auto& declarator = variable->declarators.front();
        const TypeId target = semantics.requireVariable(semantics.requireDeclarationId(declarator)).type;
        declarator.initializer = array ? arrayLoop(*loop, loopScope, arrayLocal, lengthLocal, array->component)
                                       : iterableLoop(*loop, loopScope, *source, target);
        auto declaration = makeUniq<ast::DeclStatement>();
        declaration->range = variable->range;
        declaration->declaration = smove(variable);

        auto body = makeUniq<ast::BlockStatement>();
        body->range = source->body->range;
        body->statements.push_back(smove(declaration));
        body->statements.push_back(smove(source->body));
        auto& scope = semantics.scopes.at(bodyScope);
        scope.kind = semantic::ScopeKind::Block;
        scope.parent = loopScope;
        scope.jumpTarget = nullptr;
        semantics.introducedScopes.erase(source);
        semantics.introducedScopes.emplace(body.get(), bodyScope);
        loop->body = smove(body);
        *slot = smove(loop);

        if (enclosing)
        {
            enclosing->statements.push_back(smove(node));
            node = smove(enclosing);
        }
        LoweringWalker::rewriteStatement(node);
    }

    void ASTTransformer::enhancedFor(ast::ParserResult& parserResult)
    {
        EnhancedForLowering lowering(semantics);
        lowering.walk(parserResult.compilationUnit);
    }
}
