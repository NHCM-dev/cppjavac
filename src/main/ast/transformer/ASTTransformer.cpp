//
// Created by NHCM on 2026/12/15.
//

#include "ASTTransformer.h"

#include <algorithm>
#include <limits>
#include <stdexcept>
#include <utility>

#include "main/bytecode/defs/ClassFileDef.h"
#include "main/util/DataUtil.h"

namespace javac
{
    template<class Table>
    static typename Table::key_type nextId(const Table&, uint32_t& maximum)
    {
        using Id = typename Table::key_type;
        if (maximum == std::numeric_limits<uint32_t>::max())
        {
            throw std::length_error("No semantic IDs available for a default constructor");
        }
        return static_cast<Id>(++maximum);
    }

    static semantic::TypeId voidType(semantic::SemanticResult& semantics)
    {
        auto& id = semantics.lowering.specials[semantic::SpecialType::Void];
        if (id == semantic::TypeId::Invalid)
        {
            id = nextId(semantics.types, semantics.lowering.lastType);
            semantics.types.emplace(id, semantic::SpecialType::Void);
        }
        return id;
    }

    ASTTransformer::ASTTransformer(
            std::map<Path, ast::ParserResult> parserResults,
            semantic::SemanticResult semanticResult,
            LangLevel targetLevel, std::set<JavacOptimization> optimizations)
    : parserResults(smove(parserResults)), semantics(smove(semanticResult)), targetLevel(targetLevel),
      optimizations(smove(optimizations))
    {
        // Per-file walkers must not rescan the entire program for each synthetic type or ID.
        auto& index = semantics.lowering;
        for (const auto& [id, symbol] : semantics.symbols)
            index.lastSymbol = std::max(index.lastSymbol, static_cast<uint32_t>(id));
        for (const auto& [id, scope] : semantics.scopes)
            index.lastScope = std::max(index.lastScope, static_cast<uint32_t>(id));
        for (const auto& [id, type] : semantics.types)
        {
            index.lastType = std::max(index.lastType, static_cast<uint32_t>(id));
            if (const auto* primitive = std::get_if<PrimitiveType>(&type))
                index.primitives.try_emplace(*primitive, id);
            else if (const auto* special = std::get_if<semantic::SpecialType>(&type))
                index.specials.try_emplace(*special, id);
            else if (const auto* array = std::get_if<semantic::ArrayType>(&type))
                index.arrays.try_emplace(array->component, id);
            else if (const auto* declared = std::get_if<semantic::DeclaredType>(&type);
                declared && declared->arguments.empty() && declared->enclosingType == semantic::TypeId::Invalid && !declared->isRaw)
                index.declared.try_emplace(declared->declaration, id);
        }
    }

