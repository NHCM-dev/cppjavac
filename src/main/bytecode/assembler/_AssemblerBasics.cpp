//
// Created by NHCM on 2026/12/14.
//

#include "BytecodeAssembler.h"

namespace javac::bc
{
    ustr BytecodeAssembler::internalClassName(const semantic::TypeSymbol& type)
    {
        ustr name = type.binaryName;
        std::ranges::replace(name, u'.', u'/');
        return name;
    }

    ustr BytecodeAssembler::getClassName(semantic::TypeId type) const
    {
        const auto& declared = std::get<semantic::DeclaredType>(semanticResult.types.at(type));
        const auto& symbol = semanticResult.symbols.at(declared.declaration);
        return internalClassName(std::get<semantic::TypeSymbol>(symbol.data));
    }

    ustr BytecodeAssembler::getDescriptor(semantic::TypeId type) const
    {
        const auto& record = semanticResult.types.at(type);
        if (const auto* primitive = std::get_if<PrimitiveType>(&record))
        {
            return ustr(1, primitiveDescriptorCode(*primitive));
        }
        if (std::holds_alternative<semantic::DeclaredType>(record))
        {
            return u"L" + getClassName(type) + u";";
        }
        if (const auto* array = std::get_if<semantic::ArrayType>(&record))
        {
            return u"[" + getDescriptor(array->component);
        }
        if (const auto* variable = std::get_if<semantic::TypeVariable>(&record))
        {
            const auto& parameter = std::get<semantic::TypeParameterSymbol>(
                semanticResult.symbols.at(variable->declaration).data);
            return parameter.upperBounds.empty() ? u"Ljava/lang/Object;"
                                                 : getDescriptor(parameter.upperBounds.front());
        }
        if (const auto* special = std::get_if<semantic::SpecialType>(&record);
            special && *special == semantic::SpecialType::Void)
        {
            return u"V";
        }
        throw std::logic_error("Type cannot be represented in a JVM descriptor");
    }

    ustr BytecodeAssembler::getDescriptor(const semantic::ExecutableSymbol& executable) const
    {
        ustr descriptor = u"(";
        for (const semantic::SymbolId parameter : executable.parameters)
        {
            const auto& variable = std::get<semantic::VariableSymbol>(semanticResult.symbols.at(parameter).data);
            descriptor += getDescriptor(variable.type);
        }
        descriptor += u')';
        descriptor += executable.kind == semantic::ExecutableKind::Constructor
            ? u"V" : getDescriptor(executable.returnType);
        return descriptor;
    }
}