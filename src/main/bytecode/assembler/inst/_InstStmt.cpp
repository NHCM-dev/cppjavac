//
// Created by NHCM on 2026/12/20.
//

#include "InstAssembler.h"
#include "main/bytecode/assembler/BCAssembler.h"

namespace javac::bc
{
    void InstAssembler::processReturnStatement(const symbolic::ReturnStatement& stmt)
    {
        if (!stmt.value)
            return routeExit({});
        pushOrProcessExpr(*stmt.value);
        const auto kind = valueKind(stmt.value->type);
        if (kind == ValueKind::Reference && returnType != semantic::TypeId::Invalid)
            coerceReference(assembler.getClassName(returnType));
        if (!cleanups.empty())
        {
            const auto value = reserveLocal(kind);
            emitLocalAccess(value, true);
            return routeExit({.value = value});
        }
        constexpr Opcode returns[] = {Opcode::IRETURN, Opcode::LRETURN, Opcode::FRETURN, Opcode::DRETURN, Opcode::ARETURN};
        emit(returns[static_cast<std::size_t>(kind)], slotWidth(kind));
        markUnreachable();
    }

    void InstAssembler::processExprStatement(const symbolic::ExprStatement& statement)
    {
        discardExpression(*statement.expression);
    }

    void InstAssembler::discardExpression(const symbolic::Expr& expression)
    {
        const auto& value = BCAssembler::unparenthesized(expression);
        if (const auto* update = dynamic_cast<const symbolic::UpdateExpr*>(&value))
        {
            return processUpdateExpr(*update, false);
        }
        if (const auto* assignment = dynamic_cast<const symbolic::AssignExpr*>(&value))
        {
            return processAssignExpr(*assignment, false);
        }
        const auto depth = stackDepth;
        pushOrProcessExpr(expression);
        if (stackDepth == depth + 1)
            emit(Opcode::POP, 1);
        else if (stackDepth == depth + 2)
            emit(Opcode::POP2, 2);
        else if (stackDepth != depth)
            throw std::logic_error("Unexpected expression statement stack effect");
    }


    void InstAssembler::processConstructorCallStatement(const symbolic::ConstructorCallStatement& statement)
    {
        const auto start = position();
        const auto& symbol = *BCAssembler::requireInvocation(statement).target;
        const auto& constructor = std::get<semantic::ExecutableSymbol>(symbol.data);
        const auto& owner = assembler.requireTypeSymbol(symbol.owner);
        const uint16_t methodRef = generator.addMethodRef(
            BCAssembler::internalClassName(owner), INIT_METHOD, assembler.getDescriptor(constructor));
        pushThis();
        if (statement.qualifier)
            throw std::logic_error("Constructor qualifier must be lowered into the argument list");
        const auto consumed = pushArguments(statement.arguments, constructor, 1);
        collectTypeArguments(TypeAnnotationKind::ConstructorTypeArgument, start, statement.typeArguments);
        emitU2(Opcode::INVOKESPECIAL, consumed, 0, methodRef);
        initializeReceiver();
    }

    void InstAssembler::processIfStatement(const symbolic::IfStatement& statement)
    {
        const auto onFalse = makeLabel();
        branchIfFalse(*statement.condition, onFalse);
        if (reachable)
            processStatement(*statement.thenBranch);
        if (!statement.elseBranch)
        {
            // The false branch skips the body.
            return bindLabel(onFalse);
        }

        const auto end = makeLabel();
        // Only a then branch that falls through needs to skip the else body.
        if (reachable)
            emitJump(end);
        bindLabel(onFalse);
        if (reachable)
            processStatement(*statement.elseBranch);
        bindLabel(end);
    }

    void InstAssembler::processSwitchStatement(const symbolic::SwitchStatement& statement)
    {
        const auto end = makeLabel();
        breakTargets.emplace(statement.id, JumpTarget{end, cleanups.size()});
        processSwitchCases(statement, end);
        breakTargets.erase(statement.id);
        bindLabel(end);
    }

