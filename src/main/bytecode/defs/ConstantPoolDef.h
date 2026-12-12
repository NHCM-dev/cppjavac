//
// Created by NHCM on 2026/12/2.
//

#ifndef CPPJAVAC_CONSTANTPOOLDEF_H
#define CPPJAVAC_CONSTANTPOOLDEF_H
#include "main/core/def/JavaDef.h"

namespace javac::bc
{
    enum class ConstantPoolTag : uint8_t
    {
        Utf8 = 1,
        Integer = 3,
        Float = 4,
        Long = 5,
        Double = 6,
        Class = 7,
        String = 8,
        FieldRef = 9,
        MethodRef = 10,
        InterfaceMethodRef = 11,
        NameAndType = 12,
        MethodHandle = 15,
        MethodType = 16,
        Dynamic = 17,
        InvokeDynamic = 18,
        Module = 19,
        Package = 20
    };

    struct ConstantPoolObj
    {
        const ConstantPoolTag tag;

        explicit ConstantPoolObj(ConstantPoolTag tag)
            : tag(tag) {}

        virtual ~ConstantPoolObj() = default;
    };

    struct Utf8ConstantPoolObj : ConstantPoolObj
    {
        explicit Utf8ConstantPoolObj(std::u16string data = {})
            : ConstantPoolObj(ConstantPoolTag::Utf8), data(smove(data)) {}

        std::u16string data;
    };

    struct IntegerConstantPoolObj : ConstantPoolObj
    {
        explicit IntegerConstantPoolObj(jint value)
            : ConstantPoolObj(ConstantPoolTag::Integer), value(value) {}

        jint value;
    };

    struct FloatConstantPoolObj : ConstantPoolObj
    {
        explicit FloatConstantPoolObj(jfloat value)
            : ConstantPoolObj(ConstantPoolTag::Float), value(value) {}

        jfloat value;
    };

    struct LongConstantPoolObj : ConstantPoolObj
    {
        explicit LongConstantPoolObj(jlong value)
            : ConstantPoolObj(ConstantPoolTag::Long), value(value) {}

        jlong value;
    };

    struct DoubleConstantPoolObj : ConstantPoolObj
    {
        explicit DoubleConstantPoolObj(jdouble value)
            : ConstantPoolObj(ConstantPoolTag::Double), value(value) {}

        jdouble value;
    };

    struct ClassConstantPoolObj : ConstantPoolObj
    {
        explicit ClassConstantPoolObj(uint16_t nameIndex)
            : ConstantPoolObj(ConstantPoolTag::Class), nameIndex(nameIndex) {}

        uint16_t nameIndex;
    };

    struct StringConstantPoolObj : ConstantPoolObj
    {
        explicit StringConstantPoolObj(uint16_t stringIndex)
            : ConstantPoolObj(ConstantPoolTag::String), stringIndex(stringIndex) {}

        uint16_t stringIndex;
    };

    struct FieldRefConstantPoolObj : ConstantPoolObj
    {
        FieldRefConstantPoolObj(uint16_t classIndex, uint16_t nameAndTypeIndex)
            : ConstantPoolObj(ConstantPoolTag::FieldRef), classIndex(classIndex), nameAndTypeIndex(nameAndTypeIndex) {}

        uint16_t classIndex;
        uint16_t nameAndTypeIndex;
    };

    struct MethodRefConstantPoolObj : ConstantPoolObj
    {
        MethodRefConstantPoolObj(uint16_t classIndex, uint16_t nameAndTypeIndex)
            : ConstantPoolObj(ConstantPoolTag::MethodRef), classIndex(classIndex), nameAndTypeIndex(nameAndTypeIndex) {}

        uint16_t classIndex;
        uint16_t nameAndTypeIndex;
    };

    struct InterfaceMethodRefConstantPoolObj : ConstantPoolObj
    {
        InterfaceMethodRefConstantPoolObj(uint16_t classIndex, uint16_t nameAndTypeIndex)
            : ConstantPoolObj(ConstantPoolTag::InterfaceMethodRef), classIndex(classIndex), nameAndTypeIndex(nameAndTypeIndex) {}

        uint16_t classIndex;
        uint16_t nameAndTypeIndex;
    };

    struct NameAndTypeConstantPoolObj : ConstantPoolObj
    {
        NameAndTypeConstantPoolObj(uint16_t nameIndex, uint16_t descriptorIndex)
            : ConstantPoolObj(ConstantPoolTag::NameAndType), nameIndex(nameIndex), descriptorIndex(descriptorIndex) {}

        uint16_t nameIndex;
        uint16_t descriptorIndex;
    };

    struct MethodHandleConstantPoolObj : ConstantPoolObj
    {
        MethodHandleConstantPoolObj(uint8_t referenceKind, uint16_t referenceIndex)
            : ConstantPoolObj(ConstantPoolTag::MethodHandle), referenceKind(referenceKind), referenceIndex(referenceIndex) {}

        uint8_t referenceKind;
        uint16_t referenceIndex;
    };

    struct MethodTypeConstantPoolObj : ConstantPoolObj
    {
        explicit MethodTypeConstantPoolObj(uint16_t descriptorIndex)
            : ConstantPoolObj(ConstantPoolTag::MethodType), descriptorIndex(descriptorIndex) {}

        uint16_t descriptorIndex;
    };

    struct DynamicConstantPoolObj : ConstantPoolObj
    {
        DynamicConstantPoolObj(uint16_t bootstrapMethodAttrIndex, uint16_t nameAndTypeIndex)
            : ConstantPoolObj(ConstantPoolTag::Dynamic), bootstrapMethodAttrIndex(bootstrapMethodAttrIndex), nameAndTypeIndex(nameAndTypeIndex) {}

        uint16_t bootstrapMethodAttrIndex;
        uint16_t nameAndTypeIndex;
    };

    struct InvokeDynamicConstantPoolObj : ConstantPoolObj
    {
        InvokeDynamicConstantPoolObj(uint16_t bootstrapMethodAttrIndex, uint16_t nameAndTypeIndex)
            : ConstantPoolObj(ConstantPoolTag::InvokeDynamic), bootstrapMethodAttrIndex(bootstrapMethodAttrIndex), nameAndTypeIndex(nameAndTypeIndex) {}

        uint16_t bootstrapMethodAttrIndex;
        uint16_t nameAndTypeIndex;
    };

    struct ModuleConstantPoolObj : ConstantPoolObj
    {
        explicit ModuleConstantPoolObj(uint16_t nameIndex)
            : ConstantPoolObj(ConstantPoolTag::Module), nameIndex(nameIndex) {}

        uint16_t nameIndex;
    };

    struct PackageConstantPoolObj : ConstantPoolObj
    {
        explicit PackageConstantPoolObj(uint16_t nameIndex)
            : ConstantPoolObj(ConstantPoolTag::Package), nameIndex(nameIndex) {}

        uint16_t nameIndex;
    };
}

#endif //CPPJAVAC_CONSTANTPOOLDEF_H
