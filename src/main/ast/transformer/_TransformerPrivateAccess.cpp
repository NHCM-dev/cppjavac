#include "ASTTransformer.h"
#include "main/core/def/GeneratedNames.h"
#include "TypedLoweringWalker.h"

namespace javac
{
    namespace
    {
        using semantic::ScopeId;
        using semantic::SymbolId;
        using semantic::TypeId;

        ustr numberedName(ustr_view prefix, std::size_t index)
        {
            auto digits = std::to_string(index);
            return ustr(prefix) + ustr(digits.begin(), digits.end());
        }

        class PrivateAccessLowering : public TypedLoweringWalker
        {
        public:
            explicit PrivateAccessLowering(semantic::SemanticResult& semantics) : TypedLoweringWalker(semantics) {}
            void lower(std::map<Path, ast::ParserResult>& results);

        private:
            SymbolId owner = SymbolId::Invalid;
            std::map<SymbolId, ast::TypeDecl*> types;
            std::map<SymbolId, std::vector<uptr<ast::Decl>>> generated;
            std::map<SymbolId, SymbolId> methods;
            std::map<SymbolId, SymbolId> constructors;
            std::map<std::pair<SymbolId, SymbolId>, semantic::FieldAccessors> fields;

            void declaration(ast::Decl& node) override;
            void statement(ast::Statement* node) override;
            void expression(uptr<ast::Expr>& expr) override;
            bool crossesPrivate(SymbolId id) const;
            TypeId classType(SymbolId symbol);
            uptr<ast::Expr> receiver(SymbolId symbol, bool isStatic);
            uptr<ast::MemberAccessExpr> member(SymbolId symbol, uptr<ast::Expr> receiver);
            SymbolId addExecutable(ast::Decl& node, SymbolId targetOwner, ustr name, semantic::ExecutableSymbol executable,
                std::vector<FlagType> flags, ast::BlockStatement& body);
            SymbolId parameter(SymbolId method, ast::Decl& declaration, std::vector<uptr<ast::ParameterDecl>>& params,
                TypeId type, ustr name);
            uptr<ast::MethodDecl> method(SymbolId targetOwner, ustr name, TypeId returns);
            SymbolId methodBridge(SymbolId target);
            SymbolId fieldBridge(SymbolId host, SymbolId target, bool write);
            SymbolId fieldBridgeHost(SymbolId field, const ast::Expr& expr) const;
            SymbolId constructorBridge(SymbolId target);
            void adjustConstructor(const ast::ASTNode& node, std::vector<uptr<ast::Expr>>& arguments);
            void adjustMethod(ast::CallExpr& call);
        };

        bool PrivateAccessLowering::crossesPrivate(SymbolId id) const
        {
            const auto& symbol = semantics.requireSymbol(id);
            return symbol.owner != owner && semantics.findTypeSymbol(symbol.owner)
                && std::ranges::find(symbol.modifiers, FlagType::Private) != symbol.modifiers.end()
                && std::holds_alternative<semantic::SourceDeclaration>(semantics.requireSymbol(symbol.owner).origin);
        }

        TypeId PrivateAccessLowering::classType(SymbolId symbol)
        {
            return internType(semantic::DeclaredType{.declaration = symbol});
        }

        uptr<ast::Expr> PrivateAccessLowering::receiver(SymbolId symbol, bool isStatic)
        {
            uptr<ast::Expr> result;
            if (isStatic)
            {
                auto name = makeUniq<ast::NameExpr>();
                name->name = semantics.requireSymbol(symbol).name;
                semantics.references.emplace(name.get(), symbol);
                result = smove(name);
            } else
            {
                result = makeUniq<ast::ThisExpr>();
            }
            semantics.expressions.emplace(result.get(), semantic::ExpressionInfo{.type = classType(symbol)});
            return result;
        }

        uptr<ast::MemberAccessExpr> PrivateAccessLowering::member(SymbolId id, uptr<ast::Expr> receiver)
        {
            auto node = makeUniq<ast::MemberAccessExpr>();
            node->receiver = smove(receiver);
            node->name = semantics.requireSymbol(id).name;
            semantics.references.emplace(node.get(), id);
            semantics.expressions.emplace(node.get(), semantic::ExpressionInfo{.type = semantics.requireVariable(id).type});
            return node;
        }

