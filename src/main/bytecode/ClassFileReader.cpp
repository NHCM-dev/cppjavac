//
// Created by Lpixel on 2026/12/2.
//

#include "ClassFileReader.h"

#include <bit>
#include <stdexcept>

#include "main/tool/FileIoTool.h"
#include "main/tool/EncodingTool.h"

namespace javac::bc
{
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
        const auto nameIndex = reader.readU2();
        const uint32_t length = reader.readU4();
        const std::span<const std::byte> bytes = reader.readBytes(length);
        return {nameIndex, ByteArray(bytes.begin(), bytes.end())};
    }

    void ClassFileReader::readConstantPool(ClassFile& result, uint16_t slotCount)
    {
        for (uint16_t slot = 0; slot < slotCount; ++slot)
        {
            const size_t tagOffset = reader.position();
            const uptr<ConstantPoolTag> tag(ConstantPoolTagFromU1(reader.readU1()));

            if (tag == nullptr)
            {
                throw bytecode_exception(BCExceptionType::InvalidConstantPoolTag, tagOffset);
            }

            bool occupiesTwoSlots = *tag == ConstantPoolTag::Long || *tag == ConstantPoolTag::Double;

            if (occupiesTwoSlots && slot + 1 == slotCount)
            {
                throw bytecode_exception(BCExceptionType::InvalidConstantPoolCount, tagOffset);
            }

            switch (*tag)
            {
                case ConstantPoolTag::Utf8:
                {
                    const uint16_t length = reader.readU2();
                    const size_t offset = reader.position();
                    const std::span<const std::byte> bytes = reader.readBytes(length);
                    try
                    {
                        result.addConstant(makeUniq<Utf8ConstantPoolObj>(EncodingTool::decodeModifiedUtf8(bytes)));
                    }
                    catch (const EncodingTool::ModifiedUtf8Error& error)
                    {
                        throw bytecode_exception(BCExceptionType::InvalidModifiedUtf8, offset + error.offset);
                    }
                    break;
                }
                case ConstantPoolTag::Integer:
                    result.addConstant(makeUniq<IntegerConstantPoolObj>(std::bit_cast<int32_t>(reader.readU4())));
                    break;
                case ConstantPoolTag::Float:
                    result.addConstant(makeUniq<FloatConstantPoolObj>(std::bit_cast<float>(reader.readU4())));
                    break;
                case ConstantPoolTag::Long:
                    result.addConstant(makeUniq<LongConstantPoolObj>(std::bit_cast<int64_t>(reader.readU8())));
                    break;
                case ConstantPoolTag::Double:
                    result.addConstant(makeUniq<DoubleConstantPoolObj>(std::bit_cast<double>(reader.readU8())));
                    break;
                case ConstantPoolTag::Class:
                    result.addConstant(makeUniq<ClassConstantPoolObj>(reader.readU2()));
                    break;
                case ConstantPoolTag::String:
                    result.addConstant(makeUniq<StringConstantPoolObj>(reader.readU2()));
                    break;
                case ConstantPoolTag::FieldRef:
                {
                    const auto classIndex = reader.readU2();
                    const auto nameAndTypeIndex = reader.readU2();
                    result.addConstant(makeUniq<FieldRefConstantPoolObj>(classIndex, nameAndTypeIndex));
                    break;
                }
                case ConstantPoolTag::MethodRef:
                {
                    const auto classIndex = reader.readU2();
                    const auto nameAndTypeIndex = reader.readU2();
                    result.addConstant(makeUniq<MethodRefConstantPoolObj>(classIndex, nameAndTypeIndex));
                    break;
                }
                case ConstantPoolTag::InterfaceMethodRef:
                {
                    const auto classIndex = reader.readU2();
                    const auto nameAndTypeIndex = reader.readU2();
                    result.addConstant(makeUniq<InterfaceMethodRefConstantPoolObj>(classIndex, nameAndTypeIndex));
                    break;
                }
                case ConstantPoolTag::NameAndType:
                {
                    const auto nameIndex = reader.readU2();
                    const auto descriptorIndex = reader.readU2();
                    result.addConstant(makeUniq<NameAndTypeConstantPoolObj>(nameIndex, descriptorIndex));
                    break;
                }
                case ConstantPoolTag::MethodHandle:
                {
                    const auto referenceKind = reader.readU1();
                    const auto referenceIndex = reader.readU2();
                    result.addConstant(makeUniq<MethodHandleConstantPoolObj>(referenceKind, referenceIndex));
                    break;
                }
                case ConstantPoolTag::MethodType:
                    result.addConstant(makeUniq<MethodTypeConstantPoolObj>(reader.readU2()));
                    break;
                case ConstantPoolTag::Dynamic:
                {
                    const auto bootstrapMethodAttrIndex = reader.readU2();
                    const auto nameAndTypeIndex = reader.readU2();
                    result.addConstant(makeUniq<DynamicConstantPoolObj>(bootstrapMethodAttrIndex, nameAndTypeIndex));
                    break;
                }
                case ConstantPoolTag::InvokeDynamic:
                {
                    const auto bootstrapMethodAttrIndex = reader.readU2();
                    const auto nameAndTypeIndex = reader.readU2();
                    result.addConstant(makeUniq<InvokeDynamicConstantPoolObj>(bootstrapMethodAttrIndex, nameAndTypeIndex));
                    break;
                }
                case ConstantPoolTag::Module:
                    result.addConstant(makeUniq<ModuleConstantPoolObj>(reader.readU2()));
                    break;
                case ConstantPoolTag::Package:
                    result.addConstant(makeUniq<PackageConstantPoolObj>(reader.readU2()));
                    break;
            }

            if (occupiesTwoSlots)
            {
                ++slot;
            }
        }
    }

    void ClassFileReader::readFields(ClassFile& result)
    {
        const uint16_t fieldsCount = reader.readU2();
        result.fields.reserve(fieldsCount);

        for (uint16_t fieldIndex = 0;fieldIndex < fieldsCount;fieldIndex++)
        {
            FieldInfo fieldInfo;

            fieldInfo.accessFlags = reader.readU2();
            fieldInfo.nameIndex = reader.readU2();
            fieldInfo.descriptorIndex = reader.readU2();
            const uint16_t attributesCount = reader.readU2();

            fieldInfo.attributes.reserve(attributesCount);

            for (uint16_t i = 0;i < attributesCount;i++)
            {
                fieldInfo.attributes.emplace_back(readAttribute());
            }

            result.fields.emplace_back(smove(fieldInfo));
        }
    }

    void ClassFileReader::readMethods(ClassFile& result)
    {
        const uint16_t methodsCount = reader.readU2();
        result.methods.reserve(methodsCount);

        for (uint16_t i = 0; i < methodsCount; ++i)
        {
            MethodInfo methodInfo;

            methodInfo.accessFlags = reader.readU2();
            methodInfo.nameIndex = reader.readU2();
            methodInfo.descriptorIndex = reader.readU2();
            const uint16_t attributesCount = reader.readU2();

            methodInfo.attributes.reserve(attributesCount);
            for (uint16_t j = 0;j < attributesCount; ++j)
            {
                methodInfo.attributes.emplace_back(readAttribute());
            }

            result.methods.emplace_back(smove(methodInfo));
        }
    }

    void ClassFileReader::readAttributes(ClassFile& result)
    {
        const uint16_t attributeCount = reader.readU2();
        result.attributes.reserve(attributeCount);

        for (uint16_t i = 0; i < attributeCount; ++i)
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
            
            const uint16_t slotCount = count - 1;
            result.constantPool.reserve(slotCount);

            readConstantPool(result, slotCount);

            result.accessFlags = reader.readU2();
            result.thisClass = reader.readU2();
            result.superClass = reader.readU2();

            const uint16_t interfacesCount = reader.readU2();
            result.interfaces.reserve(interfacesCount);
            for (size_t i = 0; i < interfacesCount; ++i)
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
