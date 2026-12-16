//
// Created by NHCM on 2026/12/2.
//

#ifndef CPPJAVAC_CLASSFILEDEF_H
#define CPPJAVAC_CLASSFILEDEF_H

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

#include "main/core/DataDef.h"
#include "ConstantPoolDef.h"

namespace javac::bc
{
    struct ClassFile;
    class ClassFileReader;
    inline constexpr uint32_t MAGIC_NUMBER = 0xCAFEBABE;
    inline constexpr uint16_t FIRST_CLASS_FILE_MAJOR_VERSION = 45;
    inline constexpr uint16_t DEFAULT_CLASS_FILE_MINOR_VERSION = 0x0000;

    inline constexpr ustr_view INIT_METHOD = u"<init>";
    inline constexpr ustr_view CLINIT_METHOD = u"<clinit>";

    [[nodiscard]] constexpr uint16_t classFileMajorVersion(LangLevel level) noexcept
    {
        return static_cast<uint16_t>(FIRST_CLASS_FILE_MAJOR_VERSION - 1 + static_cast<uint16_t>(level));
    }

    // Returns the release that introduced this major version. Java 1.0 and 1.1 share major 45.
    [[nodiscard]] constexpr opt<uint16_t> javaReleaseForMajorVersion(uint16_t version) noexcept
    {
        if (version < FIRST_CLASS_FILE_MAJOR_VERSION)
        {
            return std::nullopt;
        }
        return static_cast<uint16_t>(version - FIRST_CLASS_FILE_MAJOR_VERSION + 1);
    }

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
        PUBLIC    = 0x0001,
        PRIVATE   = 0x0002,
        PROTECTED = 0x0004,
        STATIC    = 0x0008,
        FINAL     = 0x0010,
        INTERFACE = 0x0200,
        ABSTRACT  = 0x0400,
        SYNTHETIC = 0x1000,
        ANNOTATION = 0x2000,
        ENUM      = 0x4000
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

    // Encodes modifiers for the given class-file structure. Pass declaration-kind
    // and generated flags through extra, after resolving Java's implicit modifiers.
    [[nodiscard]] uint16_t makeClassAccessFlags(std::span<const FlagType> modifiers,
        std::initializer_list<ClassAccessFlag> extra = {}) noexcept;
    [[nodiscard]] uint16_t makeInnerClassAccessFlags(std::span<const FlagType> modifiers,
        std::initializer_list<InnerClassAccessFlag> extra = {}) noexcept;
    [[nodiscard]] uint16_t makeFieldAccessFlags(std::span<const FlagType> modifiers,
        std::initializer_list<FieldAccessFlag> extra = {}) noexcept;
    [[nodiscard]] uint16_t makeMethodAccessFlags(std::span<const FlagType> modifiers, LangLevel target,
        std::initializer_list<MethodAccessFlag> extra = {}) noexcept;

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
        uint16_t accessFlags = 0;
        uint16_t nameIndex = 0;
        uint16_t descriptorIndex = 0;
        std::vector<AttributeInfo> attributes;

        [[nodiscard]] uint16_t getAttributeCount() const;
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
        uint16_t accessFlags = 0;
        uint16_t nameIndex = 0;
        uint16_t descriptorIndex = 0;
        std::vector<AttributeInfo> attributes;

        [[nodiscard]] uint16_t getAttributeCount() const;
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

    private:
        friend class ClassFileReader;

        uint16_t minorVersion = DEFAULT_CLASS_FILE_MINOR_VERSION;
        uint16_t majorVersion = classFileMajorVersion(LangLevel::Eight);
        // JVM index n is stored at n - 1. The second slot of Long and Double is null.
        std::vector<uptr<ConstantPoolObj>> constantPool;
        uint16_t accessFlags = 0;
        uint16_t thisClass = 0;
        uint16_t superClass = 0;
        std::vector<uint16_t> interfaces;
        std::vector<FieldInfo> fields;
        std::vector<MethodInfo> methods;
        std::vector<AttributeInfo> attributes;

    public:
        [[nodiscard]] uint16_t getMinorVersion() const noexcept { return minorVersion; }
        [[nodiscard]] uint16_t getMajorVersion() const noexcept { return majorVersion; }
        [[nodiscard]] uint16_t getAccessFlags() const noexcept { return accessFlags; }
        [[nodiscard]] uint16_t getThisClassIndex() const noexcept { return thisClass; }
        [[nodiscard]] uint16_t getSuperClassIndex() const noexcept { return superClass; }

        void setVersion(uint16_t major, uint16_t minor = DEFAULT_CLASS_FILE_MINOR_VERSION) noexcept;
        void setAccessFlags(uint16_t flags) noexcept { accessFlags = flags; }
        void setThisClassIndex(uint16_t index) noexcept { thisClass = index; }
        void setSuperClassIndex(uint16_t index) noexcept { superClass = index; }

        // Includes the implicit zero index and the reserved slots of Long and Double.
        [[nodiscard]] uint16_t getConstantPoolCount() const noexcept;
        [[nodiscard]] uint16_t getInterfaceCount() const noexcept;
        [[nodiscard]] uint16_t getFieldCount() const noexcept;
        [[nodiscard]] uint16_t getMethodCount() const noexcept;
        [[nodiscard]] uint16_t getAttributeCount() const noexcept;
        [[nodiscard]] const std::vector<uint16_t>& getInterfaces() const noexcept { return interfaces; }
        [[nodiscard]] const std::vector<FieldInfo>& getFields() const noexcept { return fields; }
        [[nodiscard]] const std::vector<MethodInfo>& getMethods() const noexcept { return methods; }
        [[nodiscard]] const std::vector<AttributeInfo>& getClassAttributes() const noexcept { return attributes; }

        // Returns the one-based index of the appended constant.
        uint16_t addConstant(uptr<ConstantPoolObj> constant);
        void addInterface(uint16_t index);
        void addField(FieldInfo field);
        void addMethod(MethodInfo method);
        void addAttribute(AttributeInfo attribute);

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
