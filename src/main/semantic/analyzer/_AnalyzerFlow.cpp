#include "SemanticAnalyzer.h"

#include <ranges>

namespace javac::semantic
{
    using analyzer_detail::AssignmentState;
    using analyzer_detail::Branches;
    using analyzer_detail::JumpTarget;

    static AssignmentState merge(AssignmentState left, const AssignmentState& right)
    {
        if (!left.hasFlow())
        {
            return right;
        }
        if (!right.hasFlow())
        {
            return left;
        }
        if (left.reachable && right.reachable)
        {
            std::erase_if(left.assigned, [&](SymbolId symbol)
            {
                return !right.assigned.contains(symbol);
            });
        }
        else if (right.reachable)
        {
            left.assigned = right.assigned;
        }
        left.reachable |= right.reachable;
        left.hypothetical = !left.reachable;
        left.possiblyAssigned.insert(right.possiblyAssigned.begin(), right.possiblyAssigned.end());
        return left;
    }

    class AssignmentFlow
    {
        SemanticResult& result;
        SourceUnitId unitId;
        std::vector<JumpTarget*> targets;
        std::vector<AssignmentState*> yields;
        std::unordered_set<const ast::Expr*> reported;
        std::unordered_set<const ast::Expr*> reportedWrites;
        std::unordered_set<SymbolId> reassigned;
        std::unordered_map<const ast::Expr*, SymbolId> captures;
        std::unordered_set<const ast::Expr*> classCaptures;
        std::vector<std::unordered_set<SymbolId>*> exceptionWrites;
        SymbolId lambdaOwner = SymbolId::Invalid;
        SymbolId capturingClass = SymbolId::Invalid;
        std::unordered_set<SymbolId> blankFields;
        JumpTarget* constructorExit = nullptr;
        SymbolId localFunction = SymbolId::Invalid;
        std::unordered_map<const ast::Expr*, SymbolId> localFunctionReads;

        struct LocalFunctionCall
        {
            const ast::CallExpr* site;
            SymbolId caller;
            SymbolId callee;
            std::unordered_set<SymbolId> assigned;
            bool reachable;
        };
        std::vector<LocalFunctionCall> localFunctionCalls;

        bool outsideLocalFunction(SymbolId function, SymbolId variable) const
        {
            if (function == SymbolId::Invalid || blankFields.contains(variable))
                return false;
            const auto& origin = std::get<SourceDeclaration>(result.requireSymbol(function).origin);
            const auto owner = result.requireSymbol(variable).owner;
            auto scope = result.requireScope(result.requireIntroducedScopeId(*origin.node)).parent;
            for (; scope != ScopeId::Invalid; scope = result.requireScope(scope).parent)
            {
                if (result.requireScope(scope).owner == owner)
                    return true;
            }
            return false;
        }

        bool addLocalFunctionCapture(SymbolId function, SymbolId variable)
        {
            if (!outsideLocalFunction(function, variable))
                return false;
            auto& variables = result.localFunctionCaptures.at(function);
            if (jcutils::contains(variables, variable))
                return false;
            variables.push_back(variable);
            return true;
        }

        void reportRepeatedAssignment(const ast::Expr& input, SymbolId symbol)
        {
            if (reportedWrites.insert(&input).second)
            {
                result.errors.emplace_back(SemanticErrorKind::ReassignedBlankFinal, unitId, input.range,
                                           std::vector<SymbolId>{symbol}, std::vector<TypeId>{}, std::nullopt,
                                           result.symbols.at(symbol).name);
            }
        }

        void checkLoopWrites(const JumpTarget& target, const AssignmentState& backEdge)
        {
            if (!backEdge.hasFlow())
            {
                return;
            }
            for (const auto& [symbol, site] : target.loopWrites)
            {
                if (!target.loopDeclarations.contains(symbol) && backEdge.possiblyAssigned.contains(symbol))
                {
                    reassigned.insert(symbol);
                    const SymbolRecord& record = result.symbols.at(symbol);
                    if (jcutils::contains(record.modifiers, FlagType::Final))
                    {
                        reportRepeatedAssignment(*site, symbol);
                    }
                }
            }
        }

        SymbolId variableAt(const ast::Expr* input) const
        {
            input = ast::unparenthesizedExpr(input);
            const auto reference = result.references.find(input);
            if (reference == result.references.end())
            {
                return SymbolId::Invalid;
            }
            if (blankFields.contains(reference->second))
            {
                if (dynamic_cast<const ast::NameExpr*>(input))
                {
                    return reference->second;
                }
                if (const ast::MemberAccessExpr* member = dynamic_cast<const ast::MemberAccessExpr*>(input))
                {
                    const ast::Expr* receiver = ast::unparenthesizedExpr(member->receiver.get());
                    if (const ast::ThisExpr* self = dynamic_cast<const ast::ThisExpr*>(receiver);
                        self && self->qualifier.empty())
                    {
                        return reference->second;
                    }
                }
            }
            const VariableSymbol* variable = std::get_if<VariableSymbol>(&result.symbols.at(reference->second).data);
            if (variable && (variable->kind == VariableKind::Local || variable->kind == VariableKind::Parameter
                || variable->kind == VariableKind::LambdaParameter || variable->kind == VariableKind::CatchParameter))
            {
                return reference->second;
            }
            return SymbolId::Invalid;
        }

        bool capturedByClass(SymbolId symbol) const
        {
            if (capturingClass == SymbolId::Invalid || blankFields.contains(symbol))
            {
                return false;
            }
            for (SymbolId owner = result.symbols.at(symbol).owner; owner != SymbolId::Invalid;)
            {
                const SymbolRecord& record = result.symbols.at(owner);
                if (std::holds_alternative<TypeSymbol>(record.data))
                {
                    return owner != capturingClass;
                }
                owner = record.owner;
            }
            return false;
        }

