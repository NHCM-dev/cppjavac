#include "ASTTransformer.h"
#include "TypedLoweringWalker.h"

namespace javac
{
    namespace
    {
        class StructureBindingLowering : public TypedLoweringWalker
        {
            uptr<ast::Expr> index(const ast::StructureComponentExpr& component, semantic::SymbolId receiver)
            {
                const auto intType = internType(PrimitiveType::Int);
                const auto integer = [&](jint value)
                {
                    auto literal = makeUniq<ast::IntExpr>();
                    literal->value = value;
                    semantics.expressions.emplace(literal.get(), semantic::ExpressionInfo{
                        .type = intType, .constantValue = value
                    });
                    return literal;
                };
                if (component.index != 0)
                    return integer(static_cast<jint>(component.index));

                // Force an out-of-bounds access before any bindings when the array has the wrong arity.
                auto length = makeUniq<ast::MemberAccessExpr>();
                length->name = u"length";
                length->receiver = local(receiver);
                semantics.expressions.emplace(length.get(), semantic::ExpressionInfo{.type = intType});
                auto check = makeUniq<ast::CompareExpr>();
                check->left = smove(length);
                check->right = integer(static_cast<jint>(component.count));
                semantics.expressions.emplace(check.get(),
                    semantic::ExpressionInfo{.type = internType(PrimitiveType::Boolean)});
                auto selected = makeUniq<ast::ConditionalExpr>();
                selected->condition = smove(check);
                selected->whenTrue = integer(0);
                selected->whenFalse = integer(-1);
                semantics.expressions.emplace(selected.get(), semantic::ExpressionInfo{.type = intType});
                return selected;
            }

            void expression(uptr<ast::Expr>& expr) override
            {
                const auto* component = dynamic_cast<const ast::StructureComponentExpr*>(expr.get());
                if (!component)
                    return LoweringWalker::expression(expr);
                const auto receiver = semantics.findReferenceId(*component).value();
                const auto info = semantics.requireExpression(*component);
                uptr<ast::Expr> replacement;
                if (info.structureMember == semantic::SymbolId::Invalid)
                {
                    auto access = makeUniq<ast::ArrayAccessExpr>();
                    access->arrayExpr = local(receiver);
                    access->indexExpr = index(*component, receiver);
                    replacement = smove(access);
                }
                else if (std::holds_alternative<semantic::ExecutableSymbol>(
                    semantics.requireSymbol(info.structureMember).data))
                {
                    replacement = call(semantic::InvocationInfo{
                        .target = info.structureMember,
                        .receiverType = semantics.requireVariable(receiver).type,
                        .signature = {.returnType = info.type}
                    }, local(receiver), info.type);
                }
                else
                {
                    auto access = makeUniq<ast::MemberAccessExpr>();
                    access->name = semantics.requireSymbol(info.structureMember).name;
                    access->receiver = local(receiver);
                    semantics.references.emplace(access.get(), info.structureMember);
                    replacement = smove(access);
                }
                replacement->range = component->range;
                semantics.expressions.try_emplace(replacement.get(), info);
                discardConstant(component);
                expr = smove(replacement);
            }

        public:
            explicit StructureBindingLowering(semantic::SemanticResult& semantics) : TypedLoweringWalker(semantics) {}
        };
    }

    void ASTTransformer::lowerStructureBindings(ast::ParserResult& parserResult)
    {
        StructureBindingLowering(semantics).walk(parserResult.compilationUnit);
    }
}
