//
// Created by NHCM on 2026/12/13.
//

#include "ClassFileGenerator.h"

#include <bit>
#include <limits>
#include <stdexcept>

#include "main/tool/EncodingTool.h"

namespace javac::bc
{
    ClassFileGenerator::ClassFileGenerator(LangLevel targetLangLevel)
    : targetLangLevel(targetLangLevel)
    {
        init();
    }

    ClassFileGenerator::ClassFileGenerator(ClassFile file)
        : targetLangLevel(LangLevel::Eight), classFile(smove(file))
    {
    }

    void ClassFileGenerator::init()
    {
        classFile = ClassFile{};
        utf8Constants.clear();
        constants.clear();
        classFile.setVersion(classFileMajorVersion(targetLangLevel));
        generator = {};
    }

    void ClassFileGenerator::setMajorVersion(LangLevel majorVersion)
    {
        targetLangLevel = majorVersion;
        classFile.setVersion(classFileMajorVersion(majorVersion), classFile.getMinorVersion());
    }

    void ClassFileGenerator::setMinorVersion(uint16_t minorVersion)
    {
        classFile.setVersion(classFile.getMajorVersion(), minorVersion);
    }

    uint16_t ClassFileGenerator::addConstantObj(uptr<ConstantPoolObj> constant)
    {
        return classFile.addConstant(smove(constant));
    }

    void ClassFileGenerator::defineClass(ustr_view name, uint16_t flags, ustr_view superName)
    {
        const uint16_t classIndex = addClass(name);
        const uint16_t superIndex = superName.empty() ? 0 : addClass(superName);
        classFile.setThisClassIndex(classIndex);
        classFile.setSuperClassIndex(superIndex);
        classFile.setAccessFlags(flags);
    }

    void ClassFileGenerator::addInterface(ustr_view name)
    {
        classFile.addInterface(addClass(name));
    }

    uint16_t ClassFileGenerator::addUtf8(ustr_view text)
    {
        if (const auto entry = utf8Constants.find(text); entry != utf8Constants.end())
            return entry->second;
        const auto index = addConstantObj(makeUniq<Utf8ConstantPoolObj>(ustr(text)));
        utf8Constants.emplace(text, index);
        return index;
    }

    uint16_t ClassFileGenerator::addClass(ustr_view name)
    {
        const auto nameIndex = addUtf8(name);
        return internConstant<ClassConstantPoolObj>(ConstantPoolTag::Class, nameIndex, 0, nameIndex);
    }

    uint16_t ClassFileGenerator::addString(ustr_view value)
    {
        const auto textIndex = addUtf8(value);
        return internConstant<StringConstantPoolObj>(ConstantPoolTag::String, textIndex, 0, textIndex);
    }

    uint16_t ClassFileGenerator::addInteger(jint value)
    {
        return internConstant<IntegerConstantPoolObj>(ConstantPoolTag::Integer, static_cast<uint32_t>(value), 0, value);
    }

    uint16_t ClassFileGenerator::addFloat(jfloat value)
    {
        return internConstant<FloatConstantPoolObj>(ConstantPoolTag::Float, std::bit_cast<uint32_t>(value), 0, value);
    }

    uint16_t ClassFileGenerator::addLong(jlong value)
    {
        return internConstant<LongConstantPoolObj>(ConstantPoolTag::Long, static_cast<uint64_t>(value), 0, value);
    }

    uint16_t ClassFileGenerator::addDouble(jdouble value)
    {
        return internConstant<DoubleConstantPoolObj>(ConstantPoolTag::Double, std::bit_cast<uint64_t>(value), 0, value);
    }

    uint16_t ClassFileGenerator::addNameAndType(ustr_view name, ustr_view descriptor)
    {
        const uint16_t nameIndex = addUtf8(name);
        const uint16_t descriptorIndex = addUtf8(descriptor);
        return internConstant<NameAndTypeConstantPoolObj>(ConstantPoolTag::NameAndType, nameIndex,
            descriptorIndex, nameIndex, descriptorIndex);
    }

