#include "Optimization.h"

#include <stdexcept>
#include <string>

namespace javac
{
    std::span<const OptimizationInfo> listOptimizations()
    {
        using enum JavacOptimization;
        static constexpr OptimizationInfo optimizations[] = {
            {ConstantFolding, "constant-folding"},
            {ConstantPropagation, "constant-propagation"},
            {ConstantFieldInlining, "constant-field-inlining"},
            {ControlFlow, "control-flow"},
            {LocalUpdates, "local-updates"},
            {StringConcatenation, "string-concatenation"},
            {InlineDefaultArguments, "inline-default-arguments"},
            {InlineImmediateLambdas, "inline-immediate-lambdas"},
        };
        return optimizations;
    }

    const std::set<JavacOptimization> DefaultOptimization = parseOptimizations("all");

    opt<JavacOptimization> parseOptimization(std::string_view name)
    {
        for (const auto& [optimization, optimizationName] : listOptimizations())
        {
            if (name == optimizationName)
            {
                return optimization;
            }
        }
        return std::nullopt;
    }

    std::set<JavacOptimization> parseOptimizations(std::string_view value)
    {
        std::set<JavacOptimization> result;
        if (value == "all")
        {
            for (const auto& info : listOptimizations())
            {
                result.insert(info.optimization);
            }
            return result;
        }

        while (true)
        {
            const auto comma = value.find(',');
            const auto name = value.substr(0, comma);
            if (name.empty())
            {
                throw std::invalid_argument("Empty optimization name");
            }
            const auto optimization = parseOptimization(name);
            if (!optimization)
            {
                throw std::invalid_argument("Unknown optimization \"" + std::string(name)
                    + "\". Use --list-optimizations to see valid names");
            }
            result.insert(*optimization);
            if (comma == std::string_view::npos)
            {
                return result;
            }
            value.remove_prefix(comma + 1);
        }
    }
}
