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

    void InstAssembler::processBlock(const symbolic::BlockStatement& block)
    {
        const auto debugStart = activeDebugLocals.size();
        const auto annotatedStart = annotatedLocals.size();
        auto& targets = gotoBlocks.emplace_back();
        for (const auto& statement : block.statements)
            if (const auto* labeled = dynamic_cast<const symbolic::LabeledStatement*>(statement.get()))
                targets.try_emplace(labeled->label, JumpTarget{makeLabel(), cleanups.size()});
        for (const auto& statement : block.statements)
        {
            if (const auto* labeled = dynamic_cast<const symbolic::LabeledStatement*>(statement.get()))
                bindLabel(gotoBlocks.back().at(labeled->label).label);
            if (reachable)
                processStatement(*statement);
        }
        gotoBlocks.pop_back();
        finishDebugScope(debugStart);
        finishLocalAnnotationScope(annotatedStart);
    }
}
