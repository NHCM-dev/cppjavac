#ifndef CPPJAVAC_JAVASOURCERENDERTOOL_H
#define CPPJAVAC_JAVASOURCERENDERTOOL_H

#include <span>
#include <unordered_map>
#include <unordered_set>

#include "../../semantic/semanticdefs/SymbolicAST.h"

namespace javac
{
    namespace source_render_detail
    {
        struct EnumBody
        {
            std::unordered_map<semantic::SymbolId, const symbolic::NewExpr*> constants;
            std::unordered_set<semantic::SymbolId> subclasses;
        };
    }

    class JavaSourceRenderTool
    {
    public:
        [[nodiscard]] static std::map<Path, std::string> render(const symbolic::SymbolicAST& ast);
        [[nodiscard]] static std::map<const symbolic::MethodDecl*, std::string> renderMethodDeclarations(
            const symbolic::SymbolicAST& ast, std::span<const symbolic::MethodDecl* const> methods);
    };
}

#endif // CPPJAVAC_JAVASOURCERENDERTOOL_H
