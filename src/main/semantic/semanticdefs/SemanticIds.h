//
// Created by NHCM on 2026/11/28.
//

#ifndef CPPJAVAC_SEMANTICIDS_H
#define CPPJAVAC_SEMANTICIDS_H

#include <cstdint>

namespace javac::semantic
{
    // Indices into the corresponding tables of one semantic result.
    enum class SymbolId : std::uint32_t {};
    enum class TypeId : std::uint32_t {};
    enum class ScopeId : std::uint32_t {};
    enum class SourceUnitId : std::uint32_t {};
} // javac::semantic

#endif //CPPJAVAC_SEMANTICIDS_H