    uint16_t ClassFileGenerator::addFieldRef(ustr_view owner, ustr_view name, ustr_view descriptor)
    {
        const uint16_t classIndex = addClass(owner);
        const uint16_t nameAndTypeIndex = addNameAndType(name, descriptor);
        return internConstant<FieldRefConstantPoolObj>(ConstantPoolTag::FieldRef, classIndex,
            nameAndTypeIndex, classIndex, nameAndTypeIndex);
    }

    uint16_t ClassFileGenerator::addMethodRef(ustr_view owner, ustr_view name, ustr_view descriptor, bool interfaceOwner)
    {
        const uint16_t classIndex = addClass(owner);
        const uint16_t nameAndTypeIndex = addNameAndType(name, descriptor);
        if (interfaceOwner)
        {
            return internConstant<InterfaceMethodRefConstantPoolObj>(ConstantPoolTag::InterfaceMethodRef, classIndex,
                nameAndTypeIndex, classIndex, nameAndTypeIndex);
        }
        return internConstant<MethodRefConstantPoolObj>(ConstantPoolTag::MethodRef, classIndex,
            nameAndTypeIndex, classIndex, nameAndTypeIndex);
    }

    AttributeInfo ClassFileGenerator::makeAttribute(ustr_view name, ByteArray bytes)
    {
        return AttributeInfo(addUtf8(name), smove(bytes));
    }

    AttributeInfo ClassFileGenerator::makeAttribute(AttributeType type, ByteArray bytes)
    {
        const ustr_view name = attributeName(type);
        if (name.empty())
        {
            throw std::invalid_argument("Unknown attribute type requires an explicit name");
        }
        return makeAttribute(name, smove(bytes));
    }

    static ByteArray attributeIndex(uint16_t index)
    {
        HexGenerator output;
        output.writeU2(index);
        return smove(output).takeBytes();
    }

    static void writeAttributeCount(HexGenerator& output, std::size_t count)
    {
        if (count > std::numeric_limits<uint16_t>::max())
        {
            throw std::length_error("Attribute table exceeds the u2 count limit");
        }
        output.writeU2(static_cast<uint16_t>(count));
    }

    AttributeInfo ClassFileGenerator::makeConstantValueAttribute(uint16_t constantIndex)
    {
        return makeAttribute(AttributeType::ConstantValue, attributeIndex(constantIndex));
    }

    AttributeInfo ClassFileGenerator::makeSourceFileAttribute(ustr_view fileName)
    {
        return makeAttribute(AttributeType::SourceFile, attributeIndex(addUtf8(fileName)));
    }

    AttributeInfo ClassFileGenerator::makeSignatureAttribute(ustr_view signature)
    {
        return makeAttribute(AttributeType::Signature, attributeIndex(addUtf8(signature)));
    }

    AttributeInfo ClassFileGenerator::makeExceptionsAttribute(std::span<const ustr_view> classNames)
    {
        HexGenerator output;
        writeAttributeCount(output, classNames.size());
        for (ustr_view name : classNames)
        {
            output.writeU2(addClass(name));
        }
        return makeAttribute(AttributeType::Exceptions, smove(output).takeBytes());
    }

    AttributeInfo ClassFileGenerator::makeLineNumberTableAttribute(std::span<const LineNumberEntry> entries)
    {
        HexGenerator output;
        writeAttributeCount(output, entries.size());
        for (const auto& entry : entries)
        {
            output.writeU2(entry.startPc);
            output.writeU2(entry.lineNumber);
        }
        return makeAttribute(AttributeType::LineNumberTable, smove(output).takeBytes());
    }

