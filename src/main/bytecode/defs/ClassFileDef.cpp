//
// Created by NHCM on 2026/12/2.
//

#include "ClassFileDef.h"
#include "AttributeDef.h"

#include <algorithm>

#include "main/tool/HexReader.h"

namespace javac::bc
{
    namespace
    {
        template<typename Flag, std::size_t Size>
        std::vector<Flag> collectFlags(uint16_t flags, const Flag (&knownFlags)[Size])
        {
            std::vector<Flag> result;
            for (const auto flag : knownFlags)
            {
                if (hasFlag(flags, flag))
                {
                    result.push_back(flag);
                }
            }
            return result;
        }
    }

    ConstantPoolTag* ConstantPoolTagFromU1(uint8_t u1)
    {
        const auto tag = static_cast<ConstantPoolTag>(u1);
        switch (tag)
        {
            case ConstantPoolTag::Utf8:
            case ConstantPoolTag::Integer:
            case ConstantPoolTag::Float:
            case ConstantPoolTag::Long:
            case ConstantPoolTag::Double:
            case ConstantPoolTag::Class:
            case ConstantPoolTag::String:
            case ConstantPoolTag::FieldRef:
            case ConstantPoolTag::MethodRef:
            case ConstantPoolTag::InterfaceMethodRef:
            case ConstantPoolTag::NameAndType:
            case ConstantPoolTag::MethodHandle:
            case ConstantPoolTag::MethodType:
            case ConstantPoolTag::Dynamic:
            case ConstantPoolTag::InvokeDynamic:
            case ConstantPoolTag::Module:
            case ConstantPoolTag::Package:
                return new ConstantPoolTag(tag);
        }

        return nullptr;
    }

    bool hasFlag(uint16_t flags, ClassAccessFlag flag)
    {
        return (flags & static_cast<uint16_t>(flag)) != 0;
    }

    std::vector<ClassAccessFlag> getClassFlags(uint16_t flags)
    {
        constexpr ClassAccessFlag knownFlags[] = {
            ClassAccessFlag::PUBLIC,
            ClassAccessFlag::FINAL,
            ClassAccessFlag::SUPER,
            ClassAccessFlag::INTERFACE,
            ClassAccessFlag::ABSTRACT,
            ClassAccessFlag::SYNTHETIC,
            ClassAccessFlag::ANNOTATION,
            ClassAccessFlag::ENUM,
            ClassAccessFlag::MODULE
        };

        return collectFlags(flags, knownFlags);
    }

    opt<ustr_view> FieldInfo::getName(const ClassFile& classFile) const
    {
        return classFile.utf8At(this->nameIndex);
    }
    opt<ustr_view> FieldInfo::getDescriptor(const ClassFile& classFile) const
    {
        return classFile.utf8At(this->descriptorIndex);
    }
    opt<ustr_view> MethodInfo::getName(const ClassFile& classFile) const
    {
        return classFile.utf8At(this->nameIndex);
    }
    opt<ustr_view> MethodInfo::getDescriptor(const ClassFile& classFile) const
    {
        return classFile.utf8At(this->descriptorIndex);
    }

    bool hasFlag(uint16_t flags, InnerClassAccessFlag flag)
    {
        return (flags & static_cast<uint16_t>(flag)) != 0;
    }

    bool hasFlag(uint16_t flags, FieldAccessFlag flag)
    {
        return (flags & static_cast<uint16_t>(flag)) != 0;
    }

    std::vector<FieldAccessFlag> getFieldFlags(uint16_t flags)
    {
        constexpr FieldAccessFlag knownFlags[] = {
            FieldAccessFlag::PUBLIC,
            FieldAccessFlag::PRIVATE,
            FieldAccessFlag::PROTECTED,
            FieldAccessFlag::STATIC,
            FieldAccessFlag::FINAL,
            FieldAccessFlag::VOLATILE,
            FieldAccessFlag::TRANSIENT,
            FieldAccessFlag::SYNTHETIC,
            FieldAccessFlag::ENUM
        };
        return collectFlags(flags, knownFlags);
    }

    std::vector<FieldAccessFlag> getFieldFlags(const FieldInfo& field)
    {
        return getFieldFlags(field.accessFlags);
    }

    bool hasFlag(uint16_t flags, MethodAccessFlag flag)
    {
        return (flags & static_cast<uint16_t>(flag)) != 0;
    }

    std::vector<MethodAccessFlag> getMethodFlags(uint16_t flags)
    {
        constexpr MethodAccessFlag knownFlags[] = {
            MethodAccessFlag::PUBLIC,
            MethodAccessFlag::PRIVATE,
            MethodAccessFlag::PROTECTED,
            MethodAccessFlag::STATIC,
            MethodAccessFlag::FINAL,
            MethodAccessFlag::SYNCHRONIZED,
            MethodAccessFlag::BRIDGE,
            MethodAccessFlag::VARARGS,
            MethodAccessFlag::NATIVE,
            MethodAccessFlag::ABSTRACT,
            MethodAccessFlag::STRICT,
            MethodAccessFlag::SYNTHETIC
        };
        return collectFlags(flags, knownFlags);
    }

    std::vector<MethodAccessFlag> getMethodFlags(const MethodInfo& method)
    {
        return getMethodFlags(method.accessFlags);
    }

    opt<ustr_view> getThisClass(ClassFile& classFile)
    {
        return classFile.getClassName();
    }

    opt<ustr_view> getSuperClass(ClassFile& classFile)
    {
        if (classFile.superClass != 0)
        {
            return classFile.getSuperClassName();
        }
        return OBJECT_CLASS;
    }

    std::vector<ClassAccessFlag> getClassFlags(ClassFile& classFile)
    {
        return getClassFlags(classFile.accessFlags);
    }

    bool ClassFile::hasAccessFlag(ClassAccessFlag flag) const
    {
        return hasFlag(accessFlags, flag);
    }

    bool ClassFile::isInterface() const { return hasAccessFlag(ClassAccessFlag::INTERFACE); }
    bool ClassFile::isAnnotation() const { return hasAccessFlag(ClassAccessFlag::ANNOTATION); }
    bool ClassFile::isEnum() const { return hasAccessFlag(ClassAccessFlag::ENUM); }
    bool ClassFile::isModule() const { return hasAccessFlag(ClassAccessFlag::MODULE); }
    bool ClassFile::isRecord() const noexcept { return findAttribute<RecordAttr>() != nullptr; }

    opt<ustr_view> ClassFile::getClassName() const noexcept
    {
        return classNameAt(thisClass);
    }

    opt<ustr_view> ClassFile::getSuperClassName() const noexcept
    {
        return classNameAt(superClass);
    }

    opt<ustr_view> ClassFile::getPackageName() const noexcept
    {
        const auto name = getClassName();
        if (!name)
        {
            return std::nullopt;
        }

        const auto separator = name->rfind(u'/');
        return separator == ustr_view::npos ? name->substr(0, 0) : name->substr(0, separator);
    }

    opt<ustr_view> ClassFile::getSimpleClassName() const noexcept
    {
        const auto name = getClassName();
        if (!name)
        {
            return std::nullopt;
        }

        const auto separator = name->rfind(u'/');
        return separator == ustr_view::npos ? *name : name->substr(separator + 1);
    }

