#include "ASTTransformer.h"
#include "main/core/def/GeneratedNames.h"
#include "TypedLoweringWalker.h"

#include <map>
#include <utility>

namespace javac
{
    namespace
    {
        using semantic::SymbolId;
        using semantic::ScopeId;
        using semantic::TypeId;

        ustr numbered(ustr_view prefix, std::size_t index)
        {
            const auto digits = std::to_string(index);
            return ustr(prefix) + ustr(digits.begin(), digits.end());
        }

        class LambdaCaptures : public LoweringWalker
        {
        public:
            LambdaCaptures(semantic::SemanticResult& semantics, SymbolId lambda)
                : semantics(semantics), lambda(lambda) {}

            std::map<SymbolId, SymbolId> variables;
            bool usesInstance = false;
            bool rewrite = false;
            void read(ast::LambdaExpr& expr)
            {
                expression(expr.exprBody);
                statement(expr.blockBody.get());
            }

        protected:
            semantic::SemanticResult& semantics;
            SymbolId lambda;

            bool belongsToLambda(SymbolId symbol) const
            {
                for (; symbol != SymbolId::Invalid; symbol = semantics.requireSymbol(symbol).owner)
                {
                    if (symbol == lambda)
                        return true;
                    if (semantics.findTypeSymbol(symbol))
                        break;
                }
                return false;
            }

            void expression(uptr<ast::Expr>& expr) override
            {
                LoweringWalker::expression(expr);
                if (!expr)
                    return;
                if (dynamic_cast<ast::ThisExpr*>(expr.get()) || dynamic_cast<ast::SuperExpr*>(expr.get()))
                    usesInstance = true;
                if (!dynamic_cast<ast::NameExpr*>(expr.get()))
                    return;
                auto reference = semantics.references.find(expr.get());
                if (reference == semantics.references.end())
                    return;
                const auto symbol = reference->second;
                const auto* variable = semantics.findVariable(symbol);
                if (variable && variable->kind != semantic::VariableKind::Field
                    && variable->kind != semantic::VariableKind::EnumConstant)
                {
                    if (!rewrite && !belongsToLambda(symbol))
                        variables.try_emplace(symbol, SymbolId::Invalid);
                    else if (rewrite)
                    {
                        if (const auto entry = variables.find(symbol); entry != variables.end())
                        {
                            reference->second = entry->second;
                            dynamic_cast<ast::NameExpr&>(*expr).name = semantics.requireSymbol(entry->second).name;
                        }
                    }
                } else if (variable || semantics.findExecutable(symbol))
                {
                    const auto& modifiers = semantics.requireSymbol(symbol).modifiers;
                    if (std::ranges::find(modifiers, FlagType::Static) == modifiers.end())
                        usesInstance = true;
                }
            }
        };

        class LambdaLowering : public TypedLoweringWalker
        {
        public:
            LambdaLowering(semantic::SemanticResult& semantics, bool inlineImmediate)
                : TypedLoweringWalker(semantics), inlineImmediate(inlineImmediate) {}

            void lower(std::map<Path, ast::ParserResult>& units);

        protected:
            using Arguments = std::vector<uptr<ast::Expr>>;

            using Function = transformer_detail::Function;

            SymbolId owner = SymbolId::Invalid;
            bool staticContext = false;
            const bool inlineImmediate;
            std::size_t count = 0;
            std::vector<uptr<ast::Decl>> classes;
            std::map<SymbolId, ast::TypeDecl*> owners;
            std::map<SymbolId, std::vector<uptr<ast::Decl>>> methods;

            void declaration(ast::Decl& node) override;
            void statement(ast::Statement* node) override;
            void expression(uptr<ast::Expr>& expr) override;
            bool immediate(uptr<ast::Expr>& expr);
            Function implementation(uptr<ast::Expr>& expr, const semantic::FunctionalTarget& target);
            Function lambdaMethod(ast::LambdaExpr& lambda, const semantic::FunctionalTarget& target);
            Function referenceMethod(ast::MethodRefExpr& ref, const semantic::FunctionalTarget& target);

            TypeId declaredType(SymbolId symbol);
            TypeId voidType();
            void mark(ast::Expr& expr, TypeId type);
            void written(ast::TypeNode& node, TypeId type);
            bool isStatic(SymbolId symbol) const;
            uptr<ast::Expr> typeName(SymbolId symbol);
            uptr<ast::Expr> self();
            uptr<ast::Expr> fieldAccess(uptr<ast::Expr> receiver, SymbolId field);
            uptr<ast::Expr> enclosing(SymbolId type, bool exact = false);
            uptr<ast::Expr> captured(SymbolId variable);
            bool subtype(SymbolId type, SymbolId base) const;

