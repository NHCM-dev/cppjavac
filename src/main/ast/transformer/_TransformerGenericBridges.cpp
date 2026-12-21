#include "ASTTransformer.h"
#include "main/core/def/GeneratedNames.h"
#include "TypedLoweringWalker.h"

namespace javac
{
    namespace
    {
        using semantic::SymbolId;
        using semantic::TypeId;

        class GenericBridgeLowering : public TypedLoweringWalker
        {
        public:
            explicit GenericBridgeLowering(semantic::SemanticResult& semantics) : TypedLoweringWalker(semantics) {}

        protected:
            void declaration(ast::Decl& node) override;
            TypeId erase(TypeId type);
            semantic::ExecutableSignature descriptor(SymbolId method);
            void addBridge(ast::TypeDecl& type, const semantic::MethodBridge& plan);
        };

        TypeId GenericBridgeLowering::erase(TypeId type)
        {
            const auto bound = erasureBound(type);
            if (bound == TypeId::Invalid)
                return internType(semantic::DeclaredType{.declaration = semantics.classes.at(ustr(JAVA_LANG_OBJECT))});
            if (const auto* array = std::get_if<semantic::ArrayType>(&semantics.requireType(bound)))
                return internType(semantic::ArrayType{.component = erase(array->component)});
            if (const auto* declared = std::get_if<semantic::DeclaredType>(&semantics.requireType(bound)))
                return internType(semantic::DeclaredType{.declaration = declared->declaration});
            if (const auto* primitive = std::get_if<PrimitiveType>(&semantics.requireType(bound)))
                return internType(*primitive);
            return internType(std::get<semantic::SpecialType>(semantics.requireType(bound)));
        }

        semantic::ExecutableSignature GenericBridgeLowering::descriptor(SymbolId method)
        {
            const auto& executable = semantics.requireExecutable(method);
            semantic::ExecutableSignature signature{.returnType = erase(executable.returnType)};
            for (auto parameter : executable.parameters)
                signature.parameterTypes.push_back(erase(semantics.requireVariable(parameter).type));
            return signature;
        }

