//
// Created by NHCM on 2026/12/12.
//

#include <algorithm>
#include <utility>

#include "SemanticAnalyzer.h"

namespace javac::semantic
{
    // A missing result leaves completion to a control-flow analysis pass.
    opt<bool> SemanticAnalyzer::completesNormally(const ast::Statement& statement)
    {
        if (dynamic_cast<const ast::ReturnStatement*>(&statement) || dynamic_cast<const ast::ThrowStatement*>(&
            statement))
        {
            return false;
        }
        if (const ast::BlockStatement* block = dynamic_cast<const ast::BlockStatement*>(&statement))
        {
            for (const uptr<ast::Statement>& child : block->statements)
            {
                const opt<bool> completes = completesNormally(*child);
                if (!completes || !*completes)
                {
                    return completes;
                }
            }
            return true;
        }
        if (const ast::IfStatement* branch = dynamic_cast<const ast::IfStatement*>(&statement))
        {
            if (!branch->elseBranch)
            {
                return true;
            }
            const opt<bool> left = completesNormally(*branch->thenBranch);
            const opt<bool> right = completesNormally(*branch->elseBranch);
            if (left.value_or(false) || right.value_or(false))
            {
                return true;
            }
            return left && right ? opt<bool>{false} : std::nullopt;
        }
        if (dynamic_cast<const ast::ExprStatement*>(&statement) || dynamic_cast<const ast::DeclStatement*>(&statement)
            || dynamic_cast<const ast::EmptyStatement*>(&statement) || dynamic_cast<const ast::AssertStatement*>(&
                statement))
        {
            return true;
        }
        return std::nullopt;
    }

    ScopeId SemanticAnalyzer::fieldInitializerScope(SymbolId field, const ast::VariableDeclarator& declaration)
    {
        if (const auto entry = result.introducedScopes.find(&declaration); entry != result.introducedScopes.end())
        {
            return entry->second;
        }

        const SymbolRecord& symbol = querySymbol(field);
        const ScopeId scope =
            addScope(ScopeRecord{
                .kind = ScopeKind::Initializer,
                .parent = queryAsTypeSymbol(symbol.owner).memberScope,
                .owner = field,
                .staticContext = jcutils::contains(symbol.modifiers, FlagType::Static)
            });
        result.introducedScopes.emplace(&declaration, scope);
        return scope;
    }

    bool SemanticAnalyzer::isStaticContext(const ScopeRecord& scope)
    {
        return scope.staticContext
            || (scope.kind == ScopeKind::Executable
                && jcutils::contains(querySymbol(scope.owner).modifiers, FlagType::Static));
    }

    bool SemanticAnalyzer::hasEnclosingInstance(SymbolId owner, ScopeId scope)
    {
        SymbolId constructing = SymbolId::Invalid;
        for (; scope != ScopeId::Invalid; scope = queryScope(scope).parent)
        {
            const ScopeRecord& record = queryScope(scope);
            if (isStaticContext(record))
            {
                return false;
            }
            if (record.kind == ScopeKind::ConstructorArguments)
            {
                constructing = querySymbol(record.owner).owner;
            }
            if (record.kind == ScopeKind::Type)
            {
                if (record.owner != constructing && isSubtypeOf(record.owner, owner))
                {
                    return true;
                }
                if (jcutils::contains(querySymbol(record.owner).modifiers, FlagType::Static))
                {
                    return false;
                }
            }
        }
        return false;
    }

    void SemanticAnalyzer::checkThrownException(TypeId type, const ast::ASTNode& site, SourceUnitId sourceUnitId,
                                               ScopeId scope)
    {
        if (type == TypeId::Invalid)
        {
            return;
        }
        for (ustr_view name : {JAVA_LANG_RUNTIME_EXCEPTION, JAVA_LANG_ERROR})
        {
            const SymbolId unchecked = resolveTypeSymbol(name, sourceUnitId);
            if (unchecked != SymbolId::Invalid && canInvokeWith(type, addType(DeclaredType{.declaration = unchecked}), false))
            {
                return;
            }
        }

        const auto coveredBy = [&](const std::vector<TypeId>& declared)
        {
            return std::ranges::any_of(declared, [&](TypeId exception)
            {
                return canInvokeWith(type, exception, false);
            });
        };
        for (; scope != ScopeId::Invalid; scope = queryScope(scope).parent)
        {
            const ScopeRecord& record = queryScope(scope);
            if (record.suppressesExceptions || coveredBy(record.caughtExceptions))
            {
                return;
            }
            if (record.kind == ScopeKind::Executable || record.kind == ScopeKind::Lambda)
            {
                if (coveredBy(queryAsExecutableSymbol(record.owner).thrownTypes))
                {
                    return;
                }
                break;
            }
            if (record.kind == ScopeKind::Initializer)
            {
                const SymbolId owner = enclosingType(record.parent);
                const SymbolRecord& symbol = querySymbol(owner);
                const SourceDeclaration* origin = std::get_if<SourceDeclaration>(&symbol.origin);
                if (!record.staticContext && origin && dynamic_cast<const ast::NewExpr*>(origin->node))
                {
                    return;
                }
                const std::vector<SymbolId>& constructors = queryAsTypeSymbol(owner).constructors;
                if (!record.staticContext && !constructors.empty()
                    && std::ranges::all_of(constructors, [&](SymbolId constructor)
                    {
                        return coveredBy(queryAsExecutableSymbol(constructor).thrownTypes);
                    }))
                {
                    return;
                }
                break;
            }
            if (record.kind == ScopeKind::Type)
            {
                break;
            }
        }
        noticeError(SemanticErrorKind::UnhandledCheckedException, sourceUnitId, site.range, {}, {type});
    }

    void SemanticAnalyzer::analyzeBodies(SourceUnitId unitId)
    {
        for (const uptr<ast::Decl>& declaration : querySourceUnit(unitId).tree->decls)
        {
            if (const ast::TypeDecl* type = dynamic_cast<const ast::TypeDecl*>(declaration.get()))
            {
                analyzeTypeBodies(*type, unitId);
            }
        }
    }

    void SemanticAnalyzer::analyzeTypeBodies(const ast::TypeDecl& type, SourceUnitId unitId)
    {
        analyzeMemberBodies(type, type.members, result.declarations.at(&type), unitId);
    }

