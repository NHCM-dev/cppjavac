#ifndef CPPJAVAC_SYMBOLICASTRENDERTOOL_H
#define CPPJAVAC_SYMBOLICASTRENDERTOOL_H

#include "main/semantic/binder/SymbolicAST.h"

class SymbolicASTRenderTool
{
public:
    [[nodiscard]] static std::string render(const javac::symbolic::SymbolicAST& ast);
};

#endif // CPPJAVAC_SYMBOLICASTRENDERTOOL_H