        SymbolId PrivateAccessLowering::addExecutable(ast::Decl& node, SymbolId targetOwner, ustr name,
            semantic::ExecutableSymbol executable, std::vector<FlagType> flags, ast::BlockStatement& body)
        {
            const auto id = bindSymbol(node, semantic::SymbolRecord{
                .name = smove(name), .owner = targetOwner, .modifiers = smove(flags), .data = smove(executable)
            });
            const auto scope = addScope(node, semantic::ScopeKind::Executable, semantics.requireTypeSymbol(targetOwner).memberScope);
            semantics.scopes.at(scope).owner = id;
            addScope(body, semantic::ScopeKind::Block, scope);
            return id;
        }

        SymbolId PrivateAccessLowering::parameter(SymbolId method, ast::Decl& declaration,
            std::vector<uptr<ast::ParameterDecl>>& params, TypeId type, ustr name)
        {
            auto node = makeUniq<ast::ParameterDecl>();
            node->name = smove(name);
            node->type.emplace().objectType = ast::ObjectType::Inferred;
            semantics.writtenTypes.emplace(&*node->type, type);
            const auto id = bindVariable(*node, semantics.requireIntroducedScopeId(declaration), node->name,
                semantic::VariableSymbol{.kind = semantic::VariableKind::Parameter, .type = type});
            params.push_back(smove(node));
            std::get<semantic::ExecutableSymbol>(semantics.symbols.at(method).data).parameters.push_back(id);
            return id;
        }

        uptr<ast::MethodDecl> PrivateAccessLowering::method(SymbolId targetOwner, ustr name, TypeId returns)
        {
            auto node = makeUniq<ast::MethodDecl>();
            node->name = smove(name);
            std::vector flags{FlagType::Static};
            if (semantics.requireTypeSymbol(targetOwner).kind == semantic::TypeDeclarationKind::Interface)
                flags.push_back(FlagType::Public);
            for (auto flag : flags)
                node->modifiers.emplace_back().flagType = flag;
            node->returnType.objectType = ast::ObjectType::Inferred;
            semantics.writtenTypes.emplace(&node->returnType, returns);
            node->body = makeUniq<ast::BlockStatement>();
            const auto id = addExecutable(*node, targetOwner, node->name,
                semantic::ExecutableSymbol{.returnType = returns}, smove(flags), *node->body);
            semantics.scopes.at(semantics.requireIntroducedScopeId(*node)).staticContext = true;
            const auto scope = semantics.requireTypeSymbol(targetOwner).memberScope;
            semantics.scopes.at(scope).methods[node->name].push_back(semantic::ScopeEntry{.symbol = id});
            return node;
        }

        SymbolId PrivateAccessLowering::methodBridge(SymbolId target)
        {
            if (const auto entry = methods.find(target); entry != methods.end())
                return entry->second;
            const auto& symbol = semantics.requireSymbol(target);
            const auto& executable = semantics.requireExecutable(target);
            const bool isStatic = std::ranges::find(symbol.modifiers, FlagType::Static) != symbol.modifiers.end();
            auto node = method(symbol.owner, numberedName(generated::ACCESS_CALL_PREFIX, static_cast<std::size_t>(target)), executable.returnType);
            const auto id = semantics.requireDeclarationId(*node);

            auto recv = isStatic ? receiver(symbol.owner, true)
                : local(parameter(id, *node, node->parameters, classType(symbol.owner), generated::RECEIVER));
            semantic::InvocationInfo binding{.target = target, .receiverType = classType(symbol.owner),
                .signature = {.returnType = executable.returnType, .thrownTypes = executable.thrownTypes}};
            std::vector<uptr<ast::Expr>> args;
            for (const auto param : executable.parameters)
            {
                const auto type = semantics.requireVariable(param).type;
                binding.signature.parameterTypes.push_back(type);
                args.push_back(local(parameter(id, *node, node->parameters, type, numberedName(generated::ARG_PREFIX, args.size()))));
            }
            auto invoke = call(smove(binding), smove(recv), executable.returnType);
            invoke->arguments = smove(args);
            if (executable.returnType == internType(semantic::SpecialType::Void))
            {
                auto statement = makeUniq<ast::ExprStatement>();
                statement->expression = smove(invoke);
                node->body->statements.push_back(smove(statement));
            } else
            {
                auto statement = makeUniq<ast::ReturnStatement>();
                statement->value = smove(invoke);
                node->body->statements.push_back(smove(statement));
            }
            std::get<semantic::ExecutableSymbol>(semantics.symbols.at(id).data).thrownTypes = executable.thrownTypes;
            methods.emplace(target, id);
            generated[symbol.owner].push_back(smove(node));
            return id;
        }

