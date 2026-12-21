#include "ASTTransformer.h"
#include "main/core/def/GeneratedNames.h"
#include "TypedLoweringWalker.h"

#include <iterator>
#include <utility>

namespace javac
{
    static ustr enumParameterName(std::size_t index)
    {
        const auto digits = std::to_string(index);
        return generated::ARG_PREFIX + ustr(digits.begin(), digits.end());
    }

    class EnumLowering : public TypedLoweringWalker
    {
    public:
        explicit EnumLowering(semantic::SemanticResult& semantics) : TypedLoweringWalker(semantics) {}

    protected:
        using ScopeId = semantic::ScopeId;
        using SymbolId = semantic::SymbolId;

        void declaration(ast::Decl& node) override;
        void lowerEnum(ast::EnumDecl& node);
        void writtenType(ast::TypeNode& node, TypeId type);
        TypeId classType(SymbolId symbol);
        TypeId erasedType(TypeId type);
        SymbolId addExecutable(ast::Decl& node, SymbolId owner, ustr name, semantic::ExecutableKind kind,
            const std::vector<FlagType>& flags, SymbolId existing);
        SymbolId parameter(std::vector<uptr<ast::ParameterDecl>>& parameters, ScopeId scope, TypeId type, ustr name);
        uptr<ast::ConstructorDecl> constructor(SymbolId owner, ustr name, SymbolId existing,
            const std::vector<FlagType>& flags);
        void addEnumParameters(ast::ConstructorDecl& node, TypeId parent, SymbolId baseConstructor);
        void forwardConstructor(ast::ConstructorDecl& node, bool isSuper, SymbolId target, TypeId receiver,
            const std::vector<TypeId>& types, std::vector<uptr<ast::Expr>> args);
        uptr<ast::ClassDecl> constantClass(ast::EnumConstantDecl& constant, ast::EnumDecl& enumeration,
            TypeId enumType, SymbolId target, SymbolId& subclassConstructor,
            std::unordered_map<SymbolId, SymbolId>& bridges);
        void moveConstantAnnotations(ast::EnumConstantDecl& source, ast::FieldDecl& field);
        uptr<ast::FieldDecl> field(TypeId type, ustr name, const std::vector<FlagType>& flags, uptr<ast::Expr> initial);
        uptr<ast::NameExpr> className(SymbolId owner);
        uptr<ast::MemberAccessExpr> staticField(SymbolId field);
        uptr<ast::IntExpr> integer(jint value);
        uptr<ast::StringExpr> string(ustr value);
        uptr<ast::MemberAccessExpr> length(uptr<ast::Expr> array);
        uptr<ast::MethodDecl> enumMethod(SymbolId owner, SymbolId method);
        void emitValues(ast::MethodDecl& method, SymbolId backing, TypeId element, TypeId array);
        void emitValueOf(ast::MethodDecl& method, TypeId enumType, SymbolId name);
    };

    semantic::TypeId EnumLowering::classType(SymbolId symbol)
    {
        return internType(semantic::DeclaredType{.declaration = symbol});
    }

    semantic::TypeId EnumLowering::erasedType(TypeId type)
    {
        const TypeId bound = erasureBound(type);
        if (bound == TypeId::Invalid)
            return classType(semantics.classes.at(ustr(JAVA_LANG_OBJECT)));
        if (const auto* array = std::get_if<semantic::ArrayType>(&semantics.requireType(bound)))
            return internType(semantic::ArrayType{.component = erasedType(array->component)});
        if (const auto* declared = std::get_if<semantic::DeclaredType>(&semantics.requireType(bound)))
            return classType(declared->declaration);
        return bound;
    }

    void EnumLowering::writtenType(ast::TypeNode& node, TypeId type)
    {
        semantics.writtenTypes.emplace(&node, type);
        const auto& record = semantics.requireType(type);
        if (const auto* primitive = std::get_if<PrimitiveType>(&record))
        {
            node.objectType = ast::ObjectType::Primitive;
            node.primitiveType = *primitive;
        } else if (const auto* array = std::get_if<semantic::ArrayType>(&record))
        {
            node.objectType = ast::ObjectType::Array;
            node.dimensions.emplace_back();
            node.elementType = makeUniq<ast::TypeNode>();
            writtenType(*node.elementType, array->component);
        } else if (const auto* declared = std::get_if<semantic::DeclaredType>(&record))
        {
            node.objectType = ast::ObjectType::Class;
            ustr_view name = semantics.requireTypeSymbol(declared->declaration).canonicalName;
            for (;;)
            {
                const auto dot = name.find(u'.');
                node.nameParts.emplace_back().name = name.substr(0, dot);
                if (dot == ustr_view::npos)
                    break;
                name.remove_prefix(dot + 1);
            }
        } else
        {
            node.objectType = ast::ObjectType::Inferred;
        }
    }

