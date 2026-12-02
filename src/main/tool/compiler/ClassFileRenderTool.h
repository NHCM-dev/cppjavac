#ifndef CPPJAVAC_CLASSFILERENDERTOOL_H
#define CPPJAVAC_CLASSFILERENDERTOOL_H

#include <string>

#include "main/bytecode/defs/ClassFileDef.h"

class ClassFileRenderTool
{
public:
    [[nodiscard]] static std::string render(const Path& path, const javac::bc::ClassFile& file);
};

#endif // CPPJAVAC_CLASSFILERENDERTOOL_H
