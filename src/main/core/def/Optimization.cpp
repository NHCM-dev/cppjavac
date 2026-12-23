#include "Optimization.h"

#include <stdexcept>
#include <string>

namespace javac
{
    // Add optimizations here to enable them by default.
    const std::set<JavacOptimization> DefaultOptimization = {
        JavacOptimization::ArrayInline,
    };

    std::span<const OptimizationInfo> listOptimizations()
    {
        using enum JavacOptimization;
        static constexpr OptimizationInfo optimizations[] = {
            {ArrayInline, "array-inline"},
        };
        return optimizations;
    }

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
