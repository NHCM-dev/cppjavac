//
// Created by NHCM on 2026/11/24.
//

#ifndef CPPJAVAC_EXCEPTIONUTIL_H
#define CPPJAVAC_EXCEPTIONUTIL_H

#include <optional>
#include <string_view>
#include <vector>

#include "main/core/DataDef.h"
#include "main/core/def/UnicodeString.h"

namespace jcutils
{
    namespace diagnostic_detail
    {
        struct DisplayLine
        {
            ustr text;
            std::vector<std::size_t> columns{0};
        };
    }

    enum class DiagnosticSeverity
    {
        Error,
        Warning,
        Note,
        Remark,
        FatalError,
    };

    /**
     * Print a diagnostic to stderr with an optional marked source excerpt.
     * @param severity diagnostic level
     * @param path optional source file path
     * @param message diagnostic text
     * @param site optional half-open source range to mark. An empty range marks a single position
     * @param sourceFile optional full decoded UTF-16 source before Unicode escape translation.
     * When supplied, site offsets determine the displayed line and column
     * @param owner optional diagnostic source
     */
    void printDiagnostic(
        DiagnosticSeverity severity,
        opt<Path> path,
        std::string_view message,
        opt<SourceRange> site = std::nullopt,
        opt<ustr_view> sourceFile = std::nullopt,
        std::string_view owner = {});
} // jcutils

#endif //CPPJAVAC_EXCEPTIONUTIL_H
