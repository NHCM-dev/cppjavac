//
// Created by NHCM on 2026/12/12.
//

#include <cmath>

#include "SemanticAnalyzer.h"

namespace javac::semantic
{
    template<typename T>
    static bool compareConstants(T left, T right, ast::CompareOp op)
    {
        switch (op)
        {
            case ast::CompareOp::Equal:
                return left == right;
            case ast::CompareOp::NotEqual:
                return left != right;
            case ast::CompareOp::Less:
                return left < right;
            case ast::CompareOp::LessEqual:
                return left <= right;
            case ast::CompareOp::Greater:
                return left > right;
            case ast::CompareOp::GreaterEqual:
                return left >= right;
        }
        return false;
    }

    static opt<ustr> constantString(const ConstantValue& value)
    {
        return std::visit([](const auto& item) -> opt<ustr>
        {
            using T = std::remove_cvref_t<decltype(item)>;
            if constexpr (std::is_same_v<T, ustr>)
            {
                return item;
            } else if constexpr (std::is_same_v<T, jchar>)
            {
                return ustr(1, item);
            } else if constexpr (std::is_same_v<T, jboolean>)
            {
                return ustr(item ? u"true" : u"false");
            } else if constexpr (std::is_integral_v<T>)
            {
                const std::string digits = std::to_string(item);
                return ustr(digits.begin(), digits.end());
            }
            return std::nullopt;
        }, value);
    }

    opt<ConstantValue> SemanticAnalyzer::evalConstantVariable(SymbolId symbolId)
    {
        if (symbolId == SymbolId::Invalid)
        {
            return std::nullopt;
        }

        const SymbolRecord& symbol = querySymbol(symbolId);
        const VariableSymbol* variable = std::get_if<VariableSymbol>(&symbol.data);
        if (!variable || !jcutils::contains(symbol.modifiers, FlagType::Final))
        {
            return std::nullopt;
        }
        if (variable->kind != VariableKind::Field)
        {
            return variable->constantValue;
        }

        if (const auto visit = constantVariableVisits.find(symbolId); visit != constantVariableVisits.end())
        {
            return visit->second == DfsState::Done ? variable->constantValue : std::nullopt;
        }
        if (variable->constantValue)
        {
            return variable->constantValue;
        }

        const SourceDeclaration* origin = std::get_if<SourceDeclaration>(&symbol.origin);
        const ast::VariableDeclarator* declarator =
            origin ? dynamic_cast<const ast::VariableDeclarator*>(origin->node) : nullptr;
        if (!declarator || !declarator->initializer || variable->type == TypeId::Invalid)
        {
            return std::nullopt;
        }

        const PrimitiveType* primitive = std::get_if<PrimitiveType>(&queryType(variable->type));
        const opt<PrimitiveType> target = primitive ? opt<PrimitiveType>{*primitive} : std::nullopt;
        if (!target && !isType(variable->type, JAVA_LANG_STRING))
        {
            return std::nullopt;
        }

        const ScopeId initializerScope = fieldInitializerScope(symbolId, *declarator);
        constantVariableVisits.emplace(symbolId, DfsState::Visiting);
        opt<ConstantValue> constantValue =
            evalConstantValue(declarator->initializer.get(), origin->unit, initializerScope);
        if (constantValue)
        {
            if (target)
            {
                constantValue = implicitPrimitiveConvert(*constantValue, *target);
            } else if (!std::holds_alternative<ustr>(*constantValue))
            {
                constantValue = std::nullopt;
            }
        }

        opt<ConstantValue>& cachedValue = queryAsVariableSymbol(symbolId).constantValue;
        cachedValue = std::move(constantValue);
        constantVariableVisits.at(symbolId) = DfsState::Done;
        return cachedValue;
    }

