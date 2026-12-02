//
// Created by NHCM on 2026/12/2.
//

#include "ClassFileDef.h"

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

    std::optional<ustr_view> FieldInfo::getName(ClassFile& classFile) const
    {
        return classFile.utf8At(this->nameIndex);
    }
    std::optional<ustr_view> FieldInfo::getDescriptor(ClassFile& classFile) const
    {
        return classFile.utf8At(this->descriptorIndex);
    }
    std::optional<ustr_view> MethodInfo::getName(ClassFile& classFile) const
    {
        return classFile.utf8At(this->nameIndex);
    }
    std::optional<ustr_view> MethodInfo::getDescriptor(ClassFile& classFile) const
    {
        return classFile.utf8At(this->descriptorIndex);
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

    std::optional<ustr_view> getThisClass(ClassFile& classFile)
    {
        return classFile.utf8At(classFile.constantAt<ClassConstantPoolObj>(classFile.thisClass)->nameIndex);
    }

    std::optional<ustr_view> getSuperClass(ClassFile& classFile)
    {
        if (classFile.superClass != 0)
        {
            return classFile.utf8At(classFile.constantAt<ClassConstantPoolObj>(classFile.superClass)->nameIndex);
        }
        return OBJECT_CLASS;
    }

    std::vector<ClassAccessFlag> getClassFlags(ClassFile& classFile)
    {
        return getClassFlags(classFile.accessFlags);
    }

    const ConstantPoolObj* ClassFile::constantAt(std::size_t index) const noexcept
    {
        if (index == 0 || index > constantPool.size())
        {
            return nullptr;
        }
        return constantPool[index - 1].get();
    }

    std::optional<ustr_view> ClassFile::utf8At(std::size_t index) const noexcept
    {
        if (const auto* entry = constantAt<Utf8ConstantPoolObj>(index))
        {
            return ustr_view(entry->data);
        }
        return std::nullopt;
    }

    std::optional<ustr_view> ClassFile::stringAt(std::size_t index) const noexcept
    {
        if (const auto* entry = constantAt<StringConstantPoolObj>(index))
        {
            return utf8At(entry->stringIndex);
        }
        return std::nullopt;
    }

    std::optional<ustr_view> ClassFile::classNameAt(std::size_t index) const noexcept
    {
        if (const auto* entry = constantAt<ClassConstantPoolObj>(index))
        {
            return utf8At(entry->nameIndex);
        }
        return std::nullopt;
    }

    std::optional<ClassFile::NameAndType> ClassFile::nameAndTypeAt(std::size_t index) const noexcept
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
