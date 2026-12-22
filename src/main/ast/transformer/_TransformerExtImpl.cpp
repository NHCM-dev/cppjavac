#include "ASTTransformer.h"
#include "TypedLoweringWalker.h"

namespace javac
{
    namespace
    {
        using semantic::SymbolId;

        class DefaultParamLowering : public TypedLoweringWalker
        {
        public:
            explicit DefaultParamLowering(semantic::SemanticResult& semantics)
                : TypedLoweringWalker(semantics) {}

            enum class Phase { Collect, Inline, Bridges, Rewrite };
            Phase phase = Phase::Collect;
            bool hasDefaults() const { return !methods.empty(); }
            bool needsBridges() const { return !neededBridges.empty(); }

        private:
            SymbolId currentType = SymbolId::Invalid;
            std::unordered_map<SymbolId, ast::MethodDecl*> methods;
            std::unordered_map<SymbolId, std::size_t> neededBridges;
            std::unordered_map<SymbolId, std::map<std::size_t, SymbolId>> bridges;

            void declaration(ast::Decl& node) override
            {
                const auto oldType = currentType;
                auto* type = dynamic_cast<ast::TypeDecl*>(&node);
                if (type)
                    currentType = semantics.requireDeclarationId(*type);
                if (phase == Phase::Collect)
                    if (auto* method = dynamic_cast<ast::MethodDecl*>(&node);
                        method && !method->parameters.empty() && method->parameters.back()->defaultValue)
                        methods.emplace(semantics.requireDeclarationId(*method), method);
                LoweringWalker::declaration(node);
                if (phase == Phase::Bridges && type)
                    addBridges(type->members);
                currentType = oldType;
            }

            static uptr<ast::Expr> constantLiteral(const ConstantValue& constant)
            {
                return std::visit([]<class Value>(const Value& value) -> uptr<ast::Expr>
                {
                    using Literal = std::conditional_t<std::is_same_v<Value, ustr>, ast::StringExpr,
                        std::conditional_t<std::is_same_v<Value, jboolean>, ast::BooleanExpr,
                        std::conditional_t<std::is_same_v<Value, jchar>, ast::CharExpr,
                        std::conditional_t<std::is_same_v<Value, jbyte>, ast::ByteExpr,
                        std::conditional_t<std::is_same_v<Value, jshort>, ast::ShortExpr,
                        std::conditional_t<std::is_same_v<Value, jint>, ast::IntExpr,
                        std::conditional_t<std::is_same_v<Value, jlong>, ast::LongExpr,
                        std::conditional_t<std::is_same_v<Value, jfloat>, ast::FloatExpr, ast::DoubleExpr>>>>>>>>;
                    auto literal = makeUniq<Literal>();
                    literal->value = value;
                    return literal;
                }, constant);
            }

            struct InlineBinding
            {
                const ast::Expr* clone;
                semantic::ExpressionInfo expression;
                opt<semantic::InvocationInfo> invocation;
                SymbolId reference = SymbolId::Invalid;
            };

            using ConstantArguments = std::unordered_map<SymbolId, const ast::Expr*>;

