//
// Created by NHCM on 2026/12/14.
//

#include "InstAssembler.h"

#include "BCAssembler.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

#include "main/util/DataUtil.h"

namespace javac::bc
{
    using symbolic::Dispatch;

    InstAssembler::InstAssembler(BCAssembler& assembler, ClassFileGenerator& generator, bool isStatic)
        : assembler(assembler), generator(generator), maxLocals(isStatic ? 0 : 1)
    {
    }

    InstAssembler::ValueKind InstAssembler::valueKind(semantic::TypeId type) const
    {
        const auto& record = assembler.requireType(type);
        if (const auto* primitive = std::get_if<PrimitiveType>(&record))
        {
            switch (*primitive)
            {
                case PrimitiveType::Long: return ValueKind::Long;
                case PrimitiveType::Double: return ValueKind::Double;
                case PrimitiveType::Float: return ValueKind::Float;
                default: return ValueKind::Int;
            }
        }
        return ValueKind::Reference;
    }

    uint16_t InstAssembler::slotWidth(ValueKind kind) noexcept
    {
        return kind == ValueKind::Long || kind == ValueKind::Double ? 2 : 1;
    }

    void InstAssembler::allocateLocal(semantic::SymbolId symbol)
    {
        const auto& variable = assembler.requireVariable(symbol);
        const ValueKind kind = valueKind(variable.type);
        const uint16_t width = slotWidth(kind);
        if (width > std::numeric_limits<uint16_t>::max() - maxLocals)
        {
            throw std::length_error("Method exceeds JVM local slot limit");
        }
        if (!locals.try_emplace(symbol, Local{maxLocals, kind}).second)
        {
            throw std::logic_error("Local variable already has a slot");
        }
        maxLocals += width;
    }

    const InstAssembler::Local& InstAssembler::local(semantic::SymbolId symbol) const
    {
        return locals.at(symbol);
    }

    void InstAssembler::loadLocal(semantic::SymbolId symbol)
    {
        emitLocalAccess(local(symbol), false);
    }

    void InstAssembler::storeLocal(semantic::SymbolId symbol)
    {
        emitLocalAccess(local(symbol), true);
    }

    void InstAssembler::emitLocalAccess(const Local& variable, bool store)
    {
        const auto kind = static_cast<uint8_t>(variable.kind);
        // JVM load/store families both follow the Int, Long, Float, Double, Reference order.
        const auto base = static_cast<uint8_t>(store ? Opcode::ISTORE : Opcode::ILOAD);
        const auto compact = static_cast<uint8_t>(store ? Opcode::ISTORE_0 : Opcode::ILOAD_0);
        const auto opcode = static_cast<Opcode>(base + kind);
        const uint16_t width = slotWidth(variable.kind);
        const uint16_t popped = store ? width : 0;
        const uint16_t pushed = store ? 0 : width;
        if (variable.slot <= 3)
        {
            emit(static_cast<Opcode>(compact + kind * 4 + variable.slot), popped, pushed);
        }
        else if (variable.slot <= std::numeric_limits<uint8_t>::max())
        {
            const auto operand = static_cast<uint8_t>(variable.slot);
            emit(opcode, popped, pushed, operand);
        }
        else
        {
            updateStack(popped, pushed);
            hexGen.writeU1(static_cast<uint8_t>(Opcode::WIDE));
            hexGen.writeU1(static_cast<uint8_t>(opcode));
            hexGen.writeU2(variable.slot);
        }
    }

    void InstAssembler::updateStack(uint16_t popped, uint16_t pushed)
    {
        if (popped > stackDepth)
        {
            throw std::logic_error("JVM operand stack underflow");
        }
        const uint32_t depth = static_cast<uint32_t>(stackDepth) - popped + pushed;
        if (depth > std::numeric_limits<uint16_t>::max())
        {
            throw std::length_error("Method exceeds JVM operand stack limit");
        }
        stackDepth = static_cast<uint16_t>(depth);
        maxStack = std::max(maxStack, stackDepth);
    }

