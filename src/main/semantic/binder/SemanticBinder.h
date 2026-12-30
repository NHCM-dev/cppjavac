#ifndef CPPJAVAC_SEMANTICBINDER_H
#define CPPJAVAC_SEMANTICBINDER_H

#include "../semanticdefs/SymbolicAST.h"
#include "main/ast/transformer/ASTTransformer.h"

namespace javac
{
    class SemanticBinder
    {
    public:
        [[nodiscard]] static symbolic::SymbolicAST bind(LoweringResult&& lowered);
    };
}

#endif // CPPJAVAC_SEMANTICBINDER_H