            SymbolId executable(ast::Decl& declaration, ast::BlockStatement& body, SymbolId host, ustr name,
                semantic::ExecutableSymbol method, std::vector<FlagType> flags);
            SymbolId parameter(std::vector<uptr<ast::ParameterDecl>>& parameters, ScopeId scope, TypeId type, ustr name);
            void finalizeBody(ast::BlockStatement& block, uptr<ast::Expr> value, TypeId returns);
            uptr<ast::CallExpr> invoke(const Function& function, uptr<ast::Expr> receiver, Arguments arguments, TypeId result);
            uptr<ast::Expr> adapter(Function function, const semantic::FunctionalTarget& target, TypeId result);
            void addInterfaces(ast::ClassDecl& cls, std::vector<TypeId>& interfaces, TypeId type);
        };

        TypeId LambdaLowering::declaredType(SymbolId symbol)
        {
            return internType(semantic::DeclaredType{.declaration = symbol});
        }

        TypeId LambdaLowering::voidType()
        {
            return internType(semantic::SpecialType::Void);
        }

        void LambdaLowering::mark(ast::Expr& expr, TypeId type)
        {
            semantics.expressions.insert_or_assign(&expr, semantic::ExpressionInfo{.type = type});
        }

        void LambdaLowering::written(ast::TypeNode& node, TypeId type)
        {
            node.objectType = ast::ObjectType::Inferred;
            semantics.writtenTypes.emplace(&node, type);
        }

        bool hasReferenceTypeAnnotations(const ast::MethodRefExpr& reference)
        {
            return (reference.typeQualifier && ast::hasTypeAnnotations(*reference.typeQualifier))
                || std::ranges::any_of(reference.typeArguments, ast::hasTypeAnnotations);
        }

        bool LambdaLowering::isStatic(SymbolId symbol) const
        {
            const auto& modifiers = semantics.requireSymbol(symbol).modifiers;
            return std::ranges::find(modifiers, FlagType::Static) != modifiers.end();
        }

        uptr<ast::Expr> LambdaLowering::typeName(SymbolId symbol)
        {
            auto expr = makeUniq<ast::NameExpr>();
            expr->name = semantics.requireSymbol(symbol).name;
            mark(*expr, declaredType(symbol));
            semantics.references.emplace(expr.get(), symbol);
            return expr;
        }

        uptr<ast::Expr> LambdaLowering::self()
        {
            auto expr = makeUniq<ast::ThisExpr>();
            mark(*expr, declaredType(owner));
            return expr;
        }

        uptr<ast::Expr> LambdaLowering::fieldAccess(uptr<ast::Expr> receiver, SymbolId field)
        {
            auto expr = makeUniq<ast::MemberAccessExpr>();
            expr->receiver = smove(receiver);
            expr->name = semantics.requireSymbol(field).name;
            mark(*expr, semantics.requireVariable(field).type);
            semantics.references.emplace(expr.get(), field);
            return expr;
        }

        bool LambdaLowering::subtype(SymbolId type, SymbolId base) const
        {
            if (type == base)
                return true;
            const auto& cls = semantics.requireTypeSymbol(type);
            const auto extends = [&](TypeId parent)
            {
                const auto* record = semantics.findType(parent);
                const auto* declared = record ? std::get_if<semantic::DeclaredType>(record) : nullptr;
                return declared && subtype(declared->declaration, base);
            };
            return extends(cls.superclass) || std::ranges::any_of(cls.interfaces, extends);
        }

        uptr<ast::Expr> LambdaLowering::enclosing(SymbolId type, bool exact)
        {
            auto instance = self();
            auto current = owner;
            while (exact ? current != type : !subtype(current, type))
            {
                const auto layout = semantics.enclosingClasses.find(current);
                if (layout == semantics.enclosingClasses.end() || layout->second.outerField == SymbolId::Invalid)
                    throw std::logic_error("Missing lexical receiver for method reference");
                const auto field = layout->second.outerField;
                instance = fieldAccess(smove(instance), field);
                current = std::get<semantic::DeclaredType>(
                    semantics.requireType(semantics.requireVariable(field).type)).declaration;
            }
            return instance;
        }