    void InstAssembler::emitU2(Opcode opcode, uint16_t operand, uint16_t popped, uint16_t pushed)
    {
        emit(opcode, popped, pushed, static_cast<uint8_t>(operand >> 8), static_cast<uint8_t>(operand));
    }

    std::size_t InstAssembler::position() const noexcept
    {
        return hexGen.position();
    }

    const ByteArray& InstAssembler::bytes() const noexcept
    {
        return hexGen.bytes();
    }

    void InstAssembler::pushThis()
    {
        emit(Opcode::ALOAD_0, 0, 1);
    }

    void InstAssembler::processVarDecl(const symbolic::VariableDecl& declaration)
    {
        for (const auto& declarator : declaration.declarators)
        {
            allocateLocal(declarator->symbol->id);
            if (declarator->initializer)
            {
                pushOrProcessExpr(*declarator->initializer);
                storeLocal(declarator->symbol->id);
            }
        }
    }

    void InstAssembler::processExprStatement(const symbolic::ExprStatement& statement)
    {
        const auto depth = stackDepth;
        pushOrProcessExpr(*statement.expression);
        if (stackDepth == depth + 1)
            emit(Opcode::POP, 1);
        else if (stackDepth == depth + 2)
            emit(Opcode::POP2, 2);
        else if (stackDepth != depth)
            throw std::logic_error("Unexpected expression statement stack effect");
    }

    uint16_t InstAssembler::pushArguments(std::span<const uptr<symbolic::Expr>> arguments, const semantic::ExecutableSymbol& executable,
        uint16_t consumed)
    {
        std::size_t parameter = 0;
        const auto push = [&](const symbolic::Expr& argument, semantic::TypeId formal)
        {
            const auto width = slotWidth(valueKind(formal));
            if (width > std::numeric_limits<uint16_t>::max() - consumed)
                throw std::length_error("Method invocation exceeds JVM argument slot limit");
            const auto depth = stackDepth;
            pushOrProcessExpr(argument);
            if (stackDepth != depth + width)
                throw std::logic_error("Argument did not produce the expected operand stack slots");
            consumed += width;
        };

        bool hasEnclosingParameter = executable.externalEnclosingParameter != semantic::TypeId::Invalid;
        for (const auto& argument : arguments)
        {
            if (hasEnclosingParameter)
            {
                push(*argument, executable.externalEnclosingParameter);
                hasEnclosingParameter = false;
                continue;
            }
            if (parameter == executable.parameters.size())
                throw std::logic_error("Too many arguments in symbolic AST invocation");
            push(*argument, assembler.requireVariable(executable.parameters[parameter++]).type);
        }
        if (hasEnclosingParameter || parameter != executable.parameters.size())
            throw std::logic_error("Missing arguments in symbolic AST invocation");
        return consumed;
    }

    void InstAssembler::processConstructorCallStatement(const symbolic::ConstructorCallStatement& statement)
    {
        const auto& symbol = *BCAssembler::requireInvocation(statement).target;
        const auto& constructor = std::get<semantic::ExecutableSymbol>(symbol.data);
        const auto& owner = assembler.requireTypeSymbol(symbol.owner);
        if (statement.qualifier)
            throw std::logic_error("Qualified constructor invocation bytecode is not implemented");

        const uint16_t methodRef = generator.addMethodRef(
            BCAssembler::internalClassName(owner), INIT_METHOD, assembler.getDescriptor(constructor));
        pushThis();
        emitU2(Opcode::INVOKESPECIAL, methodRef, pushArguments(statement.arguments, constructor, 1), 0);
    }

