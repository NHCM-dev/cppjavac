#ifndef CPPJAVAC_JAVASOURCERENDERTOOL_H
#define CPPJAVAC_JAVASOURCERENDERTOOL_H

#include "../../semantic/semanticdefs/SymbolicAST.h"

namespace javac
{
    class JavaSourceRenderTool
    {
    public:
        [[nodiscard]] static std::map<Path, std::string> render(const symbolic::SymbolicAST& ast);
    };
}

#endif // CPPJAVAC_JAVASOURCERENDERTOOL_H