    void SemanticAnalyzer::analyzeMemberBodies(const ast::ASTNode& type, std::span<const uptr<ast::Decl>> members,
                                               SymbolId typeId, SourceUnitId unitId, bool implicitConstructor)
    {
        const TypeSymbol& typeSymbol = queryAsTypeSymbol(typeId);
        checkInheritedMethods(type, typeId, unitId);
        bool hasConstructor = false;

        for (const uptr<ast::Decl>& member : members)
        {
            if (const auto* nested = dynamic_cast<const ast::TypeDecl*>(member.get()))
            {
                analyzeTypeBodies(*nested, unitId);
            } else if (const auto* field = dynamic_cast<const ast::FieldDecl*>(member.get()))
            {
                for (const ast::VariableDeclarator& declaration : field->declarators)
                {
                    if (!declaration.initializer)
                    {
                        continue;
                    }

                    const SymbolId owner = result.declarations.at(&declaration);
                    const ScopeId fieldScope = fieldInitializerScope(owner, declaration);
                    analyzeInitializer(declaration.initializer.get(), queryAsVariableSymbol(owner).type, unitId,
                                       fieldScope);
                }
            } else if (const auto* method = dynamic_cast<const ast::MethodDecl*>(member.get()))
            {
                analyzeStatement(method->body.get(), unitId, result.introducedScopes.at(method));
                const SymbolId id = result.declarations.at(method);
                const TypeId returnType = queryAsExecutableSymbol(id).returnType;
                if (method->body && returnType != TypeId::Invalid && returnType != typeVoid()
                    && completesNormally(*method->body).value_or(false))
                {
                    opt<SourceRange> range = method->body->range;
                    if (range && range->end.offsetInFile > range->begin.offsetInFile)
                    {
                        range->begin = range->end;
                        --range->begin.offsetInFile;
                        if (range->begin.column > 1)
                            --range->begin.column;
                    }
                    noticeError(SemanticErrorKind::MissingReturn, unitId, range, {id});
                }
            } else if (const ast::ConstructorDecl* constructor =
                dynamic_cast<const ast::ConstructorDecl*>(member.get()))
            {
                hasConstructor = true;
                const ScopeId scope = result.introducedScopes.at(constructor);
                if (typeSymbol.kind == TypeDeclarationKind::Class && constructor->body
                    && (constructor->body->statements.empty()
                        || !dynamic_cast<const ast::ConstructorCallStatement*>(
                            constructor->body->statements.front().get())))
                {
                    resolveConstructor(*constructor, typeSymbol.superclass, {}, {}, unitId, scope, true);
                }

                analyzeStatement(constructor->body.get(), unitId, scope);
            } else if (const auto* initializer =
                dynamic_cast<const ast::InitializerDecl*>(member.get()))
            {
                analyzeStatement(initializer->body.get(), unitId, result.introducedScopes.at(initializer));
            }
        }

        if (implicitConstructor && !hasConstructor && typeSymbol.kind == TypeDeclarationKind::Class)
        {
            resolveConstructor(type, typeSymbol.superclass, {}, {}, unitId, typeSymbol.memberScope, true);
        }
    }

    TypeId SemanticAnalyzer::analyzeExpression(const ast::Expr* input, SourceUnitId sourceUnitId, ScopeId scopeId,
                                               TypeId expected, bool assignmentTarget)
    {
        if (!input)
        {
            return TypeId::Invalid;
        }

        const std::size_t errorsBefore = result.errors.size();
        const TypeId type = resolveExpressionType(*input, sourceUnitId, scopeId, expected, assignmentTarget);
        if (result.errors.size() == errorsBefore)
        {
            result.expressions[input].type = type;
        }
        else
        {
            result.expressions[input].type = TypeId::Invalid;
        }
        return type;
    }

    bool SemanticAnalyzer::canAssign(const ast::Expr& input, TypeId source, TypeId target, SourceUnitId sourceUnitId,
                                     ScopeId scopeId)
    {
        if (canInvokeWith(source, target, true))
        {
            return true;
        }

        const PrimitiveType* primitive = std::get_if<PrimitiveType>(&queryType(target));
        const TypeRecord& sourceType = queryType(source);
        const PrimitiveType* sourcePrimitive = std::get_if<PrimitiveType>(&sourceType);
        if (!sourcePrimitive || (*sourcePrimitive != PrimitiveType::Byte && *sourcePrimitive != PrimitiveType::Short
            && *sourcePrimitive != PrimitiveType::Char && *sourcePrimitive != PrimitiveType::Int))
        {
            return false;
        }

        opt<PrimitiveType> narrow;
        if (primitive)
        {
            narrow = *primitive;
        }
        else if (const DeclaredType* boxed = std::get_if<DeclaredType>(&queryType(target)))
        {
            narrow = unboxedPrimitiveType(queryAsTypeSymbol(boxed->declaration).canonicalName);
        }

        if (!narrow || (*narrow != PrimitiveType::Byte && *narrow != PrimitiveType::Short && *narrow !=
            PrimitiveType::Char))
        {
            return false;
        }

        const opt<ConstantValue> value = evalConstantValue(&input, sourceUnitId, scopeId);
        return value && implicitPrimitiveConvert(*value, *narrow).has_value();
    }

    TypeId SemanticAnalyzer::analyzeInitializer(const ast::Expr* input, TypeId target, SourceUnitId sourceUnitId,
                                                ScopeId scopeId)
    {
        if (!input)
        {
            return TypeId::Invalid;
        }
        const ast::Expr* poly = polyArgument(input);
        if (const ast::LambdaExpr* lambda = dynamic_cast<const ast::LambdaExpr*>(poly);
            lambda && target != TypeId::Invalid)
        {
            return analyzeLambda(*lambda, target, sourceUnitId, scopeId);
        }
        if (const auto* reference = dynamic_cast<const ast::MethodRefExpr*>(poly);
            reference && target != TypeId::Invalid)
        {
            return analyzeMethodReference(*reference, target, sourceUnitId, scopeId);
        }
        if (const ast::ArrayInitializerExpr* array = dynamic_cast<const ast::ArrayInitializerExpr*>(input);
            array && target != TypeId::Invalid)
        {
            if (const ArrayType* type = std::get_if<ArrayType>(&queryType(target)))
            {
                for (const uptr<ast::Expr>& element : array->elements)
                {
                    analyzeInitializer(element.get(), type->component, sourceUnitId, scopeId);
                }
                result.expressions[input].type = target;
                return target;
            }
            noticeError(SemanticErrorKind::InvalidInitializer, sourceUnitId, input->range, {}, {target});
            return TypeId::Invalid;
        }

        const TypeId actual = analyzeExpression(input, sourceUnitId, scopeId, target);
        if (actual != TypeId::Invalid && target != TypeId::Invalid
            && !canAssign(*input, actual, target, sourceUnitId, scopeId))
        {
            noticeError(SemanticErrorKind::TypeMismatch, sourceUnitId, input->range, {}, {actual, target});
        }
        return actual;
    }

    TypeId SemanticAnalyzer::analyzeLambda(const ast::LambdaExpr& input, TypeId target, SourceUnitId sourceUnitId,
                                           ScopeId scopeId)
    {
        const auto invalid = [&]
        {
            noticeError(SemanticErrorKind::InvalidLambda, sourceUnitId, input.range, {}, {target});
            return TypeId::Invalid;
        };
        const opt<ExecutableSignature> signature = functionalSignature(target);
        if (!signature || signature->parameterTypes.size() != input.parameters.size())
        {
            return invalid();
        }

        const TypeId expected = signature->returnType;
        const SymbolId lambda = addSymbol(SymbolRecord{
            .owner = queryScope(scopeId).owner,
            .origin = SourceDeclaration{.unit = sourceUnitId, .node = &input},
            .data = ExecutableSymbol{.returnType = expected, .thrownTypes = signature->thrownTypes}
        });
        const ScopeId lambdaScope = addScope(ScopeRecord{
            .kind = ScopeKind::Lambda,
            .parent = scopeId,
            .owner = lambda
        });
        result.introducedScopes.emplace(&input, lambdaScope);
        ScopeNames& names = queryScope(lambdaScope).variables;
        for (std::size_t i = 0; i < input.parameters.size(); ++i)
        {
            const ast::ParameterDecl& parameter = *input.parameters[i];
            const TypeId parameterType = signature->parameterTypes[i];
            if (parameter.type && parameter.type->objectType != ast::ObjectType::Inferred)
            {
                TypeId written = resolveType(*parameter.type, sourceUnitId, lambdaScope);
                for (std::size_t depth = 0; written != TypeId::Invalid
                     && depth < parameter.dimensions.size() + parameter.varargs.has_value(); ++depth)
                {
                    written = addType(ArrayType{.component = written});
                }
                if (!sameInvocationType(written, parameterType))
                {
                    return invalid();
                }
            }
            addDeclaration(names, parameter, SymbolRecord{
                               .name = parameter.name,
                               .owner = lambda,
                               .origin = SourceDeclaration{.unit = sourceUnitId, .node = &parameter},
                               .data = VariableSymbol{.kind = VariableKind::LambdaParameter, .type = parameterType}
                           });
            checkDuplicateDeclaration(names.at(parameter.name), sourceUnitId, parameter.range);
        }

        if (input.blockBody)
        {
            analyzeStatement(input.blockBody.get(), sourceUnitId, lambdaScope);
            if (expected != TypeId::Invalid && expected != typeVoid()
                && completesNormally(*input.blockBody).value_or(false))
            {
                return invalid();
            }
        } else if (input.exprBody && expected == typeVoid())
        {
            const ast::Expr* body = input.exprBody.get();
            if (!dynamic_cast<const ast::AssignExpr*>(body) && !dynamic_cast<const ast::IncDecExpr*>(body)
                && !dynamic_cast<const ast::CallExpr*>(body) && !dynamic_cast<const ast::NewExpr*>(body))
            {
                return invalid();
            }
            analyzeExpression(body, sourceUnitId, lambdaScope);
        } else
        {
            analyzeInitializer(input.exprBody.get(), expected, sourceUnitId, lambdaScope);
        }

        result.expressions[&input] = ExpressionInfo{.type = target, .targetType = target};
        return target;
    }