        uptr<ast::Expr> LambdaLowering::captured(SymbolId variable)
        {
            for (auto current = owner; current != SymbolId::Invalid;)
            {
                const auto layout = semantics.enclosingClasses.find(current);
                if (layout == semantics.enclosingClasses.end())
                    break;
                for (const auto& [original, field] : layout->second.captures)
                    if (original == variable)
                        return fieldAccess(enclosing(current, true), field);
                if (layout->second.outerField == SymbolId::Invalid)
                    break;
                current = std::get<semantic::DeclaredType>(semantics.requireType(
                    semantics.requireVariable(layout->second.outerField).type)).declaration;
            }
            return local(variable);
        }

        SymbolId LambdaLowering::executable(ast::Decl& declaration, ast::BlockStatement& body,
            SymbolId host, ustr name, semantic::ExecutableSymbol method, std::vector<FlagType> flags)
        {
            const auto id = bindSymbol(declaration, semantic::SymbolRecord{
                .name = smove(name), .owner = host, .modifiers = smove(flags), .data = smove(method)
            });
            const auto scope = addScope(declaration, semantic::ScopeKind::Executable, semantics.requireTypeSymbol(host).memberScope);
            semantics.scopes.at(scope).owner = id;
            semantics.scopes.at(scope).staticContext = isStatic(id);
            addScope(body, semantic::ScopeKind::Block, scope);
            return id;
        }

        SymbolId LambdaLowering::parameter(std::vector<uptr<ast::ParameterDecl>>& parameters,
            ScopeId scope, TypeId type, ustr name)
        {
            auto node = makeUniq<ast::ParameterDecl>();
            node->name = smove(name);
            written(node->type.emplace(), type);
            const auto id = bindVariable(*node, scope, node->name,
                semantic::VariableSymbol{.kind = semantic::VariableKind::Parameter, .type = type});
            parameters.push_back(smove(node));
            return id;
        }

        void LambdaLowering::finalizeBody(ast::BlockStatement& block, uptr<ast::Expr> value, TypeId returns)
        {
            if (returns == voidType())
            {
                auto statement = makeUniq<ast::ExprStatement>();
                statement->expression = smove(value);
                block.statements.push_back(smove(statement));
            } else
            {
                auto statement = makeUniq<ast::ReturnStatement>();
                statement->value = smove(value);
                block.statements.push_back(smove(statement));
            }
        }

