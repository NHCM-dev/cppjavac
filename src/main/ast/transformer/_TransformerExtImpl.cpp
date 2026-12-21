#include "ASTTransformer.h"
#include "TypedLoweringWalker.h"

namespace javac
{
    namespace
    {
        class DefaultParamLowering : public TypedLoweringWalker
        {
        public:
            explicit DefaultParamLowering(semantic::SemanticResult& semantics)
                : TypedLoweringWalker(semantics) {}

        protected:
            void arguments(const ast::ASTNode& call, std::vector<uptr<ast::Expr>>& args) override
            {
                LoweringWalker::arguments(call, args);
                const auto entry = semantics.invocations.find(&call);
                if (entry == semantics.invocations.end())
                    return;

                auto& invocation = entry->second;
                for (auto argument : invocation.omittedDefaults)
                {
                    auto literal = argument.constantValue ? makeLiteral(*argument.constantValue)
                        : uptr<ast::Expr>(makeUniq<ast::NullExpr>());
                    literal->range = call.range;
                    argument.targetType = invocation.signature.parameterTypes.at(args.size());
                    semantics.expressions.emplace(literal.get(), smove(argument));
                    args.push_back(smove(literal));
                }
                invocation.omittedDefaults.clear();
            }

        private:
            static uptr<ast::Expr> makeLiteral(const ConstantValue& constant)
            {
                return std::visit([]<class Value>(const Value& value) -> uptr<ast::Expr>
                {
                    using Literal = std::conditional_t<std::is_same_v<Value, ustr>, ast::StringExpr,
                        std::conditional_t<std::is_same_v<Value, jboolean>, ast::BooleanExpr,
                        std::conditional_t<std::is_same_v<Value, jchar>, ast::CharExpr,
                        std::conditional_t<std::is_same_v<Value, jbyte>, ast::ByteExpr,
                        std::conditional_t<std::is_same_v<Value, jshort>, ast::ShortExpr,
                        std::conditional_t<std::is_same_v<Value, jint>, ast::IntExpr,
                        std::conditional_t<std::is_same_v<Value, jlong>, ast::LongExpr,
                        std::conditional_t<std::is_same_v<Value, jfloat>, ast::FloatExpr, ast::DoubleExpr>>>>>>>>;
                    auto literal = makeUniq<Literal>();
                    literal->value = value;
                    return literal;
                }, constant);
            }
        };
    }

    void ASTTransformer::lowerDefaultParameters(ast::ParserResult& parserResult)
    {
        DefaultParamLowering(semantics).walk(parserResult.compilationUnit);
    }
}
