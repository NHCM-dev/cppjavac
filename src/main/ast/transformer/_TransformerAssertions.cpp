#include "ASTTransformer.h"
#include "main/core/def/GeneratedNames.h"
#include "TypedLoweringWalker.h"

#include <utility>

#include "main/bytecode/defs/ClassFileDef.h"

namespace javac
{
    class AssertionLowering : public TypedLoweringWalker
    {
    public:
        explicit AssertionLowering(semantic::SemanticResult& semantics) : TypedLoweringWalker(semantics) {}

    protected:
        using SymbolId = semantic::SymbolId;

        struct Owner
        {
            SymbolId type;
            SymbolId topLevel;
            SymbolId disabled = SymbolId::Invalid;
            uptr<ast::FieldDecl> field;
        };

        Owner* owner = nullptr;

        void declaration(ast::Decl& node) override;
        void expression(uptr<ast::Expr>& expr) override;
        void rewriteStatement(uptr<ast::Statement>& node) override;
        void declareFlag();
        void installFlag(std::vector<uptr<ast::Decl>>& members);
        void writeClassType(ast::TypeNode& node, SymbolId symbol, TypeId type);
        uptr<ast::MemberAccessExpr> flagAccess();
        uptr<ast::UnaryExpr> negate(uptr<ast::Expr> value);
        uptr<ast::NewExpr> makeError(uptr<ast::Expr> detail);
    };

    void AssertionLowering::declaration(ast::Decl& node)
    {
        auto* type = dynamic_cast<ast::TypeDecl*>(&node);
        const auto symbol = type ? semantics.findDeclarationId(*type) : std::nullopt;
        if (!symbol)
        {
            LoweringWalker::declaration(node);
            return;
        }
        Owner context{.type = *symbol, .topLevel = owner ? owner->topLevel : *symbol};
        Owner* enclosing = std::exchange(owner, &context);
        LoweringWalker::declaration(node);
        installFlag(type->members);
        owner = enclosing;
    }

    void AssertionLowering::expression(uptr<ast::Expr>& expr)
    {
        auto* creation = dynamic_cast<ast::NewExpr*>(expr.get());
        const auto symbol = creation && creation->members ? semantics.findDeclarationId(*creation) : std::nullopt;
        if (!symbol)
        {
            LoweringWalker::expression(expr);
            return;
        }

        // Qualifiers and constructor arguments still belong to the enclosing class.
        expression(creation->qualifier);
        arguments(*creation, creation->arguments);
        Owner context{.type = *symbol, .topLevel = owner ? owner->topLevel : *symbol};
        Owner* enclosing = std::exchange(owner, &context);
        for (auto& member : *creation->members)
            declaration(*member);
        installFlag(*creation->members);
        owner = enclosing;
    }

    void AssertionLowering::declareFlag()
    {
        const auto& type = semantics.requireTypeSymbol(owner->type);
        auto field = makeUniq<ast::FieldDecl>();
        const auto boolean = internType(PrimitiveType::Boolean);
        field->type.objectType = ast::ObjectType::Primitive;
        field->type.primitiveType = PrimitiveType::Boolean;
        semantics.writtenTypes.emplace(&field->type, boolean);

        const std::vector flags{type.kind == semantic::TypeDeclarationKind::Interface
            ? FlagType::Public : FlagType::Private, FlagType::Static, FlagType::Final};
        for (FlagType flag : flags)
            field->modifiers.emplace_back().flagType = flag;
        auto& variable = field->declarators.emplace_back();
        variable.name = generated::ASSERTIONS_DISABLED;
        owner->disabled = bindVariable(variable, type.memberScope, variable.name,
            semantic::VariableSymbol{.kind = semantic::VariableKind::Field, .type = boolean}, flags);
        owner->field = smove(field);
    }

    void AssertionLowering::writeClassType(ast::TypeNode& node, SymbolId symbol, TypeId type)
    {
        ustr_view tail = semantics.requireTypeSymbol(symbol).canonicalName;
        while (!tail.empty())
        {
            const auto dot = tail.find(u'.');
            node.nameParts.emplace_back().name = tail.substr(0, dot);
            if (dot == ustr_view::npos)
                break;
            tail.remove_prefix(dot + 1);
        }
        semantics.writtenTypes.emplace(&node, type);
    }

    uptr<ast::MemberAccessExpr> AssertionLowering::flagAccess()
    {
        auto qualifier = makeUniq<ast::NameExpr>();
        qualifier->name = semantics.requireSymbol(owner->type).name;
        const auto type = internType(semantic::DeclaredType{.declaration = owner->type});
        semantics.references.emplace(qualifier.get(), owner->type);
        semantics.expressions.emplace(qualifier.get(), semantic::ExpressionInfo{.type = type});

        auto access = makeUniq<ast::MemberAccessExpr>();
        access->receiver = smove(qualifier);
        access->name = semantics.requireSymbol(owner->disabled).name;
        semantics.references.emplace(access.get(), owner->disabled);
        semantics.expressions.emplace(access.get(), semantic::ExpressionInfo{.type = internType(PrimitiveType::Boolean)});
        return access;
    }

    uptr<ast::UnaryExpr> AssertionLowering::negate(uptr<ast::Expr> value)
    {
        auto result = makeUniq<ast::UnaryExpr>();
        result->op = ast::UnaryOp::Not;
        result->range = value->range;
        result->operand = smove(value);
        semantics.expressions.emplace(result.get(), semantic::ExpressionInfo{.type = internType(PrimitiveType::Boolean)});
        return result;
    }