        void recordCapture(const ast::Expr& input, SymbolId symbol)
        {
            if (outsideLocalFunction(localFunction, symbol))
            {
                addLocalFunctionCapture(localFunction, symbol);
                localFunctionReads.try_emplace(&input, symbol);
            }
            if (lambdaOwner != SymbolId::Invalid && !blankFields.contains(symbol) && result.symbols.at(symbol).owner != lambdaOwner)
            {
                captures.try_emplace(&input, symbol);
            }
            else if (capturedByClass(symbol))
            {
                captures.try_emplace(&input, symbol);
                classCaptures.insert(&input);
            }
        }

        void write(const ast::Expr& input, SymbolId symbol, AssignmentState& state, bool compound)
        {
            const SymbolRecord& record = result.symbols.at(symbol);
            const VariableSymbol& variable = std::get<VariableSymbol>(record.data);
            const bool tracked = variable.kind == VariableKind::Local || blankFields.contains(symbol);
            const bool wasAssigned = !tracked || state.possiblyAssigned.contains(symbol);
            const bool isFinal = jcutils::contains(record.modifiers, FlagType::Final);
            const bool outerVariable = (lambdaOwner != SymbolId::Invalid && record.owner != lambdaOwner)
                || capturedByClass(symbol);
            if (outsideLocalFunction(localFunction, symbol) && reportedWrites.insert(&input).second)
            {
                result.errors.emplace_back(SemanticErrorKind::AssignmentToFinal, unitId, input.range,
                                           std::vector<SymbolId>{symbol});
            }
            if (compound || wasAssigned || outerVariable)
            {
                reassigned.insert(symbol);
            }
            recordCapture(input, symbol);
            if (state.reachable)
            {
                for (std::unordered_set<SymbolId>* writes : exceptionWrites)
                {
                    writes->insert(symbol);
                }
            }
            for (JumpTarget* loop : targets)
            {
                if (loop->loop && tracked && (!isFinal || !wasAssigned))
                {
                    loop->loopWrites.try_emplace(symbol, &input);
                }
            }
            if (isFinal && outerVariable && variable.kind == VariableKind::Local)
            {
                const SourceDeclaration* origin = std::get_if<SourceDeclaration>(&record.origin);
                const auto* declaration = origin ? dynamic_cast<const ast::VariableDeclarator*>(origin->node) : nullptr;
                if (declaration && !declaration->initializer && reportedWrites.insert(&input).second)
                {
                    result.errors.emplace_back(SemanticErrorKind::AssignmentToFinal, unitId, input.range,
                                               std::vector<SymbolId>{symbol});
                }
            }
            else if (isFinal && (wasAssigned || compound || (blankFields.contains(symbol) && lambdaOwner != SymbolId::Invalid)))
            {
                const auto* origin = std::get_if<SourceDeclaration>(&record.origin);
                const auto* declaration = origin ? dynamic_cast<const ast::VariableDeclarator*>(origin->node) : nullptr;
                if (declaration && !declaration->initializer)
                {
                    reportRepeatedAssignment(input, symbol);
                }
            }
            state.assigned.insert(symbol);
            state.possiblyAssigned.insert(symbol);
        }

        void declarations(const ast::VariableDecl& declaration, AssignmentState& state, bool initialized = false)
        {
            for (const ast::VariableDeclarator& variable : declaration.declarators)
            {
                expression(variable.initializer.get(), state);
                if (const auto binding = result.declarations.find(&variable); binding != result.declarations.end())
                {
                    for (JumpTarget* loop : targets)
                    {
                        if (loop->loop)
                        {
                            loop->loopDeclarations.insert(binding->second);
                        }
                    }
                    if (variable.initializer || initialized)
                    {
                        state.assigned.insert(binding->second);
                        state.possiblyAssigned.insert(binding->second);
                    } else
                    {
                        state.assigned.erase(binding->second);
                        state.possiblyAssigned.erase(binding->second);
                    }
                }
            }
        }

        void jump(const opt<ustr>& label, bool isBreak, AssignmentState& state)
        {
            for (JumpTarget* target : std::views::reverse(targets))
            {
                bool match;
                if (label)
                {
                    match = target->label == *label && (isBreak || target->loop);
                }
                else
                {
                    match = isBreak ? target->unlabeledBreak : target->loop;
                }
                if (match)
                {
                    AssignmentState& exit = isBreak ? target->breaks : target->continues;
                    exit = merge(smove(exit), state);
                    break;
                }
            }
            state.completeAbruptly();
        }