    void SemanticAnalyzer::analyzeCondition(const ast::Expr* input, SourceUnitId sourceUnitId, ScopeId scopeId)
    {
        const TypeId type = analyzeExpression(input, sourceUnitId, scopeId);
        if (type != TypeId::Invalid && !canInvokeWith(type, typeBoolean(), true))
        {
            noticeError(SemanticErrorKind::InvalidCondition, sourceUnitId, input->range, {}, {type});
        } else if (type != TypeId::Invalid)
        {
            result.expressions[input].constantValue = evalConstantValue(input, sourceUnitId, scopeId);
        }
    }

    void SemanticAnalyzer::analyzeLocal(const ast::VariableDecl& declaration, SourceUnitId sourceUnitId,
                                        ScopeId scopeId)
    {
        const bool inferred = declaration.type.objectType == ast::ObjectType::Inferred;
        const TypeId baseType = inferred ? TypeId::Invalid : resolveType(declaration.type, sourceUnitId, scopeId);
        ScopeRecord& scope = queryScope(scopeId);
        ScopeNames& names = scope.variables;
        for (const ast::VariableDeclarator& declarator : declaration.declarators)
        {
            for (ScopeId current = scope.parent; current != ScopeId::Invalid; current = queryScope(current).parent)
            {
                const ScopeRecord& enclosing = queryScope(current);
                if (enclosing.kind == ScopeKind::Type)
                {
                    break;
                }
                const auto entry = enclosing.variables.find(declarator.name);
                if (entry != enclosing.variables.end() && !entry->second.empty())
                {
                    noticeError(SemanticErrorKind::DuplicateDeclaration, sourceUnitId, declarator.range,
                                {entry->second.front().symbol}, {}, std::nullopt, declarator.name);
                    break;
                }
            }
            TypeId type = baseType;
            for (std::size_t i = 0; i < declarator.dimensions.size() && type != TypeId::Invalid; ++i)
            {
                type = addType(ArrayType{.component = type});
            }

            std::vector<FlagType> modifiers;
            for (const ast::ModifierFlag& modifier : declaration.modifiers)
            {
                if (modifier.flagType)
                {
                    modifiers.push_back(*modifier.flagType);
                }
            }
            const SymbolId id =
                addDeclaration(names, declarator,
                               SymbolRecord{
                                   .name = declarator.name,
                                   .owner = scope.owner,
                                   .origin = SourceDeclaration{.unit = sourceUnitId, .node = &declarator},
                                   .modifiers = std::move(modifiers),
                                   .data = VariableSymbol{.kind = VariableKind::Local, .type = type}
                               });
            checkDuplicateDeclaration(names.at(declarator.name), sourceUnitId, declarator.range);
            if (declarator.range)
            {
                names.at(declarator.name).back().visibleFrom = declarator.range->begin;
            }

            const TypeId init = analyzeInitializer(declarator.initializer.get(), type, sourceUnitId, scopeId);
            if (inferred)
            {
                queryAsVariableSymbol(id).type = init;
            }
            const VariableSymbol& variable = queryAsVariableSymbol(id);
            if (declarator.initializer && init != TypeId::Invalid && variable.type != TypeId::Invalid
                && jcutils::contains(querySymbol(id).modifiers, FlagType::Final))
            {
                const opt<ConstantValue> value = evalConstantValue(declarator.initializer.get(), sourceUnitId, scopeId);
                if (value)
                {
                    if (const PrimitiveType* primitive = std::get_if<PrimitiveType>(&queryType(variable.type)))
                    {
                        queryAsVariableSymbol(id).constantValue = implicitPrimitiveConvert(*value, *primitive);
                    } else if (isType(variable.type, JAVA_LANG_STRING) && std::holds_alternative<ustr>(*value))
                    {
                        queryAsVariableSymbol(id).constantValue = value;
                    }
                }
            }
        }
    }

