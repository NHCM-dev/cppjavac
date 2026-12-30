#include "ASTTransformer.h"
#include "main/core/def/GeneratedNames.h"
#include "TypedLoweringWalker.h"

#include <map>
#include <utility>

namespace javac
{
    class SwitchLowering : public TypedLoweringWalker
    {
    public:
        explicit SwitchLowering(semantic::SemanticResult& semantics) : TypedLoweringWalker(semantics) {}

    protected:
        using ScopeId = semantic::ScopeId;
        using SymbolId = semantic::SymbolId;

        using Match = transformer_detail::Match;

        void rewriteStatement(uptr<ast::Statement>& node) override;
        void lowerTextSwitch(uptr<ast::Statement>& node, ast::SwitchStatement& selection, bool enumeration);
        std::vector<Match> replaceLabels(ast::SwitchStatement& selection, bool enumeration);
        uptr<ast::IntExpr> integer(jint value);
        uptr<ast::Statement> matchChain(const std::vector<Match>& matches, SymbolId text, SymbolId branch,
            const semantic::InvocationInfo& equals);
        uptr<ast::SwitchStatement> hashDispatch(const std::vector<Match>& matches, SymbolId text, SymbolId branch,
            const semantic::InvocationInfo& equals, ScopeId scope);
    };

    uptr<ast::IntExpr> SwitchLowering::integer(jint value)
    {
        auto result = makeUniq<ast::IntExpr>();
        result->value = value;
        semantics.expressions.emplace(result.get(), semantic::ExpressionInfo{
            .type = internType(PrimitiveType::Int), .constantValue = value
        });
        return result;
    }

    std::vector<SwitchLowering::Match> SwitchLowering::replaceLabels(ast::SwitchStatement& selection, bool enumeration)
    {
        std::vector<Match> matches;
        for (auto& arm : selection.cases)
        {
            for (auto& label : arm.labels)
            {
                for (auto& value : label.caseExprs)
                {
                    ustr text = enumeration ? semantics.requireReferencedSymbol(*value).name
                        : std::get<ustr>(semantics.requireExpression(*value).constantValue.value());
                    const auto branch = static_cast<jint>(matches.size());
                    matches.push_back({smove(text), branch});
                    auto replacement = integer(branch);
                    replacement->range = value->range;
                    discardConstant(value.get());
                    value = smove(replacement);
                }
            }
        }
        return matches;
    }

    uptr<ast::Statement> SwitchLowering::matchChain(const std::vector<Match>& matches, SymbolId text, SymbolId branch,
        const semantic::InvocationInfo& equals)
    {
        uptr<ast::Statement> chain;
        for (auto match = matches.rbegin(); match != matches.rend(); ++match)
        {
            auto literal = makeUniq<ast::StringExpr>();
            literal->value = match->value;
            semantics.expressions.emplace(literal.get(), semantic::ExpressionInfo{
                .type = semantics.requireVariable(text).type, .constantValue = literal->value
            });
            auto condition = call(equals, local(text), equals.signature.returnType);
            condition->arguments.push_back(smove(literal));

            auto assign = makeUniq<ast::AssignExpr>();
            assign->op = ast::AssignOp::Assign;
            assign->left = local(branch);
            assign->right = integer(match->branch);
            semantics.expressions.emplace(assign.get(), semantic::ExpressionInfo{.type = internType(PrimitiveType::Int)});
            auto action = makeUniq<ast::ExprStatement>();
            action->expression = smove(assign);

            auto test = makeUniq<ast::IfStatement>();
            test->condition = smove(condition);
            test->thenBranch = smove(action);
            test->elseBranch = smove(chain);
            chain = smove(test);
        }
        return chain;
    }

    uptr<ast::SwitchStatement> SwitchLowering::hashDispatch(const std::vector<Match>& matches, SymbolId text,
        SymbolId branch, const semantic::InvocationInfo& equals, ScopeId scope)
    {
        std::map<jint, std::vector<Match>> buckets;
        for (const auto& match : matches)
            buckets[javaStringHash(match.value)].push_back(match);

        auto dispatch = makeUniq<ast::SwitchStatement>();
        auto hash = runtimeMethod(JAVA_LANG_STRING, u"hashCode", 0);
        const auto intType = hash.signature.returnType;
        dispatch->selectorExpr = call(smove(hash), local(text), intType);
        addScope(*dispatch, semantic::ScopeKind::Switch, scope, dispatch.get());
        for (const auto& [key, bucket] : buckets)
        {
            auto& arm = dispatch->cases.emplace_back();
            arm.labels.emplace_back().caseExprs.push_back(integer(key));
            arm.statements.push_back(matchChain(bucket, text, branch, equals));
            arm.statements.push_back(makeUniq<ast::BreakStatement>());
        }
        return dispatch;
    }