            // Builds detached nodes first. A rejected expression must not leave stale semantic keys.
            uptr<ast::Expr> cloneDefault(const ast::Expr& expression, std::vector<InlineBinding>& bindings,
                const ConstantArguments& arguments)
            {
                const auto* info = semantics.findExpression(expression);
                if (!info)
                    return nullptr;
                uptr<ast::Expr> clone;
                opt<semantic::InvocationInfo> invocation;
                SymbolId reference = SymbolId::Invalid;

                if (info->constantValue)
                    clone = constantLiteral(*info->constantValue);
                else if (dynamic_cast<const ast::NullExpr*>(&expression))
                    clone = makeUniq<ast::NullExpr>();
                else if (const auto* paren = dynamic_cast<const ast::ParenExpr*>(&expression))
                    return cloneDefault(*paren->expression, bindings, arguments);
                else if (dynamic_cast<const ast::NameExpr*>(&expression))
                {
                    const auto symbol = semantics.findReferenceId(expression);
                    if (symbol)
                        if (const auto argument = arguments.find(*symbol); argument != arguments.end())
                            return cloneDefault(*argument->second, bindings, arguments);
                }
                else if (const auto* arithmetic = dynamic_cast<const ast::ArithmeticExpr*>(&expression))
                {
                    auto copy = makeUniq<ast::ArithmeticExpr>();
                    copy->op = arithmetic->op;
                    copy->left = cloneDefault(*arithmetic->left, bindings, arguments);
                    copy->right = cloneDefault(*arithmetic->right, bindings, arguments);
                    if (!copy->left || !copy->right)
                        return nullptr;
                    clone = smove(copy);
                }
                else if (const auto* call = dynamic_cast<const ast::CallExpr*>(&expression))
                {
                    const auto* callBinding = semantics.findInvocation(*call);
                    if (!callBinding || callBinding->usesDefaultArguments || !call->typeArguments.empty())
                        return nullptr;
                    const auto* target = std::get_if<SymbolId>(&callBinding->target);
                    if (!target)
                        return nullptr;
                    const auto& method = semantics.requireSymbol(*target);
                    const auto& owner = semantics.requireSymbol(method.owner);
                    if (std::ranges::find(method.modifiers, FlagType::Static) == method.modifiers.end())
                        return nullptr;
                    // Calls needing the declaring class's access rules stay in its evaluator.
                    if (method.owner != currentType
                        && (!std::holds_alternative<semantic::ClassFileDeclaration>(owner.origin)
                            || !semantics.requireTypeSymbol(method.owner).canonicalName.starts_with(u"java.lang.")
                            || std::ranges::find(owner.modifiers, FlagType::Public) == owner.modifiers.end()
                            || std::ranges::find(method.modifiers, FlagType::Public) == method.modifiers.end()))
                        return nullptr;
                    if (const auto* member = dynamic_cast<const ast::MemberAccessExpr*>(call->callee.get()))
                    {
                        const auto ownerId = semantics.findReferenceId(*member->receiver);
                        if (!ownerId || !semantics.findTypeSymbol(*ownerId))
                            return nullptr; // A value qualifier can also have side effects.
                    }
                    else if (!dynamic_cast<const ast::NameExpr*>(call->callee.get()))
                        return nullptr;

                    auto copy = makeUniq<ast::CallExpr>();
                    for (const auto& argument : call->arguments)
                    {
                        auto value = cloneDefault(*argument, bindings, arguments);
                        if (!value)
                            return nullptr;
                        copy->arguments.push_back(smove(value));
                    }
                    auto callee = makeUniq<ast::NameExpr>();
                    callee->name = method.name;
                    bindings.push_back({callee.get(), {}, std::nullopt, *target});
                    copy->callee = smove(callee);
                    invocation = *callBinding;
                    reference = *target;
                    clone = smove(copy);
                }
                if (!clone)
                    return nullptr;
                clone->range = expression.range;
                bindings.push_back({clone.get(), *info, smove(invocation), reference});
                return clone;
            }

            bool inlineDefaults(SymbolId target, const semantic::ExecutableSignature& signature,
                std::vector<uptr<ast::Expr>>& args)
            {
                const auto& method = *methods.at(target);
                const auto& parameters = semantics.requireExecutable(target).parameters;
                ConstantArguments arguments;
                for (std::size_t i = 0; i < args.size(); ++i)
                {
                    const auto* info = semantics.findExpression(*args[i]);
                    if (info && info->type == signature.parameterTypes[i]
                        && (info->constantValue || dynamic_cast<const ast::NullExpr*>(args[i].get())))
                        arguments.emplace(parameters[i], args[i].get());
                }
                std::vector<uptr<ast::Expr>> added;
                std::vector<InlineBinding> bindings;
                for (auto i = args.size(); i < method.parameters.size(); ++i)
                {
                    auto value = cloneDefault(*method.parameters[i]->defaultValue, bindings, arguments);
                    if (!value)
                        return false;
                    added.push_back(smove(value));
                }
                for (auto& binding : bindings)
                {
                    if (binding.expression.type != TypeId::Invalid)
                        semantics.expressions.emplace(binding.clone, smove(binding.expression));
                    if (binding.invocation)
                        semantics.invocations.emplace(binding.clone, smove(*binding.invocation));
                    if (binding.reference != SymbolId::Invalid)
                        semantics.references.emplace(binding.clone, binding.reference);
                }
                for (auto& value : added)
                    args.push_back(smove(value));
                return true;
            }