    EnumLowering::SymbolId EnumLowering::addExecutable(ast::Decl& node, SymbolId owner, ustr name,
        semantic::ExecutableKind kind, const std::vector<FlagType>& flags, SymbolId existing)
    {
        const auto typeScope = semantics.requireTypeSymbol(owner).memberScope;
        const auto id = existing != SymbolId::Invalid ? existing : bindSymbol(node, semantic::SymbolRecord{
            .name = smove(name), .owner = owner, .modifiers = flags,
            .data = semantic::ExecutableSymbol{.kind = kind, .returnType = internType(semantic::SpecialType::Void)}
        });
        semantics.declarations.insert_or_assign(&node, id);
        auto& symbol = semantics.symbols.at(id);
        const auto unit = std::get<semantic::SourceDeclaration>(semantics.requireSymbol(owner).origin).unit;
        symbol.origin = semantic::SourceDeclaration{.unit = unit, .node = &node};
        const auto scope = addScope(node, semantic::ScopeKind::Executable, typeScope);
        auto& executableScope = semantics.scopes.at(scope);
        executableScope.owner = id;
        executableScope.staticContext = std::ranges::find(flags, FlagType::Static) != flags.end();
        return id;
    }

    EnumLowering::SymbolId EnumLowering::parameter(std::vector<uptr<ast::ParameterDecl>>& parameters,
        ScopeId scope, TypeId type, ustr name)
    {
        auto node = makeUniq<ast::ParameterDecl>();
        node->name = smove(name);
        writtenType(node->type.emplace(), type);
        const auto id = bindVariable(*node, scope, node->name,
            semantic::VariableSymbol{.kind = semantic::VariableKind::Parameter, .type = type});
        parameters.push_back(smove(node));
        return id;
    }

    uptr<ast::ConstructorDecl> EnumLowering::constructor(SymbolId owner, ustr name, SymbolId existing,
        const std::vector<FlagType>& flags)
    {
        auto node = makeUniq<ast::ConstructorDecl>();
        node->name = smove(name);
        for (auto flag : flags)
            node->modifiers.emplace_back().flagType = flag;
        const auto id = addExecutable(*node, owner, node->name, semantic::ExecutableKind::Constructor, flags, existing);
        if (existing == SymbolId::Invalid)
            std::get<semantic::TypeSymbol>(semantics.symbols.at(owner).data).constructors.push_back(id);
        node->body = makeUniq<ast::BlockStatement>();
        addScope(*node->body, semantic::ScopeKind::Block, semantics.requireIntroducedScopeId(*node));
        return node;
    }

    void EnumLowering::forwardConstructor(ast::ConstructorDecl& node, bool isSuper, SymbolId target, TypeId receiver,
        const std::vector<TypeId>& types, std::vector<uptr<ast::Expr>> args)
    {
        auto call = makeUniq<ast::ConstructorCallStatement>();
        call->isSuper = isSuper;
        call->arguments = smove(args);
        semantics.references.emplace(call.get(), target);
        semantics.invocations.emplace(call.get(), semantic::InvocationInfo{
            .target = target, .receiverType = receiver,
            .signature = {.parameterTypes = types, .returnType = internType(semantic::SpecialType::Void)}
        });
        node.body->statements.insert(node.body->statements.begin(), smove(call));
    }

