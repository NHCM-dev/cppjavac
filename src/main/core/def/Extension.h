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
    AllowKeywordIdentifiers,
    AllowNumericStartIdentifiers,
    AllowAutoAsVar,                     // Use auto as alias of keyword var

    AllowDefaultParameters,             // Evaluate omitted trailing arguments in the declaring method's scope.
    AllowGoto,                          // Jump between labels without bypassing structured entry or definite assignment.

    // Names and imports.
    AllowPublicClassNameMismatch,       // Use the declared name for the class file.
    AllowMultiplePublicClasses,         // Emit one class file per public top-level declaration.
    AllowVariableShadowing,             // Allow nested blocks to shadow locals with separate JVM slots.

    // Local declarations and control flow.
    AllowUncheckedThrows,              // Treat exceptions as unchecked throughout this compilation.

    // Expressions and literals.
    AllowImplicitNewRecord,             // Initialize record with only brace list and without assigning type
    AllowImplicitNewArray,              // Initialize array with only brace list and without assigning type
    AllowImplicitNewCollection,         // Initialize some collection types with only brace list and without assigning type
    AllowStructureBinding,              // Bind array elements or object components to local variables.
    AllowUnsignedIntegers,              // Use int/long bit storage and unsigned comparison and division.

    // Methods and types.
    AllowOperatorOverloading,           // Resolve supported operators to explicitly declared methods.
    AllowLocalFunctions,                // Lower local functions to synthetic methods with explicit captures.
    AllowTypeAliases,                   // Expand aliases during type resolution with cycle detection.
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
