#include "ASTTransformer.h"
#include "main/core/def/GeneratedNames.h"
#include "TypedLoweringWalker.h"

#include <iterator>
#include <utility>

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

        uptr<ast::Expr> checkedQualifier(semantic::SemanticResult& semantics, uptr<ast::Expr> value)
        {
            const auto type = semantics.requireExpressionType(*value);
            auto check = makeUniq<ast::ConversionExpr>();
            check->kind = ast::ConversionKind::RequireNonNull;
            check->range = value->range;
            check->value = smove(value);
            semantics.expressions.emplace(check.get(), semantic::ExpressionInfo{.type = type, .targetType = type});
            return check;
        }

        class ClassMaterializer : public TypedLoweringWalker
        {
        public:
            explicit ClassMaterializer(semantic::SemanticResult& semantics) : TypedLoweringWalker(semantics) {}

            void materialize(ast::CompilationUnit& unit)
            {
                walk(unit);
                unit.decls.insert(unit.decls.end(), std::make_move_iterator(classes.begin()),
                    std::make_move_iterator(classes.end()));
                classes.clear();
            }

        protected:
            std::vector<uptr<ast::Decl>> classes;

            void rewriteStatement(uptr<ast::Statement>& node) override;
            void expression(uptr<ast::Expr>& expr) override;
            TypeId erased(TypeId type);
            SymbolId parameter(ast::ConstructorDecl& constructor, ScopeId scope, TypeId type, ustr name);
        };

        TypeId ClassMaterializer::erased(TypeId type)
        {
            const auto bound = erasureBound(type);
            if (bound == TypeId::Invalid)
                return internType(semantic::DeclaredType{.declaration = semantics.classes.at(ustr(JAVA_LANG_OBJECT))});
            if (const auto* array = std::get_if<semantic::ArrayType>(&semantics.requireType(bound)))
                return internType(semantic::ArrayType{.component = erased(array->component)});
            if (const auto* declared = std::get_if<semantic::DeclaredType>(&semantics.requireType(bound)))
                return internType(semantic::DeclaredType{.declaration = declared->declaration});
            return bound;
        }

        SymbolId ClassMaterializer::parameter(ast::ConstructorDecl& constructor, ScopeId scope, TypeId type, ustr name)
        {
            auto node = makeUniq<ast::ParameterDecl>();
            node->name = smove(name);
            node->type.emplace().objectType = ast::ObjectType::Inferred;
            semantics.writtenTypes.emplace(&*node->type, type);
            const auto id = bindVariable(*node, scope, node->name,
                semantic::VariableSymbol{.kind = semantic::VariableKind::Parameter, .type = type});
            constructor.parameters.push_back(smove(node));
            return id;
        }

        void ClassMaterializer::rewriteStatement(uptr<ast::Statement>& node)
        {
            LoweringWalker::rewriteStatement(node);
            if (auto* statement = dynamic_cast<ast::DeclStatement*>(node.get());
                statement && dynamic_cast<ast::TypeDecl*>(statement->declaration.get()))
            {
                classes.push_back(smove(statement->declaration));
                auto empty = makeUniq<ast::EmptyStatement>();
                empty->range = node->range;
                node = smove(empty);
            }
        }

        void ClassMaterializer::expression(uptr<ast::Expr>& expr)
        {
            LoweringWalker::expression(expr);
            auto* creation = dynamic_cast<ast::NewExpr*>(expr.get());
            if (!creation || !creation->members)
                return;

            const auto id = semantics.requireDeclarationId(*creation);
            const auto& type = semantics.requireTypeSymbol(id);
            const auto anonymousType = internType(semantic::DeclaredType{.declaration = id});
            auto cls = makeUniq<ast::ClassDecl>();
            cls->name = type.binaryName.substr(type.binaryName.find_last_of(u'.') + 1);
            cls->range = creation->range;
            cls->members = smove(*creation->members);
            creation->members.reset();

            auto& source = std::get<semantic::SourceDeclaration>(semantics.symbols.at(id).origin);
            const auto unit = source.unit;
            source.node = cls.get();
            semantics.declarations.erase(creation);
            semantics.declarations.emplace(cls.get(), id);
            semantics.introducedScopes.erase(creation);
            semantics.introducedScopes.emplace(cls.get(), type.memberScope);

            ast::TypeNode* base = nullptr;
            if (type.interfaces.empty())
                base = &cls->superClass.emplace(smove(creation->type));
            else
                base = &cls->interfaces.emplace_back(smove(creation->type));
            if (auto written = semantics.writtenTypes.extract(&creation->type); !written.empty())
            {
                written.key() = base;
                semantics.writtenTypes.insert(smove(written));
            }
            if (auto reference = semantics.references.extract(&creation->type); !reference.empty())
            {
                reference.key() = base;
                semantics.references.insert(smove(reference));
            }
            if (ast::hasTypeAnnotations(*base))
                creation->anonymousBaseType = base;
            creation->type = ast::TypeNode{};
            creation->type.nameParts.emplace_back().name = cls->name;
            semantics.writtenTypes.emplace(&creation->type, anonymousType);
            semantics.references.emplace(&creation->type, id);

            const auto voidType = internType(semantic::SpecialType::Void);
            auto constructor = makeUniq<ast::ConstructorDecl>();
            constructor->name = cls->name;
            constructor->body = makeUniq<ast::BlockStatement>();
            const auto ctor = bindSymbol(*constructor, semantic::SymbolRecord{
                .name = constructor->name, .owner = id, .origin = semantic::SourceDeclaration{.unit = unit, .node = constructor.get()},
                .data = semantic::ExecutableSymbol{.kind = semantic::ExecutableKind::Constructor, .returnType = voidType}
            });
            std::get<semantic::TypeSymbol>(semantics.symbols.at(id).data).constructors.push_back(ctor);
            const auto scope = addScope(*constructor, semantic::ScopeKind::Executable, type.memberScope);
            semantics.scopes.at(scope).owner = ctor;
            addScope(*constructor->body, semantic::ScopeKind::Block, scope);

            auto super = makeUniq<ast::ConstructorCallStatement>();
            super->isSuper = true;
            auto& executable = std::get<semantic::ExecutableSymbol>(semantics.symbols.at(ctor).data);
            semantic::InvocationInfo binding;
            if (const auto* previous = semantics.findInvocation(*creation))
                binding = *previous;
            else
                binding = { .target = semantics.requireDeclaredTypeSymbol(type.superclass).constructors.front(),
                    .receiverType = type.superclass, .signature = {.returnType = voidType} };
            const auto baseCtor = std::get<SymbolId>(binding.target);
            auto superBinding = binding;
            superBinding.usesVariableArity = false;
            superBinding.signature.parameterTypes.clear();

            for (auto original : semantics.requireExecutable(baseCtor).parameters)
            {
                const auto paramType = erased(semantics.requireVariable(original).type);
                const auto param = parameter(*constructor, scope, paramType, numberedName(generated::ARG_PREFIX, executable.parameters.size()));
                executable.parameters.push_back(param);
                super->arguments.push_back(local(param));
                superBinding.signature.parameterTypes.push_back(paramType);
            }
            if (creation->qualifier)
            {
                const auto qualifierType = semantics.requireExpressionType(*creation->qualifier);
                auto param = parameter(*constructor, scope, erased(qualifierType), generated::QUALIFIED_SUPER);
                std::rotate(constructor->parameters.begin(), constructor->parameters.end() - 1, constructor->parameters.end());
                executable.parameters.insert(executable.parameters.begin(), param);
                super->qualifier = local(param);
                creation->arguments.insert(creation->arguments.begin(), checkedQualifier(semantics, smove(creation->qualifier)));
                binding.signature.parameterTypes.insert(binding.signature.parameterTypes.begin(), qualifierType);
            }
            semantics.invocations.emplace(super.get(), smove(superBinding));
            semantics.references.emplace(super.get(), baseCtor);
            constructor->body->statements.push_back(smove(super));
            binding.target = ctor;
            binding.receiverType = anonymousType;
            semantics.invocations.insert_or_assign(creation, smove(binding));
            semantics.references.insert_or_assign(creation, ctor);
            cls->members.insert(cls->members.begin(), smove(constructor));
            classes.push_back(smove(cls));
        }
    }

    void ASTTransformer::materializeLocalClasses()
    {
        ClassMaterializer materializer(semantics);
        for (auto& [path, result] : parserResults)
            materializer.materialize(result.compilationUnit);
    }

    namespace
    {
        class EnclosingLowering : public TypedLoweringWalker
        {
        public:
            explicit EnclosingLowering(semantic::SemanticResult& semantics) : TypedLoweringWalker(semantics) {}

            void lower(std::map<Path, ast::ParserResult>& results);

        private:
            struct Capture
            {
                SymbolId variable;
                SymbolId field = SymbolId::Invalid;
            };

            struct Class
            {
                ast::ClassDecl* node;
                SymbolId outer;
                SymbolId outerField = SymbolId::Invalid;
                std::vector<Capture> captures;
            };

            struct Constructor
            {
                SymbolId outer = SymbolId::Invalid;
                std::vector<SymbolId> captures;
            };

            std::map<SymbolId, Class> classes;
            std::map<SymbolId, Constructor> constructors;
            std::vector<std::pair<SymbolId, SymbolId>> calls;
            std::map<std::pair<SymbolId, SymbolId>, SymbolId> superBridges;
            std::map<SymbolId, std::vector<uptr<ast::Decl>>> superMethods;
            SymbolId owner = SymbolId::Invalid;
            SymbolId executable = SymbolId::Invalid;
            bool scanning = true;
            bool constructorArguments = false;

            void declaration(ast::Decl& node) override;
            void statement(ast::Statement* node) override;
            void expression(uptr<ast::Expr>& expr) override;
            SymbolId enclosingType(SymbolId symbol) const;
            SymbolId lexicalOuter(SymbolId symbol) const;
            bool recordCapture(SymbolId type, SymbolId variable);
            bool isSubtype(SymbolId sub, SymbolId base) const;
            TypeId classType(SymbolId symbol);
            SymbolId field(Class& cls, ustr name, TypeId type);
            SymbolId parameter(ScopeId scope, std::vector<uptr<ast::ParameterDecl>>& params, ustr name, TypeId type);
            void prepareClass(SymbolId id, Class& cls);
            uptr<ast::Expr> self();
            uptr<ast::MemberAccessExpr> access(uptr<ast::Expr> receiver, SymbolId member);
            uptr<ast::Expr> enclosingInstance(SymbolId target, bool exact = false);
            uptr<ast::Expr> capturedValue(SymbolId variable);
            void prefixArguments(const ast::ASTNode& node, uptr<ast::Expr>& qualifier, std::vector<uptr<ast::Expr>>& args);
            void storeCapture(ast::ConstructorDecl& constructor, SymbolId field, SymbolId parameter);
            SymbolId qualifiedSuperOwner(const ast::SuperExpr& super) const;
            void rewriteQualifiedSuper(ast::CallExpr& call);
            SymbolId superBridge(SymbolId host, SymbolId target);
        };

        TypeId EnclosingLowering::classType(SymbolId symbol)
        {
            return internType(semantic::DeclaredType{.declaration = symbol});
        }

        SymbolId EnclosingLowering::enclosingType(SymbolId symbol) const
        {
            while (symbol != SymbolId::Invalid)
            {
                const auto& record = semantics.requireSymbol(symbol);
                if (std::holds_alternative<semantic::TypeSymbol>(record.data))
                    return symbol;
                symbol = record.owner;
            }
            return SymbolId::Invalid;
        }

        SymbolId EnclosingLowering::lexicalOuter(SymbolId symbol) const
        {
            const auto& record = semantics.requireSymbol(symbol);
            if (std::ranges::find(record.modifiers, FlagType::Static) != record.modifiers.end())
                return SymbolId::Invalid;
            auto scope = semantics.requireScope(semantics.requireTypeSymbol(symbol).memberScope).parent;
            const bool directMember = scope != ScopeId::Invalid
                && semantics.requireScope(scope).kind == semantic::ScopeKind::Type;
            while (scope != ScopeId::Invalid)
            {
                const auto& current = semantics.requireScope(scope);
                if (current.staticContext || current.kind == semantic::ScopeKind::ConstructorArguments)
                    return SymbolId::Invalid;
                if (current.kind == semantic::ScopeKind::Executable)
                {
                    const auto& flags = semantics.requireSymbol(current.owner).modifiers;
                    if (std::ranges::find(flags, FlagType::Static) != flags.end())
                        return SymbolId::Invalid;
                }
                if (current.kind == semantic::ScopeKind::Type)
                {
                    const auto kind = semantics.requireTypeSymbol(current.owner).kind;
                    if (current.owner == record.owner && (!directMember
                        || (kind != semantic::TypeDeclarationKind::Interface && kind != semantic::TypeDeclarationKind::Annotation)))
                        return current.owner;
                    return SymbolId::Invalid;
                }
                scope = current.parent;
            }
            return SymbolId::Invalid;
        }

        bool EnclosingLowering::recordCapture(SymbolId type, SymbolId variable)
        {
            const auto found = classes.find(type);
            const auto declaringClass = enclosingType(semantics.requireSymbol(variable).owner);
            if (found == classes.end() || declaringClass == type || declaringClass == SymbolId::Invalid)
                return false;
            auto& captures = found->second.captures;
            if (std::ranges::find(captures, variable, &Capture::variable) != captures.end())
                return false;
            captures.push_back(Capture{.variable = variable});
            return true;
        }

        bool EnclosingLowering::isSubtype(SymbolId sub, SymbolId base) const
        {
            if (sub == base)
                return true;
            const auto& ownerType = semantics.requireTypeSymbol(sub);
            const auto matches = [&](TypeId parent)
            {
                const auto* record = semantics.findType(parent);
                const auto* declared = record ? std::get_if<semantic::DeclaredType>(record) : nullptr;
                return declared && isSubtype(declared->declaration, base);
            };
            return matches(ownerType.superclass) || std::ranges::any_of(ownerType.interfaces, matches);
        }

        void EnclosingLowering::declaration(ast::Decl& node)
        {
            if (auto* type = dynamic_cast<ast::TypeDecl*>(&node))
            {
                const auto id = semantics.requireDeclarationId(*type);
                if (scanning)
                    if (auto* cls = dynamic_cast<ast::ClassDecl*>(type))
                        classes.try_emplace(id, Class{.node = cls, .outer = lexicalOuter(id)});

                const auto previousOwner = std::exchange(owner, id);
                const auto previousExecutable = std::exchange(executable, SymbolId::Invalid);
                const auto previousArguments = std::exchange(constructorArguments, false);
                LoweringWalker::declaration(node);
                constructorArguments = previousArguments;
                executable = previousExecutable;
                owner = previousOwner;
                return;
            }

            const auto previous = executable;
            if (dynamic_cast<ast::MethodDecl*>(&node) || dynamic_cast<ast::ConstructorDecl*>(&node))
                executable = semantics.requireDeclarationId(node);
            LoweringWalker::declaration(node);
            executable = previous;
        }

        SymbolId EnclosingLowering::field(Class& cls, ustr name, TypeId type)
        {
            auto declaration = makeUniq<ast::FieldDecl>();
            declaration->type.objectType = ast::ObjectType::Inferred;
            semantics.writtenTypes.emplace(&declaration->type, type);
            auto& variable = declaration->declarators.emplace_back();
            variable.name = smove(name);
            declaration->modifiers.emplace_back().flagType = FlagType::Final;
            const auto scope = semantics.requireIntroducedScopeId(*cls.node);
            const auto id = bindVariable(variable, scope, variable.name,
                semantic::VariableSymbol{.kind = semantic::VariableKind::Field, .type = type}, {FlagType::Final});
            cls.node->members.push_back(smove(declaration));
            return id;
        }

        SymbolId EnclosingLowering::parameter(ScopeId scope, std::vector<uptr<ast::ParameterDecl>>& params,
            ustr name, TypeId type)
        {
            auto node = makeUniq<ast::ParameterDecl>();
            node->name = smove(name);
            node->type.emplace().objectType = ast::ObjectType::Inferred;
            semantics.writtenTypes.emplace(&*node->type, type);
            const auto id = bindVariable(*node, scope, node->name,
                semantic::VariableSymbol{.kind = semantic::VariableKind::Parameter, .type = type});
            params.push_back(smove(node));
            return id;
        }

        void EnclosingLowering::storeCapture(ast::ConstructorDecl& constructor, SymbolId field, SymbolId parameter)
        {
            auto assign = makeUniq<ast::AssignExpr>();
            assign->left = access(self(), field);
            assign->right = local(parameter);
            semantics.expressions.emplace(assign.get(), semantic::ExpressionInfo{.type = semantics.requireVariable(field).type});
            auto store = makeUniq<ast::ExprStatement>();
            store->expression = smove(assign);
            // These stores may precede super(): they write fields of the class being initialized.
            constructor.body->statements.insert(constructor.body->statements.begin(), smove(store));
        }

        void EnclosingLowering::prepareClass(SymbolId id, Class& cls)
        {
            if (cls.outer != SymbolId::Invalid)
                cls.outerField = field(cls, generated::OUTER_THIS, classType(cls.outer));
            for (auto& capture : cls.captures)
                capture.field = field(cls, numberedName(generated::CAPTURE_PREFIX, static_cast<std::size_t>(capture.variable)),
                    semantics.requireVariable(capture.variable).type);
            if (cls.outerField == SymbolId::Invalid && cls.captures.empty())
                return;

            auto& layout = semantics.enclosingClasses[id];
            layout.outerField = cls.outerField;
            for (const auto& capture : cls.captures)
                layout.captures.emplace_back(capture.variable, capture.field);

            owner = id;
            for (auto& member : cls.node->members)
            {
                auto* ctor = dynamic_cast<ast::ConstructorDecl*>(member.get());
                if (!ctor)
                    continue;
                const auto symbol = semantics.requireDeclarationId(*ctor);
                auto& entry = constructors[symbol];
                const auto scope = semantics.requireIntroducedScopeId(*ctor);
                std::vector<uptr<ast::ParameterDecl>> hidden;
                std::vector<SymbolId> leading;
                const auto* call = ctor->body->statements.empty() ? nullptr
                    : dynamic_cast<const ast::ConstructorCallStatement*>(ctor->body->statements.front().get());
                const bool initialize = !call || call->isSuper;
                if (cls.outerField != SymbolId::Invalid)
                {
                    entry.outer = parameter(scope, hidden, generated::OUTER, semantics.requireVariable(cls.outerField).type);
                    leading.push_back(entry.outer);
                    if (initialize)
                        storeCapture(*ctor, cls.outerField, entry.outer);
                }
                for (const auto& capture : cls.captures)
                {
                    const auto value = parameter(scope, hidden, semantics.requireSymbol(capture.field).name,
                        semantics.requireVariable(capture.field).type);
                    entry.captures.push_back(value);
                    leading.push_back(value);
                    if (initialize)
                        storeCapture(*ctor, capture.field, value);
                }
                auto& parameters = std::get<semantic::ExecutableSymbol>(semantics.symbols.at(symbol).data).parameters;
                parameters.insert(parameters.begin(), leading.begin(), leading.end());
                ctor->parameters.insert(ctor->parameters.begin(), std::make_move_iterator(hidden.begin()),
                    std::make_move_iterator(hidden.end()));
            }
            owner = SymbolId::Invalid;
        }

        uptr<ast::Expr> EnclosingLowering::self()
        {
            auto expr = makeUniq<ast::ThisExpr>();
            semantics.expressions.emplace(expr.get(), semantic::ExpressionInfo{.type = classType(owner)});
            return expr;
        }

        uptr<ast::MemberAccessExpr> EnclosingLowering::access(uptr<ast::Expr> receiver, SymbolId member)
        {
            auto expr = makeUniq<ast::MemberAccessExpr>();
            expr->receiver = smove(receiver);
            expr->name = semantics.requireSymbol(member).name;
            semantics.references.emplace(expr.get(), member);
            if (const auto* field = semantics.findVariable(member))
                semantics.expressions.emplace(expr.get(), semantic::ExpressionInfo{.type = field->type});
            return expr;
        }

        uptr<ast::Expr> EnclosingLowering::enclosingInstance(SymbolId target, bool exact)
        {
            SymbolId current = owner;
            uptr<ast::Expr> receiver;
            if (constructorArguments)
            {
                const auto ctor = constructors.find(executable);
                if (ctor == constructors.end() || ctor->second.outer == SymbolId::Invalid)
                    return nullptr;
                receiver = local(ctor->second.outer);
                current = classes.at(owner).outer;
            }
            while (current != SymbolId::Invalid)
            {
                if (exact ? current == target : isSubtype(current, target))
                    return receiver ? smove(receiver) : self();
                const auto entry = classes.find(current);
                if (entry == classes.end() || entry->second.outerField == SymbolId::Invalid)
                    return nullptr;
                receiver = access(receiver ? smove(receiver) : self(), entry->second.outerField);
                current = entry->second.outer;
            }
            return nullptr;
        }

        uptr<ast::Expr> EnclosingLowering::capturedValue(SymbolId variable)
        {
            if (const auto found = classes.find(owner); found != classes.end())
            {
                const auto& captures = found->second.captures;
                const auto capture = std::ranges::find(captures, variable, &Capture::variable);
                if (capture != captures.end())
                {
                    if (constructorArguments)
                        return local(constructors.at(executable).captures.at(capture - captures.begin()));
                    return access(self(), capture->field);
                }
            }
            return local(variable);
        }

        void EnclosingLowering::prefixArguments(const ast::ASTNode& node, uptr<ast::Expr>& qualifier,
            std::vector<uptr<ast::Expr>>& args)
        {
            auto binding = semantics.invocations.find(&node);
            if (binding == semantics.invocations.end())
                return;
            const auto target = std::get<SymbolId>(binding->second.target);
            const auto callee = semantics.requireSymbol(target).owner;
            if (scanning)
            {
                calls.emplace_back(owner, callee);
                return;
            }
            const auto cls = classes.find(callee);
            const auto externalType = semantics.requireExecutable(target).externalEnclosingParameter;
            TypeId outerType = externalType;
            if (cls != classes.end() && cls->second.outer != SymbolId::Invalid)
                outerType = classType(cls->second.outer);

            std::vector<TypeId> types;
            std::vector<uptr<ast::Expr>> hidden;
            if (outerType != TypeId::Invalid)
            {
                auto outer = qualifier ? checkedQualifier(semantics, smove(qualifier))
                    : enclosingInstance(std::get<semantic::DeclaredType>(semantics.requireType(outerType)).declaration);
                if (!outer)
                    throw std::logic_error("Missing enclosing instance during constructor lowering");
                hidden.push_back(smove(outer));
                types.push_back(outerType);
            }
            if (cls != classes.end())
            {
                for (const auto& capture : cls->second.captures)
                {
                    hidden.push_back(capturedValue(capture.variable));
                    types.push_back(semantics.requireVariable(capture.variable).type);
                }
            }
            auto& parameters = binding->second.signature.parameterTypes;
            parameters.insert(parameters.begin(), types.begin(), types.end());
            args.insert(args.begin(), std::make_move_iterator(hidden.begin()), std::make_move_iterator(hidden.end()));
        }

        void EnclosingLowering::statement(ast::Statement* node)
        {
            if (auto* call = dynamic_cast<ast::ConstructorCallStatement*>(node))
            {
                const auto previous = std::exchange(constructorArguments, true);
                LoweringWalker::statement(node);
                prefixArguments(*call, call->qualifier, call->arguments);
                constructorArguments = previous;
                return;
            }
            LoweringWalker::statement(node);
        }

        SymbolId EnclosingLowering::qualifiedSuperOwner(const ast::SuperExpr& super) const
        {
            const auto* info = semantics.findExpression(super);
            if (super.qualifier.empty() || !info)
                return SymbolId::Invalid;
            const auto* type = semantics.findType(info->type);
            const auto* base = type ? std::get_if<semantic::DeclaredType>(type) : nullptr;
            if (!base || semantics.requireTypeSymbol(base->declaration).kind == semantic::TypeDeclarationKind::Interface)
                return SymbolId::Invalid;
            for (auto current = owner; current != SymbolId::Invalid;)
            {
                const auto& record = semantics.requireSymbol(current);
                if (record.name == super.qualifier || semantics.requireTypeSymbol(current).canonicalName == super.qualifier)
                    return current;
                const auto found = classes.find(current);
                current = found == classes.end() ? SymbolId::Invalid : found->second.outer;
            }
            return SymbolId::Invalid;
        }

        SymbolId EnclosingLowering::superBridge(SymbolId host, SymbolId target)
        {
            const auto key = std::pair{host, target};
            if (auto entry = superBridges.find(key); entry != superBridges.end())
                return entry->second;

            const auto& original = semantics.requireExecutable(target);
            auto method = makeUniq<ast::MethodDecl>();
            method->name = numberedName(generated::ACCESS_SUPER_PREFIX, superBridges.size());
            method->modifiers.emplace_back().flagType = FlagType::Final;
            method->returnType.objectType = ast::ObjectType::Inferred;
            semantics.writtenTypes.emplace(&method->returnType, original.returnType);
            method->body = makeUniq<ast::BlockStatement>();
            const auto id = bindSymbol(*method, semantic::SymbolRecord{
                .name = method->name, .owner = host, .modifiers = {FlagType::Final},
                .data = semantic::ExecutableSymbol{.returnType = original.returnType, .thrownTypes = original.thrownTypes}
            });
            const auto parent = semantics.requireTypeSymbol(host).memberScope;
            const auto scope = addScope(*method, semantic::ScopeKind::Executable, parent);
            semantics.scopes.at(scope).owner = id;
            addScope(*method->body, semantic::ScopeKind::Block, scope);

            const auto superType = semantics.requireTypeSymbol(host).superclass;
            auto super = makeUniq<ast::SuperExpr>();
            semantics.expressions.emplace(super.get(), semantic::ExpressionInfo{.type = superType});
            semantic::InvocationInfo binding{.target = target, .receiverType = superType,
                .signature = {.returnType = original.returnType, .thrownTypes = original.thrownTypes}};
            std::vector<uptr<ast::Expr>> arguments;
            auto& executable = std::get<semantic::ExecutableSymbol>(semantics.symbols.at(id).data);
            for (const auto originalParam : original.parameters)
            {
                const auto type = semantics.requireVariable(originalParam).type;
                const auto param = parameter(scope, method->parameters, numberedName(generated::ARG_PREFIX, arguments.size()), type);
                executable.parameters.push_back(param);
                binding.signature.parameterTypes.push_back(type);
                arguments.push_back(local(param));
            }
            auto invoke = call(smove(binding), smove(super), original.returnType);
            invoke->arguments = smove(arguments);
            if (original.returnType == internType(semantic::SpecialType::Void))
            {
                auto statement = makeUniq<ast::ExprStatement>();
                statement->expression = smove(invoke);
                method->body->statements.push_back(smove(statement));
            } else
            {
                auto statement = makeUniq<ast::ReturnStatement>();
                statement->value = smove(invoke);
                method->body->statements.push_back(smove(statement));
            }
            semantics.scopes.at(parent).methods[method->name].push_back(semantic::ScopeEntry{.symbol = id});
            superBridges.emplace(key, id);
            superMethods[host].push_back(smove(method));
            return id;
        }

        void EnclosingLowering::rewriteQualifiedSuper(ast::CallExpr& call)
        {
            auto* member = dynamic_cast<ast::MemberAccessExpr*>(call.callee.get());
            auto* super = member ? dynamic_cast<ast::SuperExpr*>(member->receiver.get()) : nullptr;
            if (!super)
                return;
            const auto host = qualifiedSuperOwner(*super);
            if (host == SymbolId::Invalid)
                return;
            const auto found = semantics.invocations.find(&call);
            if (found == semantics.invocations.end())
                return;

            auto& binding = found->second;
            const auto bridge = superBridge(host, std::get<SymbolId>(binding.target));
            auto receiver = enclosingInstance(host, true);
            if (!receiver)
                throw std::logic_error("Missing receiver for qualified super invocation");
            semantics.expressions.erase(super);
            member->receiver = smove(receiver);
            member->name = semantics.requireSymbol(bridge).name;
            semantics.references.insert_or_assign(member, bridge);
            binding.target = bridge;
            binding.receiverType = classType(host);
        }

        void EnclosingLowering::expression(uptr<ast::Expr>& expr)
        {
            LoweringWalker::expression(expr);
            if (!expr || owner == SymbolId::Invalid)
                return;
            if (auto* creation = dynamic_cast<ast::NewExpr*>(expr.get()))
            {
                prefixArguments(*creation, creation->qualifier, creation->arguments);
                return;
            }
            if (!scanning)
            {
                if (auto* call = dynamic_cast<ast::CallExpr*>(expr.get()))
                {
                    rewriteQualifiedSuper(*call);
                    return;
                }
                if (auto* member = dynamic_cast<ast::MemberAccessExpr*>(expr.get()))
                {
                    const auto id = semantics.findReferenceId(*member);
                    const auto* super = dynamic_cast<const ast::SuperExpr*>(member->receiver.get());
                    if (super && id && semantics.findVariable(*id))
                    {
                        const auto host = qualifiedSuperOwner(*super);
                        if (host != SymbolId::Invalid)
                        {
                            auto receiver = enclosingInstance(host, true);
                            if (!receiver)
                                throw std::logic_error("Missing receiver for qualified super field");
                            semantics.expressions.erase(super);
                            member->receiver = smove(receiver);
                        }
                    }
                }
                if (const auto* current = dynamic_cast<const ast::ThisExpr*>(expr.get()); current && !current->qualifier.empty())
                {
                    const auto target = std::get<semantic::DeclaredType>(
                        semantics.requireType(semantics.requireExpressionType(*expr))).declaration;
                    auto replacement = enclosingInstance(target, true);
                    if (replacement)
                    {
                        semantics.expressions.erase(expr.get());
                        replacement->range = expr->range;
                        expr = smove(replacement);
                    }
                    return;
                }
            }

            if (!dynamic_cast<const ast::NameExpr*>(expr.get()))
                return;
            const auto reference = semantics.findReferenceId(*expr);
            if (!reference)
                return;
            const auto& symbol = semantics.requireSymbol(*reference);
            uptr<ast::Expr> replacement;
            if (const auto* variable = semantics.findVariable(*reference);
                variable && variable->kind != semantic::VariableKind::Field && variable->kind != semantic::VariableKind::EnumConstant)
            {
                if (scanning)
                    recordCapture(owner, *reference);
                else if (enclosingType(symbol.owner) != owner)
                    replacement = capturedValue(*reference);
            } else if (!scanning && (semantics.findVariable(*reference) || semantics.findExecutable(*reference))
                && std::ranges::find(symbol.modifiers, FlagType::Static) == symbol.modifiers.end())
            {
                const auto target = enclosingType(symbol.owner);
                if (target != SymbolId::Invalid && (!isSubtype(owner, target) || constructorArguments))
                    if (auto receiver = enclosingInstance(target))
                        replacement = access(smove(receiver), *reference);
            }

            if (replacement)
            {
                replacement->range = expr->range;
                if (auto info = semantics.expressions.extract(expr.get()); !info.empty())
                {
                    semantics.expressions.erase(replacement.get());
                    info.key() = replacement.get();
                    semantics.expressions.insert(smove(info));
                }
                semantics.references.erase(expr.get());
                expr = smove(replacement);
            }
        }

        void EnclosingLowering::lower(std::map<Path, ast::ParserResult>& results)
        {
            for (auto& [path, result] : results)
                walk(result.compilationUnit);

            bool changed;
            do
            {
                changed = false;
                for (const auto& [caller, callee] : calls)
                {
                    const auto target = classes.find(callee);
                    if (target != classes.end() && caller != callee)
                    {
                        for (const auto& capture : target->second.captures)
                            changed |= recordCapture(caller, capture.variable);
                    }
                }
            } while (changed);

            for (auto& [id, cls] : classes)
                prepareClass(id, cls);
            scanning = false;
            for (auto& [path, result] : results)
                walk(result.compilationUnit);
            for (auto& [id, methods] : superMethods)
            {
                auto& members = classes.at(id).node->members;
                for (auto& method : methods)
                    members.push_back(smove(method));
            }
        }
    }

    void ASTTransformer::lowerEnclosingInstances()
    {
        EnclosingLowering lowering(semantics);
        lowering.lower(parserResults);
    }

}