    void InstAssembler::pushOrProcessExpr(const symbolic::Expr& expression)
    {
        const symbolic::Expr& value = BCAssembler::unparenthesized(expression);
        if (const auto* call = dynamic_cast<const symbolic::CallExpr*>(&value))
        {
            return pushOrProcessCallExpr(*call);
        }
        if (dynamic_cast<const symbolic::ThisExpr*>(&value))
        {
            return pushThis();
        }
        if (const auto* name = dynamic_cast<const symbolic::NameExpr*>(&value))
        {
            return pushNameExpr(*name);
        }
        if (const auto* memberAccess = dynamic_cast<const symbolic::MemberAccessExpr*>(&value))
        {
            return pushMemberAccessExpr(*memberAccess);
        }
        if (dynamic_cast<const symbolic::NullExpr*>(&value))
        {
            return emit(Opcode::ACONST_NULL, 0, 1);
        }
        if (const auto* str = dynamic_cast<const symbolic::StringExpr*>(&value))
        {
            uint16_t index = generator.addString(str->value);
            if (index > 255)
            {
                return emitU2(Opcode::LDC_W, 0, 1, index);
            }
            return emit(Opcode::LDC_W, 0, 1, static_cast<uint8_t>(index));
        }

        pushNumber(value);
    }

    void InstAssembler::pushNameExpr(const symbolic::NameExpr& nameExpr)
    {
        if (nameExpr.reference)
        {
            if (const auto* var = std::get_if<semantic::VariableSymbol>(&nameExpr.reference->data))
            {
                switch (var->kind)
                {
                    case semantic::VariableKind::Field:
                    case semantic::VariableKind::EnumConstant:
                    case semantic::VariableKind::RecordComponent:
                    {
                        const auto& field = *nameExpr.reference;
                        const auto& owner = assembler.requireTypeSymbol(field.owner);
                        uint16_t fieldRef = generator.addFieldRef(
                            BCAssembler::internalClassName(owner),
                            field.name,
                            assembler.getDescriptor(var->type));
                        uint16_t width = slotWidth(valueKind(var->type));
                        if (var->kind == semantic::VariableKind::EnumConstant
                            || jcutils::contains(field.modifiers, FlagType::Static))
                        {
                            emitU2(Opcode::GETSTATIC, fieldRef, 0, width);
                        }
                        else
                        {
                            pushThis();
                            emitU2(Opcode::GETFIELD, fieldRef, 1, width);
                        }
                    }
                    default:
                        return loadLocal(nameExpr.reference->id);
                }
            }
        }
    }

    void InstAssembler::pushMemberAccessExpr(const symbolic::MemberAccessExpr& memberExpr)
    {
        const auto& field = *memberExpr.reference;
        const auto var = std::get<semantic::VariableSymbol>(field.data);

        const auto& receiver = BCAssembler::unparenthesized(*memberExpr.receiver);
        const bool isStatic = var.kind == semantic::VariableKind::EnumConstant
            || jcutils::contains(field.modifiers, FlagType::Static);
        const bool isTypeReceiver = dynamic_cast<const symbolic::TypeReference*>(&receiver) != nullptr;
        const uint16_t width = slotWidth(valueKind(var.type));

        if (!isTypeReceiver)
        {
            if (dynamic_cast<const symbolic::SuperExpr*>(&receiver))
            {
                pushThis();
            } else
            {
                pushOrProcessExpr(receiver);
            }

            if (isStatic)
            {
                emit(Opcode::POP, 1, 0);
            }
        }

        if (const auto* accessor = memberExpr.readAccessor)
        {
            const auto& method = std::get<semantic::ExecutableSymbol>(accessor->data);
            const auto& owner = assembler.requireTypeSymbol(accessor->owner);
            const bool isInterface = owner.kind == semantic::TypeDeclarationKind::Interface
                || owner.kind == semantic::TypeDeclarationKind::Annotation;
            const uint16_t methodRef = generator.addMethodRef(
                BCAssembler::internalClassName(owner),
                accessor->name,
                assembler.getDescriptor(method),
                isInterface);
            emitU2(Opcode::INVOKESTATIC, methodRef, isStatic ? 0 : 1, width);
            return;
        }

        const auto& owner = assembler.requireTypeSymbol(field.owner);
        const uint16_t fieldRef = generator.addFieldRef(
            BCAssembler::internalClassName(owner),
            field.name,
            assembler.getDescriptor(var.type));
        if (isStatic)
        {
            emitU2(Opcode::GETSTATIC, fieldRef, 0, width);
        } else
        {
            emitU2(Opcode::GETFIELD, fieldRef, 1, width);
        }
    }