    opt<ClassFile::InnerClassInfo> ClassFile::getInnerClassInfo() const
    {
        const auto name = getClassName();
        const auto* attribute = findAttribute<InnerClassesAttr>();
        if (!name || !attribute)
        {
            return std::nullopt;
        }

        HexReader reader(attribute->bytes());
        const auto count = reader.readU2();
        for (uint16_t i = 0; i < count; ++i)
        {
            const auto innerIndex = reader.readU2();
            const auto outerIndex = reader.readU2();
            const auto nameIndex = reader.readU2();
            const auto flags = reader.readU2();
            if (classNameAt(innerIndex) == name)
            {
                return InnerClassInfo{
                    .outerName = classNameAt(outerIndex),
                    .simpleName = utf8At(nameIndex),
                    .accessFlags = flags
                };
            }
        }
        return std::nullopt;
    }

    opt<std::vector<ustr>> ClassFile::getPermittedSubclassBinaryNames() const
    {
        const auto* attribute = findAttribute<PermittedSubclassesAttr>();
        if (!attribute)
        {
            return std::nullopt;
        }

        HexReader reader(attribute->bytes());
        const auto count = reader.readU2();
        std::vector<ustr> names;
        names.reserve(count);
        for (uint16_t i = 0; i < count; ++i)
        {
            if (const auto name = classNameAt(reader.readU2()))
            {
                auto& binaryName = names.emplace_back(*name);
                std::ranges::replace(binaryName, u'/', u'.');
            }
        }
        return names;
    }

    opt<ustr_view> ClassFile::interfaceNameAt(std::size_t index) const noexcept
    {
        if (index >= interfaces.size())
        {
            return std::nullopt;
        }
        return classNameAt(interfaces[index]);
    }

    const FieldInfo* ClassFile::findField(ustr_view name, ustr_view descriptor) const
    {
        for (const auto& field : fields)
        {
            if (field.getName(*this) == name && field.getDescriptor(*this) == descriptor)
            {
                return &field;
            }
        }
        return nullptr;
    }

    const MethodInfo* ClassFile::findMethod(ustr_view name, ustr_view descriptor) const
    {
        for (const auto& method : methods)
        {
            if (method.getName(*this) == name && method.getDescriptor(*this) == descriptor)
            {
                return &method;
            }
        }
        return nullptr;
    }

    const AttributeInfo* ClassFile::findAttribute(ustr_view name) const noexcept
    {
        return findAttribute(attributes, name);
    }

    const AttributeInfo* ClassFile::findAttribute(
        std::span<const AttributeInfo> entries, ustr_view name) const noexcept
    {
        for (const auto& attribute : entries)
        {
            if (utf8At(attribute.nameIndex) == name)
            {
                return &attribute;
            }
        }
        return nullptr;
    }

    const ConstantPoolObj* ClassFile::constantAt(std::size_t index) const noexcept
    {
        if (index == 0 || index > constantPool.size())
        {
            return nullptr;
        }
        return constantPool[index - 1].get();
    }

    opt<ustr_view> ClassFile::utf8At(std::size_t index) const noexcept
    {
        if (const auto* entry = constantAt<Utf8ConstantPoolObj>(index))
        {
            return ustr_view(entry->data);
        }
        return std::nullopt;
    }

    opt<ustr_view> ClassFile::stringAt(std::size_t index) const noexcept
    {
        if (const auto* entry = constantAt<StringConstantPoolObj>(index))
        {
            return utf8At(entry->stringIndex);
        }
        return std::nullopt;
    }

    opt<ustr_view> ClassFile::classNameAt(std::size_t index) const noexcept
    {
        if (const auto* entry = constantAt<ClassConstantPoolObj>(index))
        {
            return utf8At(entry->nameIndex);
        }
        return std::nullopt;
    }

    opt<ClassFile::NameAndType> ClassFile::nameAndTypeAt(std::size_t index) const noexcept
    {
        const auto* entry = constantAt<NameAndTypeConstantPoolObj>(index);
        if (!entry)
        {
            return std::nullopt;
        }

        const auto name = utf8At(entry->nameIndex);
        const auto descriptor = utf8At(entry->descriptorIndex);
        if (!name || !descriptor)
        {
            return std::nullopt;
        }
        return NameAndType{*name, *descriptor};
    }
}
