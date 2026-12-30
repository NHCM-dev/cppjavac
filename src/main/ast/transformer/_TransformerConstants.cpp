#include "ASTTransformer.h"
#include "TypedLoweringWalker.h"

#include <utility>

namespace javac
{
    namespace
    {
        class ConstantFolding : public TypedLoweringWalker
        {
        public:
            ConstantFolding(semantic::SemanticResult& semantics, const std::set<JavacOptimization>& optimizations)
                : TypedLoweringWalker(semantics), fold(optimizations.contains(JavacOptimization::ConstantFolding)),
                  propagate(optimizations.contains(JavacOptimization::ConstantPropagation)),
                  inlineFields(optimizations.contains(JavacOptimization::ConstantFieldInlining)) {}

        private:
            void expression(uptr<ast::Expr>& expr) override;
            void rewrite(uptr<ast::Expr>& expr);
            void lvalue(uptr<ast::Expr>& expr);
            const bool fold;
            const bool propagate;
            const bool inlineFields;
            bool preserveRead = false;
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
            const bool enclosingRead = std::exchange(preserveRead, false);
            rewrite(expr);
            preserveRead |= enclosingRead;
        }

        void ConstantFolding::rewrite(uptr<ast::Expr>& expr)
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
            const auto reference = semantics.findReferenceId(*expr);
            const auto* variable = reference ? semantics.findVariable(*reference) : nullptr;
            if (variable && info->constantValue)
            {
                const bool field = variable->kind == semantic::VariableKind::Field;
                preserveRead |= field ? !inlineFields : !propagate;
            }
            else if (!fold)
            {
                return;
            }
            if (preserveRead)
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

            auto replacement = constantLiteral(*folded.constantValue);
            if (typeid(*replacement) == typeid(*expr))
                return;

            replacement->range = expr->range;
            discardConstant(expr.get());
            semantics.expressions.emplace(replacement.get(), smove(folded));
            expr = smove(replacement);
        }
    }

    void ASTTransformer::foldConstants(ast::ParserResult& parserResult)
    {
        ConstantFolding(semantics, optimizations).walk(parserResult.compilationUnit);
    }
}
