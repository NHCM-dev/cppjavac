//
// Created by NHCM on 2026/11/22.
//

#ifndef JAVACOMPILER_ENCODINGTOOL_H
#define JAVACOMPILER_ENCODINGTOOL_H
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>

#include "main/core/def/TextEncoding.h"
#include "main/core/DataDef.h"

class EncodingTool
{
public:
    class ModifiedUtf8Error : public std::invalid_argument
    {
    public:
        const std::size_t offset;

        explicit ModifiedUtf8Error(std::size_t offset);
    };

    // Modified UTF-8 encodes each UTF-16 code unit separately.
    static ByteArray encodeModifiedUtf8(ustr_view text);
    static ustr decodeModifiedUtf8(std::span<const std::byte> bytes);

    // Throws std::invalid_argument for malformed UTF-8.
    static ustr utf8ToUtf16(const std::string& string);
    static std::string utf16ToUtf8(ustr_view text);
    static ustr decodeToUtf16(const std::string& bytes, TextEncoding originalEncoding);
};


#endif //JAVACOMPILER_ENCODINGTOOL_H