    AttributeInfo ClassFileGenerator::makeLocalVariableTableAttribute(std::span<const LocalVariableEntry> entries,
        bool genericSignatures)
    {
        HexGenerator output;
        writeAttributeCount(output, entries.size());
        for (const auto& entry : entries)
        {
            output.writeU2(entry.startPc);
            output.writeU2(entry.length);
            output.writeU2(entry.nameIndex);
            output.writeU2(entry.typeIndex);
            output.writeU2(entry.slot);
        }
        return makeAttribute(genericSignatures ? AttributeType::LocalVariableTypeTable
                                               : AttributeType::LocalVariableTable, smove(output).takeBytes());
    }

    AttributeInfo ClassFileGenerator::makeInnerClassesAttribute(std::span<const InnerClassEntry> entries)
    {
        HexGenerator output;
        writeAttributeCount(output, entries.size());
        for (const auto& entry : entries)
        {
            output.writeU2(entry.innerClassIndex);
            output.writeU2(entry.outerClassIndex);
            output.writeU2(entry.innerNameIndex);
            output.writeU2(entry.accessFlags);
        }
        return makeAttribute(AttributeType::InnerClasses, smove(output).takeBytes());
    }

    AttributeInfo ClassFileGenerator::makeMethodParametersAttribute(std::span<const MethodParameterEntry> entries)
    {
        if (entries.size() > std::numeric_limits<uint8_t>::max())
        {
            throw std::length_error("MethodParameters attribute exceeds the u1 count limit");
        }
        HexGenerator output;
        output.writeU1(static_cast<uint8_t>(entries.size()));
        for (const auto& entry : entries)
        {
            output.writeU2(entry.nameIndex);
            output.writeU2(entry.accessFlags);
        }
        return makeAttribute(AttributeType::MethodParameters, smove(output).takeBytes());
    }

    AttributeInfo ClassFileGenerator::makeStackMapTableAttribute(std::span<const StackMapFullFrame> frames)
    {
        HexGenerator output;
        writeAttributeCount(output, frames.size());
        const auto writeTypes = [&](std::span<const VerificationTypeInfo> types)
        {
            writeAttributeCount(output, types.size());
            for (const auto& type : types)
            {
                output.writeU1(static_cast<uint8_t>(type.tag));
                if (type.tag == VerificationTypeTag::Object || type.tag == VerificationTypeTag::Uninitialized)
                {
                    output.writeU2(type.operand);
                }
            }
        };
        for (const auto& frame : frames)
        {
            output.writeU1(STACK_MAP_FULL_FRAME);
            output.writeU2(frame.offsetDelta);
            writeTypes(frame.locals);
            writeTypes(frame.stack);
        }
        return makeAttribute(AttributeType::StackMapTable, smove(output).takeBytes());
    }

    AttributeInfo ClassFileGenerator::makeCodeAttribute(uint16_t maxStack, uint16_t maxLocals,
        std::span<const std::byte> code, std::span<const AttributeInfo> attributes,
        std::span<const ExceptionTable> handlers)
    {
        if (code.empty() || code.size() > std::numeric_limits<uint16_t>::max())
        {
            throw std::length_error("Code attribute must contain between 1 and 65535 instruction bytes");
        }
        HexGenerator output;
        output.writeU2(maxStack);
        output.writeU2(maxLocals);
        output.writeU4(static_cast<uint32_t>(code.size()));
        output.writeBytes(code);
        writeAttributeCount(output, handlers.size());
        for (const auto& handler : handlers)
        {
            if (handler.startPc >= handler.endPc || handler.endPc > code.size() || handler.handlerPc >= code.size())
            {
                throw std::invalid_argument("Code exception handler is outside the instruction range");
            }
            output.writeU2(handler.startPc);
            output.writeU2(handler.endPc);
            output.writeU2(handler.handlerPc);
            output.writeU2(handler.catchTypeIndex);
        }
        writeAttributeCount(output, attributes.size());
        for (const AttributeInfo& attribute : attributes)
        {
            writeAttribute(output, attribute);
        }
        return makeAttribute(AttributeType::Code, smove(output).takeBytes());
    }

