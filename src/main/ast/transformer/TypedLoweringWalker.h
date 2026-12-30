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
        auto& index = semantics.lowering;
        TypeId& id = [&]() -> TypeId&
        {
            if constexpr (std::is_same_v<Record, PrimitiveType>)
                return index.primitives[record];
            else if constexpr (std::is_same_v<Record, semantic::SpecialType>)
                return index.specials[record];
            else if constexpr (std::is_same_v<Record, semantic::ArrayType>)
                return index.arrays[record.component];
            else
                return index.declared[record.declaration];
        }();
        if (id != TypeId::Invalid)
            return id;
        if (index.lastType == std::numeric_limits<uint32_t>::max())
            throw std::length_error("No semantic type IDs available for conversion");
        id = TypeId{++index.lastType};
        semantics.types.emplace(id, record);
        return id;
    }
}

#endif //CPPJAVAC_TYPEDLOWERINGWALKER_H