        Branches condition(const ast::Expr* input, AssignmentState state)
        {
            if (const auto known = result.expressions.find(input);
                known != result.expressions.end() && known->second.constantValue)
            {
                if (const bool* value = std::get_if<jboolean>(&*known->second.constantValue))
                {
                    // A constant's impossible outcome is vacuously unassigned at entry. Writes in that arm
                    // can still affect definite unassignment after it.
                    AssignmentState unreachable{.reachable = false, .hypothetical = state.hasFlow()};
                    if (*value)
                    {
                        return {smove(state), smove(unreachable)};
                    }
                    return {smove(unreachable), smove(state)};
                }
            }
            if (const ast::ParenExpr* paren = dynamic_cast<const ast::ParenExpr*>(input))
            {
                return condition(paren->expression.get(), smove(state));
            }
            if (const ast::BooleanExpr* literal = dynamic_cast<const ast::BooleanExpr*>(input))
            {
                AssignmentState unreachable{.reachable = false, .hypothetical = state.hasFlow()};
                if (literal->value)
                {
                    return {smove(state), smove(unreachable)};
                }
                return {smove(unreachable), smove(state)};
            }
            if (const ast::UnaryExpr* unary = dynamic_cast<const ast::UnaryExpr*>(input);
                unary && unary->op == ast::UnaryOp::Not)
            {
                Branches inverted = condition(unary->operand.get(), smove(state));
                return {smove(inverted.whenFalse), smove(inverted.whenTrue)};
            }
            if (const ast::LogicalExpr* logical = dynamic_cast<const ast::LogicalExpr*>(input))
            {
                Branches left = condition(logical->left.get(), smove(state));
                if (logical->op == ast::LogicalOp::And)
                {
                    Branches right = condition(logical->right.get(), smove(left.whenTrue));
                    return {smove(right.whenTrue), merge(smove(right.whenFalse), left.whenFalse)};
                }
                Branches right = condition(logical->right.get(), smove(left.whenFalse));
                return {merge(smove(right.whenTrue), left.whenTrue), smove(right.whenFalse)};
            }
            if (const ast::ConditionalExpr* test = dynamic_cast<const ast::ConditionalExpr*>(input))
            {
                Branches testBranch = condition(test->condition.get(), smove(state));
                Branches left = condition(test->whenTrue.get(), smove(testBranch.whenTrue));
                Branches right = condition(test->whenFalse.get(), smove(testBranch.whenFalse));
                return {merge(smove(left.whenTrue), right.whenTrue), merge(smove(left.whenFalse), right.whenFalse)};
            }
            expression(input, state);
            return {state, smove(state)};
        }

        void expression(const ast::Expr* input, AssignmentState& state)
        {
            if (!input || !state.hasFlow())
            {
                return;
            }
            if (dynamic_cast<const ast::NameExpr*>(input) || dynamic_cast<const ast::MemberAccessExpr*>(input))
            {
                if (const auto* member = dynamic_cast<const ast::MemberAccessExpr*>(input))
                {
                    expression(member->receiver.get(), state);
                }
                const SymbolId symbol = variableAt(input);
                if (symbol == SymbolId::Invalid)
                {
                    return;
                }
                recordCapture(*input, symbol);
                const VariableSymbol& variable = std::get<VariableSymbol>(result.symbols.at(symbol).data);
                if (state.reachable && (variable.kind == VariableKind::Local || blankFields.contains(symbol))
                    && !state.assigned.contains(symbol) && !outsideLocalFunction(localFunction, symbol)
                    && reported.insert(input).second)
                {
                    result.errors.emplace_back(SemanticErrorKind::UninitializedLocal, unitId, input->range,
                                               std::vector<SymbolId>{symbol}, std::vector<TypeId>{}, std::nullopt,
                                               result.symbols.at(symbol).name);
                }
            } else if (const auto* assignment = dynamic_cast<const ast::AssignExpr*>(input))
            {
                const SymbolId target = variableAt(assignment->left.get());
                if (assignment->op != ast::AssignOp::Assign || target == SymbolId::Invalid)
                {
                    expression(assignment->left.get(), state);
                }
                expression(assignment->right.get(), state);
                if (target != SymbolId::Invalid)
                {
                    write(*assignment->left, target, state, assignment->op != ast::AssignOp::Assign);
                }
            } else if (dynamic_cast<const ast::LogicalExpr*>(input) || dynamic_cast<const ast::ConditionalExpr*>(input))
            {
                Branches branches = condition(input, smove(state));
                state = merge(smove(branches.whenTrue), branches.whenFalse);
            } else if (const auto* binary = dynamic_cast<const ast::BinaryExpr*>(input))
            {
                expression(binary->left.get(), state);
                expression(binary->right.get(), state);
            } else if (const auto* paren = dynamic_cast<const ast::ParenExpr*>(input))
            {
                expression(paren->expression.get(), state);
            } else if (const auto* unary = dynamic_cast<const ast::UnaryExpr*>(input))
            {
                expression(unary->operand.get(), state);
            } else if (const auto* increment = dynamic_cast<const ast::IncDecExpr*>(input))
            {
                expression(increment->operand.get(), state);
                const SymbolId target = variableAt(increment->operand.get());
                if (target != SymbolId::Invalid)
                {
                    write(*increment->operand, target, state, true);
                }
            } else if (const auto* cast = dynamic_cast<const ast::CastExpr*>(input))
            {
                expression(cast->value.get(), state);
            } else if (const auto* selection = dynamic_cast<const ast::SwitchExpr*>(input))
            {
                expression(selection->selectorExpr.get(), state);
                AssignmentState exits{.reachable = false}, previous{.reachable = false};
                yields.push_back(&exits);
                for (const auto& branch : selection->cases)
                {
                    auto entry = merge(state, previous);
                    for (const auto& label : branch.labels)
                        expression(label.guardExpr.get(), entry);
                    if (branch.ruleExpr)
                    {
                        expression(branch.ruleExpr.get(), entry);
                        exits = merge(smove(exits), entry);
                    }
                    else if (branch.ruleStatement)
                        statement(branch.ruleStatement.get(), entry);
                    else
                    {
                        for (const auto& child : branch.statements)
                            statement(child.get(), entry);
                        previous = smove(entry);
                    }
                }
                yields.pop_back();
                state = smove(exits);
            } else if (const auto* test = dynamic_cast<const ast::InstanceOfExpr*>(input))
            {
                expression(test->value.get(), state);
            } else if (const auto* access = dynamic_cast<const ast::ArrayAccessExpr*>(input))
            {
                expression(access->arrayExpr.get(), state);
                expression(access->indexExpr.get(), state);
            } else if (const auto* call = dynamic_cast<const ast::CallExpr*>(input))
            {
                expression(call->callee.get(), state);
                for (const auto& argument : call->arguments)
                {
                    expression(argument.get(), state);
                }
                if (const auto* invocation = result.findInvocation(*call))
                {
                    if (const auto* target = std::get_if<SymbolId>(&invocation->target);
                        target && result.localFunctionCaptures.contains(*target))
                        localFunctionCalls.push_back({call, localFunction, *target, state.assigned, state.reachable});
                }
            } else if (const auto* created = dynamic_cast<const ast::NewExpr*>(input))
            {
                expression(created->qualifier.get(), state);
                for (const auto& argument : created->arguments)
                {
                    expression(argument.get(), state);
                }
                if (created->members)
                {
                    analyzeScopedClass(*created, *created->members, state);
                }
            } else if (const auto* array = dynamic_cast<const ast::NewArrayExpr*>(input))
            {
                for (const auto& dimension : array->dimensions)
                {
                    expression(dimension.sizeExpr.get(), state);
                }
                expression(array->initializer.get(), state);
            } else if (const auto* initializer = dynamic_cast<const ast::ArrayInitializerExpr*>(input))
            {
                for (const auto& item : initializer->elements)
                {
                    expression(item.get(), state);
                }
            } else if (const auto* lambda = dynamic_cast<const ast::LambdaExpr*>(input))
            {
                AssignmentState captured = state;
                auto enclosingTargets = std::exchange(targets, {});
                JumpTarget* enclosingExit = std::exchange(constructorExit, nullptr);
                auto enclosingWrites = std::exchange(exceptionWrites, {});
                const auto scope = result.introducedScopes.find(lambda);
                const SymbolId owner = scope == result.introducedScopes.end()
                                           ? SymbolId::Invalid
                                           : result.scopes.at(scope->second).owner;
                const SymbolId enclosingLambda = std::exchange(lambdaOwner, owner);
                expression(lambda->exprBody.get(), captured);
                statement(lambda->blockBody.get(), captured);
                lambdaOwner = enclosingLambda;
                targets = smove(enclosingTargets);
                constructorExit = enclosingExit;
                exceptionWrites = smove(enclosingWrites);
            } else if (const auto* reference = dynamic_cast<const ast::MethodRefExpr*>(input))
            {
                expression(reference->exprQualifier.get(), state);
            }
        }

