//
// Created by NHCM on 2026/12/14.
//

#include "InstAssembler.h"

#include "../BCAssembler.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

#include "main/tool/EncodingTool.h"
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
            return valueKind(*primitive);
        }
        return ValueKind::Reference;
    }

    InstAssembler::ValueKind InstAssembler::valueKind(PrimitiveType type)
    {
        switch (type)
        {
            case PrimitiveType::Long: return ValueKind::Long;
            case PrimitiveType::Double: return ValueKind::Double;
            case PrimitiveType::Float: return ValueKind::Float;
            default: return ValueKind::Int;
        }
    }

    uint16_t InstAssembler::slotWidth(ValueKind kind) noexcept
    {
        return kind == ValueKind::Long || kind == ValueKind::Double ? 2 : 1;
    }

    void InstAssembler::allocateLocal(semantic::SymbolId symbol)
    {
        if (locals.contains(symbol))
        {
            throw std::logic_error("Local variable already has a slot");
        }
        locals.emplace(symbol, reserveLocal(valueKind(assembler.requireVariable(symbol).type)));
    }

    InstAssembler::Local InstAssembler::reserveLocal(ValueKind kind)
    {
        const auto width = slotWidth(kind);
        if (width > std::numeric_limits<uint16_t>::max() - maxLocals)
        {
            throw std::length_error("Method exceeds JVM local slot limit");
        }
        const Local result{maxLocals, kind};
        maxLocals += width;
        return result;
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

    void InstAssembler::emitU2(Opcode opcode, uint16_t popped, uint16_t pushed, uint16_t operand)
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

    void InstAssembler::pushInt(jint value)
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
                    return emitU2(Opcode::SIPUSH, 0, 1, static_cast<uint16_t>(value));
                }
                uint16_t index = generator.addInteger(value);
                if (index > 255)
                {
                    return emitU2(Opcode::LDC_W, 0, 1, index);
                }
                return emit(Opcode::LDC, 0, 1, static_cast<uint8_t>(index));
        }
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

    bool InstAssembler::processBlock(const symbolic::BlockStatement& block, semantic::TypeId returnType)
    {
        for (const auto& statement : block.statements)
        {
            if (dynamic_cast<const symbolic::EmptyStatement*>(statement.get()))
            {
                emit(Opcode::NOP);
                continue;
            }
            if (const auto* ret = dynamic_cast<const symbolic::ReturnStatement*>(statement.get()))
            {
                processReturnStatement(*ret);
                continue;
            }
            if (const auto* nested = dynamic_cast<const symbolic::BlockStatement*>(statement.get()))
            {
                if (processBlock(*nested, returnType))
                {
                    return true;
                }
                continue;
            }
            if (const auto* local = dynamic_cast<const symbolic::DeclStatement*>(statement.get()))
            {
                const auto* declaration = dynamic_cast<const symbolic::VariableDecl*>(local->declaration.get());
                if (!declaration)
                {
                    throw std::logic_error("Local declaration bytecode is not implemented");
                }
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
            if (const auto* returned = dynamic_cast<const symbolic::ReturnStatement*>(statement.get()))
            {
                if (returned->value)
                {
                    constexpr Opcode returns[] = {Opcode::IRETURN, Opcode::LRETURN, Opcode::FRETURN,
                        Opcode::DRETURN, Opcode::ARETURN};
                    const auto kind = valueKind(returnType);
                    pushOrProcessExpr(*returned->value);
                    emit(returns[static_cast<std::size_t>(kind)], slotWidth(kind));
                }
                else
                {
                    emit(Opcode::RETURN);
                }
                return true;
            }
            throw std::logic_error("Statement bytecode is not implemented for symbolic node @"
                + std::to_string(static_cast<std::uint32_t>(statement->id)));
        }
        return false;
    }
}
