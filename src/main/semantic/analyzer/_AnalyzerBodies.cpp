//
// Created by NHCM on 2026/12/12.
//

#include <algorithm>

#include "SemanticAnalyzer.h"

namespace javac::semantic
{
    ScopeId SemanticAnalyzer::fieldInitializerScope(SymbolId field, const ast::VariableDeclarator& declaration)
    {
        if (const auto entry = result.introducedScopes.find(&declaration); entry != result.introducedScopes.end())
        {
            return entry->second;
        }

        const SymbolRecord& symbol = querySymbol(field);
        const ScopeId scope =
            addScope(ScopeRecord{.kind = ScopeKind::Initializer,
                                 .parent = queryAsTypeSymbol(symbol.owner).memberScope,
                                 .owner = field,
                                 .staticContext = jcutils::contains(symbol.modifiers, FlagType::Static)});
        result.introducedScopes.emplace(&declaration, scope);
        return scope;
    }

    bool SemanticAnalyzer::isStaticContext(const ScopeRecord& scope)
    {
        return scope.staticContext
               || (scope.kind == ScopeKind::Executable
                   && jcutils::contains(querySymbol(scope.owner).modifiers, FlagType::Static));
    }

    void SemanticAnalyzer::analyzeBodies(SourceUnitId unitId)
    {
        const auto visit = [&](auto&& self, const ast::TypeDecl& type) -> void
        {
            for (const uptr<ast::Decl>& member : type.members)
            {
                if (const auto* nested = dynamic_cast<const ast::TypeDecl*>(member.get()))
                {
                    self(self, *nested);
                }
                else if (const auto* field = dynamic_cast<const ast::FieldDecl*>(member.get()))
                {
                    for (const ast::VariableDeclarator& declaration : field->declarators)
                    {
                        if (!declaration.initializer)
                        {
                            continue;
                        }

                        const SymbolId owner = result.declarations.at(&declaration);
                        const ScopeId fieldScope = fieldInitializerScope(owner, declaration);
                        analyzeExpression(declaration.initializer.get(), unitId, fieldScope);
                    }
                }
                else if (const auto* method = dynamic_cast<const ast::MethodDecl*>(member.get()))
                {
                    analyzeStatement(method->body.get(), unitId, result.introducedScopes.at(method));
                }
                else if (const auto* constructor =
                             dynamic_cast<const ast::ConstructorDecl*>(member.get()))
                {
                    analyzeStatement(constructor->body.get(), unitId, result.introducedScopes.at(constructor));
                }
                else if (const auto* initializer =
                             dynamic_cast<const ast::InitializerDecl*>(member.get()))
                {
                    analyzeStatement(initializer->body.get(), unitId, result.introducedScopes.at(initializer));
                }
            }
        };
        for (const uptr<ast::Decl>& declaration : querySourceUnit(unitId).tree->decls)
        {
            if (const auto* type = dynamic_cast<const ast::TypeDecl*>(declaration.get()))
            {
                visit(visit, *type);
            }
        }
    }

