//
// Created by NHCM on 2026/12/8.
//

#ifndef CPPJAVAC_CLASSPATHREADER_H
#define CPPJAVAC_CLASSPATHREADER_H
#include <unordered_map>

#include "main/bytecode/defs/ClassFileDef.h"
#include "main/core/DataDef.h"
#include "main/core/def/UnicodeString.h"

namespace javac::semantic
{
    struct LocatedClassFile
    {
        Path path;
        bc::ClassFile file;
    };

    class ClasspathReader
    {
        std::vector<Path> classpaths;
        std::unordered_map<ustr, uptr<LocatedClassFile>> classFiles;

        static opt<Path> runtimeArchive(const Path& home);
        static opt<Path> findRuntimeArchive();
    public:

        ClasspathReader(const std::vector<Path>& classpaths);

        // Returns nullptr if the class is not found. Will use internal cached table for cached class files
        const LocatedClassFile* readClass(ustr_view internalName);
    };
} // javac

#endif //CPPJAVAC_CLASSPATHREADER_H