    void InstAssembler::processSwitchCases(const symbolic::SwitchBody& body, LabelId fallback, const YieldTarget* yield)
    {
        const auto annotatedStart = annotatedLocals.size();
        std::vector<LabelId> cases;
        for (std::size_t i = 0; i < body.cases.size(); ++i)
            cases.push_back(makeLabel());
        emitSwitch(body, cases, fallback);
        for (std::size_t i = 0; i < cases.size(); ++i)
        {
            bindLabel(cases[i]);
            if (!reachable)
                continue;
            const auto& group = *body.cases[i];
            if (group.ruleExpr)
            {
                if (yield)
                {
                    pushOrProcessExpr(*group.ruleExpr);
                    emitLocalAccess(yield->result, true);
                    setLocalType(yield->result, yield->type);
                }
                else
                    discardExpression(*group.ruleExpr);
                emitJump(yield ? yield->destination.label : fallback);
            }
            else if (group.ruleStatement)
            {
                processStatement(*group.ruleStatement);
                if (reachable)
                    emitJump(yield ? yield->destination.label : fallback);
            }
            else
            {
                for (const auto& child : group.statements)
                {
                    if (!reachable)
                        break;
                    processStatement(*child);
                }
            }
        }
        finishLocalAnnotationScope(annotatedStart);
    }

    void InstAssembler::processWhileStatement(const symbolic::WhileStatement& statement)
    {
        const auto test = makeLabel();
        const auto end = makeLabel();

        bindLabel(test);
        branchIfFalse(*statement.condition, end);

        breakTargets.emplace(statement.id, JumpTarget{end, cleanups.size()});
        continueTargets.emplace(statement.id, JumpTarget{test, cleanups.size()});
        if (reachable)
            processStatement(*statement.body);
        continueTargets.erase(statement.id);
        breakTargets.erase(statement.id);

        if (reachable)
        {
            emitJump(test);
        }

        bindLabel(end);
    }

    void InstAssembler::processDoWhileStatement(const symbolic::DoWhileStatement& statement)
    {
        const auto body = makeLabel();
        const auto test = makeLabel();
        const auto end = makeLabel();
        bindLabel(body);
        breakTargets.emplace(statement.id, JumpTarget{end, cleanups.size()});
        continueTargets.emplace(statement.id, JumpTarget{test, cleanups.size()});
        processStatement(*statement.body);
        continueTargets.erase(statement.id);
        breakTargets.erase(statement.id);
        bindLabel(test);
        branchIfTrue(*statement.condition, body);
        bindLabel(end);
    }

    void InstAssembler::processForStatement(const symbolic::ForStatement& statement)
    {
        const auto debugStart = activeDebugLocals.size();
        const auto annotatedStart = annotatedLocals.size();
        if (statement.initializerDecl)
            processVarDecl(*statement.initializerDecl);
        for (const auto& initializer : statement.initializerExprs)
            discardExpression(*initializer);

        const auto test = makeLabel();
        const auto update = makeLabel();
        const auto end = makeLabel();
        bindLabel(test);
        if (statement.condition)
            branchIfFalse(*statement.condition, end);
        breakTargets.emplace(statement.id, JumpTarget{end, cleanups.size()});
        continueTargets.emplace(statement.id, JumpTarget{update, cleanups.size()});
        if (reachable)
            processStatement(*statement.body);
        continueTargets.erase(statement.id);
        breakTargets.erase(statement.id);

        bindLabel(update);
        if (reachable)
        {
            for (const auto& expression : statement.updateExprs)
                discardExpression(*expression);
            emitJump(test);
        }
        bindLabel(end);
        finishDebugScope(debugStart);
        finishLocalAnnotationScope(annotatedStart);
    }

    void InstAssembler::routeExit(const Exit& exit)
    {
        const auto depth = exit.target ? exit.target->cleanupDepth : 0;
        if (cleanups.size() > depth)
        {
            const auto label = makeLabel();
            cleanups.back().exits.emplace_back(label, exit);
            return emitJump(label);
        }
        if (exit.target)
            return emitJump(exit.target->label);
        if (exit.value)
        {
            constexpr Opcode returns[] = {Opcode::IRETURN, Opcode::LRETURN, Opcode::FRETURN,
                Opcode::DRETURN, Opcode::ARETURN};
            const auto kind = exit.value->kind;
            emitLocalAccess(*exit.value, false);
            emit(returns[static_cast<std::size_t>(kind)], slotWidth(kind));
        }
        else
            emit(Opcode::RETURN);
        markUnreachable();
    }

    void InstAssembler::emitCleanup(const Cleanup& cleanup)
    {
        if (cleanup.block)
            processBlock(*cleanup.block);
        else
        {
            emitLocalAccess(*cleanup.monitor, false);
            emit(Opcode::MONITOREXIT, 1);
        }
    }

