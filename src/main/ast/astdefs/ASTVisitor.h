#ifndef CPPJAVAC_ASTVISITOR_H
#define CPPJAVAC_ASTVISITOR_H

#include <stdexcept>
#include <type_traits>
#include <typeinfo>

#include "Expressions.h"

namespace javac::ast
{
    namespace detail
    {
        // Test the exact dynamic type once per candidate, without walking the base class hierarchy.
        // The same checked cast serves mutable lowering passes and the read-only binder.
        template<class First, class... Rest, class Base, class Visitor>
        decltype(auto) dispatch(Base& node, Visitor& visitor)
        {
            if (typeid(node) == typeid(First))
            {
                using Target = std::conditional_t<std::is_const_v<Base>, const First, First>;
                return visitor(static_cast<Target&>(node));
            }
            if constexpr (sizeof...(Rest) != 0)
                return dispatch<Rest...>(node, visitor);
            else
                throw std::logic_error("Unknown AST node: " + std::string(typeid(node).name()));
        }
    }

    template<class Visitor>
    decltype(auto) visitExpr(auto& node, Visitor&& visitor)
    {
        return detail::dispatch<
            NameExpr, MemberAccessExpr, CallExpr, IntExpr, StringExpr, ThisExpr, AssignExpr, NewExpr, CompareExpr,
            ParenExpr, ArithmeticExpr, BooleanExpr, NullExpr, ConversionExpr, CastExpr, ArrayAccessExpr,
            UnaryExpr, ConditionalExpr, LogicalExpr, InstanceOfExpr, NewArrayExpr, IncDecExpr,
            ArrayInitializerExpr, ClassLiteralExpr, BitwiseExpr, UpdateExpr, UpdateValueExpr, LongExpr,
            DoubleExpr, LambdaExpr, SuperExpr, ShiftExpr, MethodRefExpr, CharExpr, FloatExpr, SwitchExpr,
            ByteExpr, ShortExpr, Annotation, StructureComponentExpr, BinaryExpr>(node, visitor);
    }

    template<class Visitor>
    decltype(auto) visitStatement(auto& node, Visitor&& visitor)
    {
        return detail::dispatch<
            BlockStatement, ExprStatement, ReturnStatement, IfStatement, DeclStatement, ConstructorCallStatement,
            ThrowStatement, ForStatement, EnhancedForStatement, WhileStatement, BreakStatement, TryStatement,
            SwitchStatement, ContinueStatement, AssertStatement, EmptyStatement, InstanceInitStatement,
            DoWhileStatement, LabeledStatement, YieldStatement, GotoStatement, SynchronizedStatement>(node, visitor);
    }
}
#endif
