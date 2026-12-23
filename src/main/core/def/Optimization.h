#ifndef JAVACOMPILER_OPTIMIZATION_H
#define JAVACOMPILER_OPTIMIZATION_H

#include <cstdint>
#include <set>
#include <span>
#include <string_view>

#include "main/core/DataDef.h"

enum class JavacOptimization : std::uint8_t
{
    ArrayInline, // Copy constant arrays from class-level templates.
};

namespace javac
{
    extern const std::set<JavacOptimization> DefaultOptimization;

    struct OptimizationInfo
    {
        JavacOptimization optimization;
        std::string_view name;
    };

    [[nodiscard]] std::span<const OptimizationInfo> listOptimizations();
    [[nodiscard]] opt<JavacOptimization> parseOptimization(std::string_view name);
    [[nodiscard]] std::set<JavacOptimization> parseOptimizations(std::string_view value);
}

#endif //JAVACOMPILER_OPTIMIZATION_H
