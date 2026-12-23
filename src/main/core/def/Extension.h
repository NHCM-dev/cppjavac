//
// Created by NHCM on 2026/11/22.
//

#ifndef JAVACOMPILER_EXTENSION_H
#define JAVACOMPILER_EXTENSION_H

#include <cstdint>
#include <optional>
#include <set>
#include <span>
#include <string_view>

#include "main/core/DataDef.h"

enum class JavacExtension : std::uint8_t
{
    // Supported by the lexer and exposed through the CLI.
    AllowKeywordIdentifiers,
    AllowNumericStartIdentifiers,

    AllowDefaultParameters,             // Evaluate omitted trailing arguments in the declaring method's scope.
    AllowGoto,                          // Jump between labels without bypassing structured entry or definite assignment.

    // Names and imports.
    AllowPublicClassNameMismatch,       // Use the declared name for the class file.
    AllowMultiplePublicClasses,         // Emit one class file per public top-level declaration.
    AllowImportAliases,                 // Bind alternate names in the source import scope.
    AllowVariableShadowing,             // Allow nested blocks to shadow locals with separate JVM slots.
    AllowTrailingCommas,                // Accept one trailing comma in nonempty argument and parameter lists.

    // Local declarations and control flow.
    AllowRecordDestructuring,           // Bind local variables through record accessors in declaration order.
    AllowTupleDestructuring,            // Bind the components of compiler-generated tuple classes.
    AllowGuardStatements,               // Require the failure branch to exit before introducing pattern bindings.
    AllowDeferStatements,               // Run deferred actions in reverse order using try/finally.
    AllowForElse,                       // Run an else block when a loop finishes without breaking it.
    AllowTryExpressions,                // Join values from try and catch branches through a temporary.
    AllowTryWithResourcesExpressions,   // Bind the result of a resource scope after cleanup.
    AllowUncheckedThrows,               // Skip checked-exception validation for an explicitly marked declaration.

    // Expressions and literals.
    AllowImplicitNewArray,              // Initialize array with only brace list and without assigning type
    AllowExpressionBodiedMethods,       // Lower a single expression to a return or expression statement.
    AllowNullCoalescing,                // Evaluate the left operand once and the fallback only when null.
    AllowNullCoalescingAssignment,      // Evaluate the assignment target once and write only when its value is null.
    AllowSafeNavigation,                // Skip member access and argument evaluation when the receiver is null.
    AllowStringInterpolation,           // Evaluate embedded expressions left to right and reuse string concatenation.
    AllowCollectionLiterals,            // Lower explicitly typed literals to standard collection construction.
    AllowSpreadArguments,               // Copy array elements into the final varargs array in evaluation order.
    AllowUnsignedIntegers,              // Use int/long bit storage and unsigned comparison and division.
    AllowCompileTimeEvaluation,         // Evaluate a bounded subset of pure constant expressions.

    // Methods and types.
    AllowReturnTypeOverloading,         // Allow methods overloading diffs from return type not input arguments
    AllowNamedArguments,                // Resolve against known parameter names and preserve source evaluation order.
    AllowOperatorOverloading,           // Resolve supported operators to explicitly declared methods.
    AllowExtensionMethods,              // Resolve scoped extension calls to static methods with a receiver parameter.
    AllowLocalFunctions,                // Lower local functions to synthetic methods with explicit captures.
    AllowImplicitVariableTypes,         // Infer the type of a local declaration from an initializer.
    AllowAutoTypeConversion,            // Apply explicit type-directed conversion hooks without chaining.
    AllowTypeAliases,                   // Expand aliases during type resolution with cycle detection.
    AllowDelegation,                    // Generate interface method forwarders to a designated field.
    AllowMixinInterfaces,               // Compose default interface methods with explicit conflict resolution.
    AllowNamedConstructorFactories,     // Emit static factory methods for named constructor declarations.
    AllowProperties,                    // Generate backing fields and accessor methods under explicit naming rules.
};

namespace javac
{
    extern const std::set<JavacExtension> DefaultExtension;

    struct ExtensionInfo
    {
        JavacExtension extension;
        std::string_view name;
    };

    [[nodiscard]] std::span<const ExtensionInfo> listExtensions();
    [[nodiscard]] opt<JavacExtension> parseExtension(std::string_view name);
    [[nodiscard]] std::set<JavacExtension> parseExtensions(std::string_view value);
}

#endif //JAVACOMPILER_EXTENSION_H
