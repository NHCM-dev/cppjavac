//
// Created by NHCM on 2026/12/8.
//

#ifndef CPPJAVAC_CLASSPATHREADER_H
#define CPPJAVAC_CLASSPATHREADER_H
#include <expected>

#include "main/core/DataDef.h"
#include "main/core/def/UnicodeString.h"
#include "semanticdefs/TypesDef.h"

namespace javac::semantic
{
    struct ClassLoadError;

    class ClasspathReader
    {
    public:
        static std::expected<SymbolId, ClassLoadError> loadClassFile(Path path);
        static std::expected<SymbolId, ClassLoadError> loadClass(ustr_view internalName);
    };
} // javac

#endif //CPPJAVAC_CLASSPATHREADER_H