    void ClassFileGenerator::addAttribute(AttributeInfo attribute)
    {
        classFile.addAttribute(smove(attribute));
    }

    void ClassFileGenerator::addAttribute(ustr_view name, ByteArray bytes)
    {
        addAttribute(makeAttribute(name, smove(bytes)));
    }

    void ClassFileGenerator::addField(ustr_view name, ustr_view descriptor, uint16_t flags,
        std::vector<AttributeInfo> attributes)
    {
        if (!parseFieldDescriptor(descriptor))
        {
            throw std::invalid_argument("Invalid JVM field descriptor");
        }
        classFile.addField({
            .accessFlags = flags,
            .nameIndex = addUtf8(name),
            .descriptorIndex = addUtf8(descriptor),
            .attributes = smove(attributes)
        });
    }

    void ClassFileGenerator::addMethod(ustr_view name, ustr_view descriptor, uint16_t flags,
        std::vector<AttributeInfo> attributes)
    {
        if (!parseMethodDescriptor(descriptor))
        {
            throw std::invalid_argument("Invalid JVM method descriptor");
        }
        classFile.addMethod({
            .accessFlags = flags,
            .nameIndex = addUtf8(name),
            .descriptorIndex = addUtf8(descriptor),
            .attributes = smove(attributes)
        });
    }

    void ClassFileGenerator::writeConstantPool()
    {
        for (uint16_t i = 1; i < classFile.getConstantPoolCount(); ++i)
        {
            const ConstantPoolObj* constant = classFile.constantAt(i);
            if (!constant)
            {
                continue;
            }
            generator.writeU1(static_cast<uint8_t>(constant->tag));
            if (const auto* obj = dynamic_cast<const Utf8ConstantPoolObj*>(constant))
            {
                const ByteArray encoded = EncodingTool::encodeModifiedUtf8(obj->data);
                if (encoded.size() > std::numeric_limits<uint16_t>::max())
                {
                    throw std::length_error("CONSTANT_Utf8 exceeds the class file length limit");
                }
                generator.writeU2(static_cast<uint16_t>(encoded.size()));
                generator.writeBytes(encoded);
                continue;
            }
            if (const auto* obj = dynamic_cast<const IntegerConstantPoolObj*>(constant))
            {
                generator.writeU4(std::bit_cast<uint32_t>(obj->value));
                continue;
            }
            if (const auto* obj = dynamic_cast<const FloatConstantPoolObj*>(constant))
            {
                generator.writeU4(std::bit_cast<std::uint32_t>(obj->value));
                continue;
            }
            if (const auto* obj = dynamic_cast<const LongConstantPoolObj*>(constant))
            {
                generator.writeU8(std::bit_cast<std::uint64_t>(obj->value));
                continue;
            }
            if (const auto* obj = dynamic_cast<const DoubleConstantPoolObj*>(constant))
            {
                generator.writeU8(std::bit_cast<std::uint64_t>(obj->value));
                continue;
            }
            if (const auto* obj = dynamic_cast<const ClassConstantPoolObj*>(constant))
            {
                generator.writeU2(obj->nameIndex);
                continue;
            }
            if (const auto* obj = dynamic_cast<const StringConstantPoolObj*>(constant))
            {
                generator.writeU2(obj->stringIndex);
                continue;
            }
            if (const auto* obj = dynamic_cast<const FieldRefConstantPoolObj*>(constant))
            {
                generator.writeU2(obj->classIndex);
                generator.writeU2(obj->nameAndTypeIndex);
                continue;
            }
            if (const auto* obj = dynamic_cast<const MethodRefConstantPoolObj*>(constant))
            {
                generator.writeU2(obj->classIndex);
                generator.writeU2(obj->nameAndTypeIndex);
                continue;
            }
            if (const auto* obj = dynamic_cast<const InterfaceMethodRefConstantPoolObj*>(constant))
            {
                generator.writeU2(obj->classIndex);
                generator.writeU2(obj->nameAndTypeIndex);
                continue;
            }
            if (const auto* obj = dynamic_cast<const NameAndTypeConstantPoolObj*>(constant))
            {
                generator.writeU2(obj->nameIndex);
                generator.writeU2(obj->descriptorIndex);
                continue;
            }
            if (const auto* obj = dynamic_cast<const MethodHandleConstantPoolObj*>(constant))
            {
                generator.writeU1(obj->referenceKind);
                generator.writeU2(obj->referenceIndex);
                continue;
            }
            if (const auto* obj = dynamic_cast<const MethodTypeConstantPoolObj*>(constant))
            {
                generator.writeU2(obj->descriptorIndex);
                continue;
            }
            if (const auto* obj = dynamic_cast<const DynamicConstantPoolObj*>(constant))
            {
                generator.writeU2(obj->bootstrapMethodAttrIndex);
                generator.writeU2(obj->nameAndTypeIndex);
                continue;
            }
            if (const auto* obj = dynamic_cast<const InvokeDynamicConstantPoolObj*>(constant))
            {
                generator.writeU2(obj->bootstrapMethodAttrIndex);
                generator.writeU2(obj->nameAndTypeIndex);
                continue;
            }
            if (const auto* obj = dynamic_cast<const ModuleConstantPoolObj*>(constant))
            {
                generator.writeU2(obj->nameIndex);
                continue;
            }
            if (const auto* obj = dynamic_cast<const PackageConstantPoolObj*>(constant))
            {
                generator.writeU2(obj->nameIndex);
                continue;
            }
            throw std::invalid_argument("Unsupported class file constant pool entry");
        }
    }

