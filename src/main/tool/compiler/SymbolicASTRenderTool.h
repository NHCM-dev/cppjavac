#ifndef CPPJAVAC_SYMBOLICASTRENDERTOOL_H
#define CPPJAVAC_SYMBOLICASTRENDERTOOL_H

#include "../../semantic/semanticdefs/SymbolicAST.h"

class SymbolicASTRenderTool
{
public:
    [[nodiscard]] static std::string render(const Path& file, const javac::symbolic::CompilationUnit& unit,
        const javac::symbolic::SymbolicAST& ast);
};

#endif // CPPJAVAC_SYMBOLICASTRENDERTOOL_H
