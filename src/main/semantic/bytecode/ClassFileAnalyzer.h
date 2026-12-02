//
// Created by Lpixel on 2026/12/2.
//

#ifndef CPPJAVAC_CLASSFILEANALYZER_H
#define CPPJAVAC_CLASSFILEANALYZER_H
#include "main/core/DataDef.h"
#include "main/tool/HexReader.h"

namespace javac::semantic
{
    struct ClassFileResult
    {
        uint16_t minorVersion;
        uint16_t majorVersion;
        uint16_t constantPoolCount;
    };

    class ClassFileAnalyzer
    {
        static constexpr uint32_t MAGIC_NUMBER = 0xCAFEBABE;

        HexReader reader = HexReader({});
        ByteArray fileData = {};
    public:
        ClassFileAnalyzer(const Path& filePath);

        ClassFileResult process();
    };
} // javac

#endif //CPPJAVAC_CLASSFILEANALYZER_H
