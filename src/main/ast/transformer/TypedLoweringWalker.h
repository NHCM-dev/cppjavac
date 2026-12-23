#ifndef CPPJAVAC_TYPEDLOWERINGWALKER_H
#define CPPJAVAC_TYPEDLOWERINGWALKER_H

#include <algorithm>
#include <limits>
#include <stdexcept>
#include <type_traits>

#include "LoweringWalker.h"
#include "main/semantic/semanticdefs/SemanticResult.h"

namespace javac
{
    class TypedLoweringWalker : public LoweringWalker
    {
        uint32_t lastTypeId = 0;
        uint32_t lastScopeId = 0;
        uint32_t lastSymbolId = 0;

    protected:
        using TypeId = semantic::TypeId;
        semantic::SemanticResult& semantics;

        explicit TypedLoweringWalker(semantic::SemanticResult& semantics);
        [[nodiscard]] TypeId erasureBound(TypeId type) const;
        semantic::ScopeId addScope(const ast::ASTNode& node, semantic::ScopeKind kind, semantic::ScopeId parent,
            const ast::Statement* jumpTarget = nullptr);
        semantic::SymbolId bindSymbol(const ast::ASTNode& node, semantic::SymbolRecord symbol);
        semantic::SymbolId bindVariable(const ast::ASTNode& node, semantic::ScopeId scope, const ustr& name,
            semantic::VariableSymbol variable, std::vector<FlagType> modifiers = {});
        semantic::SymbolId declareLocal(ast::VariableDecl& declaration, semantic::ScopeId scope, ustr name,
            TypeId type, uptr<ast::Expr> initializer, std::vector<FlagType> modifiers = {});
        uptr<ast::VariableDecl> moveVariableDecl(ast::VariableDecl& source);
        uptr<ast::NameExpr> local(semantic::SymbolId symbol);
        uptr<ast::CallExpr> call(semantic::InvocationInfo invocation, uptr<ast::Expr> receiver, TypeId resultType);
        static uptr<ast::Expr> constantLiteral(const ConstantValue& constant);

        void discardConstant(const ast::Expr* value);
        void discardType(const ast::TypeNode& type);
        void discardAnnotations(const std::vector<ast::Annotation>& annotations);

        semantic::InvocationInfo runtimeMethod(ustr_view owner, const ustr& name, std::size_t arity);

        template<class Record>
        TypeId internType(Record record);
    };

    template<class Record>
    semantic::TypeId TypedLoweringWalker::internType(Record record)
    {
        for (const auto& [id, type] : semantics.types)
        {
            if (const auto* existing = std::get_if<Record>(&type))
            {
                if constexpr (std::is_same_v<Record, PrimitiveType>)
                {
                    if (*existing == record)
                        return id;
                } else if constexpr (std::is_same_v<Record, semantic::SpecialType>)
                {
                    if (*existing == record)
                        return id;
                } else if constexpr (std::is_same_v<Record, semantic::ArrayType>)
                {
                    if (existing->component == record.component)
                        return id;
                } else if (existing->declaration == record.declaration && existing->arguments.empty()
                    && existing->enclosingType == TypeId::Invalid && !existing->isRaw)
                {
                    return id;
                }
            }
        }
        if (lastTypeId == std::numeric_limits<uint32_t>::max())
            throw std::length_error("No semantic type IDs available for conversion");
        const TypeId id{++lastTypeId};
        semantics.types.emplace(id, record);
        return id;
    }
}

#endif //CPPJAVAC_TYPEDLOWERINGWALKER_H