        SymbolId PrivateAccessLowering::fieldBridgeHost(SymbolId field, const ast::Expr& expr) const
        {
            const auto& symbol = semantics.requireSymbol(field);
            if (crossesPrivate(field))
                return symbol.owner;
            if (std::ranges::find(symbol.modifiers, FlagType::Protected) == symbol.modifiers.end())
                return SymbolId::Invalid;

            // Across packages the JVM checks both the accessing class and the
            // receiver. A nested class must go through its enclosing subclass.
            const auto package = [&](SymbolId id)
            {
                while (semantics.findTypeSymbol(id))
                    id = semantics.requireSymbol(id).owner;
                return id;
            };
            if (package(owner) == package(symbol.owner))
                return SymbolId::Invalid;
            const auto subclass = [&](SymbolId type, SymbolId base)
            {
                while (type != SymbolId::Invalid)
                {
                    if (type == base)
                        return true;
                    const auto parent = semantics.requireTypeSymbol(type).superclass;
                    if (parent == TypeId::Invalid)
                        break;
                    type = std::get<semantic::DeclaredType>(semantics.requireType(parent)).declaration;
                }
                return false;
            };
            const auto* access = dynamic_cast<const ast::MemberAccessExpr*>(&expr);
            const bool isStatic = std::ranges::find(symbol.modifiers, FlagType::Static) != symbol.modifiers.end();
            SymbolId receiver = owner;
            if (!isStatic && access)
            {
                const auto* info = semantics.findExpression(*access->receiver);
                const auto* type = info ? semantics.findType(info->type) : nullptr;
                const auto* declared = type ? std::get_if<semantic::DeclaredType>(type) : nullptr;
                if (!declared)
                    return SymbolId::Invalid;
                receiver = declared->declaration;
            }
            for (auto host = owner; semantics.findTypeSymbol(host); host = semantics.requireSymbol(host).owner)
            {
                if (subclass(host, symbol.owner) && (isStatic || subclass(receiver, host)))
                    return host == owner ? SymbolId::Invalid : host;
            }
            return SymbolId::Invalid;
        }

        SymbolId PrivateAccessLowering::fieldBridge(SymbolId host, SymbolId target, bool write)
        {
            const auto& symbol = semantics.requireSymbol(target);
            const auto type = semantics.requireVariable(target).type;
            const bool isStatic = std::ranges::find(symbol.modifiers, FlagType::Static) != symbol.modifiers.end();
            auto node = method(host, numberedName(write ? generated::ACCESS_STORE_PREFIX : generated::ACCESS_LOAD_PREFIX,
                static_cast<std::size_t>(target)), type);
            const auto id = semantics.requireDeclarationId(*node);
            auto recv = isStatic ? receiver(host, true)
                : local(parameter(id, *node, node->parameters, classType(host), generated::RECEIVER));

            auto ret = makeUniq<ast::ReturnStatement>();
            ret->value = member(target, smove(recv));
            if (write)
            {
                const auto value = parameter(id, *node, node->parameters, type, generated::VALUE);
                auto assign = makeUniq<ast::AssignExpr>();
                assign->left = smove(ret->value);
                assign->right = local(value);
                semantics.expressions.emplace(assign.get(), semantic::ExpressionInfo{.type = type});
                ret->value = smove(assign);
            }
            node->body->statements.push_back(smove(ret));
            generated[host].push_back(smove(node));
            return id;
        }