        // A jump carries local values only across scopes where those locals are visible.
        void retainVisibleLocals(AssignmentState& state, ScopeId scope, const ast::Statement& site) const
        {
            if (!state.hasFlow())
                return;
            std::unordered_set<SymbolId> visible;
            for (; scope != ScopeId::Invalid; scope = result.scopes.at(scope).parent)
                for (const auto& [name, entries] : result.scopes.at(scope).variables)
                    for (const auto& entry : entries)
                        if (!site.range || !entry.visibleFrom
                            || entry.visibleFrom->offsetInFile <= site.range->begin.offsetInFile)
                            visible.insert(entry.symbol);

            const auto hidden = [&](SymbolId id)
            {
                const auto* variable = std::get_if<VariableSymbol>(&result.symbols.at(id).data);
                return variable && variable->kind == VariableKind::Local && !visible.contains(id);
            };
            std::erase_if(state.assigned, hidden);
            std::erase_if(state.possiblyAssigned, hidden);
        }

        void gotoRegion(const ast::Statement& root, AssignmentState& state, ustr_view label)
        {
            std::map<const ast::LabeledStatement*, JumpTarget> labels;
            ast::visitPlainLabels(root, [&](const ast::LabeledStatement& node)
            {
                if (result.introducedScopes.contains(&node) && std::ranges::any_of(result.gotoTargets, [&node](const auto& entry)
                {
                    return entry.second.target == &node;
                }))
                    labels.emplace(&node, JumpTarget{.gotoLabel = &node});
            });
            if (labels.empty())
            {
                statement(&root, state, label, true);
                return;
            }

            const auto entry = state;
            const auto outerTargets = targets.size();
            for (auto& [node, target] : labels)
                targets.push_back(&target);
            bool changed;
            do
            {
                std::vector<AssignmentState> previous;
                for (const auto& [node, target] : labels)
                    previous.push_back(target.breaks);
                state = entry;
                statement(&root, state, label, true);
                changed = !std::ranges::equal(labels, previous, {}, [](const auto& label) -> const AssignmentState&
                {
                    return label.second.breaks;
                });
            } while (changed);
            targets.resize(outerTargets);
        }

