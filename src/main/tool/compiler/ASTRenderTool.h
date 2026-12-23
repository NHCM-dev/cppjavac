//
// Created by NHCM on 2026/11/27.
//

#ifndef CPPJAVAC_ASTRENDERTOOL_H
#define CPPJAVAC_ASTRENDERTOOL_H

#include <string>
#include <string_view>
#include <vector>

#include "main/ast/astdefs/Declarations.h"

namespace javac::ast_render_detail
{
    struct AstTree
    {
        std::string label;
        std::vector<AstTree> children;

        template<typename T>
        void add(std::string_view role, const T& value);

        template<typename T>
        void add(std::string_view role, const uptr<T>& value);

        template<typename T>
        void add(std::string_view role, const opt<T>& value);

        template<typename T>
        void add(std::string_view role, const std::vector<T>& values, bool showEmpty = false);
    };
}

class ASTRenderTool
{
public:
    // Render a compilation unit as a UTF-8 tree.
    [[nodiscard]] static std::string render(const Path& file, const javac::ast::CompilationUnit& unit);
};


#endif //CPPJAVAC_ASTRENDERTOOL_H