    void InstAssembler::finishCleanup()
    {
        auto cleanup = smove(cleanups.back());
        cleanups.pop_back();
        // Run copies outside the protected range. An abrupt completion from finally replaces the pending exit.
        for (const auto& [label, exit] : cleanup.exits)
        {
            bindLabel(label);
            emitCleanup(cleanup);
            if (reachable)
                routeExit(exit);
        }
    }

    void InstAssembler::processTryStatement(const symbolic::TryStatement& statement)
    {
        const auto done = JumpTarget{makeLabel(), cleanups.size()};
        const auto entryLocals = initializedLocals;
        const auto start = position();
        if (statement.finallyBlock)
            cleanups.push_back({statement.finallyBlock.get(), std::nullopt, {}});
        processBlock(*statement.tryBlock);
        const auto end = position();
        if (reachable)
            routeExit({.target = done});

        std::vector<std::pair<std::size_t, std::size_t>> protectedRanges;
        if (start != end)
        {
            protectedRanges.emplace_back(start, end);
            for (const auto& clause : statement.catches)
            {
                std::vector<uint16_t> catchTypes;
                for (std::size_t i = 0; i < clause->exceptionTypes.size(); ++i)
                {
                    const auto& type = clause->exceptionTypes[i];
                    assembler.collectTypeAnnotations(codeTypeAnnotations,
                        {TypeAnnotationKind::Catch, static_cast<uint16_t>(exceptionTables.size() + i)}, type.get(), {},
                        i == 0 ? std::span<const uptr<symbolic::ModifierFlag>>(clause->modifiers)
                            : std::span<const uptr<symbolic::ModifierFlag>>{});
                    catchTypes.push_back(generator.addClass(assembler.getClassName(type->type)));
                }
                const auto id = clause->symbol->id;
                const auto type = frameType(assembler.requireVariable(id).type);
                const auto handler = position();
                emitExceptionHandler(start, end, entryLocals, type, catchTypes);
                const auto debugStart = activeDebugLocals.size();
                allocateLocal(id);
                storeLocal(id);
                recordDebugLocal(id);
                processBlock(*clause->body);
                finishDebugScope(debugStart);
                protectedRanges.emplace_back(handler, position());
                if (reachable)
                    routeExit({.target = done});
            }
        }

        if (statement.finallyBlock)
        {
            if (!protectedRanges.empty())
            {
                const auto handler = position();
                const uint16_t any[] = {0};
                emitExceptionHandler(start, end, entryLocals, objectFrameType(u"java/lang/Throwable"), any);
                for (std::size_t i = 1; i < protectedRanges.size(); ++i)
                {
                    const auto [first, last] = protectedRanges[i];
                    exceptionTables.push_back({static_cast<uint16_t>(first), static_cast<uint16_t>(last),
                        static_cast<uint16_t>(handler), 0});
                }
                const auto thrown = reserveLocal(ValueKind::Reference);
                emitLocalAccess(thrown, true);

                // The synthetic handler runs this finally with only the enclosing cleanups active.
                auto cleanup = smove(cleanups.back());
                cleanups.pop_back();
                emitCleanup(cleanup);
                if (reachable)
                {
                    emitLocalAccess(thrown, false);
                    emit(Opcode::ATHROW, 1);
                    markUnreachable();
                }
                cleanups.push_back(smove(cleanup));
            }
            finishCleanup();
        }
        bindLabel(done.label);
    }

    void InstAssembler::processSynchronizedStatement(const symbolic::SynchronizedStatement& statement)
    {
        pushOrProcessExpr(*statement.monitorExpr);
        const auto monitor = reserveLocal(ValueKind::Reference);
        emit(Opcode::DUP, 1, 2);
        emitLocalAccess(monitor, true);
        emit(Opcode::MONITORENTER, 1);

        const auto done = JumpTarget{makeLabel(), cleanups.size()};
        const auto entryLocals = initializedLocals;
        const auto start = position();
        cleanups.push_back({nullptr, monitor, {}});
        processBlock(*statement.body);
        const auto end = position();
        if (reachable)
            routeExit({.target = done});
        if (start != end)
        {
            const uint16_t any[] = {0};
            emitExceptionHandler(start, end, entryLocals, objectFrameType(u"java/lang/Throwable"), any);
            emitCleanup(cleanups.back());
            emit(Opcode::ATHROW, 1);
            markUnreachable();
        }
        finishCleanup();
        bindLabel(done.label);
    }

    void InstAssembler::processBreakStatement(const symbolic::BreakStatement& statement)
    {
        const auto target = breakTargets.find(statement.destination);
        if (target == breakTargets.end())
            throw std::logic_error("Missing break target");
        routeExit({.target = target->second});
    }

