#include "TypedLoweringWalker.h"

#include <utility>

namespace javac
{
    TypedLoweringWalker::TypedLoweringWalker(semantic::SemanticResult& semantics) : semantics(semantics)
    {
        for (const auto& entry : semantics.types)
            lastTypeId = std::max(lastTypeId, static_cast<uint32_t>(entry.first));
    }

    template<class Table>
    static typename Table::key_type nextId(const Table& table, uint32_t& last)
    {
        if (last == 0)
        {
            for (const auto& entry : table)
                last = std::max(last, static_cast<uint32_t>(entry.first));
        }
        if (last == std::numeric_limits<uint32_t>::max())
            throw std::length_error("No semantic IDs available for lowering");
        return typename Table::key_type{++last};
    }

    semantic::ScopeId TypedLoweringWalker::addScope(const ast::ASTNode& node, semantic::ScopeKind kind,
        semantic::ScopeId parent, const ast::Statement* jumpTarget)
    {
        const semantic::ScopeId id = nextId(semantics.scopes, lastScopeId);
        const auto& enclosing = semantics.requireScope(parent);
        semantics.scopes.emplace(id, semantic::ScopeRecord{
            .kind = kind, .parent = parent, .owner = enclosing.owner,
            .staticContext = enclosing.staticContext,
            .jumpTarget = jumpTarget
        });
        semantics.introducedScopes.emplace(&node, id);
        return id;
    }

    semantic::SymbolId TypedLoweringWalker::declareLocal(ast::VariableDecl& declaration, semantic::ScopeId scope, ustr name,
        TypeId type, uptr<ast::Expr> initializer, std::vector<FlagType> modifiers)
    {
        if (const auto* primitive = std::get_if<PrimitiveType>(&semantics.requireType(type)))
        {
            declaration.type.objectType = ast::ObjectType::Primitive;
            declaration.type.primitiveType = *primitive;
        } else
        {
            declaration.type.objectType = ast::ObjectType::Inferred;
        }
        semantics.writtenTypes.emplace(&declaration.type, type);
        auto& variable = declaration.declarators.emplace_back();
        variable.name = smove(name);
        variable.initializer = smove(initializer);

        return bindVariable(variable, scope, variable.name, semantic::VariableSymbol{.type = type}, smove(modifiers));
    }

    semantic::SymbolId TypedLoweringWalker::bindSymbol(const ast::ASTNode& node, semantic::SymbolRecord symbol)
    {
        const semantic::SymbolId id = nextId(semantics.symbols, lastSymbolId);
        semantics.symbols.emplace(id, smove(symbol));
        semantics.declarations.emplace(&node, id);
        return id;
    }

    semantic::SymbolId TypedLoweringWalker::bindVariable(const ast::ASTNode& node, semantic::ScopeId scope,
        const ustr& name, semantic::VariableSymbol variable, std::vector<FlagType> modifiers)
    {
        auto& lexicalScope = semantics.scopes.at(scope);
        const auto id = bindSymbol(node, semantic::SymbolRecord{
            .name = name, .owner = lexicalScope.owner, .modifiers = smove(modifiers), .data = smove(variable)
        });
        lexicalScope.variables[name].push_back(semantic::ScopeEntry{.symbol = id});
        return id;
    }

    uptr<ast::VariableDecl> TypedLoweringWalker::moveVariableDecl(ast::VariableDecl& source)
    {
        auto variable = makeUniq<ast::VariableDecl>(smove(source));
        if (auto written = semantics.writtenTypes.extract(&source.type); !written.empty())
        {
            written.key() = &variable->type;
            semantics.writtenTypes.insert(smove(written));
        }
        return variable;
    }

    uptr<ast::NameExpr> TypedLoweringWalker::local(semantic::SymbolId symbol)
    {
        auto reference = makeUniq<ast::NameExpr>();
        reference->name = semantics.requireSymbol(symbol).name;
        semantics.references.emplace(reference.get(), symbol);
        semantics.expressions.emplace(reference.get(), semantic::ExpressionInfo{.type = semantics.requireVariable(symbol).type});
        return reference;
    }

    uptr<ast::CallExpr> TypedLoweringWalker::call(semantic::InvocationInfo invocation, uptr<ast::Expr> receiver,
        TypeId resultType)
    {
        const auto target = std::get<semantic::SymbolId>(invocation.target);
        auto member = makeUniq<ast::MemberAccessExpr>();
        member->receiver = smove(receiver);
        member->name = semantics.requireSymbol(target).name;
        semantics.references.emplace(member.get(), target);

        auto result = makeUniq<ast::CallExpr>();
        result->range = member->receiver->range;
        result->callee = smove(member);
        semantics.references.emplace(result.get(), target);
        semantics.invocations.emplace(result.get(), smove(invocation));
        semantics.expressions.emplace(result.get(), semantic::ExpressionInfo{.type = resultType});
        return result;
    }

    semantic::InvocationInfo TypedLoweringWalker::runtimeMethod(ustr_view owner, const ustr& name, std::size_t arity)
    {
        const auto ownerId = semantics.classes.at(ustr(owner));
        const auto& scope = semantics.requireScope(semantics.requireTypeSymbol(ownerId).memberScope);
        for (const auto& entry : scope.methods.at(name))
        {
            const auto& method = semantics.requireExecutable(entry.symbol);
            if (method.parameters.size() != arity)
                continue;
            semantic::ExecutableSignature signature{.returnType = method.returnType, .thrownTypes = method.thrownTypes};
            for (auto parameter : method.parameters)
                signature.parameterTypes.push_back(semantics.requireVariable(parameter).type);
            return {.target = entry.symbol, .receiverType = internType(semantic::DeclaredType{.declaration = ownerId}),
                    .signature = smove(signature)};
        }
        throw std::logic_error("Missing runtime method for lowering");
    }

    semantic::TypeId TypedLoweringWalker::erasureBound(TypeId type) const
    {
        // Type variables and captures have at most one leftmost erasure bound.
        for (std::size_t i = 0; i < semantics.types.size(); ++i)
        {
            const auto* record = semantics.findType(type);
            if (!record)
                return TypeId::Invalid;
            if (const auto* variable = std::get_if<semantic::TypeVariable>(record))
            {
                const auto& bounds = semantics.requireTypeParameter(variable->declaration).upperBounds;
                type = bounds.empty() ? TypeId::Invalid : bounds.front();
            } else if (const auto* capture = std::get_if<semantic::CapturedType>(record))
            {
                type = capture->upperBound;
            } else if (const auto* intersection = std::get_if<semantic::IntersectionType>(record))
            {
                type = intersection->bounds.empty() ? TypeId::Invalid : intersection->bounds.front();
            } else
            {
                return type;
            }
        }
        return TypeId::Invalid;
    }
}