    TypeId SemanticAnalyzer::analyzeExpression(const ast::Expr* input, SourceUnitId sourceUnitId, ScopeId scopeId)
    {
        if (!input)
        {
            return TypeId::Invalid;
        }

        const TypeId type = resolveExpressionType(*input, sourceUnitId, scopeId);
        result.expressions[input].type = type;
        return type;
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
            TypeId type = baseType;
            for (std::size_t i = 0; i < declarator.dimensions.size() && type != TypeId::Invalid; ++i)
            {
                type = addType(ArrayType{.component = type});
            }

            const SymbolId id =
                addDeclaration(names, declarator,
                               SymbolRecord{.name = declarator.name,
                                            .owner = scope.owner,
                                            .origin = SourceDeclaration{.unit = sourceUnitId, .node = &declarator},
                                            .data = VariableSymbol{.kind = VariableKind::Local, .type = type}});
            if (declarator.range)
            {
                names.at(declarator.name).back().visibleFrom = declarator.range->begin;
            }

            const TypeId init = analyzeExpression(declarator.initializer.get(), sourceUnitId, scopeId);
            if (inferred)
            {
                queryAsVariableSymbol(id).type = init;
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
            for (const uptr<ast::Statement>& child : block->statements)
            {
                analyzeStatement(child.get(), sourceUnitId, blockScope);
            }
        }
        else if (const auto* decl = dynamic_cast<const ast::DeclStatement*>(input))
        {
            if (const auto* local = dynamic_cast<const ast::VariableDecl*>(decl->declaration.get()))
            {
                analyzeLocal(*local, sourceUnitId, scopeId);
            }
        }
        else if (const auto* expr = dynamic_cast<const ast::ExprStatement*>(input))
        {
            expression(expr->expression);
        }
        else if (const auto* ret = dynamic_cast<const ast::ReturnStatement*>(input))
        {
            expression(ret->value);
        }
        else if (const auto* thrown = dynamic_cast<const ast::ThrowStatement*>(input))
        {
            expression(thrown->value);
        }
        else if (const auto* yield = dynamic_cast<const ast::YieldStatement*>(input))
        {
            expression(yield->value);
        }
        else if (const auto* branch = dynamic_cast<const ast::IfStatement*>(input))
        {
            expression(branch->condition);
            statement(branch->thenBranch.get());
            statement(branch->elseBranch.get());
        }
        else if (const auto* loop = dynamic_cast<const ast::WhileStatement*>(input))
        {
            expression(loop->condition);
            statement(loop->body.get());
        }
        else if (const auto* loop = dynamic_cast<const ast::DoWhileStatement*>(input))
        {
            statement(loop->body.get());
            expression(loop->condition);
        }
        else if (const auto* loop = dynamic_cast<const ast::ForStatement*>(input))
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
            analyzeExpression(loop->condition.get(), sourceUnitId, loopScope);
            for (const uptr<ast::Expr>& expr : loop->updateExprs)
            {
                analyzeExpression(expr.get(), sourceUnitId, loopScope);
            }
            analyzeStatement(loop->body.get(), sourceUnitId, loopScope);
        }
        else if (const auto* loop = dynamic_cast<const ast::EnhancedForStatement*>(input))
        {
            expression(loop->iterableExpr);
            const ScopeId loopScope = nestedScope(ScopeKind::For);
            analyzeLocal(loop->variableDecl, sourceUnitId, loopScope);
            analyzeStatement(loop->body.get(), sourceUnitId, loopScope);
        }
        else if (const auto* labeled = dynamic_cast<const ast::LabeledStatement*>(input))
        {
            statement(labeled->statement.get());
        }
        else if (const auto* assertion = dynamic_cast<const ast::AssertStatement*>(input))
        {
            expression(assertion->condition);
            expression(assertion->message);
        }
        else if (const auto* monitor = dynamic_cast<const ast::SynchronizedStatement*>(input))
        {
            expression(monitor->monitorExpr);
            statement(monitor->body.get());
        }
        else if (const auto* call = dynamic_cast<const ast::ConstructorCallStatement*>(input))
        {
            expression(call->qualifier);
            for (const uptr<ast::Expr>& argument : call->arguments)
            {
                expression(argument);
            }
        }
    }

    TypeId SemanticAnalyzer::resolveExpressionType(const ast::Expr& input, SourceUnitId sourceUnitId, ScopeId scopeId)
    {
        if (const auto entry = result.expressions.find(&input);
            entry != result.expressions.end() && entry->second.type != TypeId::Invalid)
        {
            return entry->second.type;
        }
        if (const auto* expr = dynamic_cast<const ast::CallExpr*>(&input))
        {
            const SymbolId method = resolveMethod(*expr, sourceUnitId, scopeId);
            return method == SymbolId::Invalid ? TypeId::Invalid : result.invocations.at(expr).signature.returnType;
        }
        if (const auto* expr = dynamic_cast<const ast::NameExpr*>(&input))
        {
            const SymbolId variable = resolveName(*expr, sourceUnitId, scopeId);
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
            if (field == SymbolId::Invalid && expr->name == u"length" && expr->receiver)
            {
                const TypeId receiver = resolveExpressionType(*expr->receiver, sourceUnitId, scopeId);
                if (receiver != TypeId::Invalid && std::holds_alternative<ArrayType>(queryType(receiver)))
                {
                    return typeInt();
                }
            }

            return field == SymbolId::Invalid ? TypeId::Invalid : queryAsVariableSymbol(field).type;
        }
        if (const auto* expr = dynamic_cast<const ast::ParenExpr*>(&input))
        {
            return expr->expression ? resolveExpressionType(*expr->expression, sourceUnitId, scopeId) : TypeId::Invalid;
        }
        if (const auto* expr = dynamic_cast<const ast::CastExpr*>(&input))
        {
            analyzeExpression(expr->value.get(), sourceUnitId, scopeId);
            return expr->additionalBounds.empty() ? resolveType(expr->castType, sourceUnitId, scopeId)
                                                  : TypeId::Invalid;
        }
        if (const auto* expr = dynamic_cast<const ast::NewExpr*>(&input))
        {
            for (const uptr<ast::Expr>& argument : expr->arguments)
            {
                analyzeExpression(argument.get(), sourceUnitId, scopeId);
            }

            return resolveType(expr->type, sourceUnitId, scopeId);
        }
        if (const auto* expr = dynamic_cast<const ast::ArrayAccessExpr*>(&input))
        {
            analyzeExpression(expr->indexExpr.get(), sourceUnitId, scopeId);
            const TypeId array = analyzeExpression(expr->arrayExpr.get(), sourceUnitId, scopeId);
            if (array != TypeId::Invalid)
            {
                if (const ArrayType* type = std::get_if<ArrayType>(&queryType(array)))
                {
                    return type->component;
                }
            }

            return TypeId::Invalid;
        }
        if (const auto* expr = dynamic_cast<const ast::BinaryExpr*>(&input))
        {
            const TypeId left = analyzeExpression(expr->left.get(), sourceUnitId, scopeId);
            const TypeId right = analyzeExpression(expr->right.get(), sourceUnitId, scopeId);
            if (left == TypeId::Invalid || right == TypeId::Invalid)
            {
                return TypeId::Invalid;
            }
            if (dynamic_cast<const ast::AssignExpr*>(expr))
            {
                return left;
            }
            if (dynamic_cast<const ast::CompareExpr*>(expr) || dynamic_cast<const ast::LogicalExpr*>(expr))
            {
                return typeBoolean();
            }
            const PrimitiveType* a = std::get_if<PrimitiveType>(&queryType(left));
            const PrimitiveType* b = std::get_if<PrimitiveType>(&queryType(right));
            if (!a || !b)
            {
                return TypeId::Invalid;
            }
            if (*a == PrimitiveType::Boolean || *b == PrimitiveType::Boolean)
            {
                return *a == *b && dynamic_cast<const ast::BitwiseExpr*>(expr) ? typeBoolean() : TypeId::Invalid;
            }
            if (dynamic_cast<const ast::ShiftExpr*>(expr))
            {
                return *a == PrimitiveType::Long ? typeLong() : typeInt();
            }

            return typePrimitive(std::max({*a, *b, PrimitiveType::Int}));
        }
        if (const auto* expr = dynamic_cast<const ast::UnaryExpr*>(&input))
        {
            const TypeId operand = analyzeExpression(expr->operand.get(), sourceUnitId, scopeId);
            if (operand == TypeId::Invalid)
            {
                return TypeId::Invalid;
            }
            const PrimitiveType* type = std::get_if<PrimitiveType>(&queryType(operand));
            if (!type)
            {
                return TypeId::Invalid;
            }
            if (expr->op == ast::UnaryOp::Not)
            {
                return *type == PrimitiveType::Boolean ? typeBoolean() : TypeId::Invalid;
            }
            if (*type == PrimitiveType::Boolean)
            {
                return TypeId::Invalid;
            }

            return typePrimitive(std::max(*type, PrimitiveType::Int));
        }
        if (const auto* expr = dynamic_cast<const ast::IncDecExpr*>(&input))
        {
            return analyzeExpression(expr->operand.get(), sourceUnitId, scopeId);
        }
        if (const auto* expr = dynamic_cast<const ast::ConditionalExpr*>(&input))
        {
            analyzeExpression(expr->condition.get(), sourceUnitId, scopeId);
            const TypeId left = analyzeExpression(expr->whenTrue.get(), sourceUnitId, scopeId);
            const TypeId right = analyzeExpression(expr->whenFalse.get(), sourceUnitId, scopeId);
            if (sameInvocationType(left, right))
            {
                return left;
            }
            if (canInvokeWith(left, right, false))
            {
                return right;
            }
            if (canInvokeWith(right, left, false))
            {
                return left;
            }

            return TypeId::Invalid;
        }
        const auto* thisExpr = dynamic_cast<const ast::ThisExpr*>(&input);
        const auto* superExpr = dynamic_cast<const ast::SuperExpr*>(&input);
        if (thisExpr || superExpr)
        {
            const ustr& qualifier = thisExpr ? thisExpr->qualifier : superExpr->qualifier;
            for (ScopeId current = scopeId; current != ScopeId::Invalid; current = queryScope(current).parent)
            {
                const ScopeRecord& scope = queryScope(current);
                if (isStaticContext(scope))
                {
                    return TypeId::Invalid;
                }
                if (scope.kind == ScopeKind::Type
                    && (qualifier.empty() || qualifier == querySymbol(scope.owner).name
                        || qualifier == queryAsTypeSymbol(scope.owner).canonicalName))
                {
                    return thisExpr ? addType(DeclaredType{.declaration = scope.owner})
                                    : queryAsTypeSymbol(scope.owner).superclass;
                }
            }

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
