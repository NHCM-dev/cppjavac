//
// Created by NHCM on 2026/11/29.
//

#ifndef CPPJAVAC_SCOPEDEF_H
#define CPPJAVAC_SCOPEDEF_H

#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "TypesDef.h"
#include "main/core/DataDef.h"

namespace javac::ast
{
    struct Statement;
}

namespace javac::semantic
{
    enum class ScopeKind : std::uint8_t
    {
        Package,
        CompilationUnit,
        Type,
        Executable,
        Initializer,
        ConstructorArguments,
        Block,
        Loop,
        For,
        Switch,
        TryResources,
        Catch,
        Lambda,
        LabeledStatement
    };

    struct ScopeEntry
    {
        SymbolId symbol = SymbolId::Invalid;
        opt<SourceLocation> visibleFrom; // First visible position in this scope's source file, when position matters.
    };

    // One name can have several entries, such as method overloads or duplicate declarations.
    using ScopeNames = std::unordered_map<ustr, std::vector<ScopeEntry>>;

    // A set of declarations and its enclosing lexical scope.
    struct ScopeRecord
    {
        ScopeKind kind = ScopeKind::Block;
        ScopeId parent = ScopeId::Invalid;
        SymbolId owner = SymbolId::Invalid; // The associated declaration, when the scope has one.
        bool staticContext = false;
        std::vector<TypeId> caughtExceptions;
        std::vector<TypeId> thrownExceptions;
        bool suppressesExceptions = false;
        const ast::Statement* jumpTarget = nullptr;
        ScopeNames types;
        ScopeNames variables;
        ScopeNames methods;
        ScopeNames labels;
    };

    using ScopeTable = std::unordered_map<ScopeId, ScopeRecord>;

    // The lexical scope and pattern variables available at one point in a method body.
    struct LookupContext
    {
        ScopeId scope = ScopeId::Invalid;
        TypeId thisType = TypeId::Invalid; // Implicit receiver type when available at this use site.
        std::vector<SymbolId> patternVariables; // E.g. s on the right of instanceof String s && ... .
    };
} // javac::semantic

#endif //CPPJAVAC_SCOPEDEF_H