        void statement(const ast::Statement* input, AssignmentState& state, ustr_view label = {},
            bool inGotoRegion = false)
        {
            if (!input)
                return;
            const auto* block = dynamic_cast<const ast::BlockStatement*>(input);
            const auto* labeled = dynamic_cast<const ast::LabeledStatement*>(input);
            const bool plain = block || labeled;
            if (!state.hasFlow() && (!plain || !inGotoRegion || result.gotoTargets.empty()))
                return;
            if (plain && !inGotoRegion && !result.gotoTargets.empty())
                return gotoRegion(*input, state, label);

            if (block)
            {
                for (const auto& child : block->statements)
                    statement(child.get(), state, {}, true);
            } else if (const auto* go = dynamic_cast<const ast::GotoStatement*>(input))
            {
                if (const auto destination = result.gotoTargets.find(go); destination != result.gotoTargets.end())
                {
                    for (auto* target : std::views::reverse(targets))
                    {
                        if (target->gotoLabel == destination->second.target)
                        {
                            retainVisibleLocals(state, destination->second.sourceScope, *go);
                            retainVisibleLocals(state, result.introducedScopes.at(target->gotoLabel), *target->gotoLabel);
                            target->breaks = merge(smove(target->breaks), state);
                            break;
                        }
                    }
                }
                state.completeAbruptly();
            } else if (const auto* declaration = dynamic_cast<const ast::DeclStatement*>(input))
            {
                if (const auto* variable = dynamic_cast<const ast::VariableDecl*>(declaration->declaration.get()))
                {
                    declarations(*variable, state);
                }
                else if (const ast::TypeDecl* local = dynamic_cast<const ast::TypeDecl*>(declaration->declaration.get()))
                {
                    analyzeScopedClass(*local, local->members, state);
                }
                else if (const auto* function = dynamic_cast<const ast::MethodDecl*>(declaration->declaration.get()))
                {
                    if (const auto id = result.findDeclarationId(*function))
                    {
                        auto enclosingTargets = std::exchange(targets, {});
                        auto enclosingWrites = std::exchange(exceptionWrites, {});
                        auto enclosingFields = std::exchange(blankFields, {});
                        auto* enclosingExit = std::exchange(constructorExit, nullptr);
                        const auto enclosingLambda = std::exchange(lambdaOwner, SymbolId::Invalid);
                        const auto enclosingFunction = std::exchange(localFunction, *id);
                        AssignmentState functionState;
                        for (const auto& parameter : function->parameters)
                            expression(parameter->defaultValue.get(), functionState);
                        statement(function->body.get(), functionState);
                        localFunction = enclosingFunction;
                        lambdaOwner = enclosingLambda;
                        constructorExit = enclosingExit;
                        blankFields = smove(enclosingFields);
                        exceptionWrites = smove(enclosingWrites);
                        targets = smove(enclosingTargets);
                    }
                }
            } else if (const auto* child = dynamic_cast<const ast::ExprStatement*>(input))
            {
                expression(child->expression.get(), state);
            } else if (const auto* yield = dynamic_cast<const ast::YieldStatement*>(input))
            {
                expression(yield->value.get(), state);
                if (!yields.empty())
                    *yields.back() = merge(smove(*yields.back()), state);
                state.completeAbruptly();
            } else if (const auto* returned = dynamic_cast<const ast::ReturnStatement*>(input))
            {
                expression(returned->value.get(), state);
                if (constructorExit)
                {
                    constructorExit->breaks = merge(smove(constructorExit->breaks), state);
                }
                state.completeAbruptly();
            } else if (const auto* thrown = dynamic_cast<const ast::ThrowStatement*>(input))
            {
                expression(thrown->value.get(), state);
                state.completeAbruptly();
            } else if (const auto* branch = dynamic_cast<const ast::IfStatement*>(input))
            {
                Branches paths = condition(branch->condition.get(), state);
                statement(branch->thenBranch.get(), paths.whenTrue);
                statement(branch->elseBranch.get(), paths.whenFalse);
                state = merge(smove(paths.whenTrue), paths.whenFalse);
            } else if (const auto* loop = dynamic_cast<const ast::WhileStatement*>(input))
            {
                JumpTarget target{.label = label, .unlabeledBreak = true, .loop = true};
                targets.push_back(&target);
                Branches paths = condition(loop->condition.get(), smove(state));
                statement(loop->body.get(), paths.whenTrue);
                targets.pop_back();
                const AssignmentState backEdge = merge(smove(paths.whenTrue), target.continues);
                checkLoopWrites(target, backEdge);
                if (backEdge.hasFlow())
                {
                    paths.whenFalse.possiblyAssigned.insert(backEdge.possiblyAssigned.begin(),
                                                            backEdge.possiblyAssigned.end());
                }
                state = merge(smove(paths.whenFalse), target.breaks);
            } else if (const auto* loop = dynamic_cast<const ast::DoWhileStatement*>(input))
            {
                JumpTarget target{.label = label, .unlabeledBreak = true, .loop = true};
                targets.push_back(&target);
                statement(loop->body.get(), state);
                Branches paths = condition(loop->condition.get(), merge(smove(state), target.continues));
                targets.pop_back();
                checkLoopWrites(target, paths.whenTrue);
                state = merge(smove(paths.whenFalse), target.breaks);
            } else if (const auto* loop = dynamic_cast<const ast::ForStatement*>(input))
            {
                if (loop->initializerDecl)
                {
                    declarations(*loop->initializerDecl, state);
                }
                for (const auto& expr : loop->initializerExprs)
                {
                    expression(expr.get(), state);
                }
                JumpTarget target{.label = label, .unlabeledBreak = true, .loop = true};
                targets.push_back(&target);
                Branches paths;
                if (loop->condition)
                {
                    paths = condition(loop->condition.get(), smove(state));
                }
                else
                {
                    paths.whenTrue = smove(state);
                    paths.whenFalse.reachable = false;
                }
                statement(loop->body.get(), paths.whenTrue);
                AssignmentState updates = merge(smove(paths.whenTrue), target.continues);
                for (const auto& expr : loop->updateExprs)
                {
                    expression(expr.get(), updates);
                }
                targets.pop_back();
                checkLoopWrites(target, updates);
                if (updates.hasFlow())
                {
                    paths.whenFalse.possiblyAssigned.insert(updates.possiblyAssigned.begin(),
                                                            updates.possiblyAssigned.end());
                }
                state = merge(smove(paths.whenFalse), target.breaks);
            } else if (const auto* loop = dynamic_cast<const ast::EnhancedForStatement*>(input))
            {
                expression(loop->iterableExpr.get(), state);
                AssignmentState body = state;
                JumpTarget target{.label = label, .unlabeledBreak = true, .loop = true};
                targets.push_back(&target);
                declarations(loop->variableDecl, body, true);
                statement(loop->body.get(), body);
                targets.pop_back();
                const AssignmentState backEdge = merge(smove(body), target.continues);
                checkLoopWrites(target, backEdge);
                if (backEdge.hasFlow())
                {
                    state.possiblyAssigned.insert(backEdge.possiblyAssigned.begin(), backEdge.possiblyAssigned.end());
                }
                state = merge(smove(state), target.breaks);
            } else if (labeled)
            {
                for (auto* entry : std::views::reverse(targets))
                {
                    if (entry->gotoLabel != labeled)
                        continue;
                    state = merge(smove(state), entry->breaks);
                    retainVisibleLocals(state, result.introducedScopes.at(labeled), *labeled);
                    if (state.reachable)
                    {
                        auto& locals = result.gotoEntryLocals[labeled];
                        locals.assign(state.assigned.begin(), state.assigned.end());
                        std::ranges::sort(locals);
                    }
                    break;
                }
                if (!state.hasFlow() && result.gotoTargets.empty())
                    return;
                JumpTarget target{.label = labeled->label};
                targets.push_back(&target);
                statement(labeled->statement.get(), state, labeled->label, true);
                targets.pop_back();
                state = merge(smove(state), target.breaks);
            } else if (const auto* brk = dynamic_cast<const ast::BreakStatement*>(input))
            {
                jump(brk->label, true, state);
            } else if (const auto* cont = dynamic_cast<const ast::ContinueStatement*>(input))
            {
                jump(cont->label, false, state);
            } else if (const auto* attempt = dynamic_cast<const ast::TryStatement*>(input))
            {
                std::vector<std::pair<AssignmentState, AssignmentState>> pending;
                if (attempt->finallyBlock)
                {
                    pending.reserve(targets.size());
                    for (JumpTarget* target : targets)
                    {
                        pending.emplace_back(std::exchange(target->breaks, AssignmentState{.reachable = false}),
                                             std::exchange(target->continues, AssignmentState{.reachable = false}));
                    }
                }

                AssignmentState normal = state;
                std::unordered_set<SymbolId> tryWrites;
                exceptionWrites.push_back(&tryWrites);
                for (const ast::TryResource& resource : attempt->resources)
                {
                    if (resource.resourceDecl)
                    {
                        declarations(*resource.resourceDecl, normal);
                    }
                    expression(resource.referenceExpr.get(), normal);
                }
                statement(attempt->tryBlock.get(), normal);
                exceptionWrites.pop_back();
                std::unordered_set<SymbolId> catchWrites;
                exceptionWrites.push_back(&catchWrites);
                for (const ast::CatchClause& clause : attempt->catches)
                {
                    AssignmentState caught = state;
                    caught.possiblyAssigned.insert(tryWrites.begin(), tryWrites.end());
                    statement(clause.body.get(), caught);
                    normal = merge(smove(normal), caught);
                }
                exceptionWrites.pop_back();
                if (attempt->finallyBlock)
                {
                    std::vector<std::pair<AssignmentState, AssignmentState>> jumps;
                    jumps.reserve(targets.size());
                    for (std::size_t i = 0; i < targets.size(); ++i)
                    {
                        jumps.emplace_back(std::exchange(targets[i]->breaks, smove(pending[i].first)),
                                           std::exchange(targets[i]->continues, smove(pending[i].second)));
                    }
                    AssignmentState finalState = state;
                    if (normal.hasFlow())
                    {
                        finalState.possiblyAssigned.insert(normal.possiblyAssigned.begin(), normal.possiblyAssigned.end());
                    }
                    finalState.possiblyAssigned.insert(tryWrites.begin(), tryWrites.end());
                    finalState.possiblyAssigned.insert(catchWrites.begin(), catchWrites.end());
                    statement(attempt->finallyBlock.get(), finalState);
                    const bool completesNormally = normal.hasFlow() && finalState.hasFlow();
                    normal.reachable &= finalState.reachable;
                    normal.hypothetical = completesNormally && !normal.reachable;
                    normal.assigned.insert(finalState.assigned.begin(), finalState.assigned.end());
                    normal.possiblyAssigned.insert(finalState.possiblyAssigned.begin(),
                                                   finalState.possiblyAssigned.end());
                    if (finalState.hasFlow())
                    {
                        for (std::size_t i = 0; i < targets.size(); ++i)
                        {
                            auto& [onBreak, onContinue] = jumps[i];
                            onBreak.assigned.insert(finalState.assigned.begin(), finalState.assigned.end());
                            onContinue.assigned.insert(finalState.assigned.begin(), finalState.assigned.end());
                            onBreak.possiblyAssigned.insert(finalState.possiblyAssigned.begin(),
                                                            finalState.possiblyAssigned.end());
                            onContinue.possiblyAssigned.insert(finalState.possiblyAssigned.begin(),
                                                               finalState.possiblyAssigned.end());
                            targets[i]->breaks = merge(smove(targets[i]->breaks), onBreak);
                            targets[i]->continues = merge(smove(targets[i]->continues), onContinue);
                        }
                    }
                }
                state = smove(normal);
            } else if (const auto* selection = dynamic_cast<const ast::SwitchStatement*>(input))
            {
                expression(selection->selectorExpr.get(), state);
                AssignmentState previous{.reachable = false};
                AssignmentState rules{.reachable = false};
                bool hasDefault = false;
                JumpTarget target{.unlabeledBreak = true};
                targets.push_back(&target);
                for (const ast::SwitchCase& branch : selection->cases)
                {
                    for (const ast::SwitchLabel& item : branch.labels)
                    {
                        hasDefault |= item.hasDefault;
                    }
                    AssignmentState entry = merge(state, previous);
                    for (const auto& item : branch.labels)
                        expression(item.guardExpr.get(), entry);
                    if (branch.ruleExpr || branch.ruleStatement)
                    {
                        expression(branch.ruleExpr.get(), entry);
                        statement(branch.ruleStatement.get(), entry);
                        rules = merge(smove(rules), entry);
                        previous = {.reachable = false};
                    } else
                    {
                        for (const auto& child : branch.statements)
                        {
                            statement(child.get(), entry);
                        }
                        previous = smove(entry);
                    }
                }
                targets.pop_back();
                AssignmentState exits = merge(merge(smove(previous), rules), target.breaks);
                state = hasDefault ? smove(exits) : merge(smove(exits), state);
            } else if (const auto* monitor = dynamic_cast<const ast::SynchronizedStatement*>(input))
            {
                expression(monitor->monitorExpr.get(), state);
                statement(monitor->body.get(), state);
            } else if (const auto* assertion = dynamic_cast<const ast::AssertStatement*>(input))
            {
                Branches paths = condition(assertion->condition.get(), state);
                expression(assertion->message.get(), paths.whenFalse);
                if (paths.whenTrue.reachable)
                {
                    state.possiblyAssigned.insert(paths.whenTrue.possiblyAssigned.begin(),
                                                  paths.whenTrue.possiblyAssigned.end());
                }
            } else if (const auto* call = dynamic_cast<const ast::ConstructorCallStatement*>(input))
            {
                expression(call->qualifier.get(), state);
                for (const auto& argument : call->arguments)
                {
                    expression(argument.get(), state);
                }
            }
        }