    void SwitchLowering::lowerTextSwitch(uptr<ast::Statement>& node, ast::SwitchStatement& selection, bool enumeration)
    {
        auto matches = replaceLabels(selection, enumeration);
        auto selector = smove(selection.selectorExpr);
        if (enumeration)
        {
            // Enum.name() survives changes to declaration order and new constants in separately compiled enums.
            auto name = runtimeMethod(JAVA_LANG_ENUM, u"name", 0);
            const auto stringType = name.signature.returnType;
            selector = call(smove(name), smove(selector), stringType);
        }
        if (matches.empty())
        {
            // Even a switch with no case values must throw on a null selector.
            auto hash = runtimeMethod(JAVA_LANG_STRING, u"hashCode", 0);
            const auto intType = hash.signature.returnType;
            selection.selectorExpr = call(smove(hash), smove(selector), intType);
            return;
        }

        auto block = makeUniq<ast::BlockStatement>();
        block->range = selection.range;
        const ScopeId switchScope = semantics.requireIntroducedScopeId(selection);
        const ScopeId scope = addScope(*block, semantic::ScopeKind::Block, semantics.requireScope(switchScope).parent);
        semantics.scopes.at(switchScope).parent = scope;

        const TypeId textType = semantics.requireExpressionType(*selector);
        auto textDecl = makeUniq<ast::VariableDecl>();
        const SymbolId text = declareLocal(*textDecl, scope, generated::SWITCH_TEXT, textType, smove(selector), {FlagType::Final});
        auto saveText = makeUniq<ast::DeclStatement>();
        saveText->declaration = smove(textDecl);
        block->statements.push_back(smove(saveText));

        auto branchDecl = makeUniq<ast::VariableDecl>();
        const SymbolId branch = declareLocal(*branchDecl, scope, generated::SWITCH_BRANCH, internType(PrimitiveType::Int), integer(-1));
        auto saveBranch = makeUniq<ast::DeclStatement>();
        saveBranch->declaration = smove(branchDecl);
        block->statements.push_back(smove(saveBranch));

        const auto equals = runtimeMethod(JAVA_LANG_STRING, u"equals", 1);
        if (matches.size() <= 2)
            block->statements.push_back(matchChain(matches, text, branch, equals));
        else
            block->statements.push_back(hashDispatch(matches, text, branch, equals, scope));

        selection.selectorExpr = local(branch);
        block->statements.push_back(smove(node));
        node = smove(block);
    }

    void SwitchLowering::rewriteStatement(uptr<ast::Statement>& node)
    {
        // Traverse the original branches before replacing their labels and selector.
        LoweringWalker::rewriteStatement(node);
        auto* selection = dynamic_cast<ast::SwitchStatement*>(node.get());
        if (!selection)
            return;

        for (const auto& branch : selection->cases)
            for (const auto& label : branch.labels)
            {
                if (!label.patterns.empty())
                    return;
                for (const auto& value : label.caseExprs)
                    if (dynamic_cast<const ast::NullExpr*>(value.get()))
                        return;
            }
        const TypeId type = semantics.requireExpressionType(*selection->selectorExpr);
        const auto* declared = std::get_if<semantic::DeclaredType>(&semantics.requireType(type));
        if (!declared)
            return;

        const auto& owner = semantics.requireTypeSymbol(declared->declaration);
        const bool enumeration = owner.kind == semantic::TypeDeclarationKind::Enum;
        if (enumeration || owner.canonicalName == JAVA_LANG_STRING)
        {
            lowerTextSwitch(node, *selection, enumeration);
        } else if (const auto primitive = unboxedPrimitiveType(owner.canonicalName))
        {
            auto unbox = makeUniq<ast::ConversionExpr>();
            unbox->kind = ast::ConversionKind::Unbox;
            unbox->range = selection->selectorExpr->range;
            unbox->value = smove(selection->selectorExpr);
            const TypeId unboxed = internType(*primitive);
            semantics.expressions.emplace(unbox.get(), semantic::ExpressionInfo{.type = unboxed, .targetType = unboxed});
            selection->selectorExpr = smove(unbox);
        }
    }

    void ASTTransformer::lowerSwitches(ast::ParserResult& parserResult)
    {
        SwitchLowering lowering(semantics);
        lowering.walk(parserResult.compilationUnit);
    }
}
