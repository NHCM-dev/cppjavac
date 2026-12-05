//
// Created by NHCM on 2026/12/4.
//

#ifndef CPPJAVAC_ATTRIBUTEDEF_H
#define CPPJAVAC_ATTRIBUTEDEF_H

#include <cstdint>

#include "ClassFileDef.h"
#include "main/tool/HexReader.h"

namespace javac::bc
{
    enum class AttributeType : uint8_t
    {
        Unknown,

        // Java 1.0.2
        ConstantValue,
        Code,
        Exceptions,
        SourceFile,
        LineNumberTable,
        LocalVariableTable,

        // Java 1.1
        InnerClasses,
        Synthetic,
        Deprecated,

        // Java 5
        EnclosingMethod,
        Signature,
        SourceDebugExtension,
        LocalVariableTypeTable,
        RuntimeVisibleAnnotations,
        RuntimeInvisibleAnnotations,
        RuntimeVisibleParameterAnnotations,
        RuntimeInvisibleParameterAnnotations,
        AnnotationDefault,

        // Java 6
        StackMapTable,

        // Java 7
        BootstrapMethods,

        // Java 8
        RuntimeVisibleTypeAnnotations,
        RuntimeInvisibleTypeAnnotations,
        MethodParameters,

        // Java 9
        Module,
        ModulePackages,
        ModuleMainClass,

        // Java 11
        NestHost,
        NestMembers,

        // Java 16
        Record,

        // Java 17
        PermittedSubclasses
    };

    using AttrType = AttributeType;

    struct AttrBase : AttributeInfo
    {
        AttributeType type = AttributeType::Unknown;

        explicit AttrBase(ByteArray byteArray)
        : AttributeInfo(0, std::move(byteArray)){}

        AttrBase(const AttributeInfo& attribute, AttrType type)
        : AttributeInfo(attribute), type(type){}

        [[nodiscard]]
        uint8_t readAsU1(std::size_t offset = 0) const
        {
            HexReader reader(data);
            reader.skip(offset);
            return reader.readU1();
        }

        [[nodiscard]]
        uint16_t readAsU2(std::size_t offset = 0) const
        {
            HexReader reader(data);
            reader.skip(offset);
            return reader.readU2();
        }

        [[nodiscard]]
        uint32_t readAsU4(std::size_t offset = 0) const
        {
            HexReader reader(data);
            reader.skip(offset);
            return reader.readU4();
        }
        using AttributeInfo::bytes;
        ByteArray& bytes() noexcept
        {
            return data;
        }
    };

    struct UnknownAttr : AttrBase
    {
        explicit UnknownAttr(const AttributeInfo& attribute)
            : AttrBase(attribute, AttributeType::Unknown) {}
    };

    struct ConstantValAttr : AttrBase
    {
        explicit ConstantValAttr(const AttributeInfo& attribute)
            : AttrBase(attribute, AttributeType::ConstantValue) {}

        [[nodiscard]]
        uint16_t constantIndex() const { return readAsU2(); }
    };

    struct CodeAttr : AttrBase
    {
        explicit CodeAttr(const AttributeInfo& attribute)
            : AttrBase(attribute, AttributeType::Code) {}

        [[nodiscard]]
        uint16_t maxStack() const { return readAsU2(); }

        [[nodiscard]]
        uint16_t maxLocals() const { return readAsU2(2); }

        [[nodiscard]]
        uint32_t codeLength() const { return readAsU4(4); }
    };

    struct ExceptionsAttr : AttrBase
    {
        explicit ExceptionsAttr(const AttributeInfo& attribute)
            : AttrBase(attribute, AttributeType::Exceptions) {}


        [[nodiscard]]
        uint16_t exceptionCount() const { return readAsU2(); }
    };

    struct SourceFileAttr : AttrBase
    {
        explicit SourceFileAttr(const AttributeInfo& attribute)
            : AttrBase(attribute, AttributeType::SourceFile) {}


        [[nodiscard]]
        uint16_t sourceFileIndex() const { return readAsU2(); }
    };

