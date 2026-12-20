//
// Created by NHCM on 2026/12/14.
//

#include "BCAssembler.h"

#include <algorithm>
#include <stdexcept>

namespace javac::bc
{
    const symbolic::Symbol& BCAssembler::requireSymbol(semantic::SymbolId id) const
    {
        return ast.symbols.at(id);
    }

    const semantic::TypeRecord& BCAssembler::requireType(semantic::TypeId id) const
    {
        return ast.types.at(id);
    }

    const semantic::TypeSymbol& BCAssembler::requireTypeSymbol(semantic::SymbolId id) const
    {
        return std::get<semantic::TypeSymbol>(requireSymbol(id).data);
    }

    const semantic::VariableSymbol& BCAssembler::requireVariable(semantic::SymbolId id) const
    {
        return std::get<semantic::VariableSymbol>(requireSymbol(id).data);
    }

    const symbolic::Expr& BCAssembler::unparenthesized(const symbolic::Expr& node)
    {
        const auto* value = &node;
        while (const auto* paren = dynamic_cast<const symbolic::ParenExpr*>(value))
            value = paren->expression.get();
        return *value;
    }

    const symbolic::Invocation& BCAssembler::requireInvocation(const symbolic::Invocable& node)
    {
        if (!node.invocation || !node.invocation->target)
            throw std::logic_error("Missing method target in symbolic AST");
        return *node.invocation;
    }

    bool BCAssembler::isVoid(semantic::TypeId type) const
    {
        const auto* kind = std::get_if<semantic::SpecialType>(&requireType(type));
        return kind && *kind == semantic::SpecialType::Void;
    }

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
        const auto& record = requireType(*erased);
        if (const auto* declared = std::get_if<semantic::DeclaredType>(&record))
            return internalClassName(requireTypeSymbol(declared->declaration));
        if (std::holds_alternative<semantic::ArrayType>(record))
            return getDescriptor(*erased);
        throw std::logic_error("Type does not name a JVM class");
    }

    opt<semantic::TypeId> BCAssembler::eraseTypeVariable(semantic::TypeId type) const
    {
        for (std::size_t i = 0; i < ast.types.size(); ++i)
        {
            const auto found = ast.types.find(type);
            if (found == ast.types.end())
                return std::nullopt;
            const auto* record = &found->second;
            if (const auto* variable = std::get_if<semantic::TypeVariable>(record))
            {
                const auto& bounds = std::get<semantic::TypeParameterSymbol>(requireSymbol(variable->declaration).data).upperBounds;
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
        const auto& record = requireType(*erased);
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
            const auto& variable = requireVariable(parameter);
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