    void SemanticAnalyzer::analyzeStatement(const ast::Statement* input, SourceUnitId sourceUnitId, ScopeId scopeId)
    {
        const auto expression = [&](const uptr<ast::Expr>& expr)
        {
            analyzeExpression(expr.get(), sourceUnitId, scopeId);
        };
        const auto statement = [&](const ast::Statement* stmt)
        {
            analyzeStatement(stmt, sourceUnitId, scopeId);
        };
        const auto nestedScope = [&](ScopeKind kind)
        {
            const ScopeId nested =
                addScope(ScopeRecord{.kind = kind, .parent = scopeId, .owner = queryScope(scopeId).owner});
            result.introducedScopes.emplace(input, nested);
            return nested;
        };
        if (const auto* block = dynamic_cast<const ast::BlockStatement*>(input))
        {
            const ScopeId blockScope = nestedScope(ScopeKind::Block);
            bool reachable = true;
            for (const uptr<ast::Statement>& child : block->statements)
            {
                if (!reachable)
                {
                    noticeError(SemanticErrorKind::UnreachableStatement, sourceUnitId, child->range);
                    break;
                }
                analyzeStatement(child.get(), sourceUnitId, blockScope);
                reachable = completesNormally(*child).value_or(true);
            }
        } else if (const auto* decl = dynamic_cast<const ast::DeclStatement*>(input))
        {
            if (const auto* local = dynamic_cast<const ast::VariableDecl*>(decl->declaration.get()))
            {
                analyzeLocal(*local, sourceUnitId, scopeId);
            }
            else if (const ast::TypeDecl* local = dynamic_cast<const ast::TypeDecl*>(decl->declaration.get()))
            {
                registerLocalType(*local, sourceUnitId, scopeId);
            }
        } else if (const auto* expr = dynamic_cast<const ast::ExprStatement*>(input))
        {
            expression(expr->expression);
        } else if (const auto* ret = dynamic_cast<const ast::ReturnStatement*>(input))
        {
            const SymbolId owner = queryScope(scopeId).owner;
            const ExecutableSymbol* method = nullptr;
            if (owner != SymbolId::Invalid)
            {
                method = std::get_if<ExecutableSymbol>(&querySymbol(owner).data);
            }
            TypeId expected;
            if (method && method->kind != ExecutableKind::Constructor)
            {
                expected = method->returnType;
            }
            else
            {
                expected = typeVoid();
            }

            TypeId actual;
            if (!ret->value)
            {
                actual = typeVoid();
            }
            else if (polyArgument(ret->value.get()) && expected != TypeId::Invalid)
            {
                actual = analyzeInitializer(ret->value.get(), expected, sourceUnitId, scopeId);
            }
            else
            {
                actual = analyzeExpression(ret->value.get(), sourceUnitId, scopeId, expected);
            }
            if (actual == TypeId::Invalid || expected == TypeId::Invalid)
            {
                return;
            }

            bool invalidReturn;
            if (ret->value)
            {
                invalidReturn = expected == typeVoid() || !canAssign(*ret->value, actual, expected, sourceUnitId, scopeId);
            }
            else
            {
                invalidReturn = expected != typeVoid();
            }
            if (invalidReturn)
            {
                noticeError(SemanticErrorKind::InvalidReturn, sourceUnitId, ret->value ? ret->value->range : ret->range,
                            {owner}, {actual, expected});
            }
        } else if (const auto* thrown = dynamic_cast<const ast::ThrowStatement*>(input))
        {
            const TypeId actual = analyzeExpression(thrown->value.get(), sourceUnitId, scopeId);
            if (actual != TypeId::Invalid)
            {
                const SymbolId throwable = resolveTypeSymbol(JAVA_LANG_THROWABLE, sourceUnitId);
                if (throwable != SymbolId::Invalid
                    && !canInvokeWith(actual, addType(DeclaredType{.declaration = throwable}), false))
                {
                    noticeError(SemanticErrorKind::InvalidThrownType, sourceUnitId, thrown->value->range, {}, {actual});
                }
                else
                {
                    const ast::Expr* value = ast::unparenthesizedExpr(thrown->value.get());
                    const auto binding = result.references.find(value);
                    const VariableSymbol* variable = binding == result.references.end() ? nullptr
                        : std::get_if<VariableSymbol>(&querySymbol(binding->second).data);
                    if (!variable || variable->kind != VariableKind::CatchParameter)
                    {
                        checkThrownException(actual, *thrown->value, sourceUnitId, scopeId);
                    }
                }
            }
        } else if (const auto* yield = dynamic_cast<const ast::YieldStatement*>(input))
        {
            expression(yield->value);
        } else if (const auto* branch = dynamic_cast<const ast::IfStatement*>(input))
        {
            analyzeCondition(branch->condition.get(), sourceUnitId, scopeId);
            statement(branch->thenBranch.get());
            statement(branch->elseBranch.get());
        } else if (const auto* loop = dynamic_cast<const ast::WhileStatement*>(input))
        {
            analyzeCondition(loop->condition.get(), sourceUnitId, scopeId);
            analyzeStatement(loop->body.get(), sourceUnitId, nestedScope(ScopeKind::Loop));
        } else if (const auto* loop = dynamic_cast<const ast::DoWhileStatement*>(input))
        {
            analyzeStatement(loop->body.get(), sourceUnitId, nestedScope(ScopeKind::Loop));
            analyzeCondition(loop->condition.get(), sourceUnitId, scopeId);
        } else if (const auto* loop = dynamic_cast<const ast::ForStatement*>(input))
        {
            const ScopeId loopScope = nestedScope(ScopeKind::For);
            if (loop->initializerDecl)
            {
                analyzeLocal(*loop->initializerDecl, sourceUnitId, loopScope);
            }

            for (const uptr<ast::Expr>& expr : loop->initializerExprs)
            {
                analyzeExpression(expr.get(), sourceUnitId, loopScope);
            }
            analyzeCondition(loop->condition.get(), sourceUnitId, loopScope);
            for (const uptr<ast::Expr>& expr : loop->updateExprs)
            {
                analyzeExpression(expr.get(), sourceUnitId, loopScope);
            }
            analyzeStatement(loop->body.get(), sourceUnitId, loopScope);
        } else if (const auto* loop = dynamic_cast<const ast::EnhancedForStatement*>(input))
        {
            expression(loop->iterableExpr);
            const ScopeId loopScope = nestedScope(ScopeKind::For);
            analyzeLocal(loop->variableDecl, sourceUnitId, loopScope);
            analyzeStatement(loop->body.get(), sourceUnitId, loopScope);
        } else if (const auto* labeled = dynamic_cast<const ast::LabeledStatement*>(input))
        {
            const ScopeId labelScope = nestedScope(ScopeKind::LabeledStatement);
            ScopeRecord& scope = queryScope(labelScope);
            addDeclaration(scope.labels, *labeled, SymbolRecord{
                               .name = labeled->label,
                               .owner = scope.owner,
                               .origin = SourceDeclaration{.unit = sourceUnitId, .node = labeled},
                               .data = LabelSymbol{}
                           });
            analyzeStatement(labeled->statement.get(), sourceUnitId, labelScope);
        } else if (const ast::BreakStatement* breakStmt = dynamic_cast<const ast::BreakStatement*>(input);
            breakStmt || dynamic_cast<const ast::ContinueStatement*>(input))
        {
            const opt<ustr>& label = breakStmt
                                         ? breakStmt->label
                                         : static_cast<const ast::ContinueStatement*>(input)->label;
            for (ScopeId current = scopeId; current != ScopeId::Invalid; current = queryScope(current).parent)
            {
                const ScopeRecord& scope = queryScope(current);
                if (!label && (scope.kind == ScopeKind::For || scope.kind == ScopeKind::Loop
                    || (breakStmt && scope.kind == ScopeKind::Switch)))
                {
                    return;
                }
                if (label && scope.kind == ScopeKind::LabeledStatement)
                {
                    const auto match = scope.labels.find(*label);
                    if (match != scope.labels.end())
                    {
                        const SymbolId id = match->second.front().symbol;
                        const auto& origin = std::get<SourceDeclaration>(querySymbol(id).origin);
                        const auto& target = static_cast<const ast::LabeledStatement&>(*origin.node);
                        const ast::Statement* body = target.statement.get();
                        if (breakStmt || dynamic_cast<const ast::WhileStatement*>(body)
                            || dynamic_cast<const ast::DoWhileStatement*>(body) || dynamic_cast<const ast::ForStatement
                                *>(body)
                            || dynamic_cast<const ast::EnhancedForStatement*>(body))
                        {
                            result.references.emplace(input, id);
                            return;
                        }
                        break;
                    }
                }
                if (scope.kind == ScopeKind::Executable || scope.kind == ScopeKind::Initializer
                    || scope.kind == ScopeKind::Lambda)
                {
                    break;
                }
            }
            ustr_view target = breakStmt ? u"break" : u"continue";
            if (label)
            {
                target = *label;
            }
            noticeError(SemanticErrorKind::InvalidJump, sourceUnitId, input->range, {}, {}, std::nullopt, target);
        } else if (const ast::TryStatement* attempt = dynamic_cast<const ast::TryStatement*>(input))
        {
            const ScopeId resourceScope = nestedScope(ScopeKind::TryResources);
            const bool suppresses = attempt->finallyBlock && !completesNormally(*attempt->finallyBlock).value_or(true);
            queryScope(resourceScope).suppressesExceptions = suppresses;
            for (const ast::CatchClause& clause : attempt->catches)
            {
                for (const ast::TypeNode& type : clause.exceptionTypes)
                {
                    const TypeId caught = resolveType(type, sourceUnitId, scopeId);
                    queryScope(resourceScope).caughtExceptions.push_back(caught);
                }
            }
            for (const ast::TryResource& resource : attempt->resources)
            {
                if (resource.resourceDecl)
                {
                    analyzeLocal(*resource.resourceDecl, sourceUnitId, resourceScope);
                }
                analyzeExpression(resource.referenceExpr.get(), sourceUnitId, resourceScope);
            }
            analyzeStatement(attempt->tryBlock.get(), sourceUnitId, resourceScope);

            for (const ast::CatchClause& clause : attempt->catches)
            {
                const SymbolId owner = queryScope(scopeId).owner;
                const ScopeId catchScope = addScope(ScopeRecord{
                    .kind = ScopeKind::Catch,
                    .parent = scopeId,
                    .owner = owner,
                    .suppressesExceptions = suppresses
                });
                result.introducedScopes.emplace(&clause, catchScope);
                std::vector<TypeId> alternatives;
                for (const ast::TypeNode& type : clause.exceptionTypes)
                {
                    alternatives.push_back(resolveType(type, sourceUnitId, scopeId));
                }
                const TypeId type = alternatives.empty() ? TypeId::Invalid : alternatives.front();
                addDeclaration(queryScope(catchScope).variables, clause, SymbolRecord{
                                   .name = clause.name,
                                   .owner = owner,
                                   .origin = SourceDeclaration{.unit = sourceUnitId, .node = &clause},
                                   .data = VariableSymbol{
                                       .kind = VariableKind::CatchParameter,
                                       .type = type,
                                       .catchAlternatives = std::move(alternatives)
                                   }
                               });
                analyzeStatement(clause.body.get(), sourceUnitId, catchScope);
            }
            statement(attempt->finallyBlock.get());
        } else if (const ast::SwitchStatement* switchStmt = dynamic_cast<const ast::SwitchStatement*>(input))
        {
            const TypeId selector = analyzeExpression(switchStmt->selectorExpr.get(), sourceUnitId, scopeId);
            SymbolId enumeration = SymbolId::Invalid;
            opt<PrimitiveType> numeric;
            bool string = false;
            if (selector != TypeId::Invalid)
            {
                const TypeRecord& type = queryType(selector);
                if (const DeclaredType* declared = std::get_if<DeclaredType>(&type))
                {
                    const TypeSymbol& symbol = queryAsTypeSymbol(declared->declaration);
                    if (symbol.kind == TypeDeclarationKind::Enum)
                    {
                        enumeration = declared->declaration;
                    }
                    numeric = unboxedPrimitiveType(symbol.canonicalName);
                    string = symbol.canonicalName == JAVA_LANG_STRING;
                } else if (const PrimitiveType* primitive = std::get_if<PrimitiveType>(&type))
                {
                    numeric = *primitive;
                }
                if (numeric != PrimitiveType::Byte && numeric != PrimitiveType::Short
                    && numeric != PrimitiveType::Char && numeric != PrimitiveType::Int)
                {
                    numeric = std::nullopt;
                }
                if (!numeric && !string && enumeration == SymbolId::Invalid)
                {
                    noticeError(SemanticErrorKind::InvalidSwitchSelector, sourceUnitId, switchStmt->selectorExpr->range,
                                {}, {selector});
                }
            }

            std::vector<ConstantValue> seenValues;
            std::unordered_set<SymbolId> seenConstants;
            bool sawDefault = false;
            const ScopeId switchScope = nestedScope(ScopeKind::Switch);
            for (const ast::SwitchCase& branch : switchStmt->cases)
            {
                for (const ast::SwitchLabel& label : branch.labels)
                {
                    if (label.hasDefault && std::exchange(sawDefault, true))
                    {
                        noticeError(SemanticErrorKind::DuplicateCaseLabel, sourceUnitId, label.range);
                    }
                    for (const uptr<ast::Expr>& value : label.caseExprs)
                    {
                        if (enumeration != SymbolId::Invalid)
                        {
                            std::vector<SymbolId> fields;
                            if (const ast::NameExpr* name = dynamic_cast<const ast::NameExpr*>(value.get()))
                            {
                                fields = findMembers(enumeration, name->name, MemberKind::Field);
                            }
                            if (fields.size() != 1 || queryAsVariableSymbol(fields.front()).kind !=
                                VariableKind::EnumConstant)
                            {
                                noticeError(SemanticErrorKind::InvalidCaseLabel, sourceUnitId, value->range, {},
                                            {selector});
                            } else
                            {
                                result.references.emplace(value.get(), fields.front());
                                result.expressions[value.get()].type = selector;
                                if (!seenConstants.insert(fields.front()).second)
                                {
                                    noticeError(SemanticErrorKind::DuplicateCaseLabel, sourceUnitId, value->range);
                                }
                            }
                            continue;
                        }
                        const TypeId actual = analyzeExpression(value.get(), sourceUnitId, switchScope);
                        if (actual == TypeId::Invalid || (!numeric && !string))
                        {
                            continue;
                        }
                        opt<ConstantValue> constant = evalConstantValue(value.get(), sourceUnitId, switchScope);
                        if (constant && numeric)
                        {
                            constant = implicitPrimitiveConvert(*constant, *numeric);
                        }
                        if (!constant || (string && !std::holds_alternative<ustr>(*constant)))
                        {
                            noticeError(SemanticErrorKind::InvalidCaseLabel, sourceUnitId, value->range, {},
                                        {selector});
                        } else if (jcutils::contains(seenValues, *constant))
                        {
                            noticeError(SemanticErrorKind::DuplicateCaseLabel, sourceUnitId, value->range);
                        } else
                        {
                            seenValues.push_back(std::move(*constant));
                        }
                    }
                    analyzeCondition(label.guardExpr.get(), sourceUnitId, switchScope);
                }
                for (const uptr<ast::Statement>& child : branch.statements)
                {
                    analyzeStatement(child.get(), sourceUnitId, switchScope);
                }
                analyzeExpression(branch.ruleExpr.get(), sourceUnitId, switchScope);
                analyzeStatement(branch.ruleStatement.get(), sourceUnitId, switchScope);
            }
        } else if (const auto* assertion = dynamic_cast<const ast::AssertStatement*>(input))
        {
            analyzeCondition(assertion->condition.get(), sourceUnitId, scopeId);
            expression(assertion->message);
        } else if (const auto* monitor = dynamic_cast<const ast::SynchronizedStatement*>(input))
        {
            expression(monitor->monitorExpr);
            statement(monitor->body.get());
        } else if (const auto* call = dynamic_cast<const ast::ConstructorCallStatement*>(input))
        {
            const SymbolId executable = queryScope(scopeId).owner;
            if (executable != SymbolId::Invalid)
            {
                const SymbolRecord& symbol = querySymbol(executable);
                if (const ExecutableSymbol* method = std::get_if<ExecutableSymbol>(&symbol.data);
                    method && method->kind == ExecutableKind::Constructor)
                {
                    TypeId target;
                    if (call->isSuper)
                    {
                        target = queryAsTypeSymbol(symbol.owner).superclass;
                    }
                    else
                    {
                        target = addType(DeclaredType{.declaration = symbol.owner});
                    }

                    const ScopeId arguments = addScope(ScopeRecord{
                        .kind = ScopeKind::ConstructorArguments, .parent = scopeId, .owner = executable
                    });
                    analyzeExpression(call->qualifier.get(), sourceUnitId, arguments);
                    resolveConstructor(*call, target, call->typeArguments, call->arguments, sourceUnitId, arguments,
                        call->isSuper);
                }
            }
        }
    }

    TypeId SemanticAnalyzer::resolveExpressionType(const ast::Expr& input, SourceUnitId sourceUnitId, ScopeId scopeId,
                                                   TypeId expected, bool assignmentTarget)
    {
        const auto operandType = [&](TypeId id) -> opt<PrimitiveType>
        {
            const TypeRecord& record = queryType(id);
            if (const PrimitiveType* primitive = std::get_if<PrimitiveType>(&record))
            {
                return *primitive;
            }
            if (const DeclaredType* type = std::get_if<DeclaredType>(&record))
            {
                return unboxedPrimitiveType(queryAsTypeSymbol(type->declaration).canonicalName);
            }
            return std::nullopt;
        };
        const auto integral = [](opt<PrimitiveType> type)
        {
            return type == PrimitiveType::Byte || type == PrimitiveType::Short || type == PrimitiveType::Char
                || type == PrimitiveType::Int || type == PrimitiveType::Long;
        };
        const auto invalidOperand = [&](ustr_view operation, const std::vector<TypeId>& types)
        {
            noticeError(SemanticErrorKind::InvalidOperand, sourceUnitId, input.range, {}, types, std::nullopt,
                        operation);
            return TypeId::Invalid;
        };
        const auto checkWriteTarget = [&](const ast::Expr& operand)
        {
            const ast::Expr* target = ast::unparenthesizedExpr(&operand);
            const auto binding = result.references.find(target);
            if (binding == result.references.end())
            {
                if (const ast::MemberAccessExpr* member = dynamic_cast<const ast::MemberAccessExpr*>(target);
                    member && member->name == u"length")
                {
                    const auto receiver = result.expressions.find(member->receiver.get());
                    if (receiver != result.expressions.end() && receiver->second.type != TypeId::Invalid
                        && std::holds_alternative<ArrayType>(queryType(receiver->second.type)))
                    {
                        noticeError(SemanticErrorKind::AssignmentToFinal, sourceUnitId, operand.range, {}, {},
                                    std::nullopt, member->name);
                    }
                }
                return;
            }
            const SymbolRecord& symbol = querySymbol(binding->second);
            if (!jcutils::contains(symbol.modifiers, FlagType::Final))
            {
                return;
            }
            const SourceDeclaration* origin = std::get_if<SourceDeclaration>(&symbol.origin);
            const auto* declarator = origin ? dynamic_cast<const ast::VariableDeclarator*>(origin->node) : nullptr;
            bool writable = declarator && !declarator->initializer;
            if (writable && std::get<VariableSymbol>(symbol.data).kind == VariableKind::Field)
            {
                const ast::MemberAccessExpr* member = dynamic_cast<const ast::MemberAccessExpr*>(target);
                const ast::ThisExpr* receiver = nullptr;
                if (member)
                {
                    receiver = dynamic_cast<const ast::ThisExpr*>(ast::unparenthesizedExpr(member->receiver.get()));
                }
                const bool isStatic = jcutils::contains(symbol.modifiers, FlagType::Static);
                writable = false;
                if (!member || (!isStatic && receiver && receiver->qualifier.empty()))
                {
                    for (ScopeId current = scopeId; current != ScopeId::Invalid; current = queryScope(current).parent)
                    {
                        const ScopeRecord& scope = queryScope(current);
                        if (scope.kind == ScopeKind::Lambda || scope.kind == ScopeKind::Type)
                        {
                            break;
                        }
                        if (scope.kind == ScopeKind::Executable)
                        {
                            writable = !isStatic && querySymbol(scope.owner).owner == symbol.owner
                                && queryAsExecutableSymbol(scope.owner).kind == ExecutableKind::Constructor;
                            break;
                        }
                        if (scope.kind == ScopeKind::Initializer)
                        {
                            writable = isStatic == scope.staticContext
                                && (scope.owner == symbol.owner || querySymbol(scope.owner).owner == symbol.owner);
                            break;
                        }
                    }
                }
            }
            if (!writable)
            {
                noticeError(SemanticErrorKind::AssignmentToFinal, sourceUnitId, operand.range, {binding->second});
            }
        };
        if (const auto entry = result.expressions.find(&input);
            entry != result.expressions.end() && entry->second.type != TypeId::Invalid)
        {
            return entry->second.type;
        }
        if (const auto* expr = dynamic_cast<const ast::CallExpr*>(&input))
        {
            const SymbolId method = resolveMethod(*expr, sourceUnitId, scopeId, expected);
            return method == SymbolId::Invalid ? TypeId::Invalid : result.invocations.at(expr).signature.returnType;
        }
        if (const auto* expr = dynamic_cast<const ast::NameExpr*>(&input))
        {
            const SymbolId variable = resolveName(*expr, sourceUnitId, scopeId, true, assignmentTarget);
            if (variable != SymbolId::Invalid)
            {
                result.references.insert_or_assign(&input, variable);
            }

            return variable == SymbolId::Invalid ? TypeId::Invalid : queryAsVariableSymbol(variable).type;
        }
        if (const auto* expr = dynamic_cast<const ast::MemberAccessExpr*>(&input))
        {
            const SymbolId field = resolveMember(*expr, sourceUnitId, scopeId);
            if (field != SymbolId::Invalid)
            {
                result.references.insert_or_assign(&input, field);
            }
            if (const auto expression = result.expressions.find(&input); expression != result.expressions.end())
            {
                return expression->second.type;
            }
            return TypeId::Invalid;
        }
        if (const auto* expr = dynamic_cast<const ast::ParenExpr*>(&input))
        {
            return analyzeExpression(expr->expression.get(), sourceUnitId, scopeId, expected, assignmentTarget);
        }
        if (const auto* expr = dynamic_cast<const ast::CastExpr*>(&input))
        {
            TypeId target = resolveType(expr->castType, sourceUnitId, scopeId);
            if (!expr->additionalBounds.empty() && target != TypeId::Invalid)
            {
                IntersectionType intersection{.bounds = {target}};
                std::unordered_set<SymbolId> distinct;
                if (const auto* first = std::get_if<DeclaredType>(&queryType(target)))
                {
                    distinct.insert(first->declaration);
                }
                for (const ast::TypeNode& bound : expr->additionalBounds)
                {
                    const TypeId id = resolveType(bound, sourceUnitId, scopeId);
                    if (id == TypeId::Invalid)
                    {
                        return TypeId::Invalid;
                    }
                    const auto* declared = std::get_if<DeclaredType>(&queryType(id));
                    if (!declared || queryAsTypeSymbol(declared->declaration).kind != TypeDeclarationKind::Interface
                        || !distinct.insert(declared->declaration).second)
                    {
                        noticeError(SemanticErrorKind::InvalidIntersectionBound, sourceUnitId, bound.range, {}, {id});
                        return TypeId::Invalid;
                    }
                    intersection.bounds.push_back(id);
                }
                target = addType(smove(intersection));
            }
            TypeId actual;
            if (polyArgument(expr->value.get()) && target != TypeId::Invalid)
            {
                actual = analyzeInitializer(expr->value.get(), target, sourceUnitId, scopeId);
            }
            else
            {
                actual = analyzeExpression(expr->value.get(), sourceUnitId, scopeId);
            }
            if (actual == TypeId::Invalid || target == TypeId::Invalid || !expr->additionalBounds.empty())
            {
                return target;
            }

            const auto* primitive = std::get_if<PrimitiveType>(&queryType(target));
            const auto* source = std::get_if<PrimitiveType>(&queryType(actual));
            const opt<PrimitiveType> unboxed = operandType(actual);
            const bool incompatible = (source && primitive
                    && ((*source == PrimitiveType::Boolean) != (*primitive == PrimitiveType::Boolean)))
                || (source && !primitive && !canInvokeWith(actual, target, true))
                || (!source && primitive && unboxed
                    && ((*unboxed == PrimitiveType::Boolean) != (*primitive == PrimitiveType::Boolean)))
                || actual == typeVoid();
            if (incompatible)
            {
                noticeError(SemanticErrorKind::InvalidCast, sourceUnitId, expr->range, {}, {actual, target});
                return TypeId::Invalid;
            }
            return target;
        }
        if (const auto* expr = dynamic_cast<const ast::NewExpr*>(&input))
        {
            const TypeId qualifier = analyzeExpression(expr->qualifier.get(), sourceUnitId, scopeId);
            if (expr->qualifier && qualifier == TypeId::Invalid)
            {
                return TypeId::Invalid;
            }
            const TypeId type = resolveType(expr->type, sourceUnitId, scopeId, true, qualifier);
            if (type != TypeId::Invalid)
            {
                const DeclaredType* declared = std::get_if<DeclaredType>(&queryType(type));
                if (declared)
                {
                    const TypeSymbol& symbol = queryAsTypeSymbol(declared->declaration);
                    const SymbolRecord& classSymbol = querySymbol(declared->declaration);
                    const bool innerMember = requiresEnclosingInstance(declared->declaration);
                    if (expr->qualifier && !innerMember)
                    {
                        noticeError(SemanticErrorKind::InvalidEnclosingQualifier, sourceUnitId, expr->type.range, {}, {type});
                        return TypeId::Invalid;
                    }
                    if (!expr->qualifier && innerMember && !hasEnclosingInstance(classSymbol.owner, scopeId))
                    {
                        noticeError(SemanticErrorKind::MissingEnclosingInstance, sourceUnitId, expr->type.range,
                                    {classSymbol.owner}, {type});
                        return TypeId::Invalid;
                    }
                    const bool interface = symbol.kind == TypeDeclarationKind::Interface || symbol.kind ==
                        TypeDeclarationKind::Annotation;
                    const bool abstract = jcutils::contains(querySymbol(declared->declaration).modifiers,
                                                            FlagType::Abstract);
                    const bool isFinal = jcutils::contains(querySymbol(declared->declaration).modifiers,
                                                           FlagType::Final);
                    if (symbol.kind == TypeDeclarationKind::Enum || (!expr->members && (abstract || interface))
                        || (expr->members && (isFinal || symbol.kind == TypeDeclarationKind::Record
                            || symbol.kind == TypeDeclarationKind::Annotation || (interface && !expr->arguments.empty()))))
                    {
                        noticeError(SemanticErrorKind::InvalidInstantiation, sourceUnitId, expr->type.range, {},
                                    {type});
                        return TypeId::Invalid;
                    }
                    if (!interface)
                    {
                        resolveConstructor(*expr, type, expr->typeArguments, expr->arguments, sourceUnitId, scopeId,
                                           expr->members.has_value());
                    }
                    if (expr->members)
                    {
                        return analyzeAnonymousClass(*expr, type, sourceUnitId, scopeId);
                    }
                }
            }
            return type;
        }
        if (const auto* expr = dynamic_cast<const ast::ArrayAccessExpr*>(&input))
        {
            const TypeId index = analyzeExpression(expr->indexExpr.get(), sourceUnitId, scopeId);
            const TypeId array = analyzeExpression(expr->arrayExpr.get(), sourceUnitId, scopeId);
            if (index != TypeId::Invalid && !canInvokeWith(index, typeInt(), true))
            {
                return invalidOperand(u"array index", {index});
            }
            if (array != TypeId::Invalid)
            {
                if (const ArrayType* type = std::get_if<ArrayType>(&queryType(array)))
                {
                    return type->component;
                }
                return invalidOperand(u"array access", {array});
            }

            return TypeId::Invalid;
        }
        if (const auto* expr = dynamic_cast<const ast::NewArrayExpr*>(&input))
        {
            TypeId type = resolveType(expr->elementType, sourceUnitId, scopeId);
            for (const ast::ArrayDimensionExpr& dimension : expr->dimensions)
            {
                const TypeId size = analyzeExpression(dimension.sizeExpr.get(), sourceUnitId, scopeId);
                if (size != TypeId::Invalid && !canInvokeWith(size, typeInt(), true))
                {
                    noticeError(SemanticErrorKind::InvalidOperand, sourceUnitId, dimension.range, {}, {size},
                                std::nullopt, u"array dimension");
                }
                if (type != TypeId::Invalid)
                {
                    type = addType(ArrayType{.component = type});
                }
            }
            analyzeInitializer(expr->initializer.get(), type, sourceUnitId, scopeId);
            return type;
        }
        if (const auto* expr = dynamic_cast<const ast::InstanceOfExpr*>(&input))
        {
            analyzeExpression(expr->value.get(), sourceUnitId, scopeId);
            if (expr->testType)
            {
                resolveType(*expr->testType, sourceUnitId, scopeId);
            }
            return typeBoolean();
        }
        if (const auto* expr = dynamic_cast<const ast::BinaryExpr*>(&input))
        {
            const ast::AssignExpr* assignment = dynamic_cast<const ast::AssignExpr*>(expr);
            const bool simpleAssignment = assignment && assignment->op == ast::AssignOp::Assign;
            const TypeId left = analyzeExpression(expr->left.get(), sourceUnitId, scopeId, TypeId::Invalid,
                                                  simpleAssignment);
            TypeId right;
            if (simpleAssignment && polyArgument(expr->right.get()) && left != TypeId::Invalid)
            {
                right = analyzeInitializer(expr->right.get(), left, sourceUnitId, scopeId);
            }
            else
            {
                const TypeId target = simpleAssignment ? left : TypeId::Invalid;
                right = analyzeExpression(expr->right.get(), sourceUnitId, scopeId, target);
            }
            if (left == TypeId::Invalid || right == TypeId::Invalid)
            {
                return TypeId::Invalid;
            }
            if (assignment)
            {
                checkWriteTarget(*assignment->left);
                if (assignment->op == ast::AssignOp::Assign)
                {
                    if (!canAssign(*assignment->right, right, left, sourceUnitId, scopeId))
                    {
                        noticeError(SemanticErrorKind::TypeMismatch, sourceUnitId, assignment->right->range, {},
                                    {right, left});
                    }
                    return left;
                }

                const opt<PrimitiveType> a = operandType(left);
                const opt<PrimitiveType> b = operandType(right);
                bool valid = a && b && a != PrimitiveType::Boolean && b != PrimitiveType::Boolean;
                using enum ast::AssignOp;
                switch (assignment->op)
                {
                    case PlusAssign:
                        valid |= isType(left, JAVA_LANG_STRING) && right != typeVoid();
                        break;
                    case AmpersandAssign:
                    case PipeAssign:
                    case CaretAssign:
                        valid = (integral(a) && integral(b))
                            || (a == PrimitiveType::Boolean && b == PrimitiveType::Boolean);
                        break;
                    case LeftShiftAssign:
                    case RightShiftAssign:
                    case UnsignedRightShiftAssign:
                        valid = integral(a) && integral(b);
                        break;
                    default:
                        break;
                }
                if (!valid)
                {
                    return invalidOperand(u"compound assignment", {left, right});
                }
                return left;
            }

            const opt<PrimitiveType> a = operandType(left);
            const opt<PrimitiveType> b = operandType(right);
            const bool bothNumeric = a && b && *a != PrimitiveType::Boolean && *b != PrimitiveType::Boolean;
            const bool bothBoolean = a == PrimitiveType::Boolean && b == PrimitiveType::Boolean;
            if (const ast::LogicalExpr* logical = dynamic_cast<const ast::LogicalExpr*>(expr))
            {
                if (bothBoolean)
                {
                    return typeBoolean();
                }
                return invalidOperand(logical->op == ast::LogicalOp::And ? u"&&" : u"||", {left, right});
            }
            if (const ast::CompareExpr* compare = dynamic_cast<const ast::CompareExpr*>(expr))
            {
                const bool equality = compare->op == ast::CompareOp::Equal || compare->op == ast::CompareOp::NotEqual;
                const bool references = !std::holds_alternative<PrimitiveType>(queryType(left))
                    && !std::holds_alternative<PrimitiveType>(queryType(right));
                if (bothNumeric || (equality && (bothBoolean || (references
                    && (canInvokeWith(left, right, false) || canInvokeWith(right, left, false)
                        || (std::holds_alternative<DeclaredType>(queryType(left))
                            && std::holds_alternative<DeclaredType>(queryType(right))))))))
                {
                    return typeBoolean();
                }
                constexpr ustr_view operators[] = {u"==", u"!=", u"<", u"<=", u">", u">="};
                return invalidOperand(operators[static_cast<std::size_t>(compare->op)], {left, right});
            }
            if (const ast::BitwiseExpr* bitwise = dynamic_cast<const ast::BitwiseExpr*>(expr))
            {
                if (bothBoolean)
                    return typeBoolean();
                if (!integral(a) || !integral(b))
                {
                    constexpr ustr_view operators[] = {u"&", u"|", u"^"};
                    return invalidOperand(operators[static_cast<std::size_t>(bitwise->op)], {left, right});
                }
            }
            if (const ast::ShiftExpr* shift = dynamic_cast<const ast::ShiftExpr*>(expr))
            {
                if (!integral(a) || !integral(b))
                {
                    constexpr ustr_view operators[] = {u"<<", u">>", u">>>"};
                    return invalidOperand(operators[static_cast<std::size_t>(shift->op)], {left, right});
                }
                return *a == PrimitiveType::Long ? typeLong() : typeInt();
            }
            if (const ast::ArithmeticExpr* arithmetic = dynamic_cast<const ast::ArithmeticExpr*>(expr))
            {
                if (arithmetic->op == ast::ArithmeticOp::Add && (isType(left, JAVA_LANG_STRING) || isType(
                        right, JAVA_LANG_STRING))
                    && left != typeVoid() && right != typeVoid())
                {
                    return isType(left, JAVA_LANG_STRING) ? left : right;
                }
                if (!bothNumeric)
                {
                    constexpr ustr_view operators[] = {u"+", u"-", u"*", u"/", u"%"};
                    return invalidOperand(operators[static_cast<std::size_t>(arithmetic->op)], {left, right});
                }
            }

            return bothNumeric ? typePrimitive(std::max({*a, *b, PrimitiveType::Int})) : TypeId::Invalid;
        }
        if (const auto* expr = dynamic_cast<const ast::UnaryExpr*>(&input))
        {
            const TypeId operand = analyzeExpression(expr->operand.get(), sourceUnitId, scopeId);
            if (operand == TypeId::Invalid)
            {
                return TypeId::Invalid;
            }
            const opt<PrimitiveType> type = operandType(operand);
            if (expr->op == ast::UnaryOp::Not)
            {
                return type == PrimitiveType::Boolean ? typeBoolean() : invalidOperand(u"!", {operand});
            }
            if (!type || type == PrimitiveType::Boolean || (expr->op == ast::UnaryOp::Complement && !integral(type)))
            {
                constexpr ustr_view operators[] = {u"+", u"-", u"!", u"~"};
                return invalidOperand(operators[static_cast<std::size_t>(expr->op)], {operand});
            }

            return typePrimitive(std::max(*type, PrimitiveType::Int));
        }
        if (const auto* expr = dynamic_cast<const ast::IncDecExpr*>(&input))
        {
            const TypeId type = analyzeExpression(expr->operand.get(), sourceUnitId, scopeId);
            if (type != TypeId::Invalid)
            {
                checkWriteTarget(*expr->operand);
                const opt<PrimitiveType> numeric = operandType(type);
                if (!numeric || numeric == PrimitiveType::Boolean)
                {
                    return invalidOperand(expr->op == ast::IncDecOp::PlusPlus ? u"++" : u"--", {type});
                }
            }
            return type;
        }
        if (const ast::ConditionalExpr* expr = dynamic_cast<const ast::ConditionalExpr*>(&input))
        {
            return analyzeConditional(*expr, expected, sourceUnitId, scopeId);
        }
        const auto* thisExpr = dynamic_cast<const ast::ThisExpr*>(&input);
        const auto* superExpr = dynamic_cast<const ast::SuperExpr*>(&input);
        if (thisExpr || superExpr)
        {
            const ustr& qualifier = thisExpr ? thisExpr->qualifier : superExpr->qualifier;
            SymbolId constructing = SymbolId::Invalid;
            for (ScopeId current = scopeId; current != ScopeId::Invalid; current = queryScope(current).parent)
            {
                const ScopeRecord& scope = queryScope(current);
                if (isStaticContext(scope))
                {
                    noticeError(SemanticErrorKind::NonStaticMember, sourceUnitId, input.range, {}, {}, std::nullopt,
                                thisExpr ? u"this" : u"super");
                    return TypeId::Invalid;
                }
                if (scope.kind == ScopeKind::ConstructorArguments)
                {
                    constructing = querySymbol(scope.owner).owner;
                }
                if (scope.kind != ScopeKind::Type)
                {
                    continue;
                }
                if (qualifier.empty() || qualifier == querySymbol(scope.owner).name
                    || qualifier == queryAsTypeSymbol(scope.owner).canonicalName)
                {
                    if (scope.owner == constructing)
                    {
                        noticeError(SemanticErrorKind::NonStaticMember, sourceUnitId, input.range, {}, {}, std::nullopt,
                                    thisExpr ? u"this" : u"super");
                        return TypeId::Invalid;
                    }
                    if (thisExpr)
                    {
                        return addType(DeclaredType{.declaration = scope.owner});
                    }
                    return queryAsTypeSymbol(scope.owner).superclass;
                }
                if (jcutils::contains(querySymbol(scope.owner).modifiers, FlagType::Static))
                {
                    noticeError(SemanticErrorKind::NonStaticMember, sourceUnitId, input.range, {}, {}, std::nullopt,
                                thisExpr ? u"this" : u"super");
                    return TypeId::Invalid;
                }
            }

            noticeError(SemanticErrorKind::UnresolvedName, sourceUnitId, input.range, {}, {}, std::nullopt, qualifier);
            return TypeId::Invalid;
        }
        if (dynamic_cast<const ast::NullExpr*>(&input))
        {
            return addType(SpecialType::Null);
        }
        if (dynamic_cast<const ast::StringExpr*>(&input))
        {
            const SymbolId string = resolveTypeSymbol(JAVA_LANG_STRING, sourceUnitId);
            return string == SymbolId::Invalid ? TypeId::Invalid : addType(DeclaredType{.declaration = string});
        }
        if (dynamic_cast<const ast::BooleanExpr*>(&input))
        {
            return typeBoolean();
        }
        if (dynamic_cast<const ast::ByteExpr*>(&input))
        {
            return typeByte();
        }
        if (dynamic_cast<const ast::ShortExpr*>(&input))
        {
            return typeShort();
        }
        if (dynamic_cast<const ast::CharExpr*>(&input))
        {
            return typeChar();
        }
        if (dynamic_cast<const ast::IntExpr*>(&input))
        {
            return typeInt();
        }
        if (dynamic_cast<const ast::LongExpr*>(&input))
        {
            return typeLong();
        }
        if (dynamic_cast<const ast::FloatExpr*>(&input))
        {
            return typeFloat();
        }
        if (dynamic_cast<const ast::DoubleExpr*>(&input))
        {
            return typeDouble();
        }

        return TypeId::Invalid;
    }
} // namespace javac::semantic
