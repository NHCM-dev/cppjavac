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
    inline constexpr ustr_view CONSTANT_VALUE_ATTRIBUTE_NAME = u"ConstantValue";
    inline constexpr ustr_view CODE_ATTRIBUTE_NAME = u"Code";
    inline constexpr ustr_view EXCEPTIONS_ATTRIBUTE_NAME = u"Exceptions";
    inline constexpr ustr_view SOURCE_FILE_ATTRIBUTE_NAME = u"SourceFile";
    inline constexpr ustr_view LINE_NUMBER_TABLE_ATTRIBUTE_NAME = u"LineNumberTable";
    inline constexpr ustr_view LOCAL_VARIABLE_TABLE_ATTRIBUTE_NAME = u"LocalVariableTable";
    inline constexpr ustr_view INNER_CLASSES_ATTRIBUTE_NAME = u"InnerClasses";
    inline constexpr ustr_view SYNTHETIC_ATTRIBUTE_NAME = u"Synthetic";
    inline constexpr ustr_view DEPRECATED_ATTRIBUTE_NAME = u"Deprecated";
    inline constexpr ustr_view ENCLOSING_METHOD_ATTRIBUTE_NAME = u"EnclosingMethod";
    inline constexpr ustr_view SIGNATURE_ATTRIBUTE_NAME = u"Signature";
    inline constexpr ustr_view SOURCE_DEBUG_EXTENSION_ATTRIBUTE_NAME = u"SourceDebugExtension";
    inline constexpr ustr_view LOCAL_VARIABLE_TYPE_TABLE_ATTRIBUTE_NAME = u"LocalVariableTypeTable";
    inline constexpr ustr_view RUNTIME_VISIBLE_ANNOTATIONS_ATTRIBUTE_NAME = u"RuntimeVisibleAnnotations";
    inline constexpr ustr_view RUNTIME_INVISIBLE_ANNOTATIONS_ATTRIBUTE_NAME = u"RuntimeInvisibleAnnotations";
    inline constexpr ustr_view RUNTIME_VISIBLE_PARAMETER_ANNOTATIONS_ATTRIBUTE_NAME = u"RuntimeVisibleParameterAnnotations";
    inline constexpr ustr_view RUNTIME_INVISIBLE_PARAMETER_ANNOTATIONS_ATTRIBUTE_NAME = u"RuntimeInvisibleParameterAnnotations";
    inline constexpr ustr_view ANNOTATION_DEFAULT_ATTRIBUTE_NAME = u"AnnotationDefault";
    inline constexpr ustr_view STACK_MAP_TABLE_ATTRIBUTE_NAME = u"StackMapTable";
    inline constexpr ustr_view BOOTSTRAP_METHODS_ATTRIBUTE_NAME = u"BootstrapMethods";
    inline constexpr ustr_view RUNTIME_VISIBLE_TYPE_ANNOTATIONS_ATTRIBUTE_NAME = u"RuntimeVisibleTypeAnnotations";
    inline constexpr ustr_view RUNTIME_INVISIBLE_TYPE_ANNOTATIONS_ATTRIBUTE_NAME = u"RuntimeInvisibleTypeAnnotations";
    inline constexpr ustr_view METHOD_PARAMETERS_ATTRIBUTE_NAME = u"MethodParameters";
    inline constexpr ustr_view MODULE_ATTRIBUTE_NAME = u"Module";
    inline constexpr ustr_view MODULE_PACKAGES_ATTRIBUTE_NAME = u"ModulePackages";
    inline constexpr ustr_view MODULE_MAIN_CLASS_ATTRIBUTE_NAME = u"ModuleMainClass";
    inline constexpr ustr_view NEST_HOST_ATTRIBUTE_NAME = u"NestHost";
    inline constexpr ustr_view NEST_MEMBERS_ATTRIBUTE_NAME = u"NestMembers";
    inline constexpr ustr_view RECORD_ATTRIBUTE_NAME = u"Record";
    inline constexpr ustr_view PERMITTED_SUBCLASSES_ATTRIBUTE_NAME = u"PermittedSubclasses";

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

    [[nodiscard]] constexpr ustr_view attributeName(AttributeType type) noexcept
    {
        switch (type)
        {
            case AttributeType::ConstantValue: return CONSTANT_VALUE_ATTRIBUTE_NAME;
            case AttributeType::Code: return CODE_ATTRIBUTE_NAME;
            case AttributeType::Exceptions: return EXCEPTIONS_ATTRIBUTE_NAME;
            case AttributeType::SourceFile: return SOURCE_FILE_ATTRIBUTE_NAME;
            case AttributeType::LineNumberTable: return LINE_NUMBER_TABLE_ATTRIBUTE_NAME;
            case AttributeType::LocalVariableTable: return LOCAL_VARIABLE_TABLE_ATTRIBUTE_NAME;
            case AttributeType::InnerClasses: return INNER_CLASSES_ATTRIBUTE_NAME;
            case AttributeType::Synthetic: return SYNTHETIC_ATTRIBUTE_NAME;
            case AttributeType::Deprecated: return DEPRECATED_ATTRIBUTE_NAME;
            case AttributeType::EnclosingMethod: return ENCLOSING_METHOD_ATTRIBUTE_NAME;
            case AttributeType::Signature: return SIGNATURE_ATTRIBUTE_NAME;
            case AttributeType::SourceDebugExtension: return SOURCE_DEBUG_EXTENSION_ATTRIBUTE_NAME;
            case AttributeType::LocalVariableTypeTable: return LOCAL_VARIABLE_TYPE_TABLE_ATTRIBUTE_NAME;
            case AttributeType::RuntimeVisibleAnnotations: return RUNTIME_VISIBLE_ANNOTATIONS_ATTRIBUTE_NAME;
            case AttributeType::RuntimeInvisibleAnnotations: return RUNTIME_INVISIBLE_ANNOTATIONS_ATTRIBUTE_NAME;
            case AttributeType::RuntimeVisibleParameterAnnotations: return RUNTIME_VISIBLE_PARAMETER_ANNOTATIONS_ATTRIBUTE_NAME;
            case AttributeType::RuntimeInvisibleParameterAnnotations: return RUNTIME_INVISIBLE_PARAMETER_ANNOTATIONS_ATTRIBUTE_NAME;
            case AttributeType::AnnotationDefault: return ANNOTATION_DEFAULT_ATTRIBUTE_NAME;
            case AttributeType::StackMapTable: return STACK_MAP_TABLE_ATTRIBUTE_NAME;
            case AttributeType::BootstrapMethods: return BOOTSTRAP_METHODS_ATTRIBUTE_NAME;
            case AttributeType::RuntimeVisibleTypeAnnotations: return RUNTIME_VISIBLE_TYPE_ANNOTATIONS_ATTRIBUTE_NAME;
            case AttributeType::RuntimeInvisibleTypeAnnotations: return RUNTIME_INVISIBLE_TYPE_ANNOTATIONS_ATTRIBUTE_NAME;
            case AttributeType::MethodParameters: return METHOD_PARAMETERS_ATTRIBUTE_NAME;
            case AttributeType::Module: return MODULE_ATTRIBUTE_NAME;
            case AttributeType::ModulePackages: return MODULE_PACKAGES_ATTRIBUTE_NAME;
            case AttributeType::ModuleMainClass: return MODULE_MAIN_CLASS_ATTRIBUTE_NAME;
            case AttributeType::NestHost: return NEST_HOST_ATTRIBUTE_NAME;
            case AttributeType::NestMembers: return NEST_MEMBERS_ATTRIBUTE_NAME;
            case AttributeType::Record: return RECORD_ATTRIBUTE_NAME;
            case AttributeType::PermittedSubclasses: return PERMITTED_SUBCLASSES_ATTRIBUTE_NAME;
            case AttributeType::Unknown: break;
        }
        return {};
    }

    inline constexpr uint8_t STACK_MAP_FULL_FRAME = 255;
    inline constexpr uint16_t CODE_CATCH_ALL = 0;

    enum class VerificationTypeTag : uint8_t
    {
        Top = 0,
        Integer = 1,
        Float = 2,
        Double = 3,
        Long = 4,
        Null = 5,
        UninitializedThis = 6,
        Object = 7,
        Uninitialized = 8
    };

    enum class MethodParameterAccessFlag : uint16_t
    {
        FINAL = 0x0010,
        SYNTHETIC = 0x1000,
        MANDATED = 0x8000
    };

    struct LineNumberEntry
    {
        uint16_t startPc;
        uint16_t lineNumber;
    };

    struct LocalVariableEntry
    {
        uint16_t startPc;
        uint16_t length;
        uint16_t nameIndex;
        uint16_t typeIndex; // Utf8 descriptor or generic signature, according to the attribute.
        uint16_t slot;
    };

    struct InnerClassEntry
    {
        uint16_t innerClassIndex;
        uint16_t outerClassIndex = 0;
        uint16_t innerNameIndex = 0;
        uint16_t accessFlags = 0;
    };

    struct MethodParameterEntry
    {
        uint16_t nameIndex = 0;
        uint16_t accessFlags = 0;
    };

    struct VerificationTypeInfo
    {
        VerificationTypeTag tag;
        uint16_t operand = 0; // Class constant index for Object, new instruction offset for Uninitialized.
    };

    struct StackMapFullFrame
    {
        uint16_t offsetDelta;
        std::span<const VerificationTypeInfo> locals;
        std::span<const VerificationTypeInfo> stack;
    };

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
        static constexpr ustr_view attributeName = CONSTANT_VALUE_ATTRIBUTE_NAME;

        explicit ConstantValAttr(const AttributeInfo& attribute)
            : AttrBase(attribute, AttributeType::ConstantValue) {}

        [[nodiscard]]
        uint16_t constantIndex() const { return readAsU2(); }
    };

    struct CodeAttr : AttrBase
    {
        static constexpr ustr_view attributeName = CODE_ATTRIBUTE_NAME;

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
        static constexpr ustr_view attributeName = EXCEPTIONS_ATTRIBUTE_NAME;

        explicit ExceptionsAttr(const AttributeInfo& attribute)
            : AttrBase(attribute, AttributeType::Exceptions) {}


        [[nodiscard]]
        uint16_t exceptionCount() const { return readAsU2(); }

        [[nodiscard]]
        uint16_t exceptionIndexAt(std::size_t index) const { return readAsU2(sizeof(uint16_t) * (index + 1)); }
    };

    struct SourceFileAttr : AttrBase
    {
        static constexpr ustr_view attributeName = SOURCE_FILE_ATTRIBUTE_NAME;

        explicit SourceFileAttr(const AttributeInfo& attribute)
            : AttrBase(attribute, AttributeType::SourceFile) {}


        [[nodiscard]]
        uint16_t sourceFileIndex() const { return readAsU2(); }
    };

    struct LineNumberTableAttr : AttrBase
    {
        static constexpr ustr_view attributeName = LINE_NUMBER_TABLE_ATTRIBUTE_NAME;

        explicit LineNumberTableAttr(const AttributeInfo& attribute)
            : AttrBase(attribute, AttributeType::LineNumberTable) {}


        [[nodiscard]]
        uint16_t lineCount() const { return readAsU2(); }
    };

    struct LocalVariableTableAttr : AttrBase
    {
        static constexpr ustr_view attributeName = LOCAL_VARIABLE_TABLE_ATTRIBUTE_NAME;

        explicit LocalVariableTableAttr(const AttributeInfo& attribute)
            : AttrBase(attribute, AttributeType::LocalVariableTable) {}


        [[nodiscard]]
        uint16_t variableCount() const { return readAsU2(); }
    };

    struct InnerClassesAttr : AttrBase
    {
        static constexpr ustr_view attributeName = INNER_CLASSES_ATTRIBUTE_NAME;

        explicit InnerClassesAttr(const AttributeInfo& attribute)
            : AttrBase(attribute, AttributeType::InnerClasses) {}


        [[nodiscard]]
        uint16_t classCount() const { return readAsU2(); }
    };

    struct SyntheticAttr : AttrBase
    {
        static constexpr ustr_view attributeName = SYNTHETIC_ATTRIBUTE_NAME;

        explicit SyntheticAttr(const AttributeInfo& attribute)
            : AttrBase(attribute, AttributeType::Synthetic) {}
    };

    struct DeprecatedAttr : AttrBase
    {
        static constexpr ustr_view attributeName = DEPRECATED_ATTRIBUTE_NAME;

        explicit DeprecatedAttr(const AttributeInfo& attribute)
            : AttrBase(attribute, AttributeType::Deprecated) {}
    };

    struct EnclosingMethodAttr : AttrBase
    {
        static constexpr ustr_view attributeName = ENCLOSING_METHOD_ATTRIBUTE_NAME;

        explicit EnclosingMethodAttr(const AttributeInfo& attribute)
            : AttrBase(attribute, AttributeType::EnclosingMethod) {}


        [[nodiscard]]
        uint16_t classIndex() const { return readAsU2(); }

        [[nodiscard]]
        uint16_t methodIndex() const { return readAsU2(2); }
    };

    struct SignatureAttr : AttrBase
    {
        static constexpr ustr_view attributeName = SIGNATURE_ATTRIBUTE_NAME;

        explicit SignatureAttr(const AttributeInfo& attribute)
            : AttrBase(attribute, AttributeType::Signature) {}


        [[nodiscard]]
        uint16_t signatureIndex() const { return readAsU2(); }
    };

    struct SourceDebugExtensionAttr : AttrBase
    {
        static constexpr ustr_view attributeName = SOURCE_DEBUG_EXTENSION_ATTRIBUTE_NAME;

        explicit SourceDebugExtensionAttr(const AttributeInfo& attribute)
            : AttrBase(attribute, AttributeType::SourceDebugExtension) {}
    };

    struct LocalVariableTypeTableAttr : AttrBase
    {
        static constexpr ustr_view attributeName = LOCAL_VARIABLE_TYPE_TABLE_ATTRIBUTE_NAME;

        explicit LocalVariableTypeTableAttr(const AttributeInfo& attribute)
            : AttrBase(attribute, AttributeType::LocalVariableTypeTable) {}


        [[nodiscard]]
        uint16_t variableCount() const { return readAsU2(); }
    };

    struct RuntimeVisibleAnnotationsAttr : AttrBase
    {
        static constexpr ustr_view attributeName = RUNTIME_VISIBLE_ANNOTATIONS_ATTRIBUTE_NAME;

        explicit RuntimeVisibleAnnotationsAttr(const AttributeInfo& attribute)
            : AttrBase(attribute, AttributeType::RuntimeVisibleAnnotations) {}


        [[nodiscard]]
        uint16_t annotationCount() const { return readAsU2(); }
    };

    struct RuntimeInvisibleAnnotationsAttr : AttrBase
    {
        static constexpr ustr_view attributeName = RUNTIME_INVISIBLE_ANNOTATIONS_ATTRIBUTE_NAME;

        explicit RuntimeInvisibleAnnotationsAttr(const AttributeInfo& attribute)
            : AttrBase(attribute, AttributeType::RuntimeInvisibleAnnotations) {}


        [[nodiscard]]
        uint16_t annotationCount() const { return readAsU2(); }
    };

    struct RuntimeVisibleParameterAnnotationsAttr : AttrBase
    {
        static constexpr ustr_view attributeName = RUNTIME_VISIBLE_PARAMETER_ANNOTATIONS_ATTRIBUTE_NAME;

        explicit RuntimeVisibleParameterAnnotationsAttr(const AttributeInfo& attribute)
            : AttrBase(attribute, AttributeType::RuntimeVisibleParameterAnnotations) {}


        [[nodiscard]]
        uint8_t parameterCount() const { return readAsU1(); }
    };

    struct RuntimeInvisibleParameterAnnotationsAttr : AttrBase
    {
        static constexpr ustr_view attributeName = RUNTIME_INVISIBLE_PARAMETER_ANNOTATIONS_ATTRIBUTE_NAME;

        explicit RuntimeInvisibleParameterAnnotationsAttr(const AttributeInfo& attribute)
            : AttrBase(attribute, AttributeType::RuntimeInvisibleParameterAnnotations) {}


        [[nodiscard]]
        uint8_t parameterCount() const { return readAsU1(); }
    };

    struct AnnotationDefaultAttr : AttrBase
    {
        static constexpr ustr_view attributeName = ANNOTATION_DEFAULT_ATTRIBUTE_NAME;

        explicit AnnotationDefaultAttr(const AttributeInfo& attribute)
            : AttrBase(attribute, AttributeType::AnnotationDefault) {}
    };

    struct StackMapTableAttr : AttrBase
    {
        static constexpr ustr_view attributeName = STACK_MAP_TABLE_ATTRIBUTE_NAME;

        explicit StackMapTableAttr(const AttributeInfo& attribute)
            : AttrBase(attribute, AttributeType::StackMapTable) {}


        [[nodiscard]]
        uint16_t entryCount() const { return readAsU2(); }
    };

    struct BootstrapMethodsAttr : AttrBase
    {
        static constexpr ustr_view attributeName = BOOTSTRAP_METHODS_ATTRIBUTE_NAME;

        explicit BootstrapMethodsAttr(const AttributeInfo& attribute)
            : AttrBase(attribute, AttributeType::BootstrapMethods) {}


        [[nodiscard]]
        uint16_t methodCount() const { return readAsU2(); }
    };

    struct RuntimeVisibleTypeAnnotationsAttr : AttrBase
    {
        static constexpr ustr_view attributeName = RUNTIME_VISIBLE_TYPE_ANNOTATIONS_ATTRIBUTE_NAME;

        explicit RuntimeVisibleTypeAnnotationsAttr(const AttributeInfo& attribute)
            : AttrBase(attribute, AttributeType::RuntimeVisibleTypeAnnotations) {}


        [[nodiscard]]
        uint16_t annotationCount() const { return readAsU2(); }
    };

    struct RuntimeInvisibleTypeAnnotationsAttr : AttrBase
    {
        static constexpr ustr_view attributeName = RUNTIME_INVISIBLE_TYPE_ANNOTATIONS_ATTRIBUTE_NAME;

        explicit RuntimeInvisibleTypeAnnotationsAttr(const AttributeInfo& attribute)
            : AttrBase(attribute, AttributeType::RuntimeInvisibleTypeAnnotations) {}


        [[nodiscard]]
        uint16_t annotationCount() const { return readAsU2(); }
    };

    struct MethodParametersAttr : AttrBase
    {
        static constexpr ustr_view attributeName = METHOD_PARAMETERS_ATTRIBUTE_NAME;

        explicit MethodParametersAttr(const AttributeInfo& attribute)
            : AttrBase(attribute, AttributeType::MethodParameters) {}


        [[nodiscard]]
        uint8_t parameterCount() const { return readAsU1(); }
    };

    struct ModuleAttr : AttrBase
    {
        static constexpr ustr_view attributeName = MODULE_ATTRIBUTE_NAME;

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
        static constexpr ustr_view attributeName = MODULE_PACKAGES_ATTRIBUTE_NAME;

        explicit ModulePackagesAttr(const AttributeInfo& attribute)
            : AttrBase(attribute, AttributeType::ModulePackages) {}


        [[nodiscard]]
        uint16_t packageCount() const { return readAsU2(); }
    };

    struct ModuleMainClassAttr : AttrBase
    {
        static constexpr ustr_view attributeName = MODULE_MAIN_CLASS_ATTRIBUTE_NAME;

        explicit ModuleMainClassAttr(const AttributeInfo& attribute)
            : AttrBase(attribute, AttributeType::ModuleMainClass) {}


        [[nodiscard]]
        uint16_t mainClassIndex() const { return readAsU2(); }
    };

    struct NestHostAttr : AttrBase
    {
        static constexpr ustr_view attributeName = NEST_HOST_ATTRIBUTE_NAME;

        explicit NestHostAttr(const AttributeInfo& attribute)
            : AttrBase(attribute, AttributeType::NestHost) {}


        [[nodiscard]]
        uint16_t hostClassIndex() const { return readAsU2(); }
    };

    struct NestMembersAttr : AttrBase
    {
        static constexpr ustr_view attributeName = NEST_MEMBERS_ATTRIBUTE_NAME;

        explicit NestMembersAttr(const AttributeInfo& attribute)
            : AttrBase(attribute, AttributeType::NestMembers) {}


        [[nodiscard]]
        uint16_t classCount() const { return readAsU2(); }
    };

    struct RecordAttr : AttrBase
    {
        static constexpr ustr_view attributeName = RECORD_ATTRIBUTE_NAME;

        explicit RecordAttr(const AttributeInfo& attribute)
            : AttrBase(attribute, AttributeType::Record) {}


        [[nodiscard]]
        uint16_t componentCount() const { return readAsU2(); }
    };

    struct PermittedSubclassesAttr : AttrBase
    {
        static constexpr ustr_view attributeName = PERMITTED_SUBCLASSES_ATTRIBUTE_NAME;

        explicit PermittedSubclassesAttr(const AttributeInfo& attribute)
            : AttrBase(attribute, AttributeType::PermittedSubclasses) {}


        [[nodiscard]]
        uint16_t classCount() const { return readAsU2(); }
    };
}

#endif //CPPJAVAC_ATTRIBUTEDEF_H
