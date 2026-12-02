//
// Created by NHCM on 2026/12/2.
//

#include "ClassFileDef.h"

namespace javac::bc
{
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
}