        LambdaLowering::Function LambdaLowering::lambdaMethod(ast::LambdaExpr& lambda,
            const semantic::FunctionalTarget& target)
        {
            LambdaCaptures capture(semantics, semantics.requireScope(semantics.requireIntroducedScopeId(lambda)).owner);
            capture.read(lambda);
            Function function{.needsInstance = capture.usesInstance && !staticContext};
            auto method = makeUniq<ast::MethodDecl>();
            method->name = numbered(generated::LAMBDA_PREFIX, count++);
            written(method->returnType, target.signature.returnType);
            const auto flags = std::vector{
                semantics.requireTypeSymbol(owner).kind == semantic::TypeDeclarationKind::Interface
                    ? FlagType::Public : FlagType::Private
            };
            auto modifiers = flags;
            if (!function.needsInstance)
                modifiers.push_back(FlagType::Static);
            for (auto flag : modifiers)
                method->modifiers.emplace_back().flagType = flag;

            // Keep parameter and body addresses stable and reuse the lambda's lexical scope.
            const auto scope = semantics.requireIntroducedScopeId(lambda);
            function.implementation = semantics.requireScope(scope).owner;
            auto& symbol = semantics.symbols.at(function.implementation);
            symbol.name = method->name;
            symbol.owner = owner;
            symbol.modifiers = smove(modifiers);
            std::get<semantic::SourceDeclaration>(symbol.origin).node = method.get();
            semantics.declarations.emplace(method.get(), function.implementation);
            semantics.introducedScopes.erase(&lambda);
            semantics.introducedScopes.emplace(method.get(), scope);
            auto& scopeRecord = semantics.scopes.at(scope);
            scopeRecord.kind = semantic::ScopeKind::Executable;
            scopeRecord.staticContext = !function.needsInstance;
            auto& signature = std::get<semantic::ExecutableSymbol>(symbol.data);

            for (auto& [variable, replacement] : capture.variables)
            {
                function.captured.push_back(captured(variable));
                replacement = parameter(method->parameters, scope, semantics.requireVariable(variable).type,
                    numbered(generated::CAPTURE_PREFIX, method->parameters.size()));
                signature.parameters.push_back(replacement);
            }
            capture.rewrite = true;
            capture.read(lambda);
            for (auto& param : lambda.parameters)
            {
                const auto id = semantics.requireDeclarationId(*param);
                signature.parameters.push_back(id);
                if (!param->type)
                    written(param->type.emplace(), semantics.requireVariable(id).type);
                method->parameters.push_back(smove(param));
            }
            if (lambda.blockBody)
                method->body = smove(lambda.blockBody);
            else
            {
                method->body = makeUniq<ast::BlockStatement>();
                addScope(*method->body, semantic::ScopeKind::Block, scope);
                finalizeBody(*method->body, smove(lambda.exprBody), target.signature.returnType);
            }
            methods[owner].push_back(smove(method));
            return function;
        }
        LambdaLowering::Function LambdaLowering::referenceMethod(ast::MethodRefExpr& ref,
            const semantic::FunctionalTarget& target)
        {
            Function function;
            auto binding = semantics.requireInvocation(ref);
            auto* super = dynamic_cast<ast::SuperExpr*>(ref.exprQualifier.get());
            SymbolId host = owner;
            if (super)
            {
                function.needsInstance = true;
                const auto type = semantics.requireExpressionType(*super);
                if (!super->qualifier.empty() && semantics.requireDeclaredTypeSymbol(type).kind != semantic::TypeDeclarationKind::Interface)
                {
                    for (auto current = owner; current != SymbolId::Invalid;)
                    {
                        const auto& symbol = semantics.requireSymbol(current);
                        if (symbol.name == super->qualifier || semantics.requireTypeSymbol(current).canonicalName == super->qualifier)
                        {
                            host = current;
                            super->qualifier.clear();
                            break;
                        }
                        const auto layout = semantics.enclosingClasses.find(current);
                        if (layout == semantics.enclosingClasses.end() || layout->second.outerField == SymbolId::Invalid)
                            break;
                        current = std::get<semantic::DeclaredType>(semantics.requireType(
                            semantics.requireVariable(layout->second.outerField).type)).declaration;
                    }
                }
                function.instance = enclosing(host, true);
            }

            auto method = makeUniq<ast::MethodDecl>();
            method->name = numbered(generated::METHOD_REF_PREFIX, count++);
            written(method->returnType, target.signature.returnType);
            method->body = makeUniq<ast::BlockStatement>();
            std::vector flags{semantics.requireTypeSymbol(host).kind == semantic::TypeDeclarationKind::Interface
                ? FlagType::Public : FlagType::Private};
            if (!function.needsInstance)
                flags.push_back(FlagType::Static);
            for (auto flag : flags)
                method->modifiers.emplace_back().flagType = flag;
            function.implementation = executable(*method, *method->body, host, method->name,
                semantic::ExecutableSymbol{.returnType = target.signature.returnType, .thrownTypes = target.signature.thrownTypes},
                flags);
            const auto scope = semantics.requireIntroducedScopeId(*method);
            auto& parameters = std::get<semantic::ExecutableSymbol>(semantics.symbols.at(function.implementation).data).parameters;
            const auto capture = [&](uptr<ast::Expr> value, TypeId formal)
            {
                function.captured.push_back(smove(value));
                const auto id = parameter(method->parameters, scope, formal, numbered(generated::CAPTURE_PREFIX, parameters.size()));
                parameters.push_back(id);
                return local(id);
            };

            Arguments hidden;
            std::vector<TypeId> hiddenTypes;
            uptr<ast::Expr> receiver;
            const auto* selected = std::get_if<SymbolId>(&binding.target);
            const auto methodOwner = selected ? semantics.requireSymbol(*selected).owner : SymbolId::Invalid;
            if (super)
                receiver = smove(ref.exprQualifier);
            else if (target.boundReference && ref.methodName)
            {
                auto checked = makeUniq<ast::ConversionExpr>();
                checked->kind = ast::ConversionKind::RequireNonNull;
                checked->value = smove(ref.exprQualifier);
                const auto actual = semantics.requireExpressionType(*checked->value);
                mark(*checked, actual);
                receiver = capture(smove(checked), actual);
            }
            else if (selected && !ref.methodName)
            {
                const auto layout = semantics.enclosingClasses.find(methodOwner);
                auto outerType = semantics.requireExecutable(*selected).externalEnclosingParameter;
                if (layout != semantics.enclosingClasses.end() && layout->second.outerField != SymbolId::Invalid)
                    outerType = semantics.requireVariable(layout->second.outerField).type;
                if (outerType != TypeId::Invalid)
                {
                    const auto outer = std::get<semantic::DeclaredType>(semantics.requireType(outerType)).declaration;
                    hidden.push_back(capture(enclosing(outer), outerType));
                    hiddenTypes.push_back(outerType);
                }
                if (layout != semantics.enclosingClasses.end())
                {
                    for (const auto& [variable, field] : layout->second.captures)
                    {
                        const auto type = semantics.requireVariable(field).type;
                        hidden.push_back(capture(captured(variable), type));
                        hiddenTypes.push_back(type);
                    }
                }
            }

            Arguments arguments;
            for (const auto type : target.signature.parameterTypes)
            {
                const auto param = parameter(method->parameters, scope, type, numbered(generated::ARG_PREFIX, arguments.size()));
                parameters.push_back(param);
                arguments.push_back(local(param));
            }

            uptr<ast::Expr> value;
            if (const auto* array = std::get_if<semantic::ArrayConstructorTarget>(&binding.target))
            {
                auto creation = makeUniq<ast::NewArrayExpr>();
                creation->dimensions.emplace_back().sizeExpr = smove(arguments.front());
                auto element = std::get<semantic::ArrayType>(semantics.requireType(array->arrayType)).component;
                while (const auto* nested = std::get_if<semantic::ArrayType>(&semantics.requireType(element)))
                {
                    creation->dimensions.emplace_back();
                    element = nested->component;
                }
                written(creation->elementType, element);
                mark(*creation, array->arrayType);
                value = smove(creation);
            } else if (!ref.methodName)
            {
                auto creation = makeUniq<ast::NewExpr>();
                written(creation->type, binding.receiverType);
                mark(*creation, binding.receiverType);
                hidden.insert(hidden.end(), std::make_move_iterator(arguments.begin()), std::make_move_iterator(arguments.end()));
                creation->arguments = smove(hidden);
                binding.signature.parameterTypes.insert(binding.signature.parameterTypes.begin(), hiddenTypes.begin(), hiddenTypes.end());
                semantics.references.emplace(creation.get(), *selected);
                semantics.invocations.emplace(creation.get(), smove(binding));
                value = smove(creation);
            } else
            {
                if (!receiver)
                {
                    if (isStatic(*selected))
                        receiver = typeName(methodOwner);
                    else
                    {
                        receiver = smove(arguments.front());
                        arguments.erase(arguments.begin());
                    }
                }
                const auto returns = binding.signature.returnType;
                auto invoke = call(smove(binding), smove(receiver), returns);
                invoke->arguments = smove(arguments);
                value = smove(invoke);
            }

            if (ref.exprQualifier)
                discardConstant(ref.exprQualifier.get());
            if (!hasReferenceTypeAnnotations(ref))
            {
                if (ref.typeQualifier)
                    discardType(*ref.typeQualifier);
                for (const auto& type : ref.typeArguments)
                    discardType(type);
            }
            finalizeBody(*method->body, smove(value), target.signature.returnType);
            methods[host].push_back(smove(method));
            return function;
        }