    void InstAssembler::pushNumber(const symbolic::Expr& expr)
    {
        const auto pushInt = [&](jint value)
        {
            switch (value)
            {
                case -1:
                    return emit(Opcode::ICONST_M1, 0, 1);
                case 0:
                    return emit(Opcode::ICONST_0, 0, 1);
                case 1:
                    return emit(Opcode::ICONST_1, 0, 1);
                case 2:
                    return emit(Opcode::ICONST_2, 0, 1);
                case 3:
                    return emit(Opcode::ICONST_3, 0, 1);
                case 4:
                    return emit(Opcode::ICONST_4, 0, 1);
                case 5:
                    return emit(Opcode::ICONST_5, 0, 1);
                default:
                    if (value >= -128 && value <= 127)
                    {
                        return emit(Opcode::BIPUSH, 0, 1, static_cast<uint8_t>(value));
                    }
                    if (value >= -32768 && value <= 32767)
                    {
                        return emitU2(Opcode::SIPUSH, static_cast<uint16_t>(value), 0, 1);
                    }
                    uint16_t index = generator.addInteger(value);
                    if (index > 255)
                    {
                        return emitU2(Opcode::LDC_W, index, 0, 1);
                    }
                    return emit(Opcode::LDC, 0, 1, static_cast<uint8_t>(index));
            }
        };

        if (const auto* boolean = dynamic_cast<const symbolic::BooleanExpr*>(&expr))
        {
            if (boolean->value)
            {
                return emit(Opcode::ICONST_1, 0, 1);
            }
            return emit(Opcode::ICONST_0, 0, 1);
        }

        if (const auto* integer = dynamic_cast<const symbolic::IntExpr*>(&expr))
        {
            return pushInt(integer->value);
        }
        if (const auto* integer = dynamic_cast<const symbolic::ByteExpr*>(&expr))
        {
            return pushInt(integer->value);
        }
        if (const auto* integer = dynamic_cast<const symbolic::ShortExpr*>(&expr))
        {
            return pushInt(integer->value);
        }
        if (const auto* integer = dynamic_cast<const symbolic::CharExpr*>(&expr))
        {
            return pushInt(integer->value);
        }

        if (const auto* floatN = dynamic_cast<const symbolic::FloatExpr*>(&expr))
        {
            if (floatN->value == 0.0f && !std::signbit(floatN->value))
            {
                return emit(Opcode::FCONST_0, 0, 1);
            }
            if (floatN->value == 1.0f)
            {
                return emit(Opcode::FCONST_1, 0, 1);
            }
            if (floatN->value == 2.0f)
            {
                return emit(Opcode::FCONST_2, 0, 1);
            }
            uint16_t index = generator.addFloat(floatN->value);
            if (index > 255)
            {
                return emitU2(Opcode::LDC_W, index, 0, 1);
            }
            return emit(Opcode::LDC, 0, 1, static_cast<uint8_t>(index));
        }
        if (const auto* doubleN = dynamic_cast<const symbolic::DoubleExpr*>(&expr))
        {
            if (doubleN->value == 0.0 && !std::signbit(doubleN->value))
            {
                return emit(Opcode::DCONST_0, 0, 2);
            }
            if (doubleN->value == 1.0)
            {
                return emit(Opcode::DCONST_1, 0, 2);
            }
            uint16_t index = generator.addDouble(doubleN->value);
            return emitU2(Opcode::LDC2_W, index, 0, 2);
        }

        if (const auto* longN = dynamic_cast<const symbolic::LongExpr*>(&expr))
        {
            if (longN->value == 0L)
            {
                return emit(Opcode::LCONST_0, 0, 2);
            }
            if (longN->value == 1L)
            {
                return emit(Opcode::LCONST_1, 0, 2);
            }
            uint16_t index = generator.addLong(longN->value);
            return emitU2(Opcode::LDC2_W, index, 0, 2);
        }
    }

