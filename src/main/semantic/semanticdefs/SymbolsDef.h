//
// Created by NHCM on 2026/11/28.
//

#ifndef CPPJAVAC_SYMBOLSDEF_H
#define CPPJAVAC_SYMBOLSDEF_H

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "TypesDef.h"

namespace javac::ast
{
    struct ASTNode;
}

namespace javac::semantic
{
    enum class SymbolType : std::uint8_t
    {
        Package,
        Unresolved,
        Module,
        Class,
        Interface,
        Annotation,
        Enum,
        Record,
        TypeParameter,
        Field,
        EnumConstant,
        RecordComponent,
        Method,
        Constructor,
        Parameter,
        LambdaParameter,
        Local,
        CatchParameter,
        ResourceVariable,
        PatternVariable,
        Label
    };

    // A declaration backed by one of the compilation units being analyzed.
    struct SymbolDeclaration
    {
        SourceUnitId unit{};
        const ast::ASTNode* node = nullptr; // Borrowed declaration or declarator that provides the source range.
    };

    struct Symbol
    {
        SymbolType type = SymbolType::Unresolved;
        std::u16string name; // Simple name, or a full module name; empty for anonymous and unnamed declarations.
        std::optional<SymbolId> owner; // Declaring module, package, type or executable, when applicable.
        std::optional<SymbolDeclaration> declaration; // Absent for classpath symbols and implicit declarations.
        std::vector<FlagType> modifiers; // Effective declaration modifiers, including implicit modifiers.

        virtual ~Symbol() = default;
    };

    // A named or unnamed package in a module.
    struct PackageSymbol : Symbol
    {
        std::u16string qualifiedName;
        ScopeId memberScope{}; // Top-level types declared in this package.
    };

    // A module dependency: requires [static] [transitive] other.module.
    struct ModuleRequirement
    {
        SymbolId module{};
        bool isStatic = false;
        bool isTransitive = false;
    };

    // An exports or opens directive for a package.
    struct ModulePackageAccess
    {
        SymbolId package{};
        std::vector<SymbolId> targetModules; // Empty for an unqualified directive.
    };

    // A service and its providers: provides Service with Impl1, Impl2.
    struct ModuleServiceProvider
    {
        SymbolId service{};
        std::vector<SymbolId> implementations;
    };

    struct ModuleSymbol : Symbol
    {
        bool isOpen = false;
        std::vector<SymbolId> packages;
        std::vector<ModuleRequirement> requirements;
        std::vector<ModulePackageAccess> exports;
        std::vector<ModulePackageAccess> opens;
        std::vector<SymbolId> usedServices;
        std::vector<ModuleServiceProvider> providedServices;
    };

    // A class, interface, annotation interface, enum or record declaration.
    struct TypeSymbol : Symbol
    {
        std::optional<std::u16string> canonicalName; // Absent when the type has no canonical name.
        ScopeId memberScope{};
        std::vector<SymbolId> typeParameters;
        std::optional<TypeId> superClass;
        std::vector<TypeId> superInterfaces;
        std::vector<SymbolId> permittedSubtypes;
        std::vector<SymbolId> constructors;
        std::vector<SymbolId> enumConstants; // Enum constants in declaration order.
        std::vector<SymbolId> recordComponents; // Record components in header order.
    };

    // A type parameter declared by a type, method or constructor.
    struct TypeParameterSymbol : Symbol
    {
        std::vector<TypeId> upperBounds; // Declared bounds in order, or the implicit Object bound.
    };

    // A field, enum constant, parameter, local, resource or pattern variable.
    struct VariableSymbol : Symbol
    {
        std::optional<TypeId> valueType; // Absent until the declared or inferred type is known.
        std::optional<ConstantValue> constantValue; // Present for a constant variable.
        std::vector<TypeId> catchAlternatives; // Written alternatives of a multi-catch parameter.
    };

    // A component of a record and its corresponding members.
    struct RecordComponentSymbol : Symbol
    {
        std::optional<TypeId> componentType;
        std::optional<SymbolId> field;
        std::optional<SymbolId> accessor;
    };

    // A method, annotation element or constructor.
    struct ExecutableSymbol : Symbol
    {
        std::vector<SymbolId> typeParameters;
        std::vector<SymbolId> parameters; // Ordinary parameters in declaration order.
        std::optional<TypeId> receiverType; // Receiver type, separate from the formal parameters.
        std::optional<ExecutableType> executableType;
        bool isVarargs = false;
    };

    // A statement label used by a labeled break or continue.
    struct LabelSymbol : Symbol {};
} // javac::semantic

#endif //CPPJAVAC_SYMBOLSDEF_H
