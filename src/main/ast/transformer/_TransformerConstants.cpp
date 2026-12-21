#include "ASTTransformer.h"
#include "TypedLoweringWalker.h"

namespace javac
{
    namespace
    {
        class ConstantFolding : public TypedLoweringWalker
        {
        public:
            explicit ConstantFolding(semantic::SemanticResult& semantics) : TypedLoweringWalker(semantics) {}

        private:
            void expression(uptr<ast::Expr>& expr) override;
            void lvalue(uptr<ast::Expr>& expr);
        };

        void ConstantFolding::lvalue(uptr<ast::Expr>& expr)
        {
            if (auto* paren = dynamic_cast<ast::ParenExpr*>(expr.get()))
                lvalue(paren->expression);
            else
                LoweringWalker::expression(expr);
        }

        void ConstantFolding::expression(uptr<ast::Expr>& expr)
        {
            if (!expr)
                return;
            if (auto* assign = dynamic_cast<ast::AssignExpr*>(expr.get()))
            {
                lvalue(assign->left);
                expression(assign->right);
                return;
            }
            if (auto* update = dynamic_cast<ast::UpdateExpr*>(expr.get()))
            {
                lvalue(update->target);
                expression(update->value);
                return;
            }

            LoweringWalker::expression(expr);
            const auto* info = semantics.findExpression(*expr);
            if (!info)
                return;
            auto folded = *info;
            const auto* type = semantics.findType(folded.type);
            const auto* primitive = type ? std::get_if<PrimitiveType>(type) : nullptr;
            if (const auto* conversion = dynamic_cast<const ast::ConversionExpr*>(expr.get());
                primitive && conversion && conversion->kind == ast::ConversionKind::Primitive)
            {
                if (const auto* source = semantics.findExpression(*conversion->value); source && source->constantValue)
                    folded.constantValue = castConstantValue(*source->constantValue, *primitive);
            }
            if (!folded.constantValue)
                return;
            if (primitive)
                folded.constantValue = castConstantValue(*folded.constantValue, *primitive);
            if (!folded.constantValue)
                return;

            auto replacement = std::visit([&]<class Value>(const Value& value) -> uptr<ast::Expr>
            {
                using Literal = std::conditional_t<std::is_same_v<Value, ustr>, ast::StringExpr,
                    std::conditional_t<std::is_same_v<Value, jboolean>, ast::BooleanExpr,
                    std::conditional_t<std::is_same_v<Value, jchar>, ast::CharExpr,
                    std::conditional_t<std::is_same_v<Value, jbyte>, ast::ByteExpr,
                    std::conditional_t<std::is_same_v<Value, jshort>, ast::ShortExpr,
                    std::conditional_t<std::is_same_v<Value, jint>, ast::IntExpr,
                    std::conditional_t<std::is_same_v<Value, jlong>, ast::LongExpr,
                    std::conditional_t<std::is_same_v<Value, jfloat>, ast::FloatExpr, ast::DoubleExpr>>>>>>>>;
                if (dynamic_cast<const Literal*>(expr.get()))
                    return nullptr;
                auto literal = makeUniq<Literal>();
                literal->value = value;
                return literal;
            }, *folded.constantValue);
            if (!replacement)
                return;

            replacement->range = expr->range;
            discardConstant(expr.get());
            semantics.expressions.emplace(replacement.get(), smove(folded));
            expr = smove(replacement);
        }
    }

    void ASTTransformer::foldConstants(ast::ParserResult& parserResult)
    {
        ConstantFolding(semantics).walk(parserResult.compilationUnit);
    }
}
