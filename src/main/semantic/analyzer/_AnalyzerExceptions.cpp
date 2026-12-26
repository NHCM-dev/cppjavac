#include "SemanticAnalyzer.h"

#include <algorithm>

namespace javac::semantic
{
    bool SemanticAnalyzer::isUncheckedException(TypeId type, SourceUnitId sourceUnitId)
    {
        return allowUncheckedThrows
            || std::ranges::any_of(std::array{JAVA_LANG_RUNTIME_EXCEPTION, JAVA_LANG_ERROR}, [&](ustr_view name)
        {
            const SymbolId unchecked = resolveTypeSymbol(name, sourceUnitId);
            return unchecked != SymbolId::Invalid
                && canInvokeWith(type, addType(DeclaredType{.declaration = unchecked}), false);
        });
    }

    void SemanticAnalyzer::checkThrownException(TypeId type, const ast::ASTNode& site,
        SourceUnitId sourceUnitId, ScopeId scope)
    {
        if (type == TypeId::Invalid)
        {
            return;
        }
        if (isUncheckedException(type, sourceUnitId))
        {
            return;
        }

        const auto coveredBy = [&](const std::vector<TypeId>& declared)
        {
            return std::ranges::any_of(declared, [&](TypeId exception)
            {
                return canInvokeWith(type, exception, false);
            });
        };
        while (scope != ScopeId::Invalid)
        {
            ScopeRecord& record = queryScope(scope);
            if (record.kind == ScopeKind::TryResources
                && !std::ranges::any_of(record.thrownExceptions, [&](TypeId recorded)
                {
                    return sameInvocationType(recorded, type);
                }))
            {
                record.thrownExceptions.push_back(type);
            }
            if (record.suppressesExceptions || coveredBy(record.caughtExceptions))
            {
                return;
            }
            if (scope == exceptionProbeScope && exceptionProbeTypes)
            {
                if (std::ranges::none_of(*exceptionProbeTypes,
                    [&](TypeId known) { return sameInvocationType(known, type); }))
                {
                    exceptionProbeTypes->push_back(type);
                }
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
                if (!record.staticContext && origin)
                {
                    if (const auto* creation = dynamic_cast<const ast::NewExpr*>(origin->node))
                    {
                        const ScopeId classScope = queryAsTypeSymbol(owner).memberScope;
                        checkThrownException(type, *creation, sourceUnitId, queryScope(classScope).parent);
                        return;
                    }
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
            scope = queryScope(scope).parent;
        }
        noticeError(SemanticErrorKind::UnhandledCheckedException, sourceUnitId, site.range, {}, {type});
    }

    void SemanticAnalyzer::checkResourceClose(TypeId type, const ast::TryResource& resource,
        SourceUnitId sourceUnitId, ScopeId scope)
    {
        if (type == TypeId::Invalid)
        {
            return;
        }
        const SymbolId closeable = resolveTypeSymbol(JAVA_LANG_AUTO_CLOSEABLE, sourceUnitId);
        if (closeable == SymbolId::Invalid || !canInvokeWith(type, addType(DeclaredType{.declaration = closeable}), false))
        {
            noticeError(SemanticErrorKind::InvalidResourceType, sourceUnitId, resource.range, {}, {type});
            return;
        }

        // The lowered cleanup invokes the interface method regardless of which declaration supplies throws.
        loadExternalMembers(closeable);
        std::vector<std::vector<TypeId>> signatures;
        for (SymbolId method : findReceiverMembers(type, u"close", MemberKind::Method))
        {
            const ExecutableSymbol& executable = queryAsExecutableSymbol(method);
            if (!executable.parameters.empty() || jcutils::contains(querySymbol(method).modifiers, FlagType::Static))
            {
                continue;
            }
            const auto bindings = receiverBindings(projectReceiver(type, querySymbol(method).owner));
            std::vector<TypeId>& thrown = signatures.emplace_back();
            for (TypeId exception : executable.thrownTypes)
            {
                thrown.push_back(substituteType(exception, bindings));
            }
        }

        std::vector<TypeId> reported;
        for (const std::vector<TypeId>& signature : signatures)
        {
            for (TypeId exception : signature)
            {
                const auto permits = [&](const std::vector<TypeId>& other)
                {
                    return std::ranges::any_of(other, [&](TypeId bound)
                    {
                        return canInvokeWith(exception, bound, false);
                    });
                };
                if (!permits(reported) && std::ranges::all_of(signatures, permits))
                {
                    checkThrownException(exception, resource, sourceUnitId, scope);
                    reported.push_back(exception);
                }
            }
        }
    }

    void SemanticAnalyzer::analyzeTryStatement(const ast::TryStatement& statement,
        SourceUnitId sourceUnitId, ScopeId scope)
    {
        analyzeStatement(statement.finallyBlock.get(), sourceUnitId, scope);
        const bool suppresses = statement.finallyBlock && !completesNormally(*statement.finallyBlock).value_or(true);
        const SymbolId owner = queryScope(scope).owner;
        const ScopeId resourceScope = addScope(ScopeRecord{
            .kind = ScopeKind::TryResources, .parent = scope, .owner = owner, .suppressesExceptions = suppresses
        });
        result.introducedScopes.emplace(&statement, resourceScope);

        for (const ast::CatchClause& clause : statement.catches)
        {
            checkAnnotations(clause.modifiers, sourceUnitId, scope, {u"PARAMETER", u"TYPE_USE"});
            for (const ast::TypeNode& type : clause.exceptionTypes)
            {
                const TypeId caught = resolveType(type, sourceUnitId, scope);
                queryScope(resourceScope).caughtExceptions.push_back(caught);
            }
        }
        for (const ast::TryResource& resource : statement.resources)
        {
            if (resource.resourceDecl)
            {
                analyzeLocal(*resource.resourceDecl, sourceUnitId, resourceScope);
                for (const ast::VariableDeclarator& declarator : resource.resourceDecl->declarators)
                {
                    const SymbolId id = result.declarations.at(&declarator);
                    SymbolRecord& symbol = querySymbol(id);
                    if (!jcutils::contains(symbol.modifiers, FlagType::Final))
                    {
                        symbol.modifiers.push_back(FlagType::Final);
                    }
                    checkResourceClose(queryAsVariableSymbol(id).type, resource, sourceUnitId, resourceScope);
                }
            }
            else
            {
                const TypeId type = analyzeExpression(resource.referenceExpr.get(), sourceUnitId, resourceScope);
                checkResourceClose(type, resource, sourceUnitId, resourceScope);
            }
        }
        analyzeStatement(statement.tryBlock.get(), sourceUnitId, resourceScope);

        std::vector<TypeId> earlier;
        const std::vector<TypeId>& thrown = queryScope(resourceScope).thrownExceptions;
        const SymbolId throwable = resolveTypeSymbol(JAVA_LANG_THROWABLE, sourceUnitId);
        if (!statement.resources.empty() && throwable != SymbolId::Invalid)
            loadExternalMembers(throwable);
        const SymbolId exception = resolveTypeSymbol(JAVA_LANG_EXCEPTION, sourceUnitId);
        for (const ast::CatchClause& clause : statement.catches)
        {
            const ScopeId catchScope = addScope(ScopeRecord{
                .kind = ScopeKind::Catch,
                .parent = scope,
                .owner = owner,
                .suppressesExceptions = suppresses
            });
            result.introducedScopes.emplace(&clause, catchScope);
            std::vector<TypeId> alternatives;
            std::vector<TypeId> rethrown;
            TypeId type = TypeId::Invalid;
            for (const ast::TypeNode& written : clause.exceptionTypes)
            {
                const TypeId caught = resolveType(written, sourceUnitId, scope);
                if (caught == TypeId::Invalid)
                {
                    continue;
                }
                if (throwable != SymbolId::Invalid
                    && !canInvokeWith(caught, addType(DeclaredType{.declaration = throwable}), false))
                {
                    noticeError(SemanticErrorKind::InvalidThrownType, sourceUnitId, written.range, {}, {caught});
                    continue;
                }
                const auto related = std::ranges::find_if(alternatives, [&](TypeId previous)
                {
                    return canInvokeWith(caught, previous, false) || canInvokeWith(previous, caught, false);
                });
                if (related != alternatives.end())
                {
                    noticeError(SemanticErrorKind::RelatedCatchAlternatives, sourceUnitId, written.range, {},
                                {caught, *related});
                    continue;
                }
                alternatives.push_back(caught);
                type = type == TypeId::Invalid ? caught : commonReferenceType(type, caught);

                const auto covers = [&](TypeId previous) { return canInvokeWith(caught, previous, false); };
                if (const auto shadow = std::ranges::find_if(earlier, covers); shadow != earlier.end())
                {
                    noticeError(SemanticErrorKind::ShadowedCatch, sourceUnitId, written.range, {}, {caught, *shadow});
                    continue;
                }
                bool matches = false;
                for (TypeId incoming : thrown)
                {
                    TypeId matched;
                    if (canInvokeWith(incoming, caught, false))
                    {
                        matched = incoming;
                    }
                    else if (canInvokeWith(caught, incoming, false))
                    {
                        matched = caught;
                    }
                    else
                    {
                        continue;
                    }
                    matches = true;
                    const auto alreadyCaught = [&](TypeId previous) { return canInvokeWith(matched, previous, false); };
                    const auto sameType = [&](TypeId previous) { return sameInvocationType(matched, previous); };
                    if (!std::ranges::any_of(earlier, alreadyCaught) && !std::ranges::any_of(rethrown, sameType))
                    {
                        rethrown.push_back(matched);
                    }
                }
                if (!matches && !isUncheckedException(caught, sourceUnitId) && exception != SymbolId::Invalid
                    && !canInvokeWith(addType(DeclaredType{.declaration = exception}), caught, false))
                {
                    noticeError(SemanticErrorKind::UnreachableCatch, sourceUnitId, written.range, {}, {caught});
                }
            }
            earlier.insert(earlier.end(), alternatives.begin(), alternatives.end());

            std::vector<FlagType> modifiers;
            if (clause.exceptionTypes.size() > 1 || std::ranges::any_of(clause.modifiers, [](const ast::ModifierFlag& flag)
                { return flag.flagType == FlagType::Final; }))
            {
                modifiers.push_back(FlagType::Final);
            }
            const SymbolId parameter = addDeclaration(queryScope(catchScope).variables, clause, SymbolRecord{
                .name = clause.name,
                .owner = owner,
                .origin = SourceDeclaration{
                    .unit = sourceUnitId,
                    .node = &clause
                },
                .modifiers = smove(modifiers),
                .data = VariableSymbol{
                    .kind = VariableKind::CatchParameter,
                    .type = type,
                    .catchAlternatives = smove(alternatives)}
            });
            catchRethrows.emplace(parameter, CatchRethrow{.types = smove(rethrown)});
            analyzeStatement(clause.body.get(), sourceUnitId, catchScope);
            const CatchRethrow& analysis = catchRethrows.at(parameter);
            if (analysis.reassigned)
            {
                for (const auto& [site, useScope] : analysis.sites)
                {
                    checkThrownException(type, *site, sourceUnitId, useScope);
                }
            }
        }
    }
} // namespace javac::semantic
