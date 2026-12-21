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
            if (const auto* jump = dynamic_cast<const symbolic::GotoStatement*>(statement.get());
                jump && !targets.contains(jump->label))
                targets.emplace(jump->label, JumpTarget{makeLabel(), cleanups.size()});
        for (const auto& statement : block.statements)
        {
            if (const auto* labeled = dynamic_cast<const symbolic::LabeledStatement*>(statement.get()))
                if (const auto target = gotoBlocks.back().find(labeled->label); target != gotoBlocks.back().end())
                    bindLabel(target->second.label);
            if (reachable)
                processStatement(*statement);
            else if (const auto* declaration = dynamic_cast<const symbolic::DeclStatement*>(statement.get());
                declaration && !gotoBlocks.back().empty())
            {
                // A forward goto can skip initialization while leaving locals in scope at its target.
                if (const auto* variable = dynamic_cast<const symbolic::VariableDecl*>(declaration->declaration.get()))
                    for (const auto& declarator : variable->declarators)
                        allocateLocal(declarator->symbol->id);
            }
        }
        gotoBlocks.pop_back();
        finishDebugScope(debugStart);
        finishLocalAnnotationScope(annotatedStart);
    }
}