        LambdaLowering::Function LambdaLowering::implementation(uptr<ast::Expr>& expr,
            const semantic::FunctionalTarget& target)
        {
            auto* lambda = dynamic_cast<ast::LambdaExpr*>(expr.get());
            auto function = lambda ? lambdaMethod(*lambda, target)
                : referenceMethod(dynamic_cast<ast::MethodRefExpr&>(*expr), target);
            if (function.needsInstance && !function.instance)
                function.instance = self();
            semantics.functionalTargets.erase(expr.get());
            semantics.references.erase(expr.get());
            semantics.invocations.erase(expr.get());
            semantics.expressions.erase(expr.get());
            return function;
        }

        uptr<ast::CallExpr> LambdaLowering::invoke(const Function& function, uptr<ast::Expr> receiver,
            Arguments arguments, TypeId result)
        {
            const auto& method = semantics.requireExecutable(function.implementation);
            const auto owner = semantics.requireSymbol(function.implementation).owner;
            semantic::InvocationInfo binding{.target = function.implementation, .receiverType = declaredType(owner),
                .signature = {.returnType = method.returnType, .thrownTypes = method.thrownTypes}};
            for (const auto parameter : method.parameters)
                binding.signature.parameterTypes.push_back(semantics.requireVariable(parameter).type);
            auto invocation = call(smove(binding), smove(receiver), result);
            invocation->arguments = smove(arguments);
            return invocation;
        }

        void LambdaLowering::addInterfaces(ast::ClassDecl& cls, std::vector<TypeId>& interfaces, TypeId type)
        {
            const auto& record = semantics.requireType(type);
            if (const auto* intersection = std::get_if<semantic::IntersectionType>(&record))
            {
                for (const auto bound : intersection->bounds)
                    addInterfaces(cls, interfaces, bound);
            } else if (const auto* declared = std::get_if<semantic::DeclaredType>(&record);
                declared && semantics.requireTypeSymbol(declared->declaration).kind == semantic::TypeDeclarationKind::Interface)
            {
                interfaces.push_back(type);
                written(cls.interfaces.emplace_back(), type);
            }
        }

