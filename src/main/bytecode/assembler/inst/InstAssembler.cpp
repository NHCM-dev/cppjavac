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