        SymbolId PrivateAccessLowering::constructorBridge(SymbolId target)
        {
            if (const auto entry = constructors.find(target); entry != constructors.end())
                return entry->second;
            const auto& symbol = semantics.requireSymbol(target);
            const auto& executable = semantics.requireExecutable(target);
            auto node = makeUniq<ast::ConstructorDecl>();
            node->name = symbol.name;
            node->body = makeUniq<ast::BlockStatement>();
            const auto id = addExecutable(*node, symbol.owner, node->name,
                semantic::ExecutableSymbol{.kind = semantic::ExecutableKind::Constructor, .returnType = executable.returnType,
                    .thrownTypes = executable.thrownTypes}, {}, *node->body);
            auto forward = makeUniq<ast::ConstructorCallStatement>();
            semantic::InvocationInfo binding{.target = target, .receiverType = classType(symbol.owner),
                .signature = {.returnType = executable.returnType, .thrownTypes = executable.thrownTypes}};
            for (const auto param : executable.parameters)
            {
                const auto type = semantics.requireVariable(param).type;
                binding.signature.parameterTypes.push_back(type);
                forward->arguments.push_back(local(parameter(id, *node, node->parameters, type,
                    numberedName(generated::ARG_PREFIX, forward->arguments.size()))));
            }

            auto& all = std::get<semantic::TypeSymbol>(semantics.symbols.at(symbol.owner).data).constructors;
            do
            {
                parameter(id, *node, node->parameters, internType(PrimitiveType::Int),
                    numberedName(generated::MARKER_PREFIX, node->parameters.size()));
            } while (std::ranges::any_of(all, [&](SymbolId ctor)
            {
                return semantics.requireExecutable(ctor).parameters.size() == node->parameters.size();
            }));

            semantics.invocations.emplace(forward.get(), smove(binding));
            semantics.references.emplace(forward.get(), target);
            node->body->statements.push_back(smove(forward));
            all.push_back(id);
            constructors.emplace(target, id);
            generated[symbol.owner].push_back(smove(node));
            return id;
        }

        void PrivateAccessLowering::adjustConstructor(const ast::ASTNode& node, std::vector<uptr<ast::Expr>>& arguments)
        {
            auto binding = semantics.invocations.find(&node);
            if (binding == semantics.invocations.end())
                return;
            auto& invocation = binding->second;
            const auto target = std::get<SymbolId>(invocation.target);
            if (!crossesPrivate(target))
                return;
            const auto bridge = constructorBridge(target);
            const auto count = semantics.requireExecutable(bridge).parameters.size();
            const auto intType = internType(PrimitiveType::Int);
            while (arguments.size() < count)
            {
                auto literal = makeUniq<ast::IntExpr>();
                semantics.expressions.emplace(literal.get(), semantic::ExpressionInfo{.type = intType, .constantValue = jint{0}});
                arguments.push_back(smove(literal));
                invocation.signature.parameterTypes.push_back(intType);
            }
            invocation.target = bridge;
            semantics.references.insert_or_assign(&node, bridge);
        }