    public:
        AssignmentFlow(SemanticResult& result, SourceUnitId unitId) : result(result), unitId(unitId)
        {}

        void checkBlankFields(const ast::ASTNode& location, const AssignmentState& state)
        {
            if (!state.reachable)
            {
                return;
            }
            for (SymbolId field : blankFields)
            {
                if (!state.assigned.contains(field))
                {
                    const SymbolRecord& record = result.symbols.at(field);
                    result.errors.emplace_back(SemanticErrorKind::UninitializedLocal, unitId, location.range,
                        std::vector<SymbolId>{field}, std::vector<TypeId>{}, std::nullopt, record.name);
                }
            }
        }

        void analyzeScopedClass(const ast::ASTNode& type, std::span<const uptr<ast::Decl>> members,
                                const AssignmentState& entry)
        {
            const auto binding = result.introducedScopes.find(&type);
            if (binding == result.introducedScopes.end())
            {
                return;
            }
            auto enclosingTargets = std::exchange(targets, {});
            auto enclosingWrites = std::exchange(exceptionWrites, {});
            auto enclosingFields = std::exchange(blankFields, {});
            JumpTarget* enclosingExit = std::exchange(constructorExit, nullptr);
            const SymbolId enclosingLambda = std::exchange(lambdaOwner, SymbolId::Invalid);
            const SymbolId enclosingClass = std::exchange(capturingClass, result.scopes.at(binding->second).owner);

            analyzeType(type, members, entry);

            capturingClass = enclosingClass;
            lambdaOwner = enclosingLambda;
            constructorExit = enclosingExit;
            blankFields = smove(enclosingFields);
            targets = smove(enclosingTargets);
            exceptionWrites = smove(enclosingWrites);
        }