    void EnumLowering::addEnumParameters(ast::ConstructorDecl& node, TypeId parent, SymbolId baseConstructor)
    {
        const auto id = semantics.requireDeclarationId(node);
        const auto scope = semantics.requireIntroducedScopeId(node);
        const auto text = classType(semantics.classes.at(ustr(JAVA_LANG_STRING)));
        const auto index = internType(PrimitiveType::Int);
        const std::vector hiddenTypes{text, index};
        std::vector<uptr<ast::ParameterDecl>> hidden;
        const auto name = parameter(hidden, scope, text, generated::ENUM_NAME);
        const auto ordinal = parameter(hidden, scope, index, generated::ENUM_ORDINAL);
        auto& executable = std::get<semantic::ExecutableSymbol>(semantics.symbols.at(id).data);
        executable.parameters.insert(executable.parameters.begin(), {name, ordinal});
        node.parameters.insert(node.parameters.begin(), std::make_move_iterator(hidden.begin()),
            std::make_move_iterator(hidden.end()));

        std::vector<uptr<ast::Expr>> args;
        args.push_back(local(name));
        args.push_back(local(ordinal));
        if (!node.body->statements.empty())
        {
            auto* call = dynamic_cast<ast::ConstructorCallStatement*>(node.body->statements.front().get());
            if (call && !call->isSuper)
            {
                call->arguments.insert(call->arguments.begin(), std::make_move_iterator(args.begin()),
                    std::make_move_iterator(args.end()));
                auto& signature = semantics.invocations.at(call).signature;
                signature.parameterTypes.insert(signature.parameterTypes.begin(), hiddenTypes.begin(), hiddenTypes.end());
                return;
            }
        }
        forwardConstructor(node, true, baseConstructor, parent, hiddenTypes, smove(args));
    }

    uptr<ast::ClassDecl> EnumLowering::constantClass(ast::EnumConstantDecl& constant, ast::EnumDecl& enumeration,
        TypeId enumType, SymbolId target, SymbolId& subclassConstructor,
        std::unordered_map<SymbolId, SymbolId>& bridges)
    {
        const auto constantScope = semantics.requireIntroducedScopeId(constant);
        const auto subclass = semantics.requireScope(constantScope).owner;
        const auto enumOwner = semantics.requireDeclarationId(enumeration);
        auto type = makeUniq<ast::ClassDecl>();
        const auto& binaryName = semantics.requireTypeSymbol(subclass).binaryName;
        type->name = binaryName.substr(binaryName.find_last_of(u'.') + 1);
        type->modifiers.emplace_back().flagType = FlagType::Final;
        type->members = smove(*constant.members);
        constant.members->clear();
        writtenType(type->superClass.emplace(), enumType);
        semantics.declarations.emplace(type.get(), subclass);
        semantics.introducedScopes.erase(&constant);
        semantics.introducedScopes.emplace(type.get(), constantScope);
        auto& subclassSymbol = semantics.symbols.at(subclass);
        std::get<semantic::SourceDeclaration>(subclassSymbol.origin).node = type.get();
        subclassSymbol.modifiers.push_back(FlagType::Final);
        subclassSymbol.modifiers.push_back(FlagType::Static);

        std::vector<TypeId> types;
        for (const auto id : semantics.requireExecutable(target).parameters)
            types.push_back(erasedType(semantics.requireVariable(id).type));

        // Java 8/9 classfiles require a package-visible bridge to the enum's private constructor.
        // Its leading int keeps its descriptor distinct from every source constructor's hidden String,int prefix.
        const TypeId intType = internType(PrimitiveType::Int);
        auto [bridge, inserted] = bridges.try_emplace(target);
        if (inserted)
        {
            auto accessor = constructor(enumOwner, enumeration.name, SymbolId::Invalid, {});
            bridge->second = semantics.requireDeclarationId(*accessor);
            const auto scope = semantics.requireIntroducedScopeId(*accessor);
            auto& parameters = std::get<semantic::ExecutableSymbol>(semantics.symbols.at(bridge->second).data).parameters;
            parameters.push_back(parameter(accessor->parameters, scope, intType, generated::ENUM_BRIDGE));
            std::vector<uptr<ast::Expr>> args;
            for (std::size_t i = 0; i < types.size(); ++i)
            {
                const auto param = parameter(accessor->parameters, scope, types[i],
                    enumParameterName(i));
                parameters.push_back(param);
                args.push_back(local(param));
            }
            forwardConstructor(*accessor, false, target, enumType, types, smove(args));
            enumeration.members.push_back(smove(accessor));
        }

        auto ctor = constructor(subclass, type->name, SymbolId::Invalid, {});
        subclassConstructor = semantics.requireDeclarationId(*ctor);
        const auto scope = semantics.requireIntroducedScopeId(*ctor);
        auto& parameters = std::get<semantic::ExecutableSymbol>(semantics.symbols.at(subclassConstructor).data).parameters;
        std::vector<uptr<ast::Expr>> args;
        args.push_back(integer(0));
        for (std::size_t i = 0; i < types.size(); ++i)
        {
            const auto param = parameter(ctor->parameters, scope, types[i], enumParameterName(i));
            parameters.push_back(param);
            args.push_back(local(param));
        }
        types.insert(types.begin(), intType);
        forwardConstructor(*ctor, true, bridge->second, enumType, types, smove(args));
        type->members.insert(type->members.begin(), smove(ctor));
        return type;
    }

