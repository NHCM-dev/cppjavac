//
// Created by NHCM on 2026/12/12.
//

#include <cmath>

#include "SemanticAnalyzer.h"

namespace javac::semantic
{
    opt<ConstantValue> SemanticAnalyzer::evalConstantValue(const ast::Expr* input, SourceUnitId sourceUnitId,
                                                           ScopeId scopeId)
    {
        if (input == nullptr)
        {
            return std::nullopt;
        }

        if (const auto* parenExpr = dynamic_cast<const ast::ParenExpr*>(input))
        {
            return evalConstantValue(parenExpr->expression.get(), sourceUnitId, scopeId);
        }

        if (const auto* expr = dynamic_cast<const ast::IntExpr*>(input))     return expr->value;
        if (const auto* expr = dynamic_cast<const ast::LongExpr*>(input))    return expr->value;
        if (const auto* expr = dynamic_cast<const ast::FloatExpr*>(input))   return expr->value;
        if (const auto* expr = dynamic_cast<const ast::DoubleExpr*>(input))  return expr->value;
        if (const auto* expr = dynamic_cast<const ast::CharExpr*>(input))    return expr->value;
        if (const auto* expr = dynamic_cast<const ast::ShortExpr*>(input))   return expr->value;
        if (const auto* expr = dynamic_cast<const ast::ByteExpr*>(input))    return expr->value;
        if (const auto* expr = dynamic_cast<const ast::BooleanExpr*>(input)) return expr->value;
        if (const auto* expr = dynamic_cast<const ast::StringExpr*>(input))  return expr->value;



        if (const auto* expr = dynamic_cast<const ast::UnaryExpr*>(input))
        {
            const opt<ConstantValue> operand = evalConstantValue(expr->operand.get(), sourceUnitId, scopeId);
            if (!operand)
            {
                return std::nullopt;
            }
            return std::visit([&](const auto& value) -> opt<ConstantValue>
            {
                using T = std::remove_cvref_t<decltype(value)>;

                if constexpr (std::is_same_v<T, jboolean>)
                {
                    if (expr->op == ast::UnaryOp::Not)
                        return ConstantValue{!value};
                } else if constexpr (std::is_arithmetic_v<T>)
                {
                    using Promoted = std::conditional_t<
                        std::is_same_v<T, jbyte> || std::is_same_v<T, jshort>
                        || std::is_same_v<T, jchar>,
                        jint, T>;
                    // Java byte is signed and must be sign-extended when promoted to int.
                    const auto promoted = static_cast<Promoted>(value);

                    switch (expr->op)
                    {
                        case ast::UnaryOp::Plus:
                            return ConstantValue{promoted};
                        case ast::UnaryOp::Minus:
                            if constexpr (std::is_integral_v<Promoted>)
                            {
                                if (promoted == std::numeric_limits<Promoted>::min())
                                    return ConstantValue{promoted};
                            }
                            return ConstantValue{static_cast<Promoted>(-promoted)};
                        case ast::UnaryOp::Complement:
                            if constexpr (std::is_integral_v<Promoted>)
                                return ConstantValue{static_cast<Promoted>(~promoted)};
                            break;
                        case ast::UnaryOp::Not:
                            break;
                    }
                }

                return std::nullopt;
            }, *operand);
        }



        if (const auto* expr = dynamic_cast<const ast::BinaryExpr*>(input))
        {
            if (dynamic_cast<const ast::AssignExpr*>(expr))
            {
                return std::nullopt;
            }

            const auto left = evalConstantValue(expr->left.get(), sourceUnitId, scopeId);
            const auto right = evalConstantValue(expr->right.get(), sourceUnitId, scopeId);
            if (!left || !right)
            {
                return std::nullopt;
            }

            if (const auto* logical = dynamic_cast<const ast::LogicalExpr*>(expr))
            {
                const auto* lhs = std::get_if<jboolean>(&*left);
                const auto* rhs = std::get_if<jboolean>(&*right);
                if (!lhs || !rhs)
                {
                    return std::nullopt;
                }

                return ConstantValue{logical->op == ast::LogicalOp::And ? *lhs && *rhs : *lhs || *rhs};
            }

            const auto* arithmetic = dynamic_cast<const ast::ArithmeticExpr*>(expr);
            if (!arithmetic)
                return std::nullopt;

            const auto hasType = [&]<typename T>(T)
            {
                return std::holds_alternative<T>(*left) || std::holds_alternative<T>(*right);
            };

            auto target = PrimitiveType::Int;
            if (hasType(jdouble{}))
            {
                target = PrimitiveType::Double;
            }
            else if (hasType(jfloat{}))
            {
                target = PrimitiveType::Float;
            }
            else if (hasType(jlong{}))
            {
                target = PrimitiveType::Long;
            }

            const auto lhs = castConstantValue(*left, target);
            const auto rhs = castConstantValue(*right, target);
            if (!lhs || !rhs)
            {
                return std::nullopt;
            }

            return std::visit([&](const auto& a) -> opt<ConstantValue>
            {
                using T = std::remove_cvref_t<decltype(a)>;

                if constexpr (std::is_same_v<T, jint> || std::is_same_v<T, jlong>
                    || std::is_same_v<T, jfloat> || std::is_same_v<T, jdouble>)
                {
                    const T b = std::get<T>(*rhs);

                    if constexpr (std::is_integral_v<T>)
                    {
                        using U = std::make_unsigned_t<T>;
                        const U x = static_cast<U>(a);
                        const U y = static_cast<U>(b);

                        switch (arithmetic->op)
                        {
                            case ast::ArithmeticOp::Add:
                                return ConstantValue{static_cast<T>(x + y)};
                            case ast::ArithmeticOp::Minus:
                                return ConstantValue{static_cast<T>(x - y)};
                            case ast::ArithmeticOp::Multiply:
                                return ConstantValue{static_cast<T>(x * y)};
                            case ast::ArithmeticOp::Divide:
                                if (b == 0)
                                    return std::nullopt;
                                if (a == std::numeric_limits<T>::min() && b == -1)
                                    return ConstantValue{a};
                                return ConstantValue{static_cast<T>(a / b)};
                            case ast::ArithmeticOp::Modulo:
                                if (b == 0)
                                    return std::nullopt;
                                if (a == std::numeric_limits<T>::min() && b == -1)
                                    return ConstantValue{T{0}};
                                return ConstantValue{static_cast<T>(a % b)};
                        }
                    } else
                    {
                        switch (arithmetic->op)
                        {
                            case ast::ArithmeticOp::Add:
                                return ConstantValue{a + b};
                            case ast::ArithmeticOp::Minus:
                                return ConstantValue{a - b};
                            case ast::ArithmeticOp::Multiply:
                                return ConstantValue{a * b};
                            case ast::ArithmeticOp::Divide:
                                return ConstantValue{a / b};
                            case ast::ArithmeticOp::Modulo:
                                return ConstantValue{std::fmod(a, b)};
                        }
                    }
                }
                return std::nullopt;
            }, *lhs);
        }



        if (const auto* expr = dynamic_cast<const ast::CastExpr*>(input))
        {
            opt<TypeId> typeId = constantValueType(expr->castType, sourceUnitId, scopeId);
            if (!typeId)
            {
                return std::nullopt;
            }
            opt<ConstantValue> castingValue = evalConstantValue(expr->value.get(), sourceUnitId, scopeId);
            if (!castingValue)
            {
                return std::nullopt;
            }
            if (isType(typeId.value(), STRING))
            {
                return std::holds_alternative<ustr>(*castingValue) ? castingValue : std::nullopt;
            }
            return castConstantValue(castingValue.value(), expr->castType.primitiveType.value());
        }



        if (const auto* expr = dynamic_cast<const ast::ConditionalExpr*>(input))
        {
            opt<ConstantValue> condition = evalConstantValue(expr->condition.get(), sourceUnitId, scopeId);
            if (!condition)
            {
                return std::nullopt;
            }
            auto* booleanPtr = std::get_if<jboolean>(&condition.value());
            if (booleanPtr == nullptr)
            {
                return std::nullopt;
            }
            const auto whenTrue = evalConstantValue(expr->whenTrue.get(), sourceUnitId, scopeId);
            const auto whenFalse = evalConstantValue(expr->whenFalse.get(), sourceUnitId, scopeId);
            if (!whenTrue || !whenFalse)
            {
                return std::nullopt;
            }

            const ConstantValue& selected = *booleanPtr ? *whenTrue : *whenFalse;
            if (whenTrue->index() == whenFalse->index())
            {
                return selected;
            }
            if (std::holds_alternative<jboolean>(*whenTrue) || std::holds_alternative<jboolean>(*whenFalse)
                || std::holds_alternative<ustr>(*whenTrue) || std::holds_alternative<ustr>(*whenFalse))
            {
                return std::nullopt;
            }

            const auto hasType = [&](PrimitiveType type)
            {
                return isPrimitiveType(*whenTrue, type) || isPrimitiveType(*whenFalse, type);
            };
            if (hasType(PrimitiveType::Byte) && hasType(PrimitiveType::Short))
            {
                return castConstantValue(selected, PrimitiveType::Short);
            }
            if (hasType(PrimitiveType::Int))
            {
                const ConstantValue& intValue = isPrimitiveType(*whenTrue, PrimitiveType::Int) ? *whenTrue : *whenFalse;
                for (const auto type : {PrimitiveType::Byte, PrimitiveType::Short, PrimitiveType::Char})
                {
                    if (hasType(type) && implicitPrimitiveConvert(intValue, type))
                    {
                        return castConstantValue(selected, type);
                    }
                }
            }
            for (const auto type : {PrimitiveType::Double, PrimitiveType::Float, PrimitiveType::Long})
            {
                if (hasType(type))
                {
                    return castConstantValue(selected, type);
                }
            }
            return castConstantValue(selected, PrimitiveType::Int);
        }

        if (const auto* expr = dynamic_cast<const ast::NameExpr*>(input))
        {
            //TODO: name resolving
        }

        if (const auto* expr = dynamic_cast<const ast::MemberAccessExpr*>(input))
        {
            //TODO: name resolving
        }

        return std::nullopt;
    }
} // javac
