//
// Created by NHCM on 2026/12/13.
//

#include "BytecodeAssembler.h"

namespace javac::bc
{
    BytecodeAssembler::BytecodeAssembler(const std::map<Path, ast::ParserResult>& parserResults, const semantic::SemanticResult& semanticResult, LangLevel sourceLevel)
    : parserResults(parserResults), semanticResult(semanticResult), sourceLevel(sourceLevel)
    {
        for (const auto& entry : parserResults)
        {
            if (!entry.second.errors.empty())
            {
                throw std::invalid_argument("Compilation unit of file \"" + entry.first.string() + "\" contains invalid AST tree");
            }
        }
        if (!semanticResult.errors.empty())
        {
            throw std::invalid_argument("Semantic analyzing of this compile failed and cannot continue");
        }
    }

    void BytecodeAssembler::processType(const ast::TypeDecl* typeDecl)
    {
        if (const auto* classDecl = dynamic_cast<const ast::ClassDecl*>(typeDecl))
        {

        }
    }

    void BytecodeAssembler::processCompilationUnit(const Path& path, const ast::CompilationUnit& compilationUnit)
    {

        for (const uptr<ast::Decl>& decl : compilationUnit.decls)
        {
            if (const auto* typeDecl = dynamic_cast<const ast::TypeDecl*>(decl.get()))
            {
                processType(typeDecl);
            }
        }
    }

    std::vector<semantic::LocatedClassFile> BytecodeAssembler::assemble()
    {
        results = std::vector<semantic::LocatedClassFile>();

        for (const auto& [path, compilationUnit] : parserResults)
        {
            processCompilationUnit(path, compilationUnit.compilationUnit);
        }

        return smove(results);
    }
} // javac