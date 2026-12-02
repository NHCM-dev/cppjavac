//
// Created by NHCM on 2026/12/2.
//

#ifndef CPPJAVAC_CLASSFILEDEF_H
#define CPPJAVAC_CLASSFILEDEF_H

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

#include "main/core/DataDef.h"
#include "ConstantPoolDef.h"

namespace javac::bc
{
    static constexpr uint32_t MAGIC_NUMBER = 0xCAFEBABE;

    // Returns an owned tag, or nullptr for an invalid JVM tag byte.
    ConstantPoolTag* ConstantPoolTagFromU1(uint8_t u1);

    enum class BCExceptionType : uint8_t
    {
        OutOfRange,
        MagicNumberMismatch,
        InvalidConstantPoolTag,
        InvalidConstantPoolCount,
        InvalidModifiedUtf8,
    };

    struct ClassFile
    {
        struct NameAndType
        {
            ustr_view name;
            ustr_view descriptor;
        };

        uint16_t minorVersion;
        uint16_t majorVersion;
        uint16_t constantPoolCount;
        // JVM index n is stored at n - 1. The second slot of Long and Double is null.
        std::vector<uptr<ConstantPoolObj>> constantPool;

        // All lookups take a one-based JVM index. Missing entries return nullptr.
        [[nodiscard]]
        const ConstantPoolObj* constantAt(std::size_t index) const noexcept;

        template<typename T>
        [[nodiscard]] const T* constantAt(std::size_t index) const noexcept
        {
            return dynamic_cast<const T*>(constantAt(index));
        }

        // Views borrow from the pool. Invalid indices and type mismatches return nullopt.
        [[nodiscard]]
        std::optional<ustr_view> utf8At(std::size_t index) const noexcept;
        [[nodiscard]]
        std::optional<ustr_view> stringAt(std::size_t index) const noexcept;
        [[nodiscard]]
        std::optional<ustr_view> classNameAt(std::size_t index) const noexcept;
        [[nodiscard]]
        std::optional<NameAndType> nameAndTypeAt(std::size_t index) const noexcept;
    };
}

#endif //CPPJAVAC_CLASSFILEDEF_H
