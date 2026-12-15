//
// Created by NHCM on 2026/12/14.
//

#include "BCAssembler.h"

#include <algorithm>
#include <limits>
#include <stdexcept>

namespace javac::bc
{
    BCAssembler::InstAssembler::InstAssembler(BCAssembler& assembler, ClassFileGenerator& generator, bool isStatic)
        : assembler(assembler), semantics(assembler.semantics), maxLocals(isStatic ? 0 : 1), generator(generator)
    {
    }

    BCAssembler::InstAssembler::ValueKind BCAssembler::InstAssembler::valueKind(semantic::TypeId type) const
    {
        const auto& record = semantics.types.at(type);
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
        if (std::holds_alternative<semantic::SpecialType>(record))
        {
            throw std::logic_error("Invalid local variable type");
        }
        return ValueKind::Reference;
    }

    uint16_t BCAssembler::InstAssembler::slotWidth(ValueKind kind) noexcept
    {
        return kind == ValueKind::Long || kind == ValueKind::Double ? 2 : 1;
    }

    void BCAssembler::InstAssembler::allocateLocal(semantic::SymbolId symbol)
    {
        const auto& variable = std::get<semantic::VariableSymbol>(semantics.symbols.at(symbol).data);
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

    const BCAssembler::InstAssembler::Local& BCAssembler::InstAssembler::local(semantic::SymbolId symbol) const
    {
        return locals.at(symbol);
    }

    void BCAssembler::InstAssembler::loadLocal(semantic::SymbolId symbol)
    {
        emitLocalAccess(local(symbol), false);
    }

    void BCAssembler::InstAssembler::storeLocal(semantic::SymbolId symbol)
    {
        emitLocalAccess(local(symbol), true);
    }

    void BCAssembler::InstAssembler::emitLocalAccess(const Local& variable, bool store)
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
            const uint8_t operand = static_cast<uint8_t>(variable.slot);
            emit(opcode, popped, pushed, std::span(&operand, 1));
        }
        else
        {
            updateStack(popped, pushed);
            hexGen.writeU1(static_cast<uint8_t>(Opcode::WIDE));
            hexGen.writeU1(static_cast<uint8_t>(opcode));
            hexGen.writeU2(variable.slot);
        }
    }

    void BCAssembler::InstAssembler::updateStack(uint16_t popped, uint16_t pushed)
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

    void BCAssembler::InstAssembler::emit(Opcode opcode, uint16_t popped, uint16_t pushed,
        std::span<const uint8_t> operands)
    {
        if (isVariableLengthOpcode(opcode) || operandCounts(opcode) != operands.size())
        {
            throw std::invalid_argument("Incorrect operands for JVM instruction");
        }
        updateStack(popped, pushed);
        hexGen.writeU1(static_cast<uint8_t>(opcode));
        hexGen.writeBytes(std::as_bytes(operands));
    }

    void BCAssembler::InstAssembler::emitU2(Opcode opcode, uint16_t operand, uint16_t popped, uint16_t pushed)
    {
        const uint8_t operands[] = {static_cast<uint8_t>(operand >> 8), static_cast<uint8_t>(operand)};
        emit(opcode, popped, pushed, operands);
    }

    std::size_t BCAssembler::InstAssembler::position() const noexcept
    {
        return hexGen.position();
    }

    const ByteArray& BCAssembler::InstAssembler::bytes() const noexcept
    {
        return hexGen.bytes();
    }

    void BCAssembler::InstAssembler::processVarDecl(const ast::VariableDecl* varDecl)
    {
        for (const auto& declarator : varDecl->declarators)
        {
            allocateLocal(semantics.declarations.at(&declarator));
            if (declarator.initializer)
            {
                //TODO
            }
        }
    }

    void BCAssembler::InstAssembler::processExprStatement(const ast::ExprStatement* exprStatement)
    {
        //TODO
    }

    void BCAssembler::InstAssembler::processConstructorCallStatement(const ast::ConstructorCallStatement* stmt)
    {
        const semantic::InvocationInfo& invocation = semantics.invocations.at(stmt);
        const auto target = std::get<semantic::SymbolId>(invocation.target);
        const semantic::SymbolRecord& symbol = semantics.symbols.at(target);
        const auto& constructor = std::get<semantic::ExecutableSymbol>(symbol.data);
        const auto& owner = std::get<semantic::TypeSymbol>(semantics.symbols.at(symbol.owner).data);

        // if (stmt->qualifier || invocation.usesVariableArity)
        // {
        //     throw std::logic_error("Constructor call requires additional lowering");
        // }
        //TODO: lowering

        uint16_t methodRef = generator.addMethodRef(
            internalClassName(owner), INIT_METHOD, assembler.getDescriptor(constructor));

        emit(Opcode::ALOAD_0, 0, 1);

        uint16_t consumed = 1;
        for (std::size_t i = 0; i < stmt->arguments.size(); ++i)
        {
            //emitArgument(*stmt->arguments[i], invocation.signature.parameterTypes.at(i));
            //TODO: argument

            const auto& parameter = std::get<semantic::VariableSymbol>(
                semantics.symbols.at(constructor.parameters.at(i)).data);
            consumed += slotWidth(valueKind(parameter.type));
        }

        emitU2(Opcode::INVOKESPECIAL, methodRef, consumed, 0);
    }

    void BCAssembler::InstAssembler::processBlock(const ast::BlockStatement* block)
    {
        for (const auto& stmtUptr : block->statements)
        {
            const ast::Statement* statement = stmtUptr.get();

            if (dynamic_cast<const ast::EmptyStatement*>(statement))
            {
                continue;
            }
            if (const auto* stmt = dynamic_cast<const ast::BlockStatement*>(statement))
            {
                processBlock(stmt);
                continue;
            }
            if (const auto* decl = dynamic_cast<const ast::DeclStatement*>(statement))
            {
                if (const auto* varDecl = dynamic_cast<const ast::VariableDecl*>(decl->declaration.get()))
                {
                    processVarDecl(varDecl);
                    continue;
                }
            }
            if (const auto* stmt = dynamic_cast<const ast::ExprStatement*>(statement))
            {
                processExprStatement(stmt);
                continue;
            }
            if (const auto* stmt = dynamic_cast<const ast::ConstructorCallStatement*>(statement))
            {
                processConstructorCallStatement(stmt);
                continue;
            }
        }
    }


}
