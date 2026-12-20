//
// Created by NHCM on 2026/12/20.
//

#include "InstAssembler.h"
#include "main/bytecode/assembler/BCAssembler.h"

namespace javac::bc
{
    void InstAssembler::processReturnStatement(const symbolic::ReturnStatement& stmt)
    {
        if (stmt.value)
        {
            pushOrProcessExpr(*stmt.value);
            auto type = assembler.requireType(stmt.value->type);
            const auto* primitive = std::get_if<PrimitiveType>(&type);
            if (!primitive)
            {
                return emit(Opcode::ARETURN, 1, 0);
            }
            switch (*primitive)
            {
                case PrimitiveType::Boolean:
                case PrimitiveType::Char:
                case PrimitiveType::Byte:
                case PrimitiveType::Short:
                case PrimitiveType::Int:
                    return emit(Opcode::IRETURN, 1, 0);
                case PrimitiveType::Float:
                    return emit(Opcode::FRETURN, 1, 0);
                case PrimitiveType::Double:
                    return emit(Opcode::DRETURN, 2, 0);
                case PrimitiveType::Long:
                    return emit(Opcode::LRETURN, 2, 0);
            }
        }
        return emit(Opcode::RETURN, 0, 0);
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
        emitU2(Opcode::INVOKESPECIAL, pushArguments(statement.arguments, constructor, 1), 0, methodRef);
    }

    void InstAssembler::processIfStatement(const symbolic::IfStatement& statement)
    {
        pushOrProcessExpr(*statement.condition);
        
    }

    void InstAssembler::processSwitchStatement(const symbolic::SwitchStatement& statement)
    {

    }

    void InstAssembler::processWhileStatement(const symbolic::WhileStatement& statement)
    {

    }

    void InstAssembler::processBreakStatement(const symbolic::BreakStatement& statement)
    {

    }

    void InstAssembler::processContinueStatement(const symbolic::ContinueStatement& statement)
    {

    }

}