        void analyzeType(const ast::ASTNode& type, std::span<const uptr<ast::Decl>> members,
                         const AssignmentState& entry = {})
        {
            for (bool isStatic : {true, false})
            {
                for (const auto& member : members)
                {
                    const auto* field = dynamic_cast<const ast::FieldDecl*>(member.get());
                    if (!field)
                    {
                        continue;
                    }

                    for (const ast::VariableDeclarator& variable : field->declarators)
                    {
                        const SymbolId id = result.declarations.at(&variable);
                        const std::vector<FlagType>& flags = result.symbols.at(id).modifiers;
                        if (!variable.initializer && jcutils::contains(flags, FlagType::Final)
                            && jcutils::contains(flags, FlagType::Static) == isStatic)
                        {
                            blankFields.insert(id);
                        }
                    }
                }

                AssignmentState initial = entry;
                if (const auto* enumeration = dynamic_cast<const ast::EnumDecl*>(&type); isStatic && enumeration)
                {
                    for (const auto& constant : enumeration->constants)
                    {
                        for (const auto& argument : constant.constructorArgs)
                            expression(argument.get(), initial);
                        if (constant.members)
                            analyzeScopedClass(constant, *constant.members, initial);
                    }
                }
                std::vector<const ast::ConstructorDecl*> constructors;
                for (const auto& member : members)
                {
                    if (const auto* block = dynamic_cast<const ast::InitializerDecl*>(member.get());
                        block && block->isStatic == isStatic)
                    {
                        statement(block->body.get(), initial);
                    }
                    else if (const auto* field = dynamic_cast<const ast::FieldDecl*>(member.get()))
                    {
                        for (const ast::VariableDeclarator& variable : field->declarators)
                        {
                            const SymbolId id = result.declarations.at(&variable);
                            const std::vector<FlagType>& flags = result.symbols.at(id).modifiers;
                            if (jcutils::contains(flags, FlagType::Static) == isStatic)
                            {
                                expression(variable.initializer.get(), initial);
                            }
                        }
                    }
                    else if (const auto* ctor = dynamic_cast<const ast::ConstructorDecl*>(member.get());
                             ctor && !isStatic)
                    {
                        constructors.push_back(ctor);
                    }
                }

                if (constructors.empty())
                {
                    checkBlankFields(type, initial);
                }

                std::unordered_map<const ast::ConstructorDecl*, AssignmentState> summaries;
                std::unordered_set<const ast::ConstructorDecl*> active;
                const auto analyzeConstructor = [&](auto&& self, const ast::ConstructorDecl& ctor) -> AssignmentState
                {
                    if (const auto found = summaries.find(&ctor); found != summaries.end())
                    {
                        return found->second;
                    }
                    if (!active.insert(&ctor).second)
                    {
                        result.errors.emplace_back(SemanticErrorKind::RecursiveConstructor, unitId, ctor.range);
                        return {.reachable = false};
                    }

                    AssignmentState state = initial;
                    if (ctor.body)
                    {
                        for (const auto& statement : ctor.body->statements)
                        {
                            const auto* call = dynamic_cast<const ast::ConstructorCallStatement*>(statement.get());
                            if (!call || call->isSuper)
                                continue;
                            const auto binding = result.references.find(call);
                            if (binding == result.references.end())
                                continue;
                            const SourceDeclaration* origin =
                                std::get_if<SourceDeclaration>(&result.symbols.at(binding->second).origin);
                            const ast::ConstructorDecl* delegate =
                                origin ? dynamic_cast<const ast::ConstructorDecl*>(origin->node) : nullptr;
                            if (delegate)
                            {
                                state = self(self, *delegate);
                            }
                            break;
                        }
                    }

                    JumpTarget exit;
                    constructorExit = &exit;
                    targets.push_back(&exit);
                    statement(ctor.body.get(), state);
                    targets.pop_back();
                    constructorExit = nullptr;
                    state = merge(smove(state), exit.breaks);
                    checkBlankFields(ctor, state);
                    active.erase(&ctor);
                    summaries.emplace(&ctor, state);
                    return state;
                };
                for (const ast::ConstructorDecl* ctor : constructors)
                {
                    analyzeConstructor(analyzeConstructor, *ctor);
                }
                blankFields.clear();
            }
            for (const auto& member : members)
            {
                if (const ast::MethodDecl* method = dynamic_cast<const ast::MethodDecl*>(member.get()))
                {
                    AssignmentState state = entry;
                    statement(method->body.get(), state);
                }
                else if (const ast::TypeDecl* nested = dynamic_cast<const ast::TypeDecl*>(member.get()))
                {
                    if (capturingClass != SymbolId::Invalid)
                    {
                        analyzeScopedClass(*nested, nested->members, entry);
                    }
                    else
                    {
                        analyzeType(*nested, nested->members);
                    }
                }
            }
        }