    void InstAssembler::pushOrProcessCallExpr(const symbolic::CallExpr& call)
    {
        const auto& invocation = BCAssembler::requireInvocation(call);
        const auto& symbol = *invocation.target;
        const auto& method = std::get<semantic::ExecutableSymbol>(symbol.data);
        const auto& owner = assembler.requireTypeSymbol(symbol.owner);
        if (invocation.dispatch == Dispatch::ArrayConstructor)
            throw std::logic_error("Array constructor dispatch is not a method call");

        const auto& callee = BCAssembler::unparenthesized(*call.callee);
        const auto* member = dynamic_cast<const symbolic::MemberAccessExpr*>(&callee);
        const auto* receiver = member && member->receiver ? &BCAssembler::unparenthesized(*member->receiver) : nullptr;
        const bool isStatic = invocation.dispatch == Dispatch::Static;
        if (!isStatic)
        {
            if (!receiver || dynamic_cast<const symbolic::SuperExpr*>(receiver))
                pushThis();
            else
            {
                const auto depth = stackDepth;
                pushOrProcessExpr(*receiver);
                if (stackDepth != depth + 1)
                    throw std::logic_error("Method receiver did not produce a reference");
            }
        }
        else if (receiver && !dynamic_cast<const symbolic::TypeReference*>(receiver))
        {
            throw std::logic_error("Static method calls through value expressions are not implemented");
        }

        const uint16_t argsToPop = pushArguments(call.arguments, method, isStatic ? 0 : 1);
        const uint16_t pushed = assembler.isVoid(method.returnType) ? 0 : slotWidth(valueKind(method.returnType));
        const bool isInterface = owner.kind == semantic::TypeDeclarationKind::Interface
            || owner.kind == semantic::TypeDeclarationKind::Annotation;
        const uint16_t methodRef = generator.addMethodRef(BCAssembler::internalClassName(owner),
            symbol.name, assembler.getDescriptor(method), isInterface);
        switch (invocation.dispatch)
        {
            case Dispatch::Static: emitU2(Opcode::INVOKESTATIC, methodRef, argsToPop, pushed); break;
            case Dispatch::Special: emitU2(Opcode::INVOKESPECIAL, methodRef, argsToPop, pushed); break;
            case Dispatch::Virtual: emitU2(Opcode::INVOKEVIRTUAL, methodRef, argsToPop, pushed); break;
            case Dispatch::Interface:
            {
                if (argsToPop > std::numeric_limits<uint8_t>::max())
                    throw std::length_error("Interface invocation exceeds the JVM argument slot limit");
                emit(Opcode::INVOKEINTERFACE, argsToPop, pushed, static_cast<uint8_t>(methodRef >> 8),
                    static_cast<uint8_t>(methodRef), static_cast<uint8_t>(argsToPop), uint8_t{0});
                break;
            }
            default: throw std::logic_error("Unsupported method dispatch");
        }
    }

    void InstAssembler::processBlock(const symbolic::BlockStatement& block)
    {
        for (const auto& statement : block.statements)
        {
            if (dynamic_cast<const symbolic::EmptyStatement*>(statement.get()))
            {
                emit(Opcode::NOP);
                continue;
            }
            if (const auto* nested = dynamic_cast<const symbolic::BlockStatement*>(statement.get()))
            {
                processBlock(*nested);
                continue;
            }
            if (const auto* local = dynamic_cast<const symbolic::DeclStatement*>(statement.get()))
            {
                const auto* declaration = dynamic_cast<const symbolic::VariableDecl*>(local->declaration.get());
                processVarDecl(*declaration);
                continue;
            }
            if (const auto* expression = dynamic_cast<const symbolic::ExprStatement*>(statement.get()))
            {
                processExprStatement(*expression);
                continue;
            }
            if (const auto* call = dynamic_cast<const symbolic::ConstructorCallStatement*>(statement.get()))
            {
                processConstructorCallStatement(*call);
                continue;
            }
        }
    }
}