    void InstAssembler::processContinueStatement(const symbolic::ContinueStatement& statement)
    {
        const auto target = continueTargets.find(statement.destination);
        if (target == continueTargets.end())
            throw std::logic_error("Missing continue target");
        routeExit({.target = target->second});
    }

    void InstAssembler::processStatement(const symbolic::Statement& statement)
    {
        recordLine(statement);
        if (const auto* loop = dynamic_cast<const symbolic::WhileStatement*>(&statement))
            return processWhileStatement(*loop);
        if (const auto* loop = dynamic_cast<const symbolic::DoWhileStatement*>(&statement))
            return processDoWhileStatement(*loop);
        if (const auto* loop = dynamic_cast<const symbolic::ForStatement*>(&statement))
            return processForStatement(*loop);
        if (const auto* sw = dynamic_cast<const symbolic::SwitchStatement*>(&statement))
            return processSwitchStatement(*sw);
        if (const auto* attempt = dynamic_cast<const symbolic::TryStatement*>(&statement))
            return processTryStatement(*attempt);
        if (const auto* lock = dynamic_cast<const symbolic::SynchronizedStatement*>(&statement))
            return processSynchronizedStatement(*lock);
        if (const auto* thrown = dynamic_cast<const symbolic::ThrowStatement*>(&statement))
        {
            pushOrProcessExpr(*thrown->value);
            emit(Opcode::ATHROW, 1);
            return markUnreachable();
        }
        if (const auto* yield = dynamic_cast<const symbolic::YieldStatement*>(&statement))
        {
            const auto target = yieldTargets.at(yield->switchTarget);
            pushOrProcessExpr(*yield->value);
            emitLocalAccess(target.result, true);
            setLocalType(target.result, target.type);
            return routeExit({.target = target.destination});
        }
        if (const auto* init = dynamic_cast<const symbolic::InstanceInitStatement*>(&statement))
            return processBlock(*init->initializer);
        if (const auto* jump = dynamic_cast<const symbolic::BreakStatement*>(&statement))
            return processBreakStatement(*jump);
        if (const auto* jump = dynamic_cast<const symbolic::ContinueStatement*>(&statement))
            return processContinueStatement(*jump);
        if (const auto* jump = dynamic_cast<const symbolic::GotoStatement*>(&statement))
        {
            for (auto block = gotoBlocks.rbegin(); block != gotoBlocks.rend(); ++block)
                if (const auto target = block->find(jump->label); target != block->end())
                    return routeExit({.target = target->second});
            throw std::logic_error("Goto target must be a label in the current or an enclosing block");
        }
        if (const auto* labeled = dynamic_cast<const symbolic::LabeledStatement*>(&statement))
        {
            const auto end = makeLabel();
            breakTargets.emplace(labeled->id, JumpTarget{end, cleanups.size()});
            processStatement(*labeled->statement);
            breakTargets.erase(labeled->id);
            return bindLabel(end);
        }
        if (dynamic_cast<const symbolic::EmptyStatement*>(&statement))
        {
            return emit(Opcode::NOP);
        }
        if (const auto* ret = dynamic_cast<const symbolic::ReturnStatement*>(&statement))
        {
            return processReturnStatement(*ret);
        }
        if (const auto* nested = dynamic_cast<const symbolic::BlockStatement*>(&statement))
        {
            return processBlock(*nested);
        }
        if (const auto* local = dynamic_cast<const symbolic::DeclStatement*>(&statement))
        {
            const auto* declaration = dynamic_cast<const symbolic::VariableDecl*>(local->declaration.get());
            if (declaration)
                return processVarDecl(*declaration);
            if (dynamic_cast<const symbolic::TypeDecl*>(local->declaration.get())
                || dynamic_cast<const symbolic::EmptyDecl*>(local->declaration.get()))
                return;
            throw std::logic_error("Local declaration must be lowered before bytecode generation");
        }
        if (const auto* expression = dynamic_cast<const symbolic::ExprStatement*>(&statement))
        {
            return processExprStatement(*expression);
        }
        if (const auto* call = dynamic_cast<const symbolic::ConstructorCallStatement*>(&statement))
        {
            return processConstructorCallStatement(*call);
        }
        if (const auto* branch = dynamic_cast<const symbolic::IfStatement*>(&statement))
        {
            return processIfStatement(*branch);
        }
        throw std::logic_error("Statement bytecode is not implemented");
    }

}