            void arguments(const ast::ASTNode& node, std::vector<uptr<ast::Expr>>& args) override
            {
                LoweringWalker::arguments(node, args);
                const auto found = semantics.invocations.find(&node);
                if (found == semantics.invocations.end() || !found->second.usesDefaultArguments)
                    return;
                auto& invocation = found->second;
                const auto target = std::get<SymbolId>(invocation.target);
                if (phase == Phase::Inline)
                {
                    if (inlineDefaults(target, invocation.signature, args))
                        invocation.usesDefaultArguments = false;
                    else
                    {
                        const auto needed = neededBridges.try_emplace(target, args.size()).first;
                        needed->second = std::min(needed->second, args.size());
                    }
                    return;
                }
                if (phase != Phase::Rewrite)
                    return;

                const auto bridge = bridges.at(target).at(args.size());
                invocation.target = bridge;
                invocation.signature.parameterTypes.resize(args.size());
                invocation.usesDefaultArguments = false;
                const auto& call = dynamic_cast<const ast::CallExpr&>(node);
                semantics.references.insert_or_assign(call.callee.get(), bridge);
                semantics.references.insert_or_assign(&node, bridge);
                const auto& name = semantics.requireSymbol(bridge).name;
                if (auto* access = dynamic_cast<ast::MemberAccessExpr*>(call.callee.get()))
                    access->name = name;
                else if (auto* access = dynamic_cast<ast::NameExpr*>(call.callee.get()))
                    access->name = name;
            }

            void addBridges(std::vector<uptr<ast::Decl>>& members)
            {
                const auto originalSize = members.size();
                for (std::size_t m = 0; m < originalSize; ++m)
                {
                    auto* method = dynamic_cast<ast::MethodDecl*>(members[m].get());
                    if (!method || method->parameters.empty() || !method->parameters.back()->defaultValue)
                        continue;

                    const auto id = semantics.requireDeclarationId(*method);
                    const auto needed = neededBridges.find(id);
                    if (needed == neededBridges.end())
                        continue;
                    const auto owner = semantics.requireSymbol(id).owner;
                    const auto executable = semantics.requireExecutable(id);
                    const bool isStatic = std::ranges::find(semantics.requireSymbol(id).modifiers, FlagType::Static)
                        != semantics.requireSymbol(id).modifiers.end();
                    SymbolId next = id;
                    for (auto i = method->parameters.size(); i > needed->second;)
                    {
                        --i;
                        next = addBridge(members, *method, id, owner, executable, isStatic, i, next);
                        bridges[id].emplace(i, next);
                    }
                }
            }

