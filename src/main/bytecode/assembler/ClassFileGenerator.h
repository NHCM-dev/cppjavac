//
// Created by NHCM on 2026/12/13.
//

#ifndef CPPJAVAC_CLASSFILEGENERATOR_H
#define CPPJAVAC_CLASSFILEGENERATOR_H
#include <map>
#include <tuple>
#include "main/bytecode/defs/AttributeDef.h"
#include "main/bytecode/defs/BytecodeDef.h"
#include "main/core/def/JavaDef.h"
#include "main/tool/HexGenerator.h"

namespace javac::bc
{
    class ClassFileGenerator
    {
        HexGenerator generator;
        LangLevel targetLangLevel;

        ClassFile classFile;
        std::map<ustr, uint16_t, std::less<>> utf8Constants;
        std::map<std::tuple<ConstantPoolTag, uint64_t, uint64_t>, uint16_t> constants;

        void writeConstantPool();
        static void writeAttribute(HexGenerator& output, const AttributeInfo& attribute);
        template<typename Constant, typename... Args>
        uint16_t internConstant(ConstantPoolTag tag, uint64_t first, uint64_t second, Args... args)
        {
            const auto key = std::tuple{tag, first, second};
            if (const auto entry = constants.find(key); entry != constants.end())
                return entry->second;
            const auto index = addConstantObj(makeUniq<Constant>(args...));
            constants.emplace(key, index);
            return index;
        }
    public:
        explicit ClassFileGenerator(LangLevel targetLangLevel = LangLevel::Eight);
        explicit ClassFileGenerator(ClassFile file);

        void init();

        [[nodiscard]] ClassFile& getClassFile() & noexcept { return classFile; }
        [[nodiscard]] const ClassFile& getClassFile() const & noexcept { return classFile; }
        [[nodiscard]] const ClassFile& getClassFile() const && = delete;
        [[nodiscard]] ByteArray generate() &&;

        void setMajorVersion(LangLevel majorVersion);
        void setMinorVersion(uint16_t minorVersion);
        uint16_t addConstantObj(uptr<ConstantPoolObj> constant);

        // Class names use JVM internal spelling, such as java/lang/Object.
        void defineClass(ustr_view name, uint16_t flags, ustr_view superName = JVM_OBJECT_CLASS);
        void addInterface(ustr_view name);

        uint16_t addUtf8(ustr_view text);
        uint16_t addClass(ustr_view name);
        uint16_t addString(ustr_view value);
        uint16_t addInteger(jint value);
        uint16_t addFloat(jfloat value);
        uint16_t addLong(jlong value);
        uint16_t addDouble(jdouble value);
        uint16_t addNameAndType(ustr_view name, ustr_view descriptor);
        uint16_t addFieldRef(ustr_view owner, ustr_view name, ustr_view descriptor);
        uint16_t addMethodRef(ustr_view owner, ustr_view name, ustr_view descriptor, bool interfaceOwner = false);

        [[nodiscard]] AttributeInfo makeAttribute(ustr_view name, ByteArray bytes);
        [[nodiscard]] AttributeInfo makeAttribute(AttributeType type, ByteArray bytes = {});
        [[nodiscard]] AttributeInfo makeConstantValueAttribute(uint16_t constantIndex);
        [[nodiscard]] AttributeInfo makeSourceFileAttribute(ustr_view fileName);
        [[nodiscard]] AttributeInfo makeSignatureAttribute(ustr_view signature);
        [[nodiscard]] AttributeInfo makeExceptionsAttribute(std::span<const ustr_view> classNames);
        [[nodiscard]] AttributeInfo makeLineNumberTableAttribute(std::span<const LineNumberEntry> entries);
        [[nodiscard]] AttributeInfo makeLocalVariableTableAttribute(std::span<const LocalVariableEntry> entries,
            bool genericSignatures = false);
        [[nodiscard]] AttributeInfo makeInnerClassesAttribute(std::span<const InnerClassEntry> entries);
        [[nodiscard]] AttributeInfo makeMethodParametersAttribute(std::span<const MethodParameterEntry> entries);
        [[nodiscard]] AttributeInfo makeStackMapTableAttribute(std::span<const StackMapFullFrame> frames);
        [[nodiscard]] AttributeInfo makeCodeAttribute(uint16_t maxStack, uint16_t maxLocals,
            std::span<const std::byte> code, std::span<const AttributeInfo> attributes = {},
            std::span<const ExceptionTable> handlers = {});
        void addAttribute(AttributeInfo attribute);
        void addAttribute(ustr_view name, ByteArray bytes);
        void addField(ustr_view name, ustr_view descriptor, uint16_t flags, std::vector<AttributeInfo> attributes = {});
        void addMethod(ustr_view name, ustr_view descriptor, uint16_t flags, std::vector<AttributeInfo> attributes = {});
    };
} // javac

#endif //CPPJAVAC_CLASSFILEGENERATOR_H
