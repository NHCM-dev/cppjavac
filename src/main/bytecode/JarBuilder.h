#ifndef CPPJAVAC_JARBUILDER_H
#define CPPJAVAC_JARBUILDER_H

#include <functional>
#include <map>
#include "defs/ClassFileDef.h"
#include "main/core/JavacConfig.h"

namespace javac::bc
{
    using JarLog = std::function<void(const std::string&)>;

    ByteArray buildJar(const JavacConfig& config, const Path& output,
                       std::map<Path, ClassFile>& classes, const JarLog& log);
}

#endif
