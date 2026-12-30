#include "ASTTransformer.h"
#include "TypedLoweringWalker.h"
#include "main/core/def/GeneratedNames.h"

#include <iterator>
#include <unordered_set>
#include <utility>

namespace javac
{
    namespace
    {
        using namespace semantic;

        class LocalFunctionLowering : public TypedLoweringWalker
        {
            LangLevel target;
            std::unordered_map<SymbolId, SymbolId> parametersByCapture;
            std::unordered_map<SymbolId, std::vector<uptr<ast::Decl>>> methods;

            void inheritTypeParameters(ScopeId scope, ExecutableSymbol& executable)
            {
                std::unordered_set<ustr> names;
                for (const auto parameter : executable.typeParameters)
                    names.insert(semantics.requireSymbol(parameter).name);
                for (scope = semantics.requireScope(scope).parent; scope != ScopeId::Invalid;
                     scope = semantics.requireScope(scope).parent)
                {
                    const auto& enclosing = semantics.requireScope(scope);
                    if (enclosing.kind == ScopeKind::Type)
                        break;
                    if (enclosing.kind != ScopeKind::Executable)
                        continue;
                    for (const auto parameter : semantics.requireExecutable(enclosing.owner).typeParameters)
                    {
                        if (names.insert(semantics.requireSymbol(parameter).name).second)
                            executable.typeParameters.push_back(parameter);
                    }
                }
            }

            void appendMethods(const ast::ASTNode& owner, std::vector<uptr<ast::Decl>>& members)
            {
                const auto scope = semantics.findIntroducedScopeId(owner);
                if (!scope)
                    return;
                auto pending = methods.extract(semantics.requireScope(*scope).owner);
                if (!pending.empty())
                {
                    for (auto& method : pending.mapped())
                        members.push_back(smove(method));
                }
            }

            void rewriteStatement(uptr<ast::Statement>& node) override
            {
                auto* declaration = dynamic_cast<ast::DeclStatement*>(node.get());
                auto* method = declaration ? dynamic_cast<ast::MethodDecl*>(declaration->declaration.get()) : nullptr;
                if (!method)
                {
                    LoweringWalker::rewriteStatement(node);
                    return;
                }

                const auto id = semantics.requireDeclarationId(*method);
                auto enclosing = std::exchange(parametersByCapture, {});
                const auto scope = semantics.requireIntroducedScopeId(*method);
                auto& symbol = semantics.symbols.at(id);
                auto& executable = std::get<ExecutableSymbol>(symbol.data);
                inheritTypeParameters(scope, executable);
                const auto digits = std::to_string(static_cast<uint32_t>(id));
                symbol.name = method->name = ustr(generated::LOCAL_FUNCTION_PREFIX) + ustr(digits.begin(), digits.end());
                const auto ownerKind = semantics.requireTypeSymbol(symbol.owner).kind;
                const auto visibility = ownerKind == TypeDeclarationKind::Interface && target < LangLevel::Nine
                    ? FlagType::Public : FlagType::Private;
                symbol.modifiers.push_back(visibility);
                method->modifiers.emplace_back().flagType = visibility;

                std::vector<uptr<ast::ParameterDecl>> parameters;
                std::vector<SymbolId> parameterIds;
                auto& variables = semantics.localFunctionCaptures.at(id);
                std::ranges::sort(variables);
                for (const auto variable : variables)
                {
                    auto parameter = makeUniq<ast::ParameterDecl>();
                    const auto index = std::to_string(parameters.size());
                    parameter->name = ustr(generated::CAPTURE_PREFIX) + u'-' + ustr(index.begin(), index.end());
                    parameter->type.emplace().objectType = ast::ObjectType::Inferred;
                    const auto type = semantics.requireVariable(variable).type;
                    semantics.writtenTypes.emplace(&*parameter->type, type);
                    const auto replacement = bindVariable(*parameter, scope, parameter->name,
                        VariableSymbol{.kind = VariableKind::Parameter, .type = type}, {FlagType::Final});
                    parametersByCapture.emplace(variable, replacement);
                    parameterIds.push_back(replacement);
                    parameters.push_back(smove(parameter));
                }

                LoweringWalker::declaration(*method);
                executable.parameters.insert(executable.parameters.begin(), parameterIds.begin(), parameterIds.end());
                method->parameters.insert(method->parameters.begin(), std::make_move_iterator(parameters.begin()),
                    std::make_move_iterator(parameters.end()));
                parametersByCapture = smove(enclosing);
                methods[symbol.owner].push_back(smove(declaration->declaration));
                auto empty = makeUniq<ast::EmptyStatement>();
                empty->range = node->range;
                node = smove(empty);
            }

            void declaration(ast::Decl& node) override
            {
                LoweringWalker::declaration(node);
                if (auto* type = dynamic_cast<ast::TypeDecl*>(&node))
                    appendMethods(node, type->members);
                else if (auto* constant = dynamic_cast<ast::EnumConstantDecl*>(&node); constant && constant->members)
                    appendMethods(node, *constant->members);
            }

            void expression(uptr<ast::Expr>& expr) override
            {
                LoweringWalker::expression(expr);
                if (!expr)
                    return;
                if (const auto reference = semantics.references.find(expr.get()); reference != semantics.references.end())
                {
                    if (const auto replacement = parametersByCapture.find(reference->second);
                        replacement != parametersByCapture.end())
                        reference->second = replacement->second;
                }
                if (auto* creation = dynamic_cast<ast::NewExpr*>(expr.get()); creation && creation->members)
                    appendMethods(*creation, *creation->members);
            }

            void arguments(const ast::ASTNode& node, std::vector<uptr<ast::Expr>>& args) override
            {
                LoweringWalker::arguments(node, args);
                const auto invocation = semantics.invocations.find(&node);
                if (invocation == semantics.invocations.end())
                    return;
                const auto* targetId = std::get_if<SymbolId>(&invocation->second.target);
                if (!targetId)
                    return;
                const auto found = semantics.localFunctionCaptures.find(*targetId);
                if (found == semantics.localFunctionCaptures.end())
                    return;

                auto captures = found->second;
                std::ranges::sort(captures);
                std::vector<uptr<ast::Expr>> arguments;
                std::vector<TypeId> types;
                for (const auto capture : captures)
                {
                    const auto replacement = parametersByCapture.find(capture);
                    arguments.push_back(local(replacement == parametersByCapture.end() ? capture : replacement->second));
                    types.push_back(semantics.requireVariable(capture).type);
                }
                args.insert(args.begin(), std::make_move_iterator(arguments.begin()),
                    std::make_move_iterator(arguments.end()));
                auto& signature = invocation->second.signature;
                signature.parameterTypes.insert(signature.parameterTypes.begin(), types.begin(), types.end());
            }

        public:
            LocalFunctionLowering(SemanticResult& semantics, LangLevel targetLevel)
                : TypedLoweringWalker(semantics), target(targetLevel) {}
        };
    }

    void ASTTransformer::lowerLocalFunctions()
    {
        if (semantics.localFunctionCaptures.empty())
            return;
        LocalFunctionLowering lowering(semantics, targetLevel);
        for (auto& [path, result] : parserResults)
            lowering.walk(result.compilationUnit);
    }
}
