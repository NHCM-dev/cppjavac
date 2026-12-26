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
                if (!initializer)
                    return;
                const auto* info = semantics.findExpression(*initializer);
                if (info && info->collectionInitializer)
                {
                    const auto& binding = *info->collectionInitializer;
                    if (binding.recordType != semantic::TypeId::Invalid)
                    {
                        auto creation = makeUniq<ast::NewExpr>();
                        creation->range = initializer->range;
                        creation->type.objectType = ast::ObjectType::Inferred;
                        creation->arguments = smove(initializer->elements);
                        creation->argumentParameterOrder = binding.argumentParameterOrder;
                        creation->argumentDesignators = smove(initializer->designators);
                        auto parameters = binding.elementTypes;
                        for (std::size_t i = 0; i < binding.argumentParameterOrder.size(); ++i)
                            parameters[i] = binding.elementTypes[binding.argumentParameterOrder[i]];
                        semantics.writtenTypes.emplace(&creation->type, binding.recordType);
                        semantics.invocations.emplace(creation.get(), semantic::InvocationInfo{
                            .target = binding.constructor,
                            .receiverType = binding.recordType,
                            .signature = {.parameterTypes = smove(parameters), .returnType = binding.recordType}
                        });
                        semantics.expressions.emplace(creation.get(), semantic::ExpressionInfo{.type = binding.recordType});
                        semantics.expressions.erase(initializer);
                        expr = smove(creation);
                    }
                    return;
                }
                if (!initializer->implicitCreation)
                    return;
                const auto type = semantics.requireExpressionType(*initializer);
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