        void checkCaptures()
        {
            bool changed;
            do
            {
                changed = false;
                for (const auto& call : localFunctionCalls)
                {
                    if (call.caller == call.callee)
                        continue;
                    for (const auto variable : result.localFunctionCaptures.at(call.callee))
                        changed |= addLocalFunctionCapture(call.caller, variable);
                }
            } while (changed);

            for (const auto& call : localFunctionCalls)
            {
                if (!call.reachable)
                    continue;
                for (const auto variable : result.localFunctionCaptures.at(call.callee))
                {
                    if (result.requireVariable(variable).kind == VariableKind::Local
                        && !outsideLocalFunction(call.caller, variable) && !call.assigned.contains(variable))
                    {
                        result.errors.emplace_back(SemanticErrorKind::UninitializedLocal, unitId, call.site->range,
                            std::vector{variable}, std::vector<TypeId>{}, std::nullopt, result.requireSymbol(variable).name);
                    }
                }
            }
            for (const auto& [site, variable] : localFunctionReads)
            {
                if (reassigned.contains(variable))
                    result.errors.emplace_back(SemanticErrorKind::InvalidLocalFunctionCapture, unitId, site->range,
                        std::vector{variable});
            }
            for (const auto& [site, symbol] : captures)
            {
                const SymbolRecord& record = result.symbols.at(symbol);
                if (reassigned.contains(symbol) && !jcutils::contains(record.modifiers, FlagType::Final))
                {
                    const SemanticErrorKind kind = classCaptures.contains(site) ? SemanticErrorKind::InvalidClassCapture
                        : SemanticErrorKind::InvalidLambdaCapture;
                    result.errors.emplace_back(kind, unitId, site->range,
                    std::vector{symbol}, std::vector<TypeId>{}, std::nullopt,
                    record.name);
                }
            }
        }

        void declaration(const ast::Decl& input)
        {
            AssignmentState state;
            if (const auto* type = dynamic_cast<const ast::TypeDecl*>(&input))
            {
                analyzeType(*type, type->members);
            } else if (const auto* method = dynamic_cast<const ast::MethodDecl*>(&input))
            {
                statement(method->body.get(), state);
            } else if (const auto* constructor = dynamic_cast<const ast::ConstructorDecl*>(&input))
            {
                statement(constructor->body.get(), state);
            } else if (const auto* initializer = dynamic_cast<const ast::InitializerDecl*>(&input))
            {
                statement(initializer->body.get(), state);
            } else if (const auto* field = dynamic_cast<const ast::FieldDecl*>(&input))
            {
                for (const auto& variable : field->declarators)
                {
                    expression(variable.initializer.get(), state);
                }
            }
        }
    };

    void SemanticAnalyzer::checkDefiniteAssignment(SourceUnitId unitId)
    {
        AssignmentFlow flow(result, unitId);
        for (const auto& declaration : querySourceUnit(unitId).tree->decls)
        {
            flow.declaration(*declaration);
        }
        flow.checkCaptures();
    }
} // namespace javac::semantic