    void EnumLowering::moveConstantAnnotations(ast::EnumConstantDecl& source, ast::FieldDecl& field)
    {
        field.modifiers.reserve(field.modifiers.size() + source.annotations.size());
        for (auto& annotation : source.annotations)
        {
            auto& modifier = field.modifiers.emplace_back();
            modifier.range = annotation.range;
            auto& moved = modifier.annotation.emplace(smove(annotation));
            if (auto reference = semantics.references.extract(&annotation); !reference.empty())
            {
                reference.key() = &moved;
                semantics.references.insert(smove(reference));
            }
            if (auto expression = semantics.expressions.extract(&annotation); !expression.empty())
            {
                expression.key() = &moved;
                semantics.expressions.insert(smove(expression));
            }
        }
        source.annotations.clear();
    }

    uptr<ast::FieldDecl> EnumLowering::field(TypeId type, ustr name, const std::vector<FlagType>& flags,
        uptr<ast::Expr> initial)
    {
        auto result = makeUniq<ast::FieldDecl>();
        writtenType(result->type, type);
        for (auto flag : flags)
            result->modifiers.emplace_back().flagType = flag;
        auto& variable = result->declarators.emplace_back();
        variable.name = smove(name);
        variable.initializer = smove(initial);
        return result;
    }

    uptr<ast::NameExpr> EnumLowering::className(SymbolId owner)
    {
        auto node = makeUniq<ast::NameExpr>();
        node->name = semantics.requireSymbol(owner).name;
        semantics.references.emplace(node.get(), owner);
        semantics.expressions.emplace(node.get(), semantic::ExpressionInfo{.type = classType(owner)});
        return node;
    }

    uptr<ast::MemberAccessExpr> EnumLowering::staticField(SymbolId id)
    {
        auto node = makeUniq<ast::MemberAccessExpr>();
        const auto& symbol = semantics.requireSymbol(id);
        node->name = symbol.name;
        node->receiver = className(symbol.owner);
        semantics.references.emplace(node.get(), id);
        semantics.expressions.emplace(node.get(), semantic::ExpressionInfo{.type = semantics.requireVariable(id).type});
        return node;
    }

    uptr<ast::IntExpr> EnumLowering::integer(jint value)
    {
        auto node = makeUniq<ast::IntExpr>();
        node->value = value;
        semantics.expressions.emplace(node.get(), semantic::ExpressionInfo{
            .type = internType(PrimitiveType::Int), .constantValue = value
        });
        return node;
    }

    uptr<ast::StringExpr> EnumLowering::string(ustr value)
    {
        auto node = makeUniq<ast::StringExpr>();
        node->value = smove(value);
        semantics.expressions.emplace(node.get(), semantic::ExpressionInfo{
            .type = classType(semantics.classes.at(ustr(JAVA_LANG_STRING))), .constantValue = node->value
        });
        return node;
    }

    uptr<ast::MemberAccessExpr> EnumLowering::length(uptr<ast::Expr> array)
    {
        auto node = makeUniq<ast::MemberAccessExpr>();
        node->receiver = smove(array);
        node->name = u"length";
        semantics.expressions.emplace(node.get(), semantic::ExpressionInfo{.type = internType(PrimitiveType::Int)});
        return node;
    }

    uptr<ast::MethodDecl> EnumLowering::enumMethod(SymbolId owner, SymbolId method)
    {
        auto node = makeUniq<ast::MethodDecl>();
        node->name = semantics.requireSymbol(method).name;
        const std::vector flags{FlagType::Public, FlagType::Static};
        for (auto flag : flags)
            node->modifiers.emplace_back().flagType = flag;
        writtenType(node->returnType, semantics.requireExecutable(method).returnType);
        addExecutable(*node, owner, node->name, semantic::ExecutableKind::Method, flags, method);
        node->body = makeUniq<ast::BlockStatement>();
        addScope(*node->body, semantic::ScopeKind::Block, semantics.requireIntroducedScopeId(*node));
        return node;
    }

