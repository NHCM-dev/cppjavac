#ifndef CPPJAVAC_SYMBOLICAST_H
#define CPPJAVAC_SYMBOLICAST_H

#include "main/semantic/semanticdefs/SemanticResult.h"

namespace javac::symbolic
{
    enum class NodeKind : std::uint8_t
    {
#define SYMBOLIC_NODE(name) name,
#include "SymbolicNodes.inc"
#undef SYMBOLIC_NODE
    };

    enum class NodeId : std::uint32_t { Invalid };

    // Values retain their operator types so consumers can use them without parsing rendered text.
    using PropertyValue = std::variant<ConstantValue, FlagType, ast::ArithmeticOp, ast::AssignOp,
        ast::BitwiseOp, ast::CompareOp, ast::LogicalOp, ast::ShiftOp, ast::UnaryOp, ast::ConversionKind,
        ast::CompilationUnitType, ast::ModuleDirectiveType>;

    struct Property
    {
        std::string_view role;
        PropertyValue value;
    };

    enum class Dispatch { Static, Virtual, Interface, Special, ArrayConstructor };

    struct Node
    {
        NodeKind kind;
        NodeId id = NodeId::Invalid;
        std::string_view role;
        opt<SourceRange> range;
        semantic::SymbolId declaration = semantic::SymbolId::Invalid;
        semantic::SymbolId reference = semantic::SymbolId::Invalid;
        semantic::TypeId type = semantic::TypeId::Invalid;
        semantic::TypeId targetType = semantic::TypeId::Invalid;
        semantic::ScopeId scope = semantic::ScopeId::Invalid;
        opt<semantic::InvocationInfo> invocation;
        opt<Dispatch> dispatch;
        opt<semantic::LookupContext> lookup;
        opt<semantic::FieldAccessors> fieldAccessors;
        opt<ConstantValue> constantValue;
        NodeId flowTarget = NodeId::Invalid; // Jump destination, enclosing update, or shared initializer body.
        std::vector<Property> properties;
        std::vector<Node> children;
    };

    struct Symbol
    {
        ustr name;
        ustr qualifiedName;
        semantic::SymbolId owner = semantic::SymbolId::Invalid;
        std::vector<FlagType> modifiers;
        semantic::SymbolData data;
        opt<Path> file;
    };

    struct Scope
    {
        semantic::ScopeKind kind;
        semantic::ScopeId parent;
        semantic::SymbolId owner;
        bool staticContext;
        bool suppressesExceptions;
        std::vector<semantic::TypeId> caughtExceptions;
        std::vector<semantic::TypeId> thrownExceptions;
    };

    struct CompilationUnit
    {
        semantic::SymbolId package;
        semantic::SymbolId module;
        Node tree;
    };

    // Owns the final AST and all records referenced by its IDs.
    struct SymbolicAST
    {
        std::map<Path, CompilationUnit> units;
        std::unordered_map<semantic::SymbolId, Symbol> symbols;
        semantic::TypeTable types;
        std::unordered_map<semantic::ScopeId, Scope> scopes;
        std::unordered_map<semantic::SymbolId, semantic::EnclosingClass> enclosingClasses;
        LangLevel targetLevel = LangLevel::Eight;
    };
}

#endif // CPPJAVAC_SYMBOLICAST_H