    void ASTTransformer::insertImplicitConstructor(ast::ParserResult& parserResult)
    {
        const auto visit = [&](auto&& self, ast::Decl& declaration) -> void
        {
            auto* type = dynamic_cast<ast::TypeDecl*>(&declaration);
            if (!type)
            {
                return;
            }
            if (auto* classDecl = dynamic_cast<ast::ClassDecl*>(type);
                classDecl && std::ranges::none_of(classDecl->members, [](const auto& member)
                {
                    return dynamic_cast<const ast::ConstructorDecl*>(member.get()) != nullptr;
                }))
            {
                auto constructor = makeUniq<ast::ConstructorDecl>();
                constructor->name = classDecl->name;
                constructor->body = makeUniq<ast::BlockStatement>();
                std::vector<FlagType> visibility;
                for (const auto& modifier : classDecl->modifiers)
                {
                    if (modifier.flagType == FlagType::Public || modifier.flagType == FlagType::Protected
                        || modifier.flagType == FlagType::Private)
                    {
                        constructor->modifiers.emplace_back().flagType = modifier.flagType;
                        visibility.push_back(*modifier.flagType);
                    }
                }
                if (const auto owner = semantics.findDeclarationId(*classDecl))
                {
                    if (visibility.empty() && jcutils::contains(semantics.requireSymbol(*owner).modifiers, FlagType::Public))
                    {
                        constructor->modifiers.emplace_back().flagType = FlagType::Public;
                        visibility.push_back(FlagType::Public);
                    }
                    auto& typeSymbol = std::get<semantic::TypeSymbol>(semantics.symbols.at(*owner).data);
                    semantic::SymbolId id;
                    if (!typeSymbol.constructors.empty())
                    {
                        id = typeSymbol.constructors.front();
                        semantics.symbols.at(id).modifiers = smove(visibility);
                    }
                    else
                    {
                        const auto origin = std::get<semantic::SourceDeclaration>(semantics.requireSymbol(*owner).origin);
                        id = nextId(semantics.symbols, semantics.lowering.lastSymbol);
                        semantics.symbols.emplace(id, semantic::SymbolRecord{
                            .name = constructor->name,
                            .owner = *owner,
                            .origin = origin,
                            .modifiers = smove(visibility),
                            .data = semantic::ExecutableSymbol{
                                .kind = semantic::ExecutableKind::Constructor, .returnType = voidType(semantics)
                            }
                        });
                        typeSymbol.constructors.push_back(id);
                    }
                    auto& symbol = semantics.symbols.at(id);
                    const auto unit = std::get<semantic::SourceDeclaration>(semantics.requireSymbol(*owner).origin).unit;
                    symbol.origin = semantic::SourceDeclaration{.unit = unit, .node = constructor.get()};
                    semantics.declarations.emplace(constructor.get(), id);
                    const auto scope = nextId(semantics.scopes, semantics.lowering.lastScope);
                    semantics.scopes.emplace(scope, semantic::ScopeRecord{
                        .kind = semantic::ScopeKind::Executable, .parent = typeSymbol.memberScope, .owner = id
                    });
                    semantics.introducedScopes.emplace(constructor.get(), scope);
                    const auto bodyScope = nextId(semantics.scopes, semantics.lowering.lastScope);
                    semantics.scopes.emplace(bodyScope, semantic::ScopeRecord{
                        .kind = semantic::ScopeKind::Block, .parent = scope, .owner = id
                    });
                    semantics.introducedScopes.emplace(constructor->body.get(), bodyScope);
                }
                classDecl->members.insert(classDecl->members.begin(), smove(constructor));
            }
            for (auto& member : type->members)
            {
                self(self, *member);
            }
        };

        for (auto& declaration : parserResult.compilationUnit.decls)
        {
            visit(visit, *declaration);
        }
    }

    void ASTTransformer::insertImplicitSuper(ast::ParserResult& parserResult)
    {
        const auto visit = [&](auto&& self, ast::Decl& declaration) -> void
        {
            auto* type = dynamic_cast<ast::TypeDecl*>(&declaration);
            if (!type)
            {
                return;
            }

            if (auto* classDecl = type; dynamic_cast<ast::ClassDecl*>(type) || dynamic_cast<ast::RecordDecl*>(type))
            {
                const auto owner = semantics.findDeclarationId(*classDecl);
                const bool isObject = owner && semantics.requireTypeSymbol(*owner).canonicalName == JAVA_LANG_OBJECT;
                if (!isObject)
                {
                    for (auto& member : classDecl->members)
                    {
                        auto* constructor = dynamic_cast<ast::ConstructorDecl*>(member.get());
                        if (!constructor || !constructor->body)
                        {
                            continue;
                        }
                        if (std::ranges::any_of(constructor->body->statements, [](const auto& statement)
                        {
                            return dynamic_cast<const ast::ConstructorCallStatement*>(statement.get()) != nullptr;
                        }))
                        {
                            continue;
                        }

                        uptr<ast::ConstructorCallStatement> call = makeUniq<ast::ConstructorCallStatement>();
                        call->isSuper = true;
                        // Semantic analysis keys implicit calls by the original constructor or class.
                        const semantic::InvocationInfo* invocation = semantics.findInvocation(*constructor);
                        if (!invocation)
                        {
                            invocation = semantics.findInvocation(*classDecl);
                        }
                        if (!invocation && owner
                            && semantics.requireTypeSymbol(*owner).superclass != semantic::TypeId::Invalid)
                        {
                            throw std::logic_error("Missing semantic binding for implicit super()");
                        }
                        if (invocation)
                        {
                            const semantic::InvocationInfo binding = *invocation;
                            semantics.invocations.emplace(call.get(), binding);
                            semantics.references.emplace(call.get(), std::get<semantic::SymbolId>(binding.target));
                        }
                        constructor->body->statements.insert(constructor->body->statements.begin(), smove(call));
                    }
                }
            }

            for (auto& member : type->members)
            {
                self(self, *member);
            }
        };

        for (auto& declaration : parserResult.compilationUnit.decls)
        {
            visit(visit, *declaration);
        }
    }

    void ASTTransformer::insertImplicitVarInit(ast::ParserResult& parserResult)
    {
        const auto visit = [&](auto&& self, ast::Decl& declaration) -> void
        {
            auto* type = dynamic_cast<ast::TypeDecl*>(&declaration);
            if (!type)
            {
                return;
            }

            if (dynamic_cast<ast::RecordDecl*>(type) || dynamic_cast<ast::ClassDecl*>(type) || dynamic_cast<ast::EnumDecl*>(type)
                || dynamic_cast<ast::InterfaceDecl*>(type) || dynamic_cast<ast::AnnotationDecl*>(type))
            {
                const auto owner = semantics.requireDeclarationId(*type);
                const auto& typeSymbol = semantics.requireTypeSymbol(owner);
                const auto unit = std::get<semantic::SourceDeclaration>(semantics.requireSymbol(owner).origin).unit;
                opt<semantic::TypeId> receiverType;
                std::vector<uptr<ast::Statement>> instanceStmt;
                std::vector<uptr<ast::Statement>> staticStmt;
                for (auto& member : type->members)
                {
                    if (auto* fieldDecl = dynamic_cast<ast::FieldDecl*>(member.get()))
                    {
                        for (auto& declarator : fieldDecl->declarators)
                        {
                            if (declarator.initializer != nullptr)
                            {
                                const auto fieldId = semantics.requireDeclarationId(declarator);
                                const auto& field = semantics.requireSymbol(fieldId);
                                const auto& variable = semantics.requireVariable(fieldId);
                                const bool isStatic = jcutils::contains(field.modifiers, FlagType::Static);

                                // A constant variable is still available to the ConstantValue emitter.
                                if (isStatic && variable.constantValue && jcutils::contains(field.modifiers, FlagType::Final))
                                {
                                    continue;
                                }

                                if (!receiverType)
                                {
                                    receiverType = nextId(semantics.types, semantics.lowering.lastType);
                                    semantics.types.emplace(*receiverType, semantic::DeclaredType{.declaration = owner});
                                }

                                uptr<ast::AssignExpr> assign = makeUniq<ast::AssignExpr>();
                                assign->op = ast::AssignOp::Assign;
                                assign->right = smove(declarator.initializer);
                                uptr<ast::MemberAccessExpr> fieldAccess = makeUniq<ast::MemberAccessExpr>();
                                fieldAccess->name = declarator.name;
                                if (isStatic)
                                {
                                    uptr<ast::NameExpr> className = makeUniq<ast::NameExpr>();
                                    className->name = type->name;
                                    semantics.references.emplace(className.get(), owner);
                                    fieldAccess->receiver = smove(className);
                                } else
                                {
                                    fieldAccess->receiver = makeUniq<ast::ThisExpr>();
                                }
                                semantics.expressions.emplace(fieldAccess->receiver.get(), semantic::ExpressionInfo{.type = *receiverType});
                                semantics.references.emplace(fieldAccess.get(), fieldId);
                                semantics.expressions.emplace(fieldAccess.get(), semantic::ExpressionInfo{.type = variable.type});
                                assign->left = smove(fieldAccess);
                                semantics.expressions.emplace(assign.get(), semantic::ExpressionInfo{.type = variable.type});

                                uptr<ast::ExprStatement> expr = makeUniq<ast::ExprStatement>();
                                expr->expression = smove(assign);
                                if (isStatic)
                                {
                                    staticStmt.push_back(smove(expr));
                                } else
                                {
                                    instanceStmt.push_back(smove(expr));
                                }
                            }
                        }
                    } else if (auto* initializer = dynamic_cast<ast::InitializerDecl*>(member.get());
                        initializer && initializer->body)
                    {
                        auto& statements = initializer->isStatic ? staticStmt : instanceStmt;
                        statements.push_back(smove(initializer->body));
                        semantics.introducedScopes.erase(initializer);
                        member.reset();
                    }
                }
                std::erase(type->members, nullptr);

                const auto appendInitializer = [&](std::vector<uptr<ast::Statement>> statements, bool isStatic)
                {
                    auto initializer = makeUniq<ast::InitializerDecl>();
                    initializer->isStatic = isStatic;
                    initializer->body = makeUniq<ast::BlockStatement>();
                    initializer->body->statements = smove(statements);

                    const auto scope = nextId(semantics.scopes, semantics.lowering.lastScope);
                    semantics.scopes.emplace(scope, semantic::ScopeRecord{
                        .kind = semantic::ScopeKind::Initializer, .parent = typeSymbol.memberScope,
                        .owner = owner, .staticContext = isStatic
                    });
                    semantics.introducedScopes.emplace(initializer.get(), scope);
                    const auto bodyScope = nextId(semantics.scopes, semantics.lowering.lastScope);
                    semantics.scopes.emplace(bodyScope, semantic::ScopeRecord{
                        .kind = semantic::ScopeKind::Block, .parent = scope, .owner = owner,
                        .staticContext = isStatic
                    });
                    semantics.introducedScopes.emplace(initializer->body.get(), bodyScope);
                    auto* result = initializer.get();
                    type->members.push_back(smove(initializer));
                    return result;
                };

                if (!staticStmt.empty())
                {
                    auto* initializer = appendInitializer(smove(staticStmt), true);
                    const auto id = nextId(semantics.symbols, semantics.lowering.lastSymbol);
                    semantics.symbols.emplace(id, semantic::SymbolRecord{
                        .name = ustr(bc::CLINIT_METHOD),
                        .owner = owner,
                        .origin = semantic::SourceDeclaration{.unit = unit, .node = initializer},
                        .modifiers = {FlagType::Static},
                        .data = semantic::ExecutableSymbol{.returnType = voidType(semantics)}
                    });
                    semantics.declarations.emplace(initializer, id);
                }
                if (!instanceStmt.empty())
                {
                    const auto* initializer = appendInitializer(smove(instanceStmt), false);
                    for (auto& member : type->members)
                    {
                        auto* constructor = dynamic_cast<ast::ConstructorDecl*>(member.get());
                        if (!constructor || !constructor->body)
                        {
                            continue;
                        }
                        auto& statements = constructor->body->statements;
                        auto call = std::ranges::find_if(statements, [](const auto& statement)
                        {
                            return dynamic_cast<const ast::ConstructorCallStatement*>(statement.get()) != nullptr;
                        });
                        if (call != statements.end())
                        {
                            if (!static_cast<const ast::ConstructorCallStatement&>(**call).isSuper)
                            {
                                continue;
                            }
                            ++call;
                        } else
                        {
                            call = statements.begin(); // java.lang.Object has no superclass constructor.
                        }
                        auto step = makeUniq<ast::InstanceInitStatement>();
                        step->body = initializer->body.get();
                        semantics.introducedScopes.emplace(step.get(), semantics.requireIntroducedScopeId(*initializer->body));
                        statements.insert(call, smove(step));
                    }
                }
            }

            for (auto& member : type->members)
            {
                self(self, *member);
            }
        };

        for (auto& declaration : parserResult.compilationUnit.decls)
        {
            visit(visit, *declaration);
        }
    }

