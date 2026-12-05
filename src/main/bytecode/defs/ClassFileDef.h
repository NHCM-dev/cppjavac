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
    struct ClassFile;
    inline constexpr uint32_t MAGIC_NUMBER = 0xCAFEBABE;
    inline constexpr ustr_view OBJECT_CLASS = u"java/lang/Object";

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

    enum class ClassAccessFlag : uint16_t
    {
        PUBLIC     = 0x0001,
        FINAL      = 0x0010,
        SUPER      = 0x0020,
        INTERFACE  = 0x0200,
        ABSTRACT   = 0x0400,
        SYNTHETIC  = 0x1000,
        ANNOTATION = 0x2000,
        ENUM       = 0x4000,
        MODULE     = 0x8000
    };

    bool hasFlag(uint16_t flags, ClassAccessFlag flag);
    std::vector<ClassAccessFlag> getClassFlags(uint16_t flags);

    enum class FieldAccessFlag : uint16_t
    {
        PUBLIC       = 0x0001,
        PRIVATE      = 0x0002,
        PROTECTED    = 0x0004,
        STATIC       = 0x0008,
        FINAL        = 0x0010,
        VOLATILE     = 0x0040,
        TRANSIENT    = 0x0080,
        SYNTHETIC    = 0x1000,
        ENUM         = 0x4000
    };

    bool hasFlag(uint16_t flags, FieldAccessFlag flag);
    std::vector<FieldAccessFlag> getFieldFlags(uint16_t flags);

    enum class MethodAccessFlag : uint16_t
    {
        PUBLIC       = 0x0001,
        PRIVATE      = 0x0002,
        PROTECTED    = 0x0004,
        STATIC       = 0x0008,
        FINAL        = 0x0010,
        SYNCHRONIZED = 0x0020,
        BRIDGE       = 0x0040,
        VARARGS      = 0x0080,
        NATIVE       = 0x0100,
        ABSTRACT     = 0x0400,
        STRICT       = 0x0800, // Defined for class file major versions 46 through 60.
        SYNTHETIC    = 0x1000
    };

    bool hasFlag(uint16_t flags, MethodAccessFlag flag);
    std::vector<MethodAccessFlag> getMethodFlags(uint16_t flags);

    struct AttributeInfo
    {
        AttributeInfo() = default;
        AttributeInfo(uint16_t nameIndex, ByteArray payload)
            : nameIndex(nameIndex), data(std::move(payload)) {}
        virtual ~AttributeInfo() = default;

        [[nodiscard]] const ByteArray& bytes() const noexcept { return data; }

        uint16_t nameIndex = 0;
    protected:
        ByteArray data;
    };

    struct FieldInfo
    {
        uint16_t accessFlags;
        uint16_t nameIndex;
        uint16_t descriptorIndex;
        uint16_t attributesCount;
        std::vector<AttributeInfo> attributes;

        opt<ustr_view> getName(ClassFile& classFile) const;
        opt<ustr_view> getDescriptor(ClassFile& classFile) const;
        [[nodiscard]] std::vector<FieldAccessFlag> getFlags() const
        {
            return getFieldFlags(accessFlags);
        }
    };

    struct MethodInfo
    {
        uint16_t accessFlags;
        uint16_t nameIndex;
        uint16_t descriptorIndex;
        uint16_t attributesCount;
        std::vector<AttributeInfo> attributes;

        opt<ustr_view> getName(ClassFile& classFile) const;
        opt<ustr_view> getDescriptor(ClassFile& classFile) const;
        [[nodiscard]] std::vector<MethodAccessFlag> getFlags() const
        {
            return getMethodFlags(accessFlags);
        }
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

        uint16_t accessFlags;
        uint16_t thisClass;
        uint16_t superClass;
        uint16_t interfacesCount;
        std::vector<uint16_t> interfaces;

        uint16_t fieldsCount;
        std::vector<FieldInfo> fields;
        uint16_t methodsCount;
        std::vector<MethodInfo> methods;
        uint16_t attributeCount;
        std::vector<AttributeInfo> attributes;

        // All lookups take a one-based JVM index. Missing entries return nullptr.

        [[nodiscard]] std::vector<ClassAccessFlag> getFlags() const
        {
            return getClassFlags(accessFlags);
        }
        [[nodiscard]]
        const ConstantPoolObj* constantAt(std::size_t index) const noexcept;

        template<typename T>
         const T* constantAt(std::size_t index) const noexcept
        {
            return dynamic_cast<const T*>(constantAt(index));
        }

        // Views borrow from the pool. Invalid indices and type mismatches return nullopt.

        [[nodiscard]]
        opt<ustr_view> utf8At(std::size_t index) const noexcept;
        [[nodiscard]]
        opt<ustr_view> stringAt(std::size_t index) const noexcept;
        [[nodiscard]]
        opt<ustr_view> classNameAt(std::size_t index) const noexcept;
        [[nodiscard]]
        opt<NameAndType> nameAndTypeAt(std::size_t index) const noexcept;
    };

    std::vector<ClassAccessFlag> getClassFlags(ClassFile& classFile);
    opt<ustr_view> getThisClass(ClassFile& classFile);
    opt<ustr_view> getSuperClass(ClassFile& classFile);
}

#endif //CPPJAVAC_CLASSFILEDEF_H
