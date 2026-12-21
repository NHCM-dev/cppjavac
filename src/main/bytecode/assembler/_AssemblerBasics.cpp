//
// Created by NHCM on 2026/12/14.
//

#include "BCAssembler.h"

#include <algorithm>
#include <stdexcept>
#include <utility>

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
            } else if (const auto* wildcard = std::get_if<semantic::WildcardType>(record))
            {
                type = wildcard->kind == semantic::WildcardKind::Extends ? wildcard->bound : semantic::TypeId::Invalid;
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

    bool BCAssembler::isAssignableClass(ustr_view source, ustr_view target) const
    {
        if (source == target || target == JVM_OBJECT_CLASS)
            return true;
        if (source.starts_with(u'['))
        {
            if (target == u"java/lang/Cloneable" || target == u"java/io/Serializable")
                return true;
            if (!target.starts_with(u'['))
                return false;
            source.remove_prefix(1);
            target.remove_prefix(1);
            const auto referenceComponent = [](ustr_view type)
            {
                return type[0] == u'L' ? type.substr(1, type.size() - 2) : type;
            };
            return source.size() > 1 && target.size() > 1
                && isAssignableClass(referenceComponent(source), referenceComponent(target));
        }
        std::vector<ustr> pending{ustr(source)};
        std::set<semantic::SymbolId> seen;
        while (!pending.empty())
        {
            const auto name = smove(pending.back());
            pending.pop_back();
            if (name == target)
                return true;
            const auto found = classes.find(name);
            if (found == classes.end() || !seen.insert(found->second->id).second)
                continue;
            const auto& type = std::get<semantic::TypeSymbol>(found->second->data);
            if (type.superclass != semantic::TypeId::Invalid)
                pending.push_back(getClassName(type.superclass));
            for (const auto interfaceType : type.interfaces)
                pending.push_back(getClassName(interfaceType));
        }
        return false;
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

    ustr BCAssembler::getSignature(semantic::TypeId type) const
    {
        const auto& record = requireType(type);
        if (const auto* variable = std::get_if<semantic::TypeVariable>(&record))
            return u"T" + requireSymbol(variable->declaration).name + u";";
        if (const auto* array = std::get_if<semantic::ArrayType>(&record))
            return u"[" + getSignature(array->component);
        if (const auto* wildcard = std::get_if<semantic::WildcardType>(&record))
        {
            if (wildcard->kind == semantic::WildcardKind::Unbounded)
                return u"*";
            return (wildcard->kind == semantic::WildcardKind::Extends ? u"+" : u"-") + getSignature(wildcard->bound);
        }
        if (const auto* declared = std::get_if<semantic::DeclaredType>(&record))
        {
            const auto& symbol = requireSymbol(declared->declaration);
            ustr result = u"L" + internalClassName(std::get<semantic::TypeSymbol>(symbol.data));
            if (declared->enclosingType != semantic::TypeId::Invalid)
            {
                const auto enclosing = getSignature(declared->enclosingType);
                if (enclosing.find(u'<') != ustr::npos)
                    result = enclosing.substr(0, enclosing.size() - 1) + u"." + symbol.name;
            }
            if (!declared->arguments.empty())
            {
                result += u'<';
                for (const auto argument : declared->arguments)
                    result += getSignature(argument);
                result += u'>';
            }
            return result + u';';
        }
        return getDescriptor(type);
    }

    ustr BCAssembler::getTypeParametersSignature(std::span<const semantic::SymbolId> parameters) const
    {
        if (parameters.empty())
            return {};
        ustr result = u"<";
        for (const auto id : parameters)
        {
            const auto& parameter = requireSymbol(id);
            const auto& bounds = std::get<semantic::TypeParameterSymbol>(parameter.data).upperBounds;
            result += parameter.name + u":";
            if (bounds.empty())
                result += u"Ljava/lang/Object;";
            for (std::size_t i = 0; i < bounds.size(); ++i)
            {
                const auto* declared = std::get_if<semantic::DeclaredType>(&requireType(bounds[i]));
                if (i > 0 || (declared && (requireTypeSymbol(declared->declaration).kind == semantic::TypeDeclarationKind::Interface
                    || requireTypeSymbol(declared->declaration).kind == semantic::TypeDeclarationKind::Annotation)))
                    result += u':';
                result += getSignature(bounds[i]);
            }
        }
        return result + u'>';
    }

    void BCAssembler::addExecutableSignature(const semantic::ExecutableSymbol& executable,
        ClassFileGenerator& generator, std::vector<AttributeInfo>& attributes) const
    {
        auto signature = getTypeParametersSignature(executable.typeParameters) + u"(";
        if (executable.externalEnclosingParameter != semantic::TypeId::Invalid)
            signature += getSignature(executable.externalEnclosingParameter);
        for (const auto parameter : executable.parameters)
            signature += getSignature(requireVariable(parameter).type);
        signature += u')';
        signature += executable.kind == semantic::ExecutableKind::Constructor
            ? u"V" : getSignature(executable.returnType);
        const bool genericThrows = std::ranges::any_of(executable.thrownTypes, [&](auto type)
        {
            return std::holds_alternative<semantic::TypeVariable>(requireType(type));
        });
        if (genericThrows)
            for (const auto type : executable.thrownTypes)
                signature += u'^' + getSignature(type);
        if (signature != getDescriptor(executable))
            attributes.push_back(generator.makeSignatureAttribute(signature));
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

    bool BCAssembler::canAnnotate(const symbolic::Annotation& annotation, ustr_view target) const
    {
        if (!annotation.reference)
            return false;
        const auto& targets = requireTypeSymbol(annotation.reference->id).annotationTargets;
        if (targets)
            return std::ranges::find(*targets, target) != targets->end();
        return target != u"TYPE_USE" && target != u"TYPE_PARAMETER";
    }

    std::vector<const symbolic::Annotation*> BCAssembler::getAnnotations(
        std::span<const uptr<symbolic::ModifierFlag>> modifiers, ustr_view target) const
    {
        std::vector<const symbolic::Annotation*> annotations;
        for (const auto& modifier : modifiers)
            if (modifier->annotation && (canAnnotate(*modifier->annotation, target)
                || (target == u"TYPE" && canAnnotate(*modifier->annotation, u"TYPE_USE"))
                || (target == u"ANNOTATION_TYPE" && (canAnnotate(*modifier->annotation, u"TYPE")
                    || canAnnotate(*modifier->annotation, u"TYPE_USE")))))
                annotations.push_back(modifier->annotation.get());
        return annotations;
    }

    void BCAssembler::writeAnnotationValue(HexGenerator& bytes, const symbolic::Expr& expression, semantic::TypeId expected,
        ClassFileGenerator& generator) const
    {
        const auto& value = unparenthesized(expression);
        if (const auto* array = std::get_if<semantic::ArrayType>(&requireType(expected)))
        {
            bytes.writeU1('[');
            if (const auto* initializer = dynamic_cast<const symbolic::ArrayInitializerExpr*>(&value))
            {
                bytes.writeU2(static_cast<uint16_t>(initializer->elements.size()));
                for (const auto& element : initializer->elements)
                    writeAnnotationValue(bytes, *element, array->component, generator);
            }
            else
            {
                bytes.writeU2(1);
                writeAnnotationValue(bytes, value, array->component, generator);
            }
        }
        else if (const auto* nested = dynamic_cast<const symbolic::Annotation*>(&value))
        {
            bytes.writeU1('@');
            writeAnnotation(bytes, *nested, generator);
        }
        else if (const auto* literal = dynamic_cast<const symbolic::ClassLiteralExpr*>(&value))
        {
            bytes.writeU1('c');
            bytes.writeU2(generator.addUtf8(getDescriptor(literal->literalType->type)));
        }
        else if (const auto* reference = dynamic_cast<const symbolic::ValueReferenceExpr*>(&value);
            reference && reference->reference && std::holds_alternative<semantic::VariableSymbol>(reference->reference->data)
            && std::get<semantic::VariableSymbol>(reference->reference->data).kind == semantic::VariableKind::EnumConstant)
        {
            bytes.writeU1('e');
            bytes.writeU2(generator.addUtf8(getDescriptor(expected)));
            bytes.writeU2(generator.addUtf8(reference->reference->name));
        }
        else
        {
            if (!value.constantValue)
                throw std::logic_error("Missing constant annotation value");
            if (const auto* string = std::get_if<ustr>(&*value.constantValue))
            {
                bytes.writeU1('s');
                bytes.writeU2(generator.addUtf8(*string));
                return;
            }
            const auto primitive = std::get<PrimitiveType>(requireType(expected));
            bytes.writeU1(static_cast<uint8_t>(primitiveDescriptorCode(primitive)));
            bytes.writeU2(std::visit([&](const auto& constant) -> uint16_t
            {
                if constexpr (std::is_arithmetic_v<std::decay_t<decltype(constant)>>)
                {
                    switch (primitive)
                    {
                        case PrimitiveType::Long: return generator.addLong(static_cast<jlong>(constant));
                        case PrimitiveType::Float: return generator.addFloat(static_cast<jfloat>(constant));
                        case PrimitiveType::Double: return generator.addDouble(static_cast<jdouble>(constant));
                        default: return generator.addInteger(static_cast<jint>(constant));
                    }
                }
                throw std::logic_error("Wrong constant type for annotation element");
            }, *value.constantValue));
        }
    }

    void BCAssembler::writeAnnotation(HexGenerator& bytes, const symbolic::Annotation& annotation,
        ClassFileGenerator& generator) const
    {
        bytes.writeU2(generator.addUtf8(u"L" + internalClassName(requireTypeSymbol(annotation.reference->id)) + u";"));
        bytes.writeU2(static_cast<uint16_t>(annotation.arguments.size()));
        for (const auto& argument : annotation.arguments)
        {
            const auto& method = *argument->reference;
            bytes.writeU2(generator.addUtf8(method.name));
            writeAnnotationValue(bytes, *argument->value, std::get<semantic::ExecutableSymbol>(method.data).returnType, generator);
        }
    }

    void BCAssembler::writeAnnotations(HexGenerator& bytes, std::span<const symbolic::Annotation* const> annotations,
        semantic::AnnotationRetention visibility, ClassFileGenerator& generator) const
    {
        std::vector<std::vector<const symbolic::Annotation*>> groups;
        std::unordered_map<semantic::SymbolId, std::size_t> indices;
        for (const auto* annotation : annotations)
        {
            if (!annotation->reference)
                continue;
            const auto [entry, inserted] = indices.try_emplace(annotation->reference->id, groups.size());
            if (inserted)
                groups.emplace_back();
            groups[entry->second].push_back(annotation);
        }
        const auto count = std::ranges::count_if(groups, [&](const auto& group)
            { return annotationGroupRetention(group) == visibility; });
        bytes.writeU2(static_cast<uint16_t>(count));
        for (const auto& group : groups)
            if (annotationGroupRetention(group) == visibility)
                writeAnnotationGroup(bytes, group, generator);
    }

    semantic::AnnotationRetention BCAssembler::annotationGroupRetention(
        std::span<const symbolic::Annotation* const> group) const
    {
        const auto& type = requireTypeSymbol(group.front()->reference->id);
        if (group.size() > 1 && !type.repeatableContainerDescriptor.empty())
        {
            const auto descriptor = ustr_view(type.repeatableContainerDescriptor);
            const auto container = classes.find(descriptor.substr(1, descriptor.size() - 2));
            if (container != classes.end())
                return std::get<semantic::TypeSymbol>(container->second->data).annotationRetention;
        }
        return type.annotationRetention;
    }

    void BCAssembler::writeAnnotationGroup(HexGenerator& bytes, std::span<const symbolic::Annotation* const> group,
        ClassFileGenerator& generator) const
    {
        if (group.size() == 1)
        {
            writeAnnotation(bytes, *group.front(), generator);
            return;
        }
        const auto& container = requireTypeSymbol(group.front()->reference->id).repeatableContainerDescriptor;
        if (container.empty())
            throw std::logic_error("Missing container for repeatable annotation");
        bytes.writeU2(generator.addUtf8(container));
        bytes.writeU2(1);
        bytes.writeU2(generator.addUtf8(u"value"));
        bytes.writeU1('[');
        bytes.writeU2(static_cast<uint16_t>(group.size()));
        for (const auto* annotation : group)
        {
            bytes.writeU1('@');
            writeAnnotation(bytes, *annotation, generator);
        }
    }

    void BCAssembler::addAnnotations(std::span<const symbolic::Annotation* const> annotations, ClassFileGenerator& generator,
        std::vector<AttributeInfo>& attributes) const
    {
        using enum semantic::AnnotationRetention;
        for (const auto visibility : {Runtime, Class})
        {
            HexGenerator bytes;
            writeAnnotations(bytes, annotations, visibility, generator);
            if (bytes.position() > 2)
                attributes.push_back(generator.makeAttribute(visibility == Runtime
                    ? AttributeType::RuntimeVisibleAnnotations : AttributeType::RuntimeInvisibleAnnotations, bytes.bytes()));
        }
    }

    void BCAssembler::addParameterAnnotations(const symbolic::ExecutableDecl& executable, ClassFileGenerator& generator,
        std::vector<AttributeInfo>& attributes) const
    {
        using enum semantic::AnnotationRetention;
        for (const auto visibility : {Runtime, Class})
        {
            HexGenerator bytes;
            bytes.writeU1(static_cast<uint8_t>(executable.parameters.size()));
            for (const auto& parameter : executable.parameters)
                writeAnnotations(bytes, getAnnotations(parameter->modifiers, u"PARAMETER"), visibility, generator);
            if (bytes.position() > 1 + 2 * executable.parameters.size())
                attributes.push_back(generator.makeAttribute(visibility == Runtime
                    ? AttributeType::RuntimeVisibleParameterAnnotations : AttributeType::RuntimeInvisibleParameterAnnotations,
                    bytes.bytes()));
        }
    }

    void BCAssembler::collectTypeAnnotations(std::vector<TypeAnnotationEntry>& entries, const TypeAnnotationTarget& target,
        const symbolic::TypeNode* type, std::span<const uptr<symbolic::ArrayDimension>> dimensions,
        std::span<const uptr<symbolic::ModifierFlag>> modifiers, const symbolic::ArrayDimension* varargs) const
    {
        symbolic::TypePath prefix;
        const auto array = [&](const symbolic::ArrayDimension& dimension)
        {
            for (const auto& annotation : dimension.annotations)
                entries.push_back({target, prefix, annotation.get()});
            prefix.push_back({symbolic::TypePathKind::ArrayElement});
        };
        // Dimensions written after a declarator surround the type written before it.
        for (const auto& dimension : dimensions)
            array(*dimension);
        std::size_t writtenArrayDepth = 0;
        if (varargs)
        {
            if (type)
            {
                const auto firstNonArray = std::ranges::find_if(type->leadingAnnotationPath,
                    [](const auto& step) { return step.kind != symbolic::TypePathKind::ArrayElement; });
                writtenArrayDepth = firstNonArray - type->leadingAnnotationPath.begin();
            }
            // The ellipsis follows the written brackets and precedes the base type.
            auto ellipsisPath = prefix;
            ellipsisPath.insert(ellipsisPath.end(), writtenArrayDepth, {symbolic::TypePathKind::ArrayElement});
            for (const auto& annotation : varargs->annotations)
                entries.push_back({target, ellipsisPath, annotation.get()});
        }
        if (type)
        {
            for (const auto& entry : type->typeAnnotations)
            {
                auto path = prefix;
                path.insert(path.end(), entry.path.begin(), entry.path.end());
                if (varargs && entry.path.size() >= writtenArrayDepth)
                    path.insert(path.begin() + prefix.size() + writtenArrayDepth, {symbolic::TypePathKind::ArrayElement});
                entries.push_back({target, smove(path), entry.annotation.get()});
            }
        }
        if (varargs)
            prefix.push_back({symbolic::TypePathKind::ArrayElement});
        if (type)
        {
            prefix.insert(prefix.end(), type->leadingAnnotationPath.begin(), type->leadingAnnotationPath.end());
        }
        for (const auto* annotation : getAnnotations(modifiers, u"TYPE_USE"))
            entries.push_back({target, prefix, annotation});
    }

    void BCAssembler::addTypeAnnotations(const std::vector<TypeAnnotationEntry>& entries, ClassFileGenerator& generator,
        std::vector<AttributeInfo>& attributes) const
    {
        using enum TypeAnnotationKind;
        using enum semantic::AnnotationRetention;
        const auto writeTarget = [](HexGenerator& bytes, const TypeAnnotationTarget& target)
        {
            bytes.writeU1(static_cast<uint8_t>(target.kind));
            switch (target.kind)
            {
                case ClassParameter: case MethodParameter: case FormalParameter:
                    bytes.writeU1(static_cast<uint8_t>(target.index));
                    break;
                case Supertype: case Throws: case Catch: case InstanceOf: case New:
                case ConstructorReference: case MethodReference:
                    bytes.writeU2(target.index);
                    break;
                case ClassParameterBound: case MethodParameterBound:
                    bytes.writeU1(static_cast<uint8_t>(target.index));
                    bytes.writeU1(target.argument);
                    break;
                case Cast: case ConstructorTypeArgument: case MethodTypeArgument:
                case ConstructorReferenceTypeArgument: case MethodReferenceTypeArgument:
                    bytes.writeU2(target.index);
                    bytes.writeU1(target.argument);
                    break;
                case Local: case Resource:
                    bytes.writeU2(static_cast<uint16_t>(target.ranges.size()));
                    for (const auto& range : target.ranges)
                    {
                        bytes.writeU2(range.startPc);
                        bytes.writeU2(range.length);
                        bytes.writeU2(range.slot);
                    }
                    break;
                case Field: case Return: case Receiver:
                    break;
            }
        };
        using Key = std::tuple<TypeAnnotationTarget, symbolic::TypePath, semantic::SymbolId>;
        std::map<Key, std::vector<const symbolic::Annotation*>> groups;
        for (const auto& entry : entries)
            if (entry.annotation->reference)
                groups[{entry.target, entry.path, entry.annotation->reference->id}].push_back(entry.annotation);
        for (const auto retention : {Runtime, Class})
        {
            const auto count = std::ranges::count_if(groups, [&](const auto& entry)
                { return annotationGroupRetention(entry.second) == retention; });
            if (!count)
                continue;
            if (!std::in_range<uint16_t>(count))
                throw std::length_error("Too many type annotations in one class-file attribute");
            HexGenerator bytes;
            bytes.writeU2(static_cast<uint16_t>(count));
            for (const auto& [key, group] : groups)
            {
                if (annotationGroupRetention(group) != retention)
                    continue;
                const auto& [target, path, symbol] = key;
                writeTarget(bytes, target);
                if (!std::in_range<uint8_t>(path.size()))
                    throw std::length_error("Type annotation path exceeds the JVM limit");
                bytes.writeU1(static_cast<uint8_t>(path.size()));
                for (const auto& step : path)
                {
                    bytes.writeU1(static_cast<uint8_t>(step.kind));
                    bytes.writeU1(step.argument);
                }
                writeAnnotationGroup(bytes, group, generator);
            }
            attributes.push_back(generator.makeAttribute(retention == Runtime
                ? AttributeType::RuntimeVisibleTypeAnnotations : AttributeType::RuntimeInvisibleTypeAnnotations, bytes.bytes()));
        }
    }

    void BCAssembler::collectTypeParameters(std::vector<TypeAnnotationEntry>& entries,
        std::span<const uptr<symbolic::GenericParameter>> parameters, bool method) const
    {
        using enum TypeAnnotationKind;
        for (std::size_t i = 0; i < parameters.size(); ++i)
        {
            const auto& parameter = *parameters[i];
            const auto index = static_cast<uint16_t>(i);
            for (const auto& annotation : parameter.annotations)
                entries.push_back({{method ? MethodParameter : ClassParameter, index}, {}, annotation.get()});
            uint8_t boundIndex = 0;
            if (!parameter.bounds.empty())
            {
                const auto* initial = std::get_if<semantic::DeclaredType>(&requireType(parameter.bounds.front()->type));
                if (initial)
                {
                    const auto kind = requireTypeSymbol(initial->declaration).kind;
                    if (kind == semantic::TypeDeclarationKind::Interface || kind == semantic::TypeDeclarationKind::Annotation)
                        boundIndex = 1; // Bound zero is reserved for the (possibly absent) class bound.
                }
            }
            for (const auto& bound : parameter.bounds)
                collectTypeAnnotations(entries, {method ? MethodParameterBound : ClassParameterBound, index, boundIndex++}, bound.get());
        }
    }

    void BCAssembler::addExecutableTypeAnnotations(const symbolic::ExecutableDecl& declaration,
        ClassFileGenerator& generator, std::vector<AttributeInfo>& attributes) const
    {
        using enum TypeAnnotationKind;
        std::vector<TypeAnnotationEntry> entries;
        collectTypeParameters(entries, declaration.typeParameters, true);
        if (const auto* method = dynamic_cast<const symbolic::MethodDecl*>(&declaration))
        {
            const auto& executable = std::get<semantic::ExecutableSymbol>(declaration.symbol->data);
            if (method->writtenReturnType && !isVoid(executable.returnType))
                collectTypeAnnotations(entries, {Return}, method->writtenReturnType.get(), method->returnDimensions, method->modifiers);
        }
        const auto* constructor = dynamic_cast<const symbolic::ConstructorDecl*>(&declaration);
        if (constructor)
        {
            for (const auto* annotation : getAnnotations(declaration.modifiers, u"TYPE_USE"))
                entries.push_back({{Return}, constructor->resultAnnotationPath, annotation});
        }
        if (declaration.receiverParam)
            collectTypeAnnotations(entries, {Receiver}, declaration.receiverParam->declaredType.get());
        uint16_t parameterIndex = 0;
        for (const auto& parameter : declaration.parameters)
        {
            if (parameter->symbol && ustr_view(parameter->symbol->name).starts_with(u"cppjavac-"))
            {
                if (!constructor)
                    ++parameterIndex;
                continue; // Constructor indices exclude the hidden parameters added by lowering.
            }
            collectTypeAnnotations(entries, {FormalParameter, parameterIndex++}, parameter->declaredType.get(),
                parameter->dimensions, parameter->modifiers, parameter->varargs.get());
        }
        for (std::size_t i = 0; i < declaration.thrownTypes.size(); ++i)
            collectTypeAnnotations(entries, {Throws, static_cast<uint16_t>(i)}, declaration.thrownTypes[i].get());
        addTypeAnnotations(entries, generator, attributes);
    }
}
