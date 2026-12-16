//
// Created by NHCM on 2026/12/14.
//

#include "InstAssembler.h"

#include "BCAssembler.h"

#include <algorithm>
#include <limits>
#include <stdexcept>

#include "main/util/DataUtil.h"

namespace javac::bc
{
    InstAssembler::InstAssembler(BCAssembler& assembler, ClassFileGenerator& generator, bool isStatic)
        : assembler(assembler), semantics(assembler.semantics), maxLocals(isStatic ? 0 : 1), generator(generator)
    {
    }

    InstAssembler::ValueKind InstAssembler::valueKind(semantic::TypeId type) const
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

    uint16_t InstAssembler::slotWidth(ValueKind kind) noexcept
    {
        return kind == ValueKind::Long || kind == ValueKind::Double ? 2 : 1;
    }

    void InstAssembler::allocateLocal(semantic::SymbolId symbol)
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

    void InstAssembler::emit(Opcode opcode, uint16_t popped, uint16_t pushed,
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

    void InstAssembler::emitU2(Opcode opcode, uint16_t operand, uint16_t popped, uint16_t pushed)
    {
        const uint8_t operands[] = {static_cast<uint8_t>(operand >> 8), static_cast<uint8_t>(operand)};
        emit(opcode, popped, pushed, operands);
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

    void InstAssembler::processVarDecl(const ast::VariableDecl* varDecl)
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

    void InstAssembler::processExprStatement(const ast::ExprStatement* exprStatement)
    {
        //TODO
    }

    void InstAssembler::processConstructorCallStatement(const ast::ConstructorCallStatement* stmt)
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
            BCAssembler::internalClassName(owner), INIT_METHOD, assembler.getDescriptor(constructor));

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

    void InstAssembler::pushOrProcessExpr(const ast::Expr* expr)
    {
        expr = ast::unparenthesizedExpr(expr);
        if (const auto* cast = dynamic_cast<const ast::CallExpr*>(expr))
        {
            return pushOrProcessCallExpr(cast);
        }
    }

    void InstAssembler::pushOrProcessCallExpr(const ast::CallExpr* expr)
    {
        const semantic::ResolvedExecutableCall call = semantics.requireExecutableCall(*expr);
        const semantic::ExecutableSymbol& method = call.executable;
        bool isStatic = call.isStatic();
        bool isInterface = call.isInterfaceOwner();
        // if (call.invocation.usesVariableArity || expr->arguments.size() != method.parameters.size())
        // {
        //     throw std::logic_error("Method argument packing is not implemented");
        // }

        const auto* member = dynamic_cast<const ast::MemberAccessExpr*>(expr->callee.get());
        const auto* receiver = member ? ast::unparenthesizedExpr(member->receiver.get()) : nullptr;
        const auto* super = dynamic_cast<const ast::SuperExpr*>(receiver);
        const bool isPrivate = jcutils::contains(call.symbol.modifiers, FlagType::Private);
        // if (super && !super->qualifier.empty() && !isInterface)
        // {
        //     throw std::logic_error("Qualified enclosing super calls are not implemented");
        // }

        uint16_t argsToPop = 0;
        if (!isStatic)
        {
            if (!receiver || super || dynamic_cast<const ast::ThisExpr*>(receiver))
            {
                pushThis();
            }
            else
            {
                const auto depth = stackDepth;
                pushOrProcessExpr(receiver);
                // if (stackDepth != static_cast<uint32_t>(depth) + 1)
                // {
                //     throw std::logic_error("Method receiver did not produce a reference");
                // }
            }
            ++argsToPop;
        }
        // else if (receiver && semantics.findExpression(*receiver))
        // {
        //     throw std::logic_error("Static method calls through value expressions are not implemented");
        // }
        for (std::size_t i = 0; i < expr->arguments.size(); ++i)
        {
            const ast::Expr* argument = ast::unparenthesizedExpr(expr->arguments[i].get());
            const ValueKind parameterKind = valueKind(semantics.requireParameter(method, i).type);
            // if (valueKind(semantics.requireExpressionType(*argument)) != parameterKind)
            // {
            //     throw std::logic_error("Method argument conversion is not implemented");
            // }
            const auto width = slotWidth(parameterKind);
            const auto depth = stackDepth;
            pushOrProcessExpr(argument);
            // if (stackDepth != static_cast<uint32_t>(depth) + width)
            // {
            //     throw std::logic_error("Method argument did not produce the expected stack slots");
            // }
            argsToPop += width;
        }

        const auto* specialReturn = std::get_if<semantic::SpecialType>(&semantics.requireType(method.returnType));
        const uint16_t pushed = specialReturn && *specialReturn == semantic::SpecialType::Void
            ? 0 : slotWidth(valueKind(method.returnType));
        const uint16_t methodRef = generator.addMethodRef(BCAssembler::internalClassName(call.owner),
            call.symbol.name, assembler.getDescriptor(method), isInterface);
        if (isStatic)
        {
            emitU2(Opcode::INVOKESTATIC, methodRef, argsToPop, pushed);
        }
        else if (super || isPrivate)
        {
            emitU2(Opcode::INVOKESPECIAL, methodRef, argsToPop, pushed);
        }
        else if (isInterface)
        {
            if (argsToPop > std::numeric_limits<uint8_t>::max())
            {
                throw std::length_error("Interface invocation exceeds the JVM argument slot limit");
            }
            const uint8_t operands[] = {static_cast<uint8_t>(methodRef >> 8), static_cast<uint8_t>(methodRef),
                static_cast<uint8_t>(argsToPop), 0};
            emit(Opcode::INVOKEINTERFACE, argsToPop, pushed, operands);
        }
        else
        {
            emitU2(Opcode::INVOKEVIRTUAL, methodRef, argsToPop, pushed);
        }
    }

    void InstAssembler::processBlock(const ast::BlockStatement* block)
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
