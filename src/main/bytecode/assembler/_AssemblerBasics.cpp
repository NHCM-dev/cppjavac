//
// Created by NHCM on 2026/12/14.
//

#include "BCAssembler.h"

#include <algorithm>

namespace javac::bc
{
    ustr BCAssembler::internalClassName(const semantic::TypeSymbol& type)
    {
        ustr name = type.binaryName;
        std::ranges::replace(name, u'.', u'/');
        return name;
    }

    ustr BCAssembler::getClassName(semantic::TypeId type) const
    {
        const auto erased = eraseTypeVariable(type);
        if (!erased)
        {
            return ustr(JVM_OBJECT_CLASS);
        }
        return internalClassName(semantics.requireDeclaredTypeSymbol(*erased));
    }

    ustr BCAssembler::getClassName(const ast::TypeNode& node) const
    {
        return getClassName(semantics.requireWrittenTypeId(node));
    }

    opt<semantic::TypeId> BCAssembler::eraseTypeVariable(semantic::TypeId type) const
    {
        for (std::size_t i = 0; i < semantics.types.size(); ++i)
        {
            const auto* record = semantics.findType(type);
            if (!record)
                return std::nullopt;
            if (const auto* variable = std::get_if<semantic::TypeVariable>(record))
            {
                const auto& bounds = semantics.requireTypeParameter(variable->declaration).upperBounds;
                type = bounds.empty() ? semantic::TypeId::Invalid : bounds.front();
            } else if (const auto* capture = std::get_if<semantic::CapturedType>(record))
            {
                type = capture->upperBound;
            } else if (const auto* intersection = std::get_if<semantic::IntersectionType>(record))
            {
                type = intersection->bounds.empty() ? semantic::TypeId::Invalid : intersection->bounds.front();
            } else
            {
                return type;
            }
        }
        return std::nullopt;
    }

    ustr BCAssembler::getDescriptor(semantic::TypeId type) const
    {
        const auto erased = eraseTypeVariable(type);
        if (!erased)
        {
            return u"L" + ustr(JVM_OBJECT_CLASS) + u";";
        }
        const auto& record = semantics.requireType(*erased);
        if (const auto* primitive = std::get_if<PrimitiveType>(&record))
        {
            return ustr(1, primitiveDescriptorCode(*primitive));
        }
        if (std::holds_alternative<semantic::DeclaredType>(record))
        {
            return u"L" + getClassName(*erased) + u";";
        }
        if (const auto* array = std::get_if<semantic::ArrayType>(&record))
        {
            return u"[" + getDescriptor(array->component);
        }
        if (const auto* special = std::get_if<semantic::SpecialType>(&record);
            special && *special == semantic::SpecialType::Void)
        {
            return u"V";
        }
        throw std::logic_error("Type cannot be represented in a JVM descriptor");
    }

    ustr BCAssembler::getDescriptor(const semantic::ExecutableSymbol& executable) const
    {
        ustr descriptor = u"(";
        if (executable.externalEnclosingParameter != semantic::TypeId::Invalid)
            descriptor += getDescriptor(executable.externalEnclosingParameter);
        for (const semantic::SymbolId parameter : executable.parameters)
        {
            const auto& variable = semantics.requireVariable(parameter);
            descriptor += getDescriptor(variable.type);
        }
        descriptor += u')';
        descriptor += executable.kind == semantic::ExecutableKind::Constructor
            ? u"V" : getDescriptor(executable.returnType);
        return descriptor;
    }

    opt<AttributeInfo> BCAssembler::makeExceptionsAttribute(const semantic::ExecutableSymbol& executable,
        ClassFileGenerator& generator) const
    {
        if (executable.thrownTypes.empty())
        {
            return std::nullopt;
        }

        std::vector<ustr> classNames;
        classNames.reserve(executable.thrownTypes.size());
        for (const semantic::TypeId type : executable.thrownTypes)
        {
            classNames.push_back(getClassName(type));
        }
        const std::vector<ustr_view> names(classNames.begin(), classNames.end());
        return generator.makeExceptionsAttribute(names);
    }
}
