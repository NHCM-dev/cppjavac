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
            trackLocalAnnotations(declaration, *declarator);
            if (declarator->initializer)
            {
                pushOrProcessExpr(*declarator->initializer);
                storeLocal(declarator->symbol->id);
                recordDebugLocal(declarator->symbol->id);
            }
        }
    }

    void InstAssembler::registerGotoTargets(const symbolic::Statement& statement, GotoRegion& region)
    {
        if (const auto* block = dynamic_cast<const symbolic::BlockStatement*>(&statement))
        {
            for (const auto& child : block->statements)
                registerGotoTargets(*child, region);
        }
        else if (const auto* label = dynamic_cast<const symbolic::LabeledStatement*>(&statement))
        {
            if (label->gotoTarget)
            {
                gotoTargets.emplace(label->id, JumpTarget{makeLabel(), cleanups.size()});
                region.targets.push_back(label->id);
            }
            registerGotoTargets(*label->statement, region);
        }
    }

    void InstAssembler::bindGotoLabel(const symbolic::LabeledStatement& statement, const GotoRegion& region)
    {
        const auto id = gotoTargets.at(statement.id).label;
        auto& label = labels.at(id.index);
        const bool needsSeed = !reachable && !label.incomingDepth && statement.gotoEntryLocals.has_value();
        if (reachable)
            mergeLabel(label, stackDepth);
        else if (needsSeed)
        {
            // The first reachable predecessor can be later in source order.
            label.locals = region.locals;
            label.stack = region.stack;
            label.incomingDepth = static_cast<uint16_t>(label.stack.size());
            // A source label in a constructor follows its explicit or implicit super call.
            if (!label.locals.empty() && label.locals.front().tag == VerificationTypeTag::UninitializedThis)
                label.locals.front() = receiverType;
        }

        if (label.incomingDepth && statement.gotoEntryLocals)
        {
            for (const auto& [symbol, slot] : locals)
            {
                const auto& variable = assembler.requireVariable(symbol);
                if (variable.kind != semantic::VariableKind::Local || !assembler.requireSymbol(symbol).file)
                    continue;
                const bool assigned = std::ranges::binary_search(*statement.gotoEntryLocals, symbol);
                if (!assigned && slot.slot < label.locals.size())
                    label.locals[slot.slot] = {};
                else if (assigned && needsSeed)
                {
                    if (label.locals.size() <= slot.slot)
                        label.locals.resize(slot.slot + 1);
                    label.locals[slot.slot] = frameType(variable.type);
                }
            }
        }
        bindLabel(id);
    }

    void InstAssembler::processLabeledStatement(const symbolic::LabeledStatement& statement, const GotoRegion* region)
    {
        if (region && statement.gotoTarget)
            bindGotoLabel(statement, *region);
        if (reachable)
            recordLine(statement);
        const auto end = makeLabel();
        breakTargets.emplace(statement.id, JumpTarget{end, cleanups.size()});
        if (region)
            processPlainStatement(*statement.statement, *region);
        else if (reachable)
            processStatement(*statement.statement);
        breakTargets.erase(statement.id);
        bindLabel(end);
    }

    void InstAssembler::processPlainStatement(const symbolic::Statement& statement, const GotoRegion& region)
    {
        if (const auto* block = dynamic_cast<const symbolic::BlockStatement*>(&statement))
        {
            if (reachable)
                recordLine(statement);
            processBlockContents(*block, region);
        }
        else if (const auto* label = dynamic_cast<const symbolic::LabeledStatement*>(&statement))
        {
            processLabeledStatement(*label, &region);
        }
        else if (reachable)
        {
            processStatement(statement);
        }
        else if (const auto* declaration = dynamic_cast<const symbolic::DeclStatement*>(&statement);
            declaration && !region.targets.empty())
        {
            // Jumping past a declaration skips its initializer, but later assignments still need a slot.
            if (const auto* variable = dynamic_cast<const symbolic::VariableDecl*>(declaration->declaration.get()))
                for (const auto& declarator : variable->declarators)
                    allocateLocal(declarator->symbol->id);
        }
    }

    void InstAssembler::processBlockContents(const symbolic::BlockStatement& block, const GotoRegion& region,
        bool methodBody)
    {
        const auto debugStart = activeDebugLocals.size();
        const auto annotatedStart = annotatedLocals.size();
        for (const auto& child : block.statements)
            processPlainStatement(*child, region);
        if (methodBody && reachable)
        {
            if (returnType != semantic::TypeId::Invalid && !assembler.isVoid(returnType))
            {
                requireVerifiableConstantEdges();
                throw std::logic_error("Non-void method reached the end of its body");
            }
            // The implicit return is still inside the method body's local scopes.
            emit(Opcode::RETURN);
        }
        finishDebugScope(debugStart);
        finishLocalAnnotationScope(annotatedStart);
    }

    void InstAssembler::processBlock(const symbolic::BlockStatement& block, bool methodBody)
    {
        GotoRegion region;
        registerGotoTargets(block, region);
        if (!region.targets.empty())
        {
            region.locals = initializedLocals;
            region.stack = operandStack;
        }
        processBlockContents(block, region, methodBody);
        for (const auto label : region.targets)
            gotoTargets.erase(label);
    }
}
