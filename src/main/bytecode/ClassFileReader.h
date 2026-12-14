//
// Created by Lpixel on 2026/12/2.
//

#ifndef CPPJAVAC_CLASSFILEANALYZER_H
#define CPPJAVAC_CLASSFILEANALYZER_H

#include <exception>

#include "main/core/DataDef.h"
#include "main/tool/HexReader.h"
#include "defs/ClassFileDef.h"

namespace javac::bc
{
    class bytecode_exception : std::exception
    {
    public:
        const size_t offset;
        const BCExceptionType type;

        bytecode_exception(BCExceptionType type, size_t offset)
        : offset(offset), type(type)
        {

        }
    };

    class ClassFileReader
    {
        HexReader reader = HexReader({});
        ByteArray fileData = {};

        AttributeInfo readAttribute();

        void readConstantPool(ClassFile& result, uint16_t slotCount);
        void readFields(ClassFile& result);
        void readMethods(ClassFile& result);
        void readAttributes(ClassFile& result);

    public:
        ClassFileReader(const Path& filePath);
        ClassFileReader(const ByteArray& fileData);

        /**
         * Read the given class file passed into the instance and return processed result
         * @throw bytecode_exception if any error occurred during processing
         * @return The class file content
         */
        ClassFile read();
    };
} // javac

#endif //CPPJAVAC_CLASSFILEANALYZER_H