        uptr<ast::Expr> LambdaLowering::adapter(Function function, const semantic::FunctionalTarget& target, TypeId result)
        {
            auto cls = makeUniq<ast::ClassDecl>();
            cls->name = numbered(generated::LAMBDA_CLASS_PREFIX, count++);
            cls->modifiers.emplace_back().flagType = FlagType::Final;
            const auto object = semantics.classes.at(ustr(JAVA_LANG_OBJECT));
            const auto objectType = declaredType(object);
            written(cls->superClass.emplace(), objectType);
            const auto& outer = semantics.requireTypeSymbol(owner);
            ustr binary = outer.binaryName + u'$' + cls->name;
            while (semantics.classes.contains(binary))
                binary += u'$';
            semantic::TypeSymbol type{.canonicalName = binary, .binaryName = binary, .superclass = objectType};
            addInterfaces(*cls, type.interfaces, target.groundType);

            const auto id = bindSymbol(*cls, semantic::SymbolRecord{.name = cls->name, .owner = owner,
                .modifiers = {FlagType::Final, FlagType::Static}, .data = smove(type)});
            const auto classScope = addScope(*cls, semantic::ScopeKind::Type, outer.memberScope);
            semantics.scopes.at(classScope).owner = id;
            auto& classSymbol = std::get<semantic::TypeSymbol>(semantics.symbols.at(id).data);
            classSymbol.memberScope = classScope;
            semantics.classes.emplace(binary, id);

            auto ctor = makeUniq<ast::ConstructorDecl>();
            ctor->name = cls->name;
            ctor->body = makeUniq<ast::BlockStatement>();
            const auto constructor = executable(*ctor, *ctor->body, id, cls->name,
                semantic::ExecutableSymbol{.kind = semantic::ExecutableKind::Constructor, .returnType = voidType()}, {});
            classSymbol.constructors.push_back(constructor);
            auto& ctorSignature = std::get<semantic::ExecutableSymbol>(semantics.symbols.at(constructor).data);
            const auto ctorScope = semantics.requireIntroducedScopeId(*ctor);
            auto super = makeUniq<ast::ConstructorCallStatement>();
            super->isSuper = true;
            const auto& objectCtors = semantics.requireTypeSymbol(object).constructors;
            const auto selected = std::ranges::find_if(objectCtors, [&](SymbolId symbol)
                { return semantics.requireExecutable(symbol).parameters.empty(); });
            if (selected == objectCtors.end())
                throw std::logic_error("Missing Object constructor for lambda adapter");
            semantics.references.emplace(super.get(), *selected);
            semantics.invocations.emplace(super.get(), semantic::InvocationInfo{
                .target = *selected, .receiverType = objectType, .signature = {.returnType = voidType()}
            });
            ctor->body->statements.push_back(smove(super));

            auto creation = makeUniq<ast::NewExpr>();
            const auto adapterType = declaredType(id);
            written(creation->type, adapterType);
            semantic::InvocationInfo create{.target = constructor, .receiverType = adapterType,
                .signature = {.returnType = voidType()}};
            if (function.needsInstance)
                function.captured.insert(function.captured.begin(), smove(function.instance));

            const auto originalOwner = std::exchange(owner, id);
            std::vector<SymbolId> fields;
            for (auto& argument : function.captured)
            {
                const auto type = semantics.requireExpressionType(*argument);
                const auto name = numbered(generated::CAPTURE_PREFIX, fields.size());
                auto field = makeUniq<ast::FieldDecl>();
                written(field->type, type);
                field->modifiers.emplace_back().flagType = FlagType::Private;
                field->modifiers.emplace_back().flagType = FlagType::Final;
                auto& variable = field->declarators.emplace_back();
                variable.name = name;
                const auto fieldId = bindVariable(variable, classScope, name,
                    semantic::VariableSymbol{.kind = semantic::VariableKind::Field, .type = type},
                    {FlagType::Private, FlagType::Final});
                fields.push_back(fieldId);
                cls->members.push_back(smove(field));
                const auto param = parameter(ctor->parameters, ctorScope, type, name);
                ctorSignature.parameters.push_back(param);
                create.signature.parameterTypes.push_back(type);
                creation->arguments.push_back(smove(argument));

                auto assign = makeUniq<ast::AssignExpr>();
                assign->left = fieldAccess(self(), fieldId);
                assign->right = local(param);
                mark(*assign, type);
                auto store = makeUniq<ast::ExprStatement>();
                store->expression = smove(assign);
                ctor->body->statements.push_back(smove(store));
            }
            cls->members.push_back(smove(ctor));

            auto method = makeUniq<ast::MethodDecl>();
            method->name = semantics.requireSymbol(target.contracts.front()).name;
            method->modifiers.emplace_back().flagType = FlagType::Public;
            written(method->returnType, target.signature.returnType);
            method->body = makeUniq<ast::BlockStatement>();
            const auto implementation = executable(*method, *method->body, id, method->name,
                semantic::ExecutableSymbol{.returnType = target.signature.returnType, .thrownTypes = target.signature.thrownTypes},
                {FlagType::Public});
            semantics.scopes.at(classScope).methods[method->name].push_back(semantic::ScopeEntry{.symbol = implementation});
            auto& signature = std::get<semantic::ExecutableSymbol>(semantics.symbols.at(implementation).data);
            const auto methodScope = semantics.requireIntroducedScopeId(*method);
            Arguments arguments;
            std::size_t first = 0;
            auto receiver = function.needsInstance ? fieldAccess(self(), fields[first++])
                : typeName(semantics.requireSymbol(function.implementation).owner);
            for (std::size_t i = first; i < fields.size(); ++i)
                arguments.push_back(fieldAccess(self(), fields[i]));
            for (const auto type : target.signature.parameterTypes)
            {
                const auto param = parameter(method->parameters, methodScope, type, numbered(generated::ARG_PREFIX, signature.parameters.size()));
                signature.parameters.push_back(param);
                arguments.push_back(local(param));
            }
            finalizeBody(*method->body, invoke(function, smove(receiver), smove(arguments), target.signature.returnType),
                target.signature.returnType);
            for (const auto contract : target.contracts)
                semantics.methodBridges.push_back({id, implementation, contract});
            cls->members.push_back(smove(method));
            classes.push_back(smove(cls));
            owner = originalOwner;

            semantics.references.emplace(creation.get(), constructor);
            semantics.invocations.emplace(creation.get(), smove(create));
            mark(*creation, result);
            return creation;
        }