    void EnumLowering::emitValues(ast::MethodDecl& method, SymbolId backing, TypeId element, TypeId array)
    {
        const auto scope = semantics.requireIntroducedScopeId(*method.body);
        auto copy = makeUniq<ast::NewArrayExpr>();
        writtenType(copy->elementType, element);
        copy->dimensions.emplace_back().sizeExpr = length(staticField(backing));
        semantics.expressions.emplace(copy.get(), semantic::ExpressionInfo{.type = array});
        auto localDeclaration = makeUniq<ast::VariableDecl>();
        const auto result = declareLocal(*localDeclaration, scope, generated::ENUM_COPY, array, smove(copy));
        auto declaration = makeUniq<ast::DeclStatement>();
        declaration->declaration = smove(localDeclaration);
        method.body->statements.push_back(smove(declaration));

        auto runtime = runtimeMethod(JAVA_LANG_SYSTEM, u"arraycopy", 5);
        const auto systemClass = std::get<semantic::SymbolId>(runtime.target);
        const auto returnType = runtime.signature.returnType;
        auto copyContents = call(smove(runtime), className(semantics.requireSymbol(systemClass).owner), returnType);
        copyContents->arguments.push_back(staticField(backing));
        copyContents->arguments.push_back(integer(0));
        copyContents->arguments.push_back(local(result));
        copyContents->arguments.push_back(integer(0));
        copyContents->arguments.push_back(length(staticField(backing)));
        auto copyStatement = makeUniq<ast::ExprStatement>();
        copyStatement->expression = smove(copyContents);
        method.body->statements.push_back(smove(copyStatement));

        auto ret = makeUniq<ast::ReturnStatement>();
        ret->value = local(result);
        method.body->statements.push_back(smove(ret));
    }

    void EnumLowering::emitValueOf(ast::MethodDecl& method, TypeId enumType, SymbolId name)
    {
        auto literal = makeUniq<ast::ClassLiteralExpr>();
        writtenType(literal->type, enumType);
        semantics.expressions.emplace(literal.get(), semantic::ExpressionInfo{
            .type = classType(semantics.classes.at(ustr(JAVA_LANG_CLASS)))
        });
        auto runtime = runtimeMethod(JAVA_LANG_ENUM, u"valueOf", 2);
        const auto base = semantics.requireSymbol(std::get<semantic::SymbolId>(runtime.target)).owner;
        const auto returnType = classType(base);
        auto lookup = call(smove(runtime), className(base), returnType);
        lookup->arguments.push_back(smove(literal));
        lookup->arguments.push_back(local(name));
        auto cast = makeUniq<ast::ConversionExpr>();
        cast->kind = ast::ConversionKind::CheckCast;
        cast->value = smove(lookup);
        semantics.expressions.emplace(cast.get(), semantic::ExpressionInfo{.type = enumType, .targetType = enumType});
        auto ret = makeUniq<ast::ReturnStatement>();
        ret->value = smove(cast);
        method.body->statements.push_back(smove(ret));
    }