            SymbolId addBridge(std::vector<uptr<ast::Decl>>& members, ast::MethodDecl& original,
                SymbolId originalId, SymbolId owner, const semantic::ExecutableSymbol& executable,
                bool isStatic, std::size_t arity, SymbolId next)
            {
                auto method = makeUniq<ast::MethodDecl>();
                const auto suffix = std::to_string(static_cast<uint32_t>(originalId)) + "-" + std::to_string(arity);
                method->name = u"cppjavac-default-" + ustr(suffix.begin(), suffix.end());
                const auto* special = std::get_if<semantic::SpecialType>(&semantics.requireType(executable.returnType));
                const bool isVoid = special && *special == semantic::SpecialType::Void;
                method->returnType.objectType = isVoid ? ast::ObjectType::Void : ast::ObjectType::Inferred;
                semantics.writtenTypes.emplace(&method->returnType, executable.returnType);

                std::vector flags{FlagType::Public};
                if (isStatic)
                    flags.push_back(FlagType::Static);
                else if (semantics.requireTypeSymbol(owner).kind == semantic::TypeDeclarationKind::Interface)
                    flags.push_back(FlagType::Default);
                else
                    flags.push_back(FlagType::Final);
                for (auto flag : flags)
                    method->modifiers.emplace_back().flagType = flag;

                auto bridge = executable;
                bridge.parameters.resize(arity);
                const auto id = bindSymbol(*method, semantic::SymbolRecord{
                    .name = method->name, .owner = owner, .modifiers = smove(flags), .data = smove(bridge)
                });
                const auto scope = addScope(*method, semantic::ScopeKind::Executable, semantics.requireTypeSymbol(owner).memberScope);
                semantics.scopes.at(scope).owner = id;
                semantics.scopes.at(scope).staticContext = isStatic;
                method->body = makeUniq<ast::BlockStatement>();
                const auto bodyScope = addScope(*method->body, semantic::ScopeKind::Block, scope);

                auto invoke = makeUniq<ast::CallExpr>();
                auto callee = makeUniq<ast::NameExpr>();
                callee->name = semantics.requireSymbol(next).name;
                semantics.references.emplace(callee.get(), next);
                invoke->callee = smove(callee);
                semantics.references.emplace(invoke.get(), next);
                semantic::ExecutableSignature signature{
                    .returnType = executable.returnType, .thrownTypes = executable.thrownTypes
                };
                for (std::size_t i = 0; i <= arity; ++i)
                {
                    const auto parameter = executable.parameters[i];
                    const auto type = semantics.requireVariable(parameter).type;
                    signature.parameterTypes.push_back(type);
                    if (i == arity)
                        break;

                    // This forwarding method supplies the same lexical parameter bindings
                    // to the moved expression. JVM slots are allocated separately per method.
                    auto formal = makeUniq<ast::ParameterDecl>();
                    formal->name = original.parameters[i]->name;
                    formal->type.emplace().objectType = ast::ObjectType::Inferred;
                    semantics.writtenTypes.emplace(&*formal->type, type);
                    semantics.declarations.emplace(formal.get(), parameter);
                    semantics.scopes.at(scope).variables[formal->name].push_back({parameter});
                    method->parameters.push_back(smove(formal));
                    invoke->arguments.push_back(local(parameter));
                }
                // Evaluate the default before loading the forwarded parameters, since the
                // expression can change an earlier parameter in this invocation.
                auto defaultLocal = makeUniq<ast::VariableDecl>();
                const auto defaultId = declareLocal(*defaultLocal, bodyScope, u"cppjavac-default-value",
                    signature.parameterTypes.back(), smove(original.parameters[arity]->defaultValue));
                auto declaration = makeUniq<ast::DeclStatement>();
                declaration->declaration = smove(defaultLocal);
                method->body->statements.push_back(smove(declaration));
                invoke->arguments.push_back(local(defaultId));
                semantics.invocations.emplace(invoke.get(), semantic::InvocationInfo{
                    .target = next, .receiverType = internType(semantic::DeclaredType{.declaration = owner}),
                    .signature = smove(signature)
                });
                semantics.expressions.emplace(invoke.get(), semantic::ExpressionInfo{.type = executable.returnType});
                if (isVoid)
                {
                    auto statement = makeUniq<ast::ExprStatement>();
                    statement->expression = smove(invoke);
                    method->body->statements.push_back(smove(statement));
                }
                else
                {
                    auto statement = makeUniq<ast::ReturnStatement>();
                    statement->value = smove(invoke);
                    method->body->statements.push_back(smove(statement));
                }
                members.push_back(smove(method));
                return id;
            }
        };
    }

    void ASTTransformer::lowerDefaultParameters()
    {
        DefaultParamLowering lowering(semantics);
        for (const auto phase : {DefaultParamLowering::Phase::Collect, DefaultParamLowering::Phase::Inline,
            DefaultParamLowering::Phase::Bridges, DefaultParamLowering::Phase::Rewrite})
        {
            if (phase == DefaultParamLowering::Phase::Inline && !lowering.hasDefaults())
                return;
            if (phase == DefaultParamLowering::Phase::Bridges && !lowering.needsBridges())
                return;
            lowering.phase = phase;
            for (auto& [path, result] : parserResults)
                lowering.walk(result.compilationUnit);
        }
    }
}
