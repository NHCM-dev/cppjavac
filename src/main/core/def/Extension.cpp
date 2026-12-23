//
// Created by NHCM on 2026/11/22.
//

#include "Extension.h"

#include <stdexcept>
#include <string>

namespace javac
{
    // Add extensions here to enable them by default.
    const std::set<JavacExtension> DefaultExtension = {
        JavacExtension::AllowKeywordIdentifiers,
        JavacExtension::AllowNumericStartIdentifiers,
        JavacExtension::AllowImplicitNewArray,
        JavacExtension::AllowDefaultParameters,
        JavacExtension::AllowGoto,
        JavacExtension::AllowPublicClassNameMismatch,
        JavacExtension::AllowMultiplePublicClasses,
    };

    std::span<const ExtensionInfo> listExtensions()
    {
        using enum JavacExtension;
        static constexpr ExtensionInfo extensions[] = {
            {AllowKeywordIdentifiers, "keyword-identifiers"},
            {AllowNumericStartIdentifiers, "numeric-start-identifiers"},

            {AllowDefaultParameters, "default-parameters"},
            {AllowGoto, "goto"},
            {AllowPublicClassNameMismatch, "public-class-name-mismatch"},
            {AllowMultiplePublicClasses, "multiple-public-classes"},
            // {AllowImportAliases, "import-aliases"},
            // {AllowVariableShadowing, "variable-shadowing"},
            // {AllowTrailingCommas, "trailing-commas"},
            // {AllowRecordDestructuring, "record-destructuring"},
            // {AllowTupleDestructuring, "tuple-destructuring"},
            // {AllowGuardStatements, "guard-statements"},
            // {AllowDeferStatements, "defer-statements"},
            // {AllowForElse, "for-else"},
            // {AllowTryExpressions, "try-expressions"},
            // {AllowTryWithResourcesExpressions, "try-with-resources-expressions"},
            // {AllowUncheckedThrows, "unchecked-throws"},
            {AllowImplicitNewArray, "implicit-new-array"},
            // {AllowExpressionBodiedMethods, "expression-bodied-methods"},
            // {AllowNullCoalescing, "null-coalescing"},
            // {AllowNullCoalescingAssignment, "null-coalescing-assignment"},
            // {AllowSafeNavigation, "safe-navigation"},
            // {AllowStringInterpolation, "string-interpolation"},
            // {AllowCollectionLiterals, "collection-literals"},
            // {AllowSpreadArguments, "spread-arguments"},
            // {AllowUnsignedIntegers, "unsigned-integers"},
            // {AllowCompileTimeEvaluation, "compile-time-evaluation"},
            // {AllowReturnTypeOverloading, "return-type-overloading"},
            // {AllowNamedArguments, "named-arguments"},
            // {AllowOperatorOverloading, "operator-overloading"},
            // {AllowExtensionMethods, "extension-methods"},
            // {AllowLocalFunctions, "local-functions"},
            // {AllowImplicitVariableTypes, "implicit-variable-types"},
            // {AllowAutoTypeConversion, "auto-type-conversion"},
            // {AllowTypeAliases, "type-aliases"},
            // {AllowDelegation, "delegation"},
            // {AllowMixinInterfaces, "mixin-interfaces"},
            // {AllowNamedConstructorFactories, "named-constructor-factories"},
            // {AllowProperties, "properties"},
        };
        return extensions;
    }

    opt<JavacExtension> parseExtension(std::string_view name)
    {
        for (const auto& [extension, extensionName] : listExtensions())
        {
            if (name == extensionName)
            {
                return extension;
            }
        }
        return std::nullopt;
    }

    std::set<JavacExtension> parseExtensions(std::string_view value)
    {
        std::set<JavacExtension> result;
        if (value == "all")
        {
            for (const auto& info : listExtensions())
            {
                result.insert(info.extension);
            }
            return result;
        }

        while (true)
        {
            const auto comma = value.find(',');
            const auto name = value.substr(0, comma);
            if (name.empty())
            {
                throw std::invalid_argument("Empty extension name");
            }
            const auto extension = parseExtension(name);
            if (!extension)
            {
                throw std::invalid_argument("Unknown extension \"" + std::string(name)
                    + "\". Use --list-extensions to see valid names");
            }
            result.insert(*extension);
            if (comma == std::string_view::npos)
            {
                return result;
            }
            value.remove_prefix(comma + 1);
        }
    }
}