    struct LineNumberTableAttr : AttrBase
    {
        explicit LineNumberTableAttr(const AttributeInfo& attribute)
            : AttrBase(attribute, AttributeType::LineNumberTable) {}


        [[nodiscard]]
        uint16_t lineCount() const { return readAsU2(); }
    };

    struct LocalVariableTableAttr : AttrBase
    {
        explicit LocalVariableTableAttr(const AttributeInfo& attribute)
            : AttrBase(attribute, AttributeType::LocalVariableTable) {}


        [[nodiscard]]
        uint16_t variableCount() const { return readAsU2(); }
    };

    struct InnerClassesAttr : AttrBase
    {
        explicit InnerClassesAttr(const AttributeInfo& attribute)
            : AttrBase(attribute, AttributeType::InnerClasses) {}


        [[nodiscard]]
        uint16_t classCount() const { return readAsU2(); }
    };

    struct SyntheticAttr : AttrBase
    {
        explicit SyntheticAttr(const AttributeInfo& attribute)
            : AttrBase(attribute, AttributeType::Synthetic) {}
    };

    struct DeprecatedAttr : AttrBase
    {
        explicit DeprecatedAttr(const AttributeInfo& attribute)
            : AttrBase(attribute, AttributeType::Deprecated) {}
    };

    struct EnclosingMethodAttr : AttrBase
    {
        explicit EnclosingMethodAttr(const AttributeInfo& attribute)
            : AttrBase(attribute, AttributeType::EnclosingMethod) {}


        [[nodiscard]]
        uint16_t classIndex() const { return readAsU2(); }

        [[nodiscard]]
        uint16_t methodIndex() const { return readAsU2(2); }
    };

    struct SignatureAttr : AttrBase
    {
        explicit SignatureAttr(const AttributeInfo& attribute)
            : AttrBase(attribute, AttributeType::Signature) {}


        [[nodiscard]]
        uint16_t signatureIndex() const { return readAsU2(); }
    };

    struct SourceDebugExtensionAttr : AttrBase
    {
        explicit SourceDebugExtensionAttr(const AttributeInfo& attribute)
            : AttrBase(attribute, AttributeType::SourceDebugExtension) {}
    };

    struct LocalVariableTypeTableAttr : AttrBase
    {
        explicit LocalVariableTypeTableAttr(const AttributeInfo& attribute)
            : AttrBase(attribute, AttributeType::LocalVariableTypeTable) {}


        [[nodiscard]]
        uint16_t variableCount() const { return readAsU2(); }
    };

    struct RuntimeVisibleAnnotationsAttr : AttrBase
    {
        explicit RuntimeVisibleAnnotationsAttr(const AttributeInfo& attribute)
            : AttrBase(attribute, AttributeType::RuntimeVisibleAnnotations) {}


        [[nodiscard]]
        uint16_t annotationCount() const { return readAsU2(); }
    };

    struct RuntimeInvisibleAnnotationsAttr : AttrBase
    {
        explicit RuntimeInvisibleAnnotationsAttr(const AttributeInfo& attribute)
            : AttrBase(attribute, AttributeType::RuntimeInvisibleAnnotations) {}


        [[nodiscard]]
        uint16_t annotationCount() const { return readAsU2(); }
    };

    struct RuntimeVisibleParameterAnnotationsAttr : AttrBase
    {
        explicit RuntimeVisibleParameterAnnotationsAttr(const AttributeInfo& attribute)
            : AttrBase(attribute, AttributeType::RuntimeVisibleParameterAnnotations) {}


        [[nodiscard]]
        uint8_t parameterCount() const { return readAsU1(); }
    };

    struct RuntimeInvisibleParameterAnnotationsAttr : AttrBase
    {
        explicit RuntimeInvisibleParameterAnnotationsAttr(const AttributeInfo& attribute)
            : AttrBase(attribute, AttributeType::RuntimeInvisibleParameterAnnotations) {}


        [[nodiscard]]
        uint8_t parameterCount() const { return readAsU1(); }
    };