        void GenericBridgeLowering::addBridge(ast::TypeDecl& type, const semantic::MethodBridge& plan)
        {
            const auto contract = descriptor(plan.contract);
            auto implementation = descriptor(plan.implementation);
            const auto equalDescriptor = [](const auto& left, const auto& right)
            {
                return left.parameterTypes == right.parameterTypes && left.returnType == right.returnType;
            };
            if (equalDescriptor(contract, implementation))
                return;

            const auto& symbol = semantics.requireSymbol(plan.implementation);
            const auto scope = semantics.requireTypeSymbol(plan.owner).memberScope;
            auto& methods = semantics.scopes.at(scope).methods[symbol.name];
            for (const auto& entry : methods)
                if (equalDescriptor(contract, descriptor(entry.symbol)))
                    return;

            auto method = makeUniq<ast::MethodDecl>();
            method->name = symbol.name;
            method->returnType.objectType = std::holds_alternative<semantic::SpecialType>(
                semantics.requireType(contract.returnType)) ? ast::ObjectType::Void : ast::ObjectType::Inferred;
            semantics.writtenTypes.emplace(&method->returnType, contract.returnType);
            std::vector<FlagType> flags;
            for (auto modifier : {FlagType::Public, FlagType::Protected})
                if (std::ranges::find(symbol.modifiers, modifier) != symbol.modifiers.end())
                {
                    flags.push_back(modifier);
                    method->modifiers.emplace_back().flagType = modifier;
                }

            const auto id = bindSymbol(*method, semantic::SymbolRecord{
                .name = method->name, .owner = plan.owner, .modifiers = smove(flags),
                .data = semantic::ExecutableSymbol{.returnType = contract.returnType, .isBridge = true}
            });
            methods.push_back(semantic::ScopeEntry{.symbol = id});
            const auto methodScope = addScope(*method, semantic::ScopeKind::Executable, scope);
            semantics.scopes.at(methodScope).owner = id;
            method->body = makeUniq<ast::BlockStatement>();
            addScope(*method->body, semantic::ScopeKind::Block, methodScope);

            // A bridge for an inherited implementation must bypass overrides in descendants.
            // Otherwise a descendant bridge can dispatch back to the method that called super.
            const bool inherited = symbol.owner != plan.owner;
            const auto receiver = inherited ? semantics.requireTypeSymbol(plan.owner).superclass
                : internType(semantic::DeclaredType{.declaration = plan.owner});
            uptr<ast::Expr> self;
            if (inherited)
                self = makeUniq<ast::SuperExpr>();
            else
                self = makeUniq<ast::ThisExpr>();
            semantics.expressions.emplace(self.get(), semantic::ExpressionInfo{.type = receiver});
            const auto returns = implementation.returnType;
            const auto implementationParameters = implementation.parameterTypes;
            auto invoke = call(semantic::InvocationInfo{
                .target = plan.implementation, .receiverType = receiver, .signature = smove(implementation)
            }, smove(self), returns);

            auto& executable = std::get<semantic::ExecutableSymbol>(semantics.symbols.at(id).data);
            for (std::size_t i = 0; i < contract.parameterTypes.size(); ++i)
            {
                auto parameter = makeUniq<ast::ParameterDecl>();
                const auto index = std::to_string(i);
                parameter->name = generated::BRIDGE_ARG_PREFIX + ustr(index.begin(), index.end());
                const auto type = contract.parameterTypes[i];
                parameter->type.emplace().objectType = ast::ObjectType::Inferred;
                semantics.writtenTypes.emplace(&*parameter->type, type);
                const auto param = bindVariable(*parameter, methodScope, parameter->name,
                    semantic::VariableSymbol{.kind = semantic::VariableKind::Parameter, .type = type});
                method->parameters.push_back(smove(parameter));
                executable.parameters.push_back(param);

                uptr<ast::Expr> argument = local(param);
                const auto wanted = implementationParameters[i];
                if (type != wanted)
                {
                    auto cast = makeUniq<ast::ConversionExpr>();
                    cast->kind = ast::ConversionKind::CheckCast;
                    cast->value = smove(argument);
                    semantics.expressions.emplace(cast.get(), semantic::ExpressionInfo{.type = wanted, .targetType = wanted});
                    argument = smove(cast);
                }
                invoke->arguments.push_back(smove(argument));
            }

            if (method->returnType.objectType == ast::ObjectType::Void)
            {
                auto statement = makeUniq<ast::ExprStatement>();
                statement->expression = smove(invoke);
                method->body->statements.push_back(smove(statement));
            } else
            {
                auto statement = makeUniq<ast::ReturnStatement>();
                statement->value = smove(invoke);
                const auto* declared = std::get_if<semantic::DeclaredType>(&semantics.requireType(contract.returnType));
                const bool returnsObject = declared
                    && semantics.requireTypeSymbol(declared->declaration).canonicalName == JAVA_LANG_OBJECT;
                if (returns != contract.returnType && !returnsObject)
                {
                    auto cast = makeUniq<ast::ConversionExpr>();
                    cast->kind = ast::ConversionKind::CheckCast;
                    cast->value = smove(statement->value);
                    semantics.expressions.emplace(cast.get(), semantic::ExpressionInfo{
                        .type = contract.returnType, .targetType = contract.returnType
                    });
                    statement->value = smove(cast);
                }
                method->body->statements.push_back(smove(statement));
            }
            type.members.push_back(smove(method));
        }

        void GenericBridgeLowering::declaration(ast::Decl& node)
        {
            LoweringWalker::declaration(node);
            auto* type = dynamic_cast<ast::TypeDecl*>(&node);
            if (!type)
                return;
            const auto id = semantics.requireDeclarationId(*type);
            for (const auto& plan : semantics.methodBridges)
                if (plan.owner == id)
                    addBridge(*type, plan);
        }
    }

    void ASTTransformer::lowerGenericBridges()
    {
        GenericBridgeLowering lowering(semantics);
        for (auto& [path, result] : parserResults)
            lowering.walk(result.compilationUnit);
    }
}
