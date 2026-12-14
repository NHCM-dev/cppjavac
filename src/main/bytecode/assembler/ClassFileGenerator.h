//
// Created by NHCM on 2026/12/13.
//

#ifndef CPPJAVAC_CLASSFILEGENERATOR_H
#define CPPJAVAC_CLASSFILEGENERATOR_H
#include "main/bytecode/defs/ClassFileDef.h"
#include "main/core/def/JavaDef.h"
#include "main/tool/HexGenerator.h"

namespace javac::bc
{
    class ClassFileGenerator
    {
        HexGenerator generator;
        LangLevel targetLangLevel;

        ClassFile classFile;

        void writeConstantPool();
        static void writeAttribute(HexGenerator& output, const AttributeInfo& attribute);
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
        [[nodiscard]] AttributeInfo makeCodeAttribute(uint16_t maxStack, uint16_t maxLocals,
            std::span<const std::byte> code, std::span<const AttributeInfo> attributes = {});
        void addAttribute(ustr_view name, ByteArray bytes);
        void addField(ustr_view name, ustr_view descriptor, uint16_t flags, std::vector<AttributeInfo> attributes = {});
        void addMethod(ustr_view name, ustr_view descriptor, uint16_t flags, std::vector<AttributeInfo> attributes = {});
    };
} // javac

#endif //CPPJAVAC_CLASSFILEGENERATOR_H