    LoweringResult ASTTransformer::lower()
    {
        lowerLocalFunctions();
        materializeLocalClasses();
        for (auto& [path, parserResult] : parserResults)
        {
            insertImplicitConstructor(parserResult);
            insertImplicitSuper(parserResult);
            lowerEnums(parserResult);
            lowerImplicitArrays(parserResult);
            lowerStructureBindings(parserResult);
            insertImplicitVarInit(parserResult);
        }
        lowerDefaultParameters();
        lowerEnclosingInstances();
        lowerLambdas();
        for (auto& [path, parserResult] : parserResults)
        {
            enhancedFor(parserResult);
            tryWithResources(parserResult);
            lowerSwitches(parserResult);
            lowerAssertions(parserResult);
            castAndBoxNumbers(parserResult);
            promoteOperatorOperands(parserResult);
            if (optimizations.contains(JavacOptimization::ConstantFolding)
                || optimizations.contains(JavacOptimization::ConstantPropagation)
                || optimizations.contains(JavacOptimization::ConstantFieldInlining))
                foldConstants(parserResult);
            stringConcat(parserResult);
        }
        alterVarargs();
        lowerPrivateAccess();
        lowerGenericBridges();

        return {smove(parserResults), smove(semantics), targetLevel};
    }
} // javac
