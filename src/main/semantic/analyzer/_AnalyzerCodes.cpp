//
// Created by NHCM on 2026/12/12.
//

#include <algorithm>
#include <cmath>
#include <ranges>

#include "SemanticAnalyzer.h"

namespace javac::semantic
{
    opt<ConstantValue> SemanticAnalyzer::evalConstantVariable(SymbolId symbolId)
    {
        if (symbolId == SymbolId::Invalid)
        {
            return std::nullopt;
        }

        const SymbolRecord& symbol = querySymbol(symbolId);
        const auto* variable = std::get_if<VariableSymbol>(&symbol.data);
        if (!variable || variable->kind != VariableKind::Field
            || !jcutils::contains(symbol.modifiers, FlagType::Final))
        {
            return std::nullopt;
        }

        if (const auto visit = constantVariableVisits.find(symbolId); visit != constantVariableVisits.end())
        {
            return visit->second == DfsState::Done ? variable->constantValue : std::nullopt;
        }
        if (variable->constantValue)
        {
            return variable->constantValue;
        }

        const auto* origin = std::get_if<SourceDeclaration>(&symbol.origin);
        const auto* declarator = origin ? dynamic_cast<const ast::VariableDeclarator*>(origin->node) : nullptr;
        if (!declarator || !declarator->initializer || variable->type == TypeId::Invalid)
        {
            return std::nullopt;
        }

        const auto* primitive = std::get_if<PrimitiveType>(&queryType(variable->type));
        const opt<PrimitiveType> target = primitive ? opt{*primitive} : std::nullopt;
        if (!target && !isType(variable->type, STRING))
        {
            return std::nullopt;
        }

        const ScopeId memberScope = queryAsTypeSymbol(symbol.owner).memberScope;
        constantVariableVisits.emplace(symbolId, DfsState::Visiting);
        auto constantValue = evalConstantValue(declarator->initializer.get(), origin->unit, memberScope);
        if (constantValue)
        {
            if (target)
            {
                constantValue = implicitPrimitiveConvert(*constantValue, *target);
            }
            else if (!std::holds_alternative<ustr>(*constantValue))
            {
                constantValue = std::nullopt;
            }
        }

        auto& cachedValue = queryAsVariableSymbol(symbolId).constantValue;
        cachedValue = std::move(constantValue);
        constantVariableVisits.at(symbolId) = DfsState::Done;
        return cachedValue;
    }

