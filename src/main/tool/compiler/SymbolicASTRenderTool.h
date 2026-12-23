#ifndef CPPJAVAC_SYMBOLICASTRENDERTOOL_H
#define CPPJAVAC_SYMBOLICASTRENDERTOOL_H

#include "../../semantic/semanticdefs/SymbolicAST.h"

namespace javac::symbolic_render_detail
{
    struct Child
    {
        std::string label;
        const symbolic::Node* node;
    };

    struct NodeDetails
    {
        std::string_view name = "Unknown";
        std::vector<Child> children;
        std::string properties;
    };
}

class SymbolicASTRenderTool
{
public:
    [[nodiscard]] static std::string render(const Path& file, const javac::symbolic::CompilationUnit& unit,
        const javac::symbolic::SymbolicAST& ast);
};

#endif // CPPJAVAC_SYMBOLICASTRENDERTOOL_H