    void AssertionLowering::installFlag(std::vector<uptr<ast::Decl>>& members)
    {
        if (!owner->field)
            return;

        auto status = runtimeMethod(JAVA_LANG_CLASS, u"desiredAssertionStatus", 0);
        auto literal = makeUniq<ast::ClassLiteralExpr>();
        const auto topType = internType(semantic::DeclaredType{.declaration = owner->topLevel});
        writeClassType(literal->type, owner->topLevel, topType);
        semantics.expressions.emplace(literal.get(), semantic::ExpressionInfo{.type = status.receiverType});
        const auto boolean = status.signature.returnType;
        auto assign = makeUniq<ast::AssignExpr>();
        assign->op = ast::AssignOp::Assign;
        assign->left = flagAccess();
        assign->right = negate(call(smove(status), smove(literal), boolean));
        semantics.expressions.emplace(assign.get(), semantic::ExpressionInfo{.type = boolean});
        auto store = makeUniq<ast::ExprStatement>();
        store->expression = smove(assign);

        // Set the flag before user static initializers. Its JVM default false enables assertions
        // if superclass initialization calls back into this class before its own initialization starts.
        for (auto& member : members)
        {
            auto* initializer = dynamic_cast<ast::InitializerDecl*>(member.get());
            if (!initializer || !initializer->isStatic)
                continue;
            const auto symbol = semantics.findDeclarationId(*initializer);
            if (symbol && semantics.requireSymbol(*symbol).name == bc::CLINIT_METHOD)
            {
                initializer->body->statements.insert(initializer->body->statements.begin(), smove(store));
                break;
            }
        }

        if (store)
        {
            auto initializer = makeUniq<ast::InitializerDecl>();
            initializer->isStatic = true;
            initializer->body = makeUniq<ast::BlockStatement>();
            initializer->body->statements.push_back(smove(store));
            const auto typeScope = semantics.requireTypeSymbol(owner->type).memberScope;
            const auto scope = addScope(*initializer, semantic::ScopeKind::Initializer, typeScope);
            semantics.scopes.at(scope).staticContext = true;
            addScope(*initializer->body, semantic::ScopeKind::Block, scope);
            bindSymbol(*initializer, semantic::SymbolRecord{
                .name = ustr(bc::CLINIT_METHOD), .owner = owner->type, .modifiers = {FlagType::Static},
                .data = semantic::ExecutableSymbol{.returnType = internType(semantic::SpecialType::Void)}
            });
            members.insert(members.begin(), smove(initializer));
        }
        members.insert(members.begin(), smove(owner->field));
    }

    uptr<ast::NewExpr> AssertionLowering::makeError(uptr<ast::Expr> detail)
    {
        const SymbolId error = semantics.classes.at(ustr(JAVA_LANG_ASSERTION_ERROR));
        const auto errorType = internType(semantic::DeclaredType{.declaration = error});
        auto creation = makeUniq<ast::NewExpr>();
        writeClassType(creation->type, error, errorType);
        semantics.expressions.emplace(creation.get(), semantic::ExpressionInfo{.type = errorType});

        opt<PrimitiveType> primitive;
        if (detail)
        {
            const auto& type = semantics.requireType(semantics.requireExpressionType(*detail));
            if (const auto* value = std::get_if<PrimitiveType>(&type))
                primitive = *value == PrimitiveType::Byte || *value == PrimitiveType::Short ? PrimitiveType::Int : *value;
            creation->arguments.push_back(smove(detail));
        }

        for (const SymbolId candidate : semantics.requireTypeSymbol(error).constructors)
        {
            const auto& constructor = semantics.requireExecutable(candidate);
            if (constructor.parameters.size() != creation->arguments.size())
                continue;
            semantic::ExecutableSignature signature;
            if (!creation->arguments.empty())
            {
                const auto parameter = semantics.requireParameter(constructor, 0).type;
                const auto& type = semantics.requireType(parameter);
                if (primitive ? !std::holds_alternative<PrimitiveType>(type) || std::get<PrimitiveType>(type) != *primitive
                    : !std::holds_alternative<semantic::DeclaredType>(type)
                        || semantics.requireDeclaredTypeSymbol(parameter).canonicalName != JAVA_LANG_OBJECT)
                    continue;
                signature.parameterTypes.push_back(parameter);
            }
            semantics.references.emplace(creation.get(), candidate);
            semantics.invocations.emplace(creation.get(), semantic::InvocationInfo{
                .target = candidate, .receiverType = errorType, .signature = smove(signature)
            });
            return creation;
        }
        throw std::logic_error("Missing AssertionError constructor for lowering");
    }

    void AssertionLowering::rewriteStatement(uptr<ast::Statement>& node)
    {
        LoweringWalker::rewriteStatement(node);
        auto* assertion = dynamic_cast<ast::AssertStatement*>(node.get());
        if (!assertion)
            return;
        if (!owner || !semantics.findExpression(*assertion->condition))
            throw std::logic_error("Missing semantic bindings for assert");

        if (!owner->field)
            declareFlag();

        auto enabledAndFalse = makeUniq<ast::LogicalExpr>();
        enabledAndFalse->op = ast::LogicalOp::And;
        enabledAndFalse->left = negate(flagAccess());
        enabledAndFalse->right = negate(smove(assertion->condition));
        semantics.expressions.emplace(enabledAndFalse.get(), semantic::ExpressionInfo{.type = internType(PrimitiveType::Boolean)});

        auto failure = makeUniq<ast::ThrowStatement>();
        failure->range = assertion->range;
        failure->value = makeError(smove(assertion->message));
        auto guard = makeUniq<ast::IfStatement>();
        guard->range = assertion->range;
        guard->condition = smove(enabledAndFalse);
        guard->thenBranch = smove(failure);
        node = smove(guard);
    }

    void ASTTransformer::lowerAssertions(ast::ParserResult& parserResult)
    {
        AssertionLowering lowering(semantics);
        lowering.walk(parserResult.compilationUnit);
    }
}
