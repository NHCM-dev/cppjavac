//
// Created by Lpixel on 2026/12/2.
//

#include "ClassFileReader.h"

#include <bit>
#include <stdexcept>

#include "main/tool/FileIoTool.h"

namespace javac::bc
{
    namespace
    {
        ustr decodeModifiedUtf8(std::span<const std::byte> bytes, std::size_t offset)
        {
            ustr result;
            result.reserve(bytes.size());
            for (std::size_t i = 0; i < bytes.size();)
            {
                const auto start = i;
                const auto first = std::to_integer<uint8_t>(bytes[i++]);
                if (first > 0 && first < 0x80)
                {
                    result.push_back(static_cast<char16_t>(first));
                    continue;
                }

                unsigned continuationCount;
                unsigned value;
                unsigned minimum;
                if ((first & 0xE0) == 0xC0)
                {
                    continuationCount = 1;
                    value = first & 0x1F;
                    minimum = 0x80;
                }
                else if ((first & 0xF0) == 0xE0)
                {
                    continuationCount = 2;
                    value = first & 0x0F;
                    minimum = 0x800;
                }
                else
                {
                    throw bytecode_exception(BCExceptionType::InvalidModifiedUtf8, offset + start);
                }

                if (bytes.size() - i < continuationCount)
                {
                    throw bytecode_exception(BCExceptionType::InvalidModifiedUtf8, offset + start);
                }
                for (unsigned j = 0; j < continuationCount; ++j)
                {
                    const auto next = std::to_integer<uint8_t>(bytes[i]);
                    if ((next & 0xC0) != 0x80)
                    {
                        throw bytecode_exception(BCExceptionType::InvalidModifiedUtf8, offset + i);
                    }
                    value = (value << 6) | (next & 0x3F);
                    ++i;
                }
                if (value < minimum && !(first == 0xC0 && value == 0))
                {
                    throw bytecode_exception(BCExceptionType::InvalidModifiedUtf8, offset + start);
                }
                result.push_back(static_cast<char16_t>(value));
            }
            return result;
        }
    }

    ClassFileReader::ClassFileReader(const Path& filePath)
    {
        fileData = FileIOTool::readBytes(filePath);
        reader = HexReader(fileData);
    }

    ClassFileReader::ClassFileReader(const ByteArray& fileData)
    {
        this->fileData = fileData;
        reader = HexReader(fileData);
    }

    AttributeInfo ClassFileReader::readAttribute()
    {
        AttributeInfo result;

        result.nameIndex = reader.readU2();

        const uint32_t length = reader.readU4();
        const std::span<const std::byte> bytes = reader.readBytes(length);
        result.data.reserve(bytes.size());
        for (const std::byte byte : bytes)
        {
            result.data.push_back(byte);
        }

        return result;
    }

    void ClassFileReader::readConstantPool(ClassFile& result)
    {
        for (uint16_t slot = 0; slot < result.constantPoolCount; ++slot)
        {
            const size_t tagOffset = reader.position();
            const uptr<ConstantPoolTag> tag(ConstantPoolTagFromU1(reader.readU1()));

            if (tag == nullptr)
            {
                throw bytecode_exception(BCExceptionType::InvalidConstantPoolTag, tagOffset);
            }

            bool occupiesTwoSlots = *tag == ConstantPoolTag::Long || *tag == ConstantPoolTag::Double;

            if (occupiesTwoSlots && slot + 1 == result.constantPoolCount)
            {
                throw bytecode_exception(BCExceptionType::InvalidConstantPoolCount, tagOffset);
            }

            switch (*tag)
            {
                case ConstantPoolTag::Utf8:
                {
                    const uint16_t length = reader.readU2();
                    const size_t offset = reader.position();
                    auto data = decodeModifiedUtf8(reader.readBytes(length), offset);
                    result.constantPool.push_back(makeUniq<Utf8ConstantPoolObj>(smove(data)));
                    break;
                }
                case ConstantPoolTag::Integer:
                    result.constantPool.push_back(makeUniq<IntegerConstantPoolObj>(std::bit_cast<int32_t>(reader.readU4())));
                    break;
                case ConstantPoolTag::Float:
                    result.constantPool.push_back(makeUniq<FloatConstantPoolObj>(std::bit_cast<float>(reader.readU4())));
                    break;
                case ConstantPoolTag::Long:
                    result.constantPool.push_back(makeUniq<LongConstantPoolObj>(std::bit_cast<int64_t>(reader.readU8())));
                    break;
                case ConstantPoolTag::Double:
                    result.constantPool.push_back(makeUniq<DoubleConstantPoolObj>(std::bit_cast<double>(reader.readU8())));
                    break;
                case ConstantPoolTag::Class:
                    result.constantPool.push_back(makeUniq<ClassConstantPoolObj>(reader.readU2()));
                    break;
                case ConstantPoolTag::String:
                    result.constantPool.push_back(makeUniq<StringConstantPoolObj>(reader.readU2()));
                    break;
                case ConstantPoolTag::FieldRef:
                {
                    const auto classIndex = reader.readU2();
                    const auto nameAndTypeIndex = reader.readU2();
                    result.constantPool.push_back(makeUniq<FieldRefConstantPoolObj>(classIndex, nameAndTypeIndex));
                    break;
                }
                case ConstantPoolTag::MethodRef:
                {
                    const auto classIndex = reader.readU2();
                    const auto nameAndTypeIndex = reader.readU2();
                    result.constantPool.push_back(makeUniq<MethodRefConstantPoolObj>(classIndex, nameAndTypeIndex));
                    break;
                }
                case ConstantPoolTag::InterfaceMethodRef:
                {
                    const auto classIndex = reader.readU2();
                    const auto nameAndTypeIndex = reader.readU2();
                    result.constantPool.push_back(makeUniq<InterfaceMethodRefConstantPoolObj>(classIndex, nameAndTypeIndex));
                    break;
                }
                case ConstantPoolTag::NameAndType:
                {
                    const auto nameIndex = reader.readU2();
                    const auto descriptorIndex = reader.readU2();
                    result.constantPool.push_back(makeUniq<NameAndTypeConstantPoolObj>(nameIndex, descriptorIndex));
                    break;
                }
                case ConstantPoolTag::MethodHandle:
                {
                    const auto referenceKind = reader.readU1();
                    const auto referenceIndex = reader.readU2();
                    result.constantPool.push_back(makeUniq<MethodHandleConstantPoolObj>(referenceKind, referenceIndex));
                    break;
                }
                case ConstantPoolTag::MethodType:
                    result.constantPool.push_back(makeUniq<MethodTypeConstantPoolObj>(reader.readU2()));
                    break;
                case ConstantPoolTag::Dynamic:
                {
                    const auto bootstrapMethodAttrIndex = reader.readU2();
                    const auto nameAndTypeIndex = reader.readU2();
                    result.constantPool.push_back(makeUniq<DynamicConstantPoolObj>(bootstrapMethodAttrIndex, nameAndTypeIndex));
                    break;
                }
                case ConstantPoolTag::InvokeDynamic:
                {
                    const auto bootstrapMethodAttrIndex = reader.readU2();
                    const auto nameAndTypeIndex = reader.readU2();
                    result.constantPool.push_back(makeUniq<InvokeDynamicConstantPoolObj>(bootstrapMethodAttrIndex, nameAndTypeIndex));
                    break;
                }
                case ConstantPoolTag::Module:
                    result.constantPool.push_back(makeUniq<ModuleConstantPoolObj>(reader.readU2()));
                    break;
                case ConstantPoolTag::Package:
                    result.constantPool.push_back(makeUniq<PackageConstantPoolObj>(reader.readU2()));
                    break;
            }

            if (occupiesTwoSlots)
            {
                result.constantPool.push_back(nullptr);
                ++slot;
            }
        }
    }