    struct AnnotationDefaultAttr : AttrBase
    {
        explicit AnnotationDefaultAttr(const AttributeInfo& attribute)
            : AttrBase(attribute, AttributeType::AnnotationDefault) {}
    };

    struct StackMapTableAttr : AttrBase
    {
        explicit StackMapTableAttr(const AttributeInfo& attribute)
            : AttrBase(attribute, AttributeType::StackMapTable) {}


        [[nodiscard]]
        uint16_t entryCount() const { return readAsU2(); }
    };

    struct BootstrapMethodsAttr : AttrBase
    {
        explicit BootstrapMethodsAttr(const AttributeInfo& attribute)
            : AttrBase(attribute, AttributeType::BootstrapMethods) {}


        [[nodiscard]]
        uint16_t methodCount() const { return readAsU2(); }
    };

    struct RuntimeVisibleTypeAnnotationsAttr : AttrBase
    {
        explicit RuntimeVisibleTypeAnnotationsAttr(const AttributeInfo& attribute)
            : AttrBase(attribute, AttributeType::RuntimeVisibleTypeAnnotations) {}


        [[nodiscard]]
        uint16_t annotationCount() const { return readAsU2(); }
    };

    struct RuntimeInvisibleTypeAnnotationsAttr : AttrBase
    {
        explicit RuntimeInvisibleTypeAnnotationsAttr(const AttributeInfo& attribute)
            : AttrBase(attribute, AttributeType::RuntimeInvisibleTypeAnnotations) {}


        [[nodiscard]]
        uint16_t annotationCount() const { return readAsU2(); }
    };

    struct MethodParametersAttr : AttrBase
    {
        explicit MethodParametersAttr(const AttributeInfo& attribute)
            : AttrBase(attribute, AttributeType::MethodParameters) {}


        [[nodiscard]]
        uint8_t parameterCount() const { return readAsU1(); }
    };

    struct ModuleAttr : AttrBase
    {
        explicit ModuleAttr(const AttributeInfo& attribute)
            : AttrBase(attribute, AttributeType::Module) {}


        [[nodiscard]]
        uint16_t moduleNameIndex() const { return readAsU2(); }

        [[nodiscard]]
        uint16_t moduleFlags() const { return readAsU2(2); }

        [[nodiscard]]
        uint16_t moduleVersionIndex() const { return readAsU2(4); }
    };

    struct ModulePackagesAttr : AttrBase
    {
        explicit ModulePackagesAttr(const AttributeInfo& attribute)
            : AttrBase(attribute, AttributeType::ModulePackages) {}


        [[nodiscard]]
        uint16_t packageCount() const { return readAsU2(); }
    };

    struct ModuleMainClassAttr : AttrBase
    {
        explicit ModuleMainClassAttr(const AttributeInfo& attribute)
            : AttrBase(attribute, AttributeType::ModuleMainClass) {}


        [[nodiscard]]
        uint16_t mainClassIndex() const { return readAsU2(); }
    };

    struct NestHostAttr : AttrBase
    {
        explicit NestHostAttr(const AttributeInfo& attribute)
            : AttrBase(attribute, AttributeType::NestHost) {}


        [[nodiscard]]
        uint16_t hostClassIndex() const { return readAsU2(); }
    };

    struct NestMembersAttr : AttrBase
    {
        explicit NestMembersAttr(const AttributeInfo& attribute)
            : AttrBase(attribute, AttributeType::NestMembers) {}


        [[nodiscard]]
        uint16_t classCount() const { return readAsU2(); }
    };

    struct RecordAttr : AttrBase
    {
        explicit RecordAttr(const AttributeInfo& attribute)
            : AttrBase(attribute, AttributeType::Record) {}


        [[nodiscard]]
        uint16_t componentCount() const { return readAsU2(); }
    };

    struct PermittedSubclassesAttr : AttrBase
    {
        explicit PermittedSubclassesAttr(const AttributeInfo& attribute)
            : AttrBase(attribute, AttributeType::PermittedSubclasses) {}


        [[nodiscard]]
        uint16_t classCount() const { return readAsU2(); }
    };
}

#endif //CPPJAVAC_ATTRIBUTEDEF_H
