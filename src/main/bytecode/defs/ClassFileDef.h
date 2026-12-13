//
// Created by NHCM on 2026/12/2.
//

#ifndef CPPJAVAC_CLASSFILEDEF_H
#define CPPJAVAC_CLASSFILEDEF_H

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

#include "main/core/DataDef.h"
#include "ConstantPoolDef.h"

namespace javac::bc
{
    struct ClassFile;
    inline constexpr uint32_t MAGIC_NUMBER = 0xCAFEBABE;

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

    [[nodiscard]] std::string_view classFileErrorMessage(BCExceptionType type);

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

    enum class InnerClassAccessFlag : uint16_t
    {
        PRIVATE   = 0x0002,
        PROTECTED = 0x0004,
        STATIC    = 0x0008
    };

    bool hasFlag(uint16_t flags, InnerClassAccessFlag flag);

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

    struct FieldDescriptor
    {
        std::variant<PrimitiveType, ustr_view> elementType;
        std::size_t dimensions = 0;
    };

    struct MethodDescriptor
    {
        std::vector<FieldDescriptor> parameters;
        opt<FieldDescriptor> returnType; // Empty for void.
    };

    [[nodiscard]] opt<FieldDescriptor> parseFieldDescriptor(ustr_view descriptor);
    [[nodiscard]] opt<MethodDescriptor> parseMethodDescriptor(ustr_view descriptor);
    [[nodiscard]] char16_t primitiveDescriptorCode(PrimitiveType type);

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

        [[nodiscard]] opt<ustr_view> getName(const ClassFile& classFile) const;
        [[nodiscard]] opt<ustr_view> getDescriptor(const ClassFile& classFile) const;
        [[nodiscard]] opt<ConstantValue> getConstantValue(const ClassFile& classFile, const FieldDescriptor& type) const;
        [[nodiscard]] std::vector<FlagType> getModifiers() const;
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

        [[nodiscard]] opt<ustr_view> getName(const ClassFile& classFile) const;
        [[nodiscard]] opt<ustr_view> getDescriptor(const ClassFile& classFile) const;
        [[nodiscard]] std::vector<FlagType> getModifiers() const;
        [[nodiscard]] std::vector<ustr_view> getExceptionNames(const ClassFile& classFile) const;
        [[nodiscard]] std::vector<MethodAccessFlag> getFlags() const
        {
            return getMethodFlags(accessFlags);
        }
    };

    struct ClassFile
    {
        enum class ModuleRequirementFlag : uint16_t
        {
            Transitive = 0x0020,
            StaticPhase = 0x0040
        };

        struct ModuleRequirement
        {
            ustr_view name;
            bool isTransitive;
            bool isStatic;
        };

        struct ModuleExport
        {
            ustr_view package;
            std::vector<ustr_view> targets;
        };

        struct ModuleDescriptor
        {
            ustr_view name;
            std::vector<ModuleRequirement> requirements;
            std::vector<ModuleExport> exports;
            std::vector<ustr_view> packages;
        };

        struct NameAndType
        {
            ustr_view name;
            ustr_view descriptor;
        };

        struct InnerClassInfo
        {
            opt<ustr_view> outerName;
            opt<ustr_view> simpleName;
            uint16_t accessFlags;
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

        [[nodiscard]] bool hasAccessFlag(ClassAccessFlag flag) const;
        [[nodiscard]] bool isInterface() const;
        [[nodiscard]] bool isAnnotation() const;
        [[nodiscard]] bool isEnum() const;
        [[nodiscard]] bool isModule() const;
        [[nodiscard]] opt<ModuleDescriptor> getModuleDescriptor() const;
        [[nodiscard]] bool isRecord() const noexcept;

        // Names use JVM internal spelling. Views borrow from the constant pool.
        [[nodiscard]] opt<ustr_view> getClassName() const noexcept;
        [[nodiscard]] opt<ustr_view> getSuperClassName() const noexcept;
        [[nodiscard]] opt<ustr_view> getPackageName() const noexcept;
        // Unqualified binary name, e.g. Outer$Inner.
        [[nodiscard]] opt<ustr_view> getSimpleClassName() const noexcept;
        // Resolves the InnerClasses entry for this class, if present.
        [[nodiscard]] opt<InnerClassInfo> getInnerClassInfo() const;
        // Returns binary names such as p.Outer$Child, or nullopt if the attribute is absent.
        [[nodiscard]] opt<std::vector<ustr>> getPermittedSubclassBinaryNames() const;
        // Interface positions are zero-based.
        [[nodiscard]] opt<ustr_view> interfaceNameAt(std::size_t index) const noexcept;

        [[nodiscard]] const FieldInfo* findField(ustr_view name, ustr_view descriptor) const;
        [[nodiscard]] const MethodInfo* findMethod(ustr_view name, ustr_view descriptor) const;
        [[nodiscard]] const AttributeInfo* findAttribute(ustr_view name) const noexcept;
        [[nodiscard]] opt<ustr_view> getSignature(std::span<const AttributeInfo> entries) const;
        [[nodiscard]] const AttributeInfo* findAttribute(
            std::span<const AttributeInfo> entries, ustr_view name) const noexcept;

        template<typename Attr>
        [[nodiscard]] const AttributeInfo* findAttribute() const noexcept
        {
            return findAttribute<Attr>(attributes);
        }

        template<typename Attr>
        [[nodiscard]] const AttributeInfo* findAttribute(std::span<const AttributeInfo> entries) const noexcept
        {
            return findAttribute(entries, Attr::attributeName);
        }

        template<typename Attr>
        [[nodiscard]] opt<Attr> getAttribute() const
        {
            return getAttribute<Attr>(attributes);
        }

        template<typename Attr>
        [[nodiscard]] opt<Attr> getAttribute(std::span<const AttributeInfo> entries) const
        {
            if (const auto* attribute = findAttribute<Attr>(entries))
            {
                return Attr(*attribute);
            }
            return std::nullopt;
        }

        template<typename Attr>
        [[nodiscard]] std::vector<Attr> getAttributes() const
        {
            return getAttributes<Attr>(attributes);
        }

        template<typename Attr>
        [[nodiscard]] std::vector<Attr> getAttributes(std::span<const AttributeInfo> entries) const
        {
            std::vector<Attr> matches;
            for (const auto& attribute : entries)
            {
                if (utf8At(attribute.nameIndex) == Attr::attributeName)
                {
                    matches.emplace_back(attribute);
                }
            }
            return matches;
        }

        // Constant pool lookups take a one-based JVM index.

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