    void ClassFileReader::readFields(ClassFile& result)
    {
        result.fieldsCount = reader.readU2();
        result.fields.reserve(result.fieldsCount);

        for (uint16_t fieldIndex = 0;fieldIndex < result.fieldsCount;fieldIndex++)
        {
            FieldInfo fieldInfo;

            fieldInfo.accessFlags = reader.readU2();
            fieldInfo.nameIndex = reader.readU2();
            fieldInfo.descriptorIndex = reader.readU2();
            fieldInfo.attributesCount = reader.readU2();

            fieldInfo.attributes.reserve(fieldInfo.attributesCount);

            for (uint16_t i = 0;i < fieldInfo.attributesCount;i++)
            {
                fieldInfo.attributes.emplace_back(readAttribute());
            }

            result.fields.emplace_back(smove(fieldInfo));
        }
    }

    void ClassFileReader::readMethods(ClassFile& result)
    {
        result.methodsCount = reader.readU2();
        result.methods.reserve(result.methodsCount);

        for (uint16_t i = 0; i < result.methodsCount; ++i)
        {
            MethodInfo methodInfo;

            methodInfo.accessFlags = reader.readU2();
            methodInfo.nameIndex = reader.readU2();
            methodInfo.descriptorIndex = reader.readU2();
            methodInfo.attributesCount = reader.readU2();

            methodInfo.attributes.reserve(methodInfo.attributesCount);
            for (uint16_t j = 0;j < methodInfo.attributesCount; ++j)
            {
                methodInfo.attributes.emplace_back(readAttribute());
            }

            result.methods.emplace_back(smove(methodInfo));
        }
    }

    void ClassFileReader::readAttributes(ClassFile& result)
    {
        result.attributeCount = reader.readU2();
        result.attributes.reserve(result.attributeCount);

        for (uint16_t i = 0; i < result.attributeCount; ++i)
        {
            result.attributes.emplace_back(readAttribute());
        }
    }

    ClassFile ClassFileReader::read()
    {
        reader = HexReader(fileData);
        try
        {
            if (reader.readU4() != MAGIC_NUMBER)
            {
                throw bytecode_exception(BCExceptionType::MagicNumberMismatch, reader.position());
            }

            ClassFile result{};

            result.minorVersion = reader.readU2();
            result.majorVersion = reader.readU2();
            const uint16_t count = reader.readU2();
            
            if (count == 0)
            {
                throw bytecode_exception(BCExceptionType::InvalidConstantPoolCount, reader.position() - 2);
            }
            
            result.constantPoolCount = count - 1;
            result.constantPool.reserve(result.constantPoolCount);

            readConstantPool(result);

            result.accessFlags = reader.readU2();
            result.thisClass = reader.readU2();
            result.superClass = reader.readU2();

            result.interfacesCount = reader.readU2();
            result.interfaces.reserve(result.interfacesCount);
            for (size_t i = 0; i < result.interfacesCount; ++i)
            {
                result.interfaces.push_back(reader.readU2());
            }

            this->readFields(result);
            this->readMethods(result);
            this->readAttributes(result);

            return result;
        } catch (const std::out_of_range& e)
        {
            throw bytecode_exception(BCExceptionType::OutOfRange, reader.position());
        }
    }
} // javac