    opt<ConstantValue> SemanticAnalyzer::evalConstantValue(const ast::Expr* input, SourceUnitId sourceUnitId,
                                                           ScopeId scopeId, bool useBindings)
    {
        if (input == nullptr)
        {
            return std::nullopt;
        }

        // During attribution, children already have their constant values. Keep the
        // recursive lookup for callers that need constants before attribution.
        const auto operand = [&](const ast::Expr* child) -> opt<ConstantValue>
        {
            if (!child)
                return std::nullopt;
            if (!useBindings)
                return evalConstantValue(child, sourceUnitId, scopeId);
            const auto* info = result.findExpression(*child);
            return info ? info->constantValue : std::nullopt;
        };

        if (const auto* parenExpr = dynamic_cast<const ast::ParenExpr*>(input))
        {
            return operand(parenExpr->expression.get());
        }

        if (const auto* expr = dynamic_cast<const ast::IntExpr*>(input))
        {
            return expr->value;
        }
        if (const auto* expr = dynamic_cast<const ast::LongExpr*>(input))
        {
            return expr->value;
        }
        if (const auto* expr = dynamic_cast<const ast::FloatExpr*>(input))
        {
            return expr->value;
        }
        if (const auto* expr = dynamic_cast<const ast::DoubleExpr*>(input))
        {
            return expr->value;
        }
        if (const auto* expr = dynamic_cast<const ast::CharExpr*>(input))
        {
            return expr->value;
        }
        if (const auto* expr = dynamic_cast<const ast::ShortExpr*>(input))
        {
            return expr->value;
        }
        if (const auto* expr = dynamic_cast<const ast::ByteExpr*>(input))
        {
            return expr->value;
        }
        if (const auto* expr = dynamic_cast<const ast::BooleanExpr*>(input))
        {
            return expr->value;
        }
        if (const auto* expr = dynamic_cast<const ast::StringExpr*>(input))
        {
            return expr->value;
        }

        if (const auto* expr = dynamic_cast<const ast::UnaryExpr*>(input))
        {
            const opt<ConstantValue> unaryValue = operand(expr->operand.get());
            if (!unaryValue)
            {
                return std::nullopt;
            }
            return std::visit(
                [&]<typename T0>(const T0& value) -> opt<ConstantValue>
                {
                    using T = std::remove_cvref_t<T0>;

                    if constexpr (std::is_same_v<T, jboolean>)
                    {
                        if (expr->op == ast::UnaryOp::Not)
                        {
                            return ConstantValue{!value};
                        }
                    } else if constexpr (std::is_arithmetic_v<T>)
                    {
                        using Promoted = std::conditional_t<
                            std::is_same_v<T, jbyte> || std::is_same_v<T, jshort> || std::is_same_v<T, jchar>, jint, T>;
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
                                    {
                                        return ConstantValue{promoted};
                                    }
                                }
                                return ConstantValue{static_cast<Promoted>(-promoted)};
                            case ast::UnaryOp::Complement:
                                if constexpr (std::is_integral_v<Promoted>)
                                {
                                    return ConstantValue{static_cast<Promoted>(~promoted)};
                                }
                                break;
                            case ast::UnaryOp::Not:
                                break;
                        }
                    }

                    return std::nullopt;
                },
                *unaryValue);
        }

        if (const auto* expr = dynamic_cast<const ast::BinaryExpr*>(input))
        {
            if (dynamic_cast<const ast::AssignExpr*>(expr))
            {
                return std::nullopt;
            }

            const opt<ConstantValue> left = operand(expr->left.get());
            const opt<ConstantValue> right = operand(expr->right.get());
            if (!left || !right)
            {
                return std::nullopt;
            }

            if (const auto* logical = dynamic_cast<const ast::LogicalExpr*>(expr))
            {
                const jboolean* lhs = std::get_if<jboolean>(&*left);
                const jboolean* rhs = std::get_if<jboolean>(&*right);
                if (!lhs || !rhs)
                {
                    return std::nullopt;
                }

                return ConstantValue{logical->op == ast::LogicalOp::And ? *lhs && *rhs : *lhs || *rhs};
            }

            const auto* arithmetic = dynamic_cast<const ast::ArithmeticExpr*>(expr);
            const auto* compare = dynamic_cast<const ast::CompareExpr*>(expr);
            const auto* bitwise = dynamic_cast<const ast::BitwiseExpr*>(expr);
            const auto* shift = dynamic_cast<const ast::ShiftExpr*>(expr);
            if (arithmetic && arithmetic->op == ast::ArithmeticOp::Add
                && (std::holds_alternative<ustr>(*left) || std::holds_alternative<ustr>(*right)))
            {
                const opt<ustr> a = constantString(*left);
                const opt<ustr> b = constantString(*right);
                return a && b ? opt<ConstantValue>{*a + *b} : std::nullopt;
            }
            if (compare && (compare->op == ast::CompareOp::Equal || compare->op == ast::CompareOp::NotEqual)
                && left->index() == right->index()
                && (std::holds_alternative<ustr>(*left) || std::holds_alternative<jboolean>(*left)))
            {
                const bool equal = *left == *right;
                return ConstantValue{compare->op == ast::CompareOp::Equal ? equal : !equal};
            }
            if (bitwise && std::holds_alternative<jboolean>(*left) && std::holds_alternative<jboolean>(*right))
            {
                const jboolean a = std::get<jboolean>(*left);
                const jboolean b = std::get<jboolean>(*right);
                switch (bitwise->op)
                {
                    case ast::BitwiseOp::And:
                        return ConstantValue{a && b};
                    case ast::BitwiseOp::Or:
                        return ConstantValue{a || b};
                    case ast::BitwiseOp::Xor:
                        return ConstantValue{a != b};
                }
            }

            const auto hasType = [&]<typename T>(T)
            {
                return std::holds_alternative<T>(*left) || std::holds_alternative<T>(*right);
            };

            PrimitiveType target = PrimitiveType::Int;
            if (shift)
            {
                if (hasType(jdouble{}) || hasType(jfloat{}))
                {
                    return std::nullopt;
                }
                target = std::holds_alternative<jlong>(*left) ? PrimitiveType::Long : PrimitiveType::Int;
            } else if (hasType(jdouble{}))
            {
                target = PrimitiveType::Double;
            } else if (hasType(jfloat{}))
            {
                target = PrimitiveType::Float;
            } else if (hasType(jlong{}))
            {
                target = PrimitiveType::Long;
            }

            const opt<ConstantValue> lhs = castConstantValue(*left, target);
            const opt<ConstantValue> rhs = castConstantValue(*right, target);
            if (!lhs || !rhs)
            {
                return std::nullopt;
            }

            return std::visit(
                [&]<typename T0>(const T0& a) -> opt<ConstantValue>
                {
                    using T = std::remove_cvref_t<T0>;

                    if constexpr (std::is_same_v<T, jint> || std::is_same_v<T, jlong> || std::is_same_v<T, jfloat>
                        || std::is_same_v<T, jdouble>)
                    {
                        const T b = std::get<T>(*rhs);
                        if (compare)
                        {
                            return ConstantValue{compareConstants(a, b, compare->op)};
                        }

                        if constexpr (std::is_integral_v<T>)
                        {
                            using U = std::make_unsigned_t<T>;
                            const U x = static_cast<U>(a);
                            const U y = static_cast<U>(b);
                            if (shift)
                            {
                                constexpr unsigned mask = std::numeric_limits<U>::digits - 1;
                                const unsigned distance = static_cast<unsigned>(y & mask);
                                switch (shift->op)
                                {
                                    case ast::ShiftOp::Left:
                                        return ConstantValue{static_cast<T>(x << distance)};
                                    case ast::ShiftOp::Right:
                                        return ConstantValue{static_cast<T>(a >> distance)};
                                    case ast::ShiftOp::UnsignedRight:
                                        return ConstantValue{static_cast<T>(x >> distance)};
                                }
                            }
                            if (bitwise)
                            {
                                switch (bitwise->op)
                                {
                                    case ast::BitwiseOp::And:
                                        return ConstantValue{static_cast<T>(x & y)};
                                    case ast::BitwiseOp::Or:
                                        return ConstantValue{static_cast<T>(x | y)};
                                    case ast::BitwiseOp::Xor:
                                        return ConstantValue{static_cast<T>(x ^ y)};
                                }
                            }
                            if (!arithmetic)
                                return std::nullopt;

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
                                    {
                                        return std::nullopt;
                                    }
                                    if (a == std::numeric_limits<T>::min() && b == -1)
                                    {
                                        return ConstantValue{a};
                                    }
                                    return ConstantValue{static_cast<T>(a / b)};
                                case ast::ArithmeticOp::Modulo:
                                    if (b == 0)
                                    {
                                        return std::nullopt;
                                    }
                                    if (a == std::numeric_limits<T>::min() && b == -1)
                                    {
                                        return ConstantValue{T{0}};
                                    }
                                    return ConstantValue{static_cast<T>(a % b)};
                            }
                        } else
                        {
                            if (!arithmetic)
                                return std::nullopt;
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
                },
                *lhs);
        }

        if (const auto* expr = dynamic_cast<const ast::CastExpr*>(input))
        {
            opt<TypeId> typeId = useBindings ? result.findWrittenTypeId(expr->castType)
                : constantValueType(expr->castType, sourceUnitId, scopeId);
            if (!typeId)
            {
                return std::nullopt;
            }
            opt<ConstantValue> castingValue = operand(expr->value.get());
            if (!castingValue)
            {
                return std::nullopt;
            }
            if (isType(typeId.value(), JAVA_LANG_STRING))
            {
                return std::holds_alternative<ustr>(*castingValue) ? castingValue : std::nullopt;
            }
            if (expr->castType.primitiveType)
                return castConstantValue(*castingValue, *expr->castType.primitiveType);
            return std::nullopt;
        }

        if (const auto* expr = dynamic_cast<const ast::ConditionalExpr*>(input))
        {
            opt<ConstantValue> condition = operand(expr->condition.get());
            if (!condition)
            {
                return std::nullopt;
            }
            const jboolean* booleanPtr = std::get_if<jboolean>(&condition.value());
            if (booleanPtr == nullptr)
            {
                return std::nullopt;
            }
            const opt<ConstantValue> whenTrue = operand(expr->whenTrue.get());
            const opt<ConstantValue> whenFalse = operand(expr->whenFalse.get());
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
                for (const PrimitiveType type : {PrimitiveType::Byte, PrimitiveType::Short, PrimitiveType::Char})
                {
                    if (hasType(type) && implicitPrimitiveConvert(intValue, type))
                    {
                        return castConstantValue(selected, type);
                    }
                }
            }
            for (const PrimitiveType type : {PrimitiveType::Double, PrimitiveType::Float, PrimitiveType::Long})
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
            const SymbolId varSymbolId = useBindings ? result.findReferenceId(*expr).value_or(SymbolId::Invalid)
                : resolveName(*expr, sourceUnitId, scopeId);
            if (varSymbolId != SymbolId::Invalid && scopeId != ScopeId::Invalid && expr->range)
            {
                const ScopeRecord& scope = queryScope(scopeId);
                const SymbolRecord& referenced = querySymbol(varSymbolId);
                const SourceDeclaration* origin = std::get_if<SourceDeclaration>(&referenced.origin);
                if (scope.kind == ScopeKind::Initializer && scope.owner != SymbolId::Invalid && origin && origin->node
                    && origin->node->range && origin->unit == sourceUnitId
                    && querySymbol(scope.owner).owner == referenced.owner
                    && scope.staticContext == jcutils::contains(referenced.modifiers, FlagType::Static)
                    && origin->node->range->begin.offsetInFile > expr->range->begin.offsetInFile)
                {
                    return std::nullopt;
                }
            }
            return evalConstantVariable(varSymbolId);
        }

        if (const auto* expr = dynamic_cast<const ast::MemberAccessExpr*>(input))
        {
            const auto* receiver = result.findExpression(*expr->receiver);
            const auto receiverSymbol = result.findReferenceId(*expr->receiver);
            if (useBindings && (!receiver || !receiverSymbol || !result.findTypeSymbol(*receiverSymbol)))
                return std::nullopt;
            const SymbolId varSymbolId = useBindings ? result.findReferenceId(*expr).value_or(SymbolId::Invalid)
                : resolveMember(*expr, sourceUnitId, scopeId, true);
            return evalConstantVariable(varSymbolId);
        }

        return std::nullopt;
    }
} // namespace javac::semantic