        void LambdaLowering::declaration(ast::Decl& node)
        {
            const auto savedOwner = owner;
            const auto savedStatic = staticContext;
            if (auto* type = dynamic_cast<ast::TypeDecl*>(&node))
            {
                owner = semantics.requireDeclarationId(*type);
                owners.emplace(owner, type);
                staticContext = false;
            } else if (const auto* initializer = dynamic_cast<ast::InitializerDecl*>(&node))
                staticContext = initializer->isStatic;
            else if (dynamic_cast<ast::ConstructorDecl*>(&node))
                staticContext = false;
            else if (dynamic_cast<ast::MethodDecl*>(&node))
                staticContext = isStatic(semantics.requireDeclarationId(node));
            else if (const auto* field = dynamic_cast<ast::FieldDecl*>(&node); field && !field->declarators.empty())
                staticContext = isStatic(semantics.requireDeclarationId(field->declarators.front()));
            else if (dynamic_cast<ast::EnumConstantDecl*>(&node))
                staticContext = true;
            LoweringWalker::declaration(node);
            staticContext = savedStatic;
            owner = savedOwner;
        }

        void LambdaLowering::statement(ast::Statement* node)
        {
            const auto saved = staticContext;
            if (dynamic_cast<ast::ConstructorCallStatement*>(node))
                staticContext = true;
            LoweringWalker::statement(node);
            staticContext = saved;
        }