    void EnumLowering::lowerEnum(ast::EnumDecl& node)
    {
        const auto owner = semantics.requireDeclarationId(node);
        const auto& type = semantics.requireTypeSymbol(owner);
        const auto enumType = classType(owner);
        const auto parent = type.superclass;
        const auto array = internType(semantic::ArrayType{.component = enumType});
        const auto intType = internType(PrimitiveType::Int);
        const auto textType = classType(semantics.classes.at(ustr(JAVA_LANG_STRING)));
        const auto base = std::get<semantic::DeclaredType>(semantics.requireType(parent)).declaration;
        const auto baseCtor = semantics.requireTypeSymbol(base).constructors.front();
        if (std::ranges::none_of(node.members, [](const auto& member)
            { return dynamic_cast<const ast::ConstructorDecl*>(member.get()) != nullptr; }))
            node.members.push_back(constructor(owner, node.name, type.constructors.front(), {FlagType::Private}));
        for (auto& member : node.members)
            if (auto* ctor = dynamic_cast<ast::ConstructorDecl*>(member.get()))
                addEnumParameters(*ctor, parent, baseCtor);

        auto all = makeUniq<ast::NewArrayExpr>();
        writtenType(all->elementType, enumType);
        all->dimensions.emplace_back();
        all->initializer = makeUniq<ast::ArrayInitializerExpr>();
        semantics.expressions.emplace(all.get(), semantic::ExpressionInfo{.type = array});
        semantics.expressions.emplace(all->initializer.get(), semantic::ExpressionInfo{.type = array});
        std::vector<uptr<ast::Decl>> fields;
        std::unordered_map<SymbolId, SymbolId> bridges;
        for (std::size_t ordinal = 0; ordinal < node.constants.size(); ++ordinal)
        {
            auto& constant = node.constants[ordinal];
            const auto id = semantics.requireDeclarationId(constant);
            auto binding = semantics.invocations.extract(&constant);
            if (binding.empty())
                throw std::logic_error("Missing enum constant constructor binding");
            semantics.references.erase(&constant);
            const auto target = std::get<SymbolId>(binding.mapped().target);

            TypeId allocatedType = enumType;
            if (constant.members)
            {
                SymbolId subclassConstructor;
                auto subclass = constantClass(constant, node, enumType, target, subclassConstructor, bridges);
                allocatedType = classType(semantics.requireDeclarationId(*subclass));
                binding.mapped().target = subclassConstructor;
                node.members.push_back(smove(subclass));
            }
            auto creation = makeUniq<ast::NewExpr>();
            creation->range = constant.range;
            writtenType(creation->type, allocatedType);
            creation->arguments.push_back(string(constant.name));
            creation->arguments.push_back(integer(static_cast<jint>(ordinal)));
            creation->arguments.insert(creation->arguments.end(), std::make_move_iterator(constant.constructorArgs.begin()),
                std::make_move_iterator(constant.constructorArgs.end()));
            constant.constructorArgs.clear();
            binding.mapped().receiverType = allocatedType;
            auto& types = binding.mapped().signature.parameterTypes;
            types.insert(types.begin(), {textType, intType});
            binding.key() = creation.get();
            semantics.references.emplace(creation.get(), std::get<SymbolId>(binding.mapped().target));
            semantics.invocations.insert(smove(binding));
            semantics.expressions.emplace(creation.get(), semantic::ExpressionInfo{.type = allocatedType});
            auto variable = field(enumType, constant.name, semantics.requireSymbol(id).modifiers, smove(creation));
            variable->range = constant.range;
            variable->declarators.front().range = constant.range;
            moveConstantAnnotations(constant, *variable);
            semantics.declarations.emplace(&variable->declarators.front(), id);
            all->initializer->elements.push_back(staticField(id));
            fields.push_back(smove(variable));
        }

        const std::vector flags{FlagType::Private, FlagType::Static, FlagType::Final};
        auto backing = field(array, generated::ENUM_VALUES, flags, smove(all));
        const auto& variable = backing->declarators.front();
        const auto backingId = bindVariable(variable, type.memberScope, variable.name,
            semantic::VariableSymbol{.kind = semantic::VariableKind::Field, .type = array}, flags);
        fields.push_back(smove(backing));
        node.members.insert(node.members.begin(), std::make_move_iterator(fields.begin()), std::make_move_iterator(fields.end()));

        auto values = enumMethod(owner, type.enumValuesMethod);
        emitValues(*values, backingId, enumType, array);
        node.members.push_back(smove(values));
        auto valueOf = enumMethod(owner, type.enumValueOfMethod);
        const auto scope = semantics.requireIntroducedScopeId(*valueOf);
        auto name = makeUniq<ast::ParameterDecl>();
        name->name = generated::ENUM_VALUE_OF_NAME;
        writtenType(name->type.emplace(), textType);
        const auto nameId = semantics.requireExecutable(type.enumValueOfMethod).parameters.front();
        semantics.declarations.emplace(name.get(), nameId);
        semantics.scopes.at(scope).variables[name->name].push_back(semantic::ScopeEntry{.symbol = nameId});
        valueOf->parameters.push_back(smove(name));
        emitValueOf(*valueOf, enumType, nameId);
        node.members.push_back(smove(valueOf));
    }

    void EnumLowering::declaration(ast::Decl& node)
    {
        if (auto* enumeration = dynamic_cast<ast::EnumDecl*>(&node))
            lowerEnum(*enumeration);
        LoweringWalker::declaration(node);
    }

    void ASTTransformer::lowerEnums(ast::ParserResult& parserResult)
    {
        EnumLowering lowering(semantics);
        lowering.walk(parserResult.compilationUnit);
    }
}