    void ClassFileGenerator::writeAttribute(HexGenerator& output, const AttributeInfo& attribute)
    {
        const ByteArray& data = attribute.bytes();
        if (data.size() > std::numeric_limits<uint32_t>::max())
        {
            throw std::length_error("Class file attribute exceeds the u4 length limit");
        }
        output.writeU2(attribute.nameIndex);
        output.writeU4(static_cast<uint32_t>(data.size()));
        output.writeBytes(data);
    }

    ByteArray ClassFileGenerator::generate() &&
    {
        generator = {};
        generator.writeU4(MAGIC_NUMBER);
        generator.writeU2(classFile.getMinorVersion());
        generator.writeU2(classFile.getMajorVersion());

        generator.writeU2(classFile.getConstantPoolCount());
        writeConstantPool();

        generator.writeU2(classFile.getAccessFlags());
        generator.writeU2(classFile.getThisClassIndex());
        generator.writeU2(classFile.getSuperClassIndex());

        generator.writeU2(classFile.getInterfaceCount());
        for (const uint16_t interface : classFile.getInterfaces())
        {
            generator.writeU2(interface);
        }

        const auto writeMember = [&](const auto& member)
        {
            generator.writeU2(member.accessFlags);
            generator.writeU2(member.nameIndex);
            generator.writeU2(member.descriptorIndex);
            generator.writeU2(member.getAttributeCount());
            for (const AttributeInfo& attribute : member.attributes)
            {
                writeAttribute(generator, attribute);
            }
        };

        generator.writeU2(classFile.getFieldCount());
        for (const FieldInfo& field : classFile.getFields())
        {
            writeMember(field);
        }

        generator.writeU2(classFile.getMethodCount());
        for (const MethodInfo& method : classFile.getMethods())
        {
            writeMember(method);
        }

        generator.writeU2(classFile.getAttributeCount());
        for (const AttributeInfo& attribute : classFile.getClassAttributes())
        {
            writeAttribute(generator, attribute);
        }

        return smove(generator).takeBytes();
    }
} // javac
