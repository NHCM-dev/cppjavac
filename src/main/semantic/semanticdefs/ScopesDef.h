//
// Created by NHCM on 2026/11/28.
//

#ifndef CPPJAVAC_SCOPESDEF_H
#define CPPJAVAC_SCOPESDEF_H

#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "SemanticIds.h"

namespace javac::semantic
{
    enum class ScopeType : std::uint8_t
    {
        Package,
        CompilationUnit,
        Type,
        Method,
        Constructor,
        Initializer,
        Block,
        For,
        Switch,
        TryResources,
        Catch,
        Lambda,
        LabeledStatement
    };

    // Declarations sharing a name within one Java name category.
    using ScopeBindings = std::unordered_map<std::u16string, std::vector<SymbolId>>;

    // Declarations introduced within one scope.
    struct Scope
    {
        ScopeType type = ScopeType::CompilationUnit;
        std::optional<ScopeId> enclosingScope;
        std::optional<SymbolId> owner;
        ScopeBindings types; // Class, interface and type parameter declarations.
        ScopeBindings variables; // Fields, parameters and locals.
        ScopeBindings methods; // Methods grouped by name, including overloads.
        ScopeBindings labels;
    };
} // javac::semantic

#endif //CPPJAVAC_SCOPESDEF_H