    opt<ConstantValue> SemanticAnalyzer::evalConstantValue(const ast::Expr* input,
        SourceUnitId sourceUnitId, ScopeId scopeId)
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
            return std::visit([&]<typename T0>(const T0& value) -> opt<ConstantValue>
            {
                using T = std::remove_cvref_t<T0>;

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

            return std::visit([&]<typename T0>(const T0& a) -> opt<ConstantValue>
            {
                using T = std::remove_cvref_t<T0>;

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
            const SymbolId varSymbolId = resolveName(*expr, sourceUnitId, scopeId);
            return evalConstantVariable(varSymbolId);
        }

        if (const auto* expr = dynamic_cast<const ast::MemberAccessExpr*>(input))
        {
            const SymbolId varSymbolId = resolveMember(*expr, sourceUnitId, scopeId, true);
            return evalConstantVariable(varSymbolId);
        }

        return std::nullopt;
    }

    SymbolId SemanticAnalyzer::resolveName(const ast::NameExpr& input, SourceUnitId sourceUnitId, ScopeId scopeId)
    {
        if (scopeId == ScopeId::Invalid)
        {
            return SymbolId::Invalid;
        }

        const ScopeRecord& scope = queryScope(scopeId);
        const auto entry = scope.variables.find(input.name);
        if (entry != scope.variables.end())
        {
            for (const auto& scopeEntry : entry->second)
            {
                if (scopeEntry.symbol == SymbolId::Invalid)
                {
                    continue;
                }
                if (scopeEntry.visibleFrom
                    && (!input.range || input.range->begin.offsetInFile < scopeEntry.visibleFrom->offsetInFile))
                {
                    continue;
                }
                return scopeEntry.symbol;
            }
        }

        return resolveName(input, sourceUnitId, scope.parent);
    }

    SymbolId SemanticAnalyzer::resolveMember(const ast::MemberAccessExpr& input, SourceUnitId sourceUnitId, ScopeId scopeId,
        bool requireTypeReceiver)
    {
        const auto [receiverType, typeQualified] =
            resolveMemberReceiver(input.receiver.get(), sourceUnitId, scopeId, requireTypeReceiver);
        return lookupField(receiverType, input.name, sourceUnitId, scopeId, typeQualified);
    }

    std::pair<TypeId, bool> SemanticAnalyzer::resolveMemberReceiver(const ast::Expr* input,
        SourceUnitId sourceUnitId, ScopeId scopeId, bool requireTypeReceiver)
    {
        ast::TypeNode ownerType;
        const ast::Expr* currentExpr = input;
        while (const auto* memberExpr = dynamic_cast<const ast::MemberAccessExpr*>(currentExpr))
        {
            auto& part = ownerType.nameParts.emplace_back();
            part.name = memberExpr->name;
            part.range = memberExpr->range;
            currentExpr = memberExpr->receiver.get();
        }
        const auto* nameExpr = dynamic_cast<const ast::NameExpr*>(currentExpr);
        const SymbolId receiverId = nameExpr ? resolveName(*nameExpr, sourceUnitId, scopeId) : SymbolId::Invalid;
        if (!nameExpr || receiverId != SymbolId::Invalid)
        {
            if (requireTypeReceiver || !currentExpr)
            {
                return {TypeId::Invalid, false};
            }

            TypeId receiverType = nameExpr ? queryAsVariableSymbol(receiverId).type
                : resolveExpressionType(*currentExpr, sourceUnitId, scopeId);
            for (auto & namePart : std::views::reverse(ownerType.nameParts))
            {
                const SymbolId fieldId = lookupField(receiverType, namePart.name, sourceUnitId, scopeId, false);
                if (fieldId == SymbolId::Invalid)
                {
                    return {TypeId::Invalid, false};
                }
                receiverType = queryAsVariableSymbol(fieldId).type;
            }
            return {receiverType, false};
        }

        ast::TypeNamePart& part = ownerType.nameParts.emplace_back();
        part.name = nameExpr->name;
        part.range = nameExpr->range;
        ownerType.range = input->range;
        std::ranges::reverse(ownerType.nameParts);

        const TypeId ownerTypeId = resolveType(ownerType, sourceUnitId, scopeId);
        // This synthesized type node does not belong to the source AST.
        result.writtenTypes.erase(&ownerType);
        result.references.erase(&ownerType);
        return {ownerTypeId, true};
    }

    TypeId SemanticAnalyzer::resolveExpressionType(const ast::Expr& input, SourceUnitId sourceUnitId, ScopeId scopeId)
    {
        if (const auto entry = result.expressions.find(&input); entry != result.expressions.end()
            && entry->second.type != TypeId::Invalid)
        {
            return entry->second.type;
        }
        if (const auto* expr = dynamic_cast<const ast::CallExpr*>(&input))
        {
            const SymbolId method = resolveMethod(*expr, sourceUnitId, scopeId);
            return method == SymbolId::Invalid ? TypeId::Invalid : queryAsExecutableSymbol(method).returnType;
        }
        if (const auto* expr = dynamic_cast<const ast::NameExpr*>(&input))
        {
            const SymbolId variable = resolveName(*expr, sourceUnitId, scopeId);
            return variable == SymbolId::Invalid ? TypeId::Invalid : queryAsVariableSymbol(variable).type;
        }
        if (const auto* expr = dynamic_cast<const ast::MemberAccessExpr*>(&input))
        {
            const SymbolId field = resolveMember(*expr, sourceUnitId, scopeId);
            return field == SymbolId::Invalid ? TypeId::Invalid : queryAsVariableSymbol(field).type;
        }
        if (const auto* expr = dynamic_cast<const ast::ParenExpr*>(&input))
        {
            return expr->expression ? resolveExpressionType(*expr->expression, sourceUnitId, scopeId) : TypeId::Invalid;
        }
        if (const auto* expr = dynamic_cast<const ast::CastExpr*>(&input))
        {
            return expr->additionalBounds.empty() ? resolveType(expr->castType, sourceUnitId, scopeId) : TypeId::Invalid;
        }
        if (dynamic_cast<const ast::BooleanExpr*>(&input)) return typeBoolean();
        if (dynamic_cast<const ast::ByteExpr*>(&input))    return typeByte();
        if (dynamic_cast<const ast::ShortExpr*>(&input))   return typeShort();
        if (dynamic_cast<const ast::CharExpr*>(&input))    return typeChar();
        if (dynamic_cast<const ast::IntExpr*>(&input))     return typeInt();
        if (dynamic_cast<const ast::LongExpr*>(&input))    return typeLong();
        if (dynamic_cast<const ast::FloatExpr*>(&input))   return typeFloat();
        if (dynamic_cast<const ast::DoubleExpr*>(&input))  return typeDouble();
        return TypeId::Invalid;
    }

    bool SemanticAnalyzer::sameInvocationType(TypeId left, TypeId right)
    {
        if (left == TypeId::Invalid || right == TypeId::Invalid)
        {
            return false;
        }
        if (left == right)
        {
            return true;
        }

        const TypeRecord& leftType = queryType(left);
        const TypeRecord& rightType = queryType(right);
        if (const auto* a = std::get_if<ArrayType>(&leftType))
        {
            const auto* b = std::get_if<ArrayType>(&rightType);
            return b && sameInvocationType(a->component, b->component);
        }
        const auto* a = std::get_if<DeclaredType>(&leftType);
        const auto* b = std::get_if<DeclaredType>(&rightType);
        return a && b && a->declaration == b->declaration && a->isRaw == b->isRaw
            && (a->enclosingType == b->enclosingType || sameInvocationType(a->enclosingType, b->enclosingType))
            && std::ranges::equal(a->arguments, b->arguments,
                [&](TypeId first, TypeId second) { return sameInvocationType(first, second); });
    }

    SymbolId SemanticAnalyzer::resolveMethod(const ast::CallExpr& input, SourceUnitId sourceUnitId, ScopeId scopeId)
    {
        if (!input.typeArguments.empty())
        {
            return SymbolId::Invalid;
        }

        const std::vector<ScopeEntry>* candidates = nullptr;
        bool requireStatic = false;
        if (const auto* expr = dynamic_cast<const ast::NameExpr*>(input.callee.get()))
        {
            for (ScopeId current = scopeId; current != ScopeId::Invalid; current = queryScope(current).parent)
            {
                const ScopeRecord& scope = queryScope(current);
                if (scope.kind == ScopeKind::Executable || scope.kind == ScopeKind::Initializer)
                {
                    requireStatic |= jcutils::contains(querySymbol(scope.owner).modifiers, FlagType::Static);
                }
                const auto entry = scope.methods.find(expr->name);
                if (entry != scope.methods.end())
                {
                    candidates = &entry->second;
                    break;
                }
            }
        }
        else if (const auto* memberExpr = dynamic_cast<const ast::MemberAccessExpr*>(input.callee.get()))
        {
            const auto [receiverType, typeQualified] = resolveMemberReceiver(memberExpr->receiver.get(), sourceUnitId, scopeId);
            if (receiverType == TypeId::Invalid)
            {
                return SymbolId::Invalid;
            }
            const auto* declared = std::get_if<DeclaredType>(&queryType(receiverType));
            if (!declared)
            {
                return SymbolId::Invalid;
            }
            const ScopeId memberScope = queryAsTypeSymbol(declared->declaration).memberScope;
            if (memberScope != ScopeId::Invalid)
            {
                const ScopeNames& methods = queryScope(memberScope).methods;
                const auto entry = methods.find(memberExpr->name);
                if (entry != methods.end())
                {
                    candidates = &entry->second;
                }
            }
            requireStatic = typeQualified;
        }
        if (!candidates)
        {
            return SymbolId::Invalid;
        }

        std::vector<TypeId> argumentTypes;
        argumentTypes.reserve(input.arguments.size());
        for (const auto& argument : input.arguments)
        {
            const TypeId type = resolveExpressionType(*argument, sourceUnitId, scopeId);
            if (type == TypeId::Invalid)
            {
                return SymbolId::Invalid;
            }
            argumentTypes.push_back(type);
        }

        SymbolId match = SymbolId::Invalid;
        for (const auto& candidate : *candidates)
        {
            if (candidate.symbol == SymbolId::Invalid)
            {
                continue;
            }
            const SymbolRecord& symbol = querySymbol(candidate.symbol);
            const auto* method = std::get_if<ExecutableSymbol>(&symbol.data);
            if (!method || method->kind == ExecutableKind::Constructor || !method->typeParameters.empty()
                || (requireStatic && !jcutils::contains(symbol.modifiers, FlagType::Static))
                || !isTypeAccessible(candidate.symbol, sourceUnitId, scopeId)
                || !std::ranges::equal(argumentTypes, method->parameters, [&](TypeId argument, SymbolId parameter)
                {
                    return sameInvocationType(argument, queryAsVariableSymbol(parameter).type);
                }))
            {
                continue;
            }
            if (match != SymbolId::Invalid)
            {
                return SymbolId::Invalid;
            }
            match = candidate.symbol;
        }
        return match;
    }

    SymbolId SemanticAnalyzer::lookupField(TypeId receiverType, const ustr& name, SourceUnitId sourceUnitId,
        ScopeId scopeId, bool requireStatic)
    {
        if (receiverType == TypeId::Invalid)
        {
            return SymbolId::Invalid;
        }

        const auto* declaredType = std::get_if<DeclaredType>(&queryType(receiverType));
        if (!declaredType)
        {
            return SymbolId::Invalid;
        }
        const ScopeId memberScope = queryAsTypeSymbol(declaredType->declaration).memberScope;
        if (memberScope == ScopeId::Invalid)
        {
            return SymbolId::Invalid;
        }

        const ScopeNames& variables = queryScope(memberScope).variables;
        const auto entry = variables.find(name);
        if (entry == variables.end() || entry->second.size() != 1)
        {
            return SymbolId::Invalid;
        }
        const SymbolId symbolId = entry->second.front().symbol;
        if (symbolId == SymbolId::Invalid)
        {
            return SymbolId::Invalid;
        }

        const SymbolRecord& symbol = querySymbol(symbolId);
        const auto* variable = std::get_if<VariableSymbol>(&symbol.data);
        if (!variable || variable->kind != VariableKind::Field
            || (requireStatic && !jcutils::contains(symbol.modifiers, FlagType::Static))
            || !isTypeAccessible(symbolId, sourceUnitId, scopeId))
        {
            return SymbolId::Invalid;
        }
        return symbolId;
    }
} // javac