        bool LambdaLowering::immediate(uptr<ast::Expr>& expr)
        {
            auto* call = dynamic_cast<ast::CallExpr*>(expr.get());
            auto* member = call ? dynamic_cast<ast::MemberAccessExpr*>(call->callee.get()) : nullptr;
            if (!member)
                return false;

            auto* slot = &member->receiver;
            while (auto* paren = dynamic_cast<ast::ParenExpr*>(slot->get()))
                slot = &paren->expression;
            if (auto* cast = dynamic_cast<ast::CastExpr*>(slot->get()); cast
                && semantics.functionalTargets.contains(ast::unparenthesizedExpr(cast->value.get())))
            {
                if (ast::hasTypeAnnotations(cast->castType) || std::ranges::any_of(cast->additionalBounds, ast::hasTypeAnnotations))
                    return false;
                slot = &cast->value;
                while (auto* paren = dynamic_cast<ast::ParenExpr*>(slot->get()))
                    slot = &paren->expression;
            }
            if (const auto* reference = dynamic_cast<const ast::MethodRefExpr*>(slot->get());
                reference && hasReferenceTypeAnnotations(*reference))
                return false;

            const auto target = semantics.functionalTargets.find(slot->get());
            const auto* binding = semantics.findInvocation(*call);
            const auto* method = binding ? std::get_if<SymbolId>(&binding->target) : nullptr;
            if (target == semantics.functionalTargets.end() || !method
                || std::ranges::find(target->second.contracts, *method) == target->second.contracts.end()
                || binding->usesVariableArity)
                return false;

            const auto functional = target->second;
            const auto result = semantics.requireExpressionType(*call);
            LoweringWalker::expression(*slot);

            // An exact static method reference can call the selected method directly.
            // Other references use an ordinary forwarding method for receiver and type adaptation.
            opt<semantic::InvocationInfo> direct;
            if (const auto* reference = dynamic_cast<const ast::MethodRefExpr*>(slot->get());
                reference && reference->methodName && !functional.boundReference)
            {
                const auto& selected = semantics.requireInvocation(*reference);
                if (const auto* id = std::get_if<SymbolId>(&selected.target);
                    id && isStatic(*id) && !selected.usesVariableArity
                    && selected.signature.parameterTypes == functional.signature.parameterTypes
                    && selected.signature.returnType == functional.signature.returnType)
                    direct = selected;
            }

            Function function;
            if (direct)
            {
                auto& reference = dynamic_cast<ast::MethodRefExpr&>(**slot);
                if (reference.exprQualifier)
                    discardConstant(reference.exprQualifier.get());
                if (reference.typeQualifier)
                    discardType(*reference.typeQualifier);
                for (const auto& type : reference.typeArguments)
                    discardType(type);
                semantics.functionalTargets.erase(&reference);
                semantics.invocations.erase(&reference);
                semantics.expressions.erase(&reference);
                semantics.references.erase(&reference);
            } else
            {
                function = implementation(*slot, functional);
            }

            auto arguments = smove(function.captured);
            for (auto& arg : call->arguments)
            {
                expression(arg);
                arguments.push_back(smove(arg));
            }
            slot->reset();
            discardConstant(call->callee.get());

            uptr<ast::CallExpr> replacement;
            if (direct)
            {
                const auto host = semantics.requireSymbol(std::get<SymbolId>(direct->target)).owner;
                replacement = TypedLoweringWalker::call(smove(*direct), typeName(host), result);
                replacement->arguments = smove(arguments);
            } else
            {
                auto receiver = function.needsInstance ? smove(function.instance)
                    : typeName(semantics.requireSymbol(function.implementation).owner);
                replacement = invoke(function, smove(receiver), smove(arguments), result);
            }
            replacement->range = call->range;
            semantics.expressions.erase(call);
            semantics.invocations.erase(call);
            semantics.references.erase(call);
            expr = smove(replacement);
            return true;
        }

        void LambdaLowering::expression(uptr<ast::Expr>& expr)
        {
            if (inlineImmediate && immediate(expr))
                return;
            LoweringWalker::expression(expr);
            if (!expr)
                return;
            const auto binding = semantics.functionalTargets.find(expr.get());
            if (binding == semantics.functionalTargets.end())
                return;
            const auto target = binding->second;
            const auto type = semantics.requireExpressionType(*expr);
            auto function = implementation(expr, target);
            auto creation = adapter(smove(function), target, type);
            creation->range = expr->range;
            if (auto* reference = dynamic_cast<ast::MethodRefExpr*>(expr.get()); reference && hasReferenceTypeAnnotations(*reference))
            {
                auto& allocation = static_cast<ast::NewExpr&>(*creation);
                allocation.loweredReference.reset(static_cast<ast::MethodRefExpr*>(expr.release()));
            }
            expr = smove(creation);
        }

        void LambdaLowering::lower(std::map<Path, ast::ParserResult>& units)
        {
            for (auto& [path, unit] : units)
            {
                walk(unit.compilationUnit);
                for (auto& cls : classes)
                    unit.compilationUnit.decls.push_back(smove(cls));
                classes.clear();
            }
            for (auto& [id, declarations] : methods)
                for (auto& declaration : declarations)
                    owners.at(id)->members.push_back(smove(declaration));
        }
    }

    void ASTTransformer::lowerLambdas()
    {
        LambdaLowering lowering(semantics, optimizations.contains(JavacOptimization::InlineImmediateLambdas));
        lowering.lower(parserResults);
    }
}
