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
        const auto* declared = std::get_if<semantic::DeclaredType>(&semantics.types.at(*erased));
        if (!declared)
        {
            throw std::logic_error("Type has no JVM internal class name");
        }
        const auto& symbol = semantics.symbols.at(declared->declaration);
        return internalClassName(std::get<semantic::TypeSymbol>(symbol.data));
    }

    ustr BCAssembler::getClassName(const ast::TypeNode& node) const
    {
        return getClassName(semantics.writtenTypes.at(&node));
    }

    opt<semantic::TypeId> BCAssembler::eraseTypeVariable(semantic::TypeId type) const
    {
        while (const auto* variable = std::get_if<semantic::TypeVariable>(&semantics.types.at(type)))
        {
            const auto& parameter = std::get<semantic::TypeParameterSymbol>(
                semantics.symbols.at(variable->declaration).data);
            if (parameter.upperBounds.empty())
            {
                return std::nullopt; // Implicit java.lang.Object bound.
            }
            type = parameter.upperBounds.front();
        }
        return type;
    }

    ustr BCAssembler::getDescriptor(semantic::TypeId type) const
    {
        const auto erased = eraseTypeVariable(type);
        if (!erased)
        {
            return u"L" + ustr(JVM_OBJECT_CLASS) + u";";
        }
        const auto& record = semantics.types.at(*erased);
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
        for (const semantic::SymbolId parameter : executable.parameters)
        {
            const auto& variable = std::get<semantic::VariableSymbol>(semantics.symbols.at(parameter).data);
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