        void PrivateAccessLowering::adjustMethod(ast::CallExpr& call)
        {
            auto binding = semantics.invocations.find(&call);
            if (binding == semantics.invocations.end())
                return;
            auto& invocation = binding->second;
            const auto target = std::get<SymbolId>(invocation.target);
            if (!crossesPrivate(target))
                return;
            const auto& symbol = semantics.requireSymbol(target);
            const auto bridge = methodBridge(target);
            const bool isStatic = std::ranges::find(symbol.modifiers, FlagType::Static) != symbol.modifiers.end();
            if (!isStatic)
            {
                auto* access = dynamic_cast<ast::MemberAccessExpr*>(call.callee.get());
                auto recv = access ? smove(access->receiver) : receiver(owner, false);
                call.arguments.insert(call.arguments.begin(), smove(recv));
                invocation.signature.parameterTypes.insert(invocation.signature.parameterTypes.begin(),
                    classType(symbol.owner));
                if (access)
                {
                    access->receiver = receiver(symbol.owner, true);
                } else
                {
                    auto replacement = makeUniq<ast::MemberAccessExpr>();
                    replacement->receiver = receiver(symbol.owner, true);
                    replacement->range = call.callee->range;
                    semantics.references.erase(call.callee.get());
                    call.callee = smove(replacement);
                }
            }
            if (auto* access = dynamic_cast<ast::MemberAccessExpr*>(call.callee.get()))
                access->name = semantics.requireSymbol(bridge).name;
            else if (auto* name = dynamic_cast<ast::NameExpr*>(call.callee.get()))
                name->name = semantics.requireSymbol(bridge).name;
            invocation.target = bridge;
            invocation.receiverType = classType(symbol.owner);
            semantics.references.insert_or_assign(call.callee.get(), bridge);
            semantics.references.insert_or_assign(&call, bridge);
        }

        void PrivateAccessLowering::declaration(ast::Decl& node)
        {
            const auto previous = owner;
            if (auto* type = dynamic_cast<ast::TypeDecl*>(&node))
            {
                owner = semantics.requireDeclarationId(*type);
                types.emplace(owner, type);
            }
            LoweringWalker::declaration(node);
            owner = previous;
        }

        void PrivateAccessLowering::statement(ast::Statement* node)
        {
            LoweringWalker::statement(node);
            if (auto* call = dynamic_cast<ast::ConstructorCallStatement*>(node))
                adjustConstructor(*call, call->arguments);
        }

        void PrivateAccessLowering::expression(uptr<ast::Expr>& expr)
        {
            LoweringWalker::expression(expr);
            if (auto* creation = dynamic_cast<ast::NewExpr*>(expr.get()))
                adjustConstructor(*creation, creation->arguments);
            else if (auto* call = dynamic_cast<ast::CallExpr*>(expr.get()))
                adjustMethod(*call);
            else if (auto* reference = dynamic_cast<ast::MethodRefExpr*>(expr.get()))
            {
                const auto* binding = semantics.findInvocation(*reference);
                const auto* target = binding ? std::get_if<SymbolId>(&binding->target) : nullptr;
                if (target && crossesPrivate(*target))
                {
                    const auto original = *target;
                    const auto bridge = semantics.requireExecutable(original).kind == semantic::ExecutableKind::Constructor
                        ? constructorBridge(original) : methodBridge(original);
                    semantics.methodReferenceAccessors.emplace(reference, bridge);
                }
            }
            else if (expr && (dynamic_cast<ast::NameExpr*>(expr.get()) || dynamic_cast<ast::MemberAccessExpr*>(expr.get())))
            {
                const auto id = semantics.findReferenceId(*expr);
                const auto* variable = id ? semantics.findVariable(*id) : nullptr;
                if (!variable || variable->kind != semantic::VariableKind::Field
                    || variable->constantValue)
                    return;
                const auto host = fieldBridgeHost(*id, *expr);
                if (host == SymbolId::Invalid)
                    return;
                auto [entry, inserted] = fields.try_emplace(std::pair{host, *id});
                if (inserted)
                {
                    entry->second.read = fieldBridge(host, *id, false);
                    const auto& flags = semantics.requireSymbol(*id).modifiers;
                    if (std::ranges::find(flags, FlagType::Final) == flags.end())
                        entry->second.write = fieldBridge(host, *id, true);
                }
                semantics.privateFieldAccesses.emplace(expr.get(), entry->second);
            }
        }

        void PrivateAccessLowering::lower(std::map<Path, ast::ParserResult>& results)
        {
            for (auto& [path, result] : results)
                walk(result.compilationUnit);
            for (auto& [id, members] : generated)
            {
                auto& target = types.at(id)->members;
                for (auto& member : members)
                    target.push_back(smove(member));
            }
        }
    }

    void ASTTransformer::lowerPrivateAccess()
    {
        PrivateAccessLowering lowering(semantics);
        lowering.lower(parserResults);
    }
}
