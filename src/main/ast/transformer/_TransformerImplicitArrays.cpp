#include "ASTTransformer.h"
#include "LoweringWalker.h"

namespace javac
{
    namespace
    {
        class ImplicitArrayLowering : public LoweringWalker
        {
            semantic::SemanticResult& semantics;

            void expression(uptr<ast::Expr>& expr) override
            {
                LoweringWalker::expression(expr);
                auto* initializer = dynamic_cast<ast::ArrayInitializerExpr*>(expr.get());
                if (!initializer || !initializer->implicitCreation)
                    return;

                const auto& info = semantics.requireExpression(*initializer);
                if (info.collectionInitializer)
                    return;
                const auto type = info.type;
                auto creation = makeUniq<ast::NewArrayExpr>();
                auto element = type;
                while (const auto* array = std::get_if<semantic::ArrayType>(&semantics.requireType(element)))
                {
                    creation->dimensions.emplace_back();
                    element = array->component;
                }
                creation->elementType.objectType = ast::ObjectType::Inferred;
                creation->range = initializer->range;
                creation->initializer.reset(static_cast<ast::ArrayInitializerExpr*>(expr.release()));
                semantics.writtenTypes.emplace(&creation->elementType, element);
                semantics.expressions.emplace(creation.get(), semantic::ExpressionInfo{.type = type});
                expr = smove(creation);
            }

        public:
            explicit ImplicitArrayLowering(semantic::SemanticResult& semantics) : semantics(semantics) {}
        };
    }

    void ASTTransformer::lowerImplicitArrays(ast::ParserResult& parserResult)
    {
        ImplicitArrayLowering(semantics).walk(parserResult.compilationUnit);
    }
}
