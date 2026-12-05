//
// Created by NHCM on 2026/12/4.
//

#ifndef CPPJAVAC_BYTECODEREADER_H
#define CPPJAVAC_BYTECODEREADER_H
#include "main/bytecode/defs/AttributeDef.h"
#include "main/bytecode/defs/BytecodeDef.h"

class HexReader;

namespace javac::bc
{
    class CodesAttrReader
    {
        const CodeAttr& codeAttr;

        void readWideOperands(HexReader& reader);
        void readSwitchOperands(HexReader& reader, Opcode opcode);
    public:
        CodesAttrReader(const CodeAttr& codeAttr)
        : codeAttr(codeAttr)
        {}

        CodeStream read();
    };

} // javac

#endif //CPPJAVAC_BYTECODEREADER_H
