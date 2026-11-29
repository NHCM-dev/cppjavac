//
// Created by NHCM on 2026/11/28.
//

#ifndef CPPJAVAC_SEMANTICMODELDEF_H
#define CPPJAVAC_SEMANTICMODELDEF_H

#include <cstdint>
#include <memory>
#include <optional>
#include <unordered_map>
#include <vector>

#include "ScopesDef.h"
#include "SymbolsDef.h"
#include "main/core/DataDef.h"

namespace javac::ast
{
    struct CompilationUnit;
    struct Expr;
    struct ImportDecl;
    struct TypeNode;
}

namespace javac::semantic
{
    // The resolved targets of an import declaration.
    struct ImportBinding
    {
        const ast::ImportDecl* declaration = nullptr;
        std::vector<SymbolId> targets; // An on-demand import records the package, type or module it names.
    };

    // One source file and its compilation-unit scope.
    struct SourceUnit
    {
        Path file;
        const ast::CompilationUnit* tree = nullptr;
        ScopeId scope{};
        std::optional<SymbolId> packageSymbol;
        std::optional<SymbolId> moduleSymbol;
        std::vector<ImportBinding> imports;
    };

    // The semantic information attached to an expression.
    struct ExpressionInfo
    {
        TypeId type{};
        std::optional<TypeId> targetType; // Contextual type when one is supplied for a poly expression.
        std::optional<ConstantValue> constantValue;
    };

    // The executable chosen for an invocation or a method or constructor reference.
    struct InvocationInfo
    {
        std::optional<SymbolId> target; // An array constructor reference has no constructor symbol.
        ExecutableType instantiatedType;
        bool usesVariableArity = false; // True when the call uses variable-arity invocation.
    };

    enum class SemanticErrorType : std::uint8_t
    {
        DuplicateDeclaration,
        UnresolvedName,
        AmbiguousName,
        InaccessibleSymbol,
        InvalidSupertype,
        CyclicInheritance,
        TypeMismatch,
        InvalidOperand,
        InvalidReturn,
        InvalidTypeArgument,
        NoApplicableOverload,
        AmbiguousOverload
    };

    struct SemanticError
    {
        SemanticErrorType type{};
        std::optional<SourceUnitId> unit;
        std::optional<SourceRange> range;
        std::vector<SymbolId> involvedSymbols;
        std::vector<TypeId> involvedTypes;
    };

    // Symbols, types and bindings for one analysis. AST pointers borrow from the input trees.
    struct SemanticResult
    {
        std::vector<SourceUnit> sourceUnits;
        std::vector<Uptr<Symbol>> symbols;
        std::vector<SemanticType> types;
        std::vector<Scope> scopes;

        std::unordered_map<const ast::ASTNode*, ScopeId> scopesByNode; // Scope introduced by a syntax node.
        std::unordered_map<const ast::ASTNode*, SymbolId> declarations; // Use each VariableDeclarator for declarations such as int a, b.
        std::unordered_map<const ast::ASTNode*, SymbolId> references; // Name use sites resolved to one declaration.
        std::unordered_map<const ast::TypeNode*, TypeId> resolvedTypes;
        std::unordered_map<const ast::Expr*, ExpressionInfo> expressions;
        std::unordered_map<const ast::ASTNode*, InvocationInfo> invocations; // Includes explicit constructor calls.

        std::vector<SemanticError> errors;
    };
} // javac::semantic

#endif //CPPJAVAC_SEMANTICMODELDEF_H
