//
// Created by NHCM on 2026/11/22.
//

#ifndef JAVACOMPILER_PRINTUTIL_H
#define JAVACOMPILER_PRINTUTIL_H

#include <cstdint>
#include <iosfwd>
#include <string>
#include <string_view>

namespace jcutils
{
    struct Color
    {
        uint8_t red;
        uint8_t green;
        uint8_t blue;
    };

    inline constexpr Color DEFAULT_COLOR{235, 240, 249};
    inline constexpr Color OWNER_COLOR{190, 202, 224};
    inline constexpr Color MESSAGE_COLOR{246, 248, 255};
    inline constexpr Color PREFIX_COLOR = OWNER_COLOR;
    inline constexpr Color INFO_COLOR{35, 218, 255};
    inline constexpr Color DEBUG_COLOR{151, 163, 184};
    inline constexpr Color SUCCESS_COLOR{63, 242, 127};
    inline constexpr Color WARNING_COLOR{255, 180, 0};
    inline constexpr Color ERROR_COLOR{255, 78, 77};
    inline constexpr Color NOTE_COLOR{255, 241, 89};
    inline constexpr Color REMARK_COLOR{115, 151, 255};
    inline constexpr Color FATAL_ERROR_COLOR{255, 65, 134};

    inline constexpr Color DIAGNOSTIC_PATH_COLOR{44, 236, 182};
    inline constexpr Color DIAGNOSTIC_SITE_COLOR{75, 191, 255};

    void printDiagnosticHeader(std::string_view message, std::string_view owner,
        std::string_view path, std::string_view location, std::string_view severity, Color severityColor);

    std::string colorString(std::string_view str);
    std::string verboseDurationSuffix(uint64_t elapsedMs);
    void print(std::string_view str = {});
    void print(std::ostream& output, std::string_view str);
    void printBy(std::string_view str = {});
    void printCustom(std::string_view str = {}, std::string_view owner = {});
    void printPrefixBy(std::string_view str = {});
    void printPrefixBy(std::string_view prefix, std::string_view str);
    void printPrefixCustom(std::string_view prefix, std::string_view str, std::string_view owner = {});
    void printInfoBy(std::string_view str = {});
    void printInfoCustom(std::string_view str = {}, std::string_view owner = {});
    void printDebugBy(std::string_view str = {});
    void printDebugCustom(std::string_view str = {}, std::string_view owner = {});
    void printSuccessBy(std::string_view str = {});
    void printSuccessCustom(std::string_view str = {}, std::string_view owner = {});
    void printWarningBy(std::string_view str = {});
    void printWarningCustom(std::string_view str = {}, std::string_view owner = {});
    void printErrorBy(std::string_view str = {});
    void printErrorCustom(std::string_view str = {}, std::string_view owner = {});
    void printNoteBy(std::string_view str = {});
    void printNoteCustom(std::string_view str = {}, std::string_view owner = {});
    void printRemarkBy(std::string_view str = {});
    void printRemarkCustom(std::string_view str = {}, std::string_view owner = {});
    void printFatalErrorBy(std::string_view str = {});
    void printFatalErrorCustom(std::string_view str = {}, std::string_view owner = {});

}

#endif //JAVACOMPILER_PRINTUTIL_H
