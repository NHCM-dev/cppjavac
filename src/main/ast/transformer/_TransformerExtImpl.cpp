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

            void rewriteCalls() { rewriting = true; }

        private:
            bool rewriting = false;
            std::unordered_map<SymbolId, std::map<std::size_t, SymbolId>> bridges;

            void declaration(ast::Decl& node) override
            {
                LoweringWalker::declaration(node);
                if (!rewriting)
                    if (auto* type = dynamic_cast<ast::TypeDecl*>(&node))
                        addBridges(type->members);
            }

            void arguments(const ast::ASTNode& node, std::vector<uptr<ast::Expr>>& args) override
            {
                LoweringWalker::arguments(node, args);
                if (!rewriting)
                    return;
                auto found = semantics.invocations.find(&node);
                if (found == semantics.invocations.end() || !found->second.usesDefaultArguments)
                    return;
                auto& invocation = found->second;
                const auto bridge = bridges.at(std::get<SymbolId>(invocation.target)).at(args.size());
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
                    const auto owner = semantics.requireSymbol(id).owner;
                    const auto executable = semantics.requireExecutable(id);
                    const bool isStatic = std::ranges::find(semantics.requireSymbol(id).modifiers, FlagType::Static)
                        != semantics.requireSymbol(id).modifiers.end();
                    SymbolId next = id;
                    for (auto i = method->parameters.size(); i > 0 && method->parameters[i - 1]->defaultValue;)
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
        for (auto& [path, result] : parserResults)
            lowering.walk(result.compilationUnit);
        lowering.rewriteCalls();
        for (auto& [path, result] : parserResults)
            lowering.walk(result.compilationUnit);
    }
}
