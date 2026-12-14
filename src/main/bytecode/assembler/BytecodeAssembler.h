//
// Created by NHCM on 2026/12/13.
//

#ifndef CPPJAVAC_BYTECODEASSEMBLER_H
#define CPPJAVAC_BYTECODEASSEMBLER_H
#include <map>

#include "main/ast/parser/Parser.h"
#include "main/core/DataDef.h"
#include "main/semantic/ClasspathReader.h"
#include "main/semantic/semanticdefs/SemanticResult.h"

namespace javac::bc
{
    class BytecodeAssembler
    {
        const LangLevel sourceLevel;
        const std::map<Path, ast::ParserResult>& parserResults;
        const semantic::SemanticResult& semanticResult;

        std::vector<semantic::LocatedClassFile> results;

        void processType(const ast::TypeDecl* typeDecl);
        void processCompilationUnit(const Path& path, const ast::CompilationUnit& compilationUnit);

    public:
        BytecodeAssembler(const std::map<Path, ast::ParserResult>& parserResults,
            const semantic::SemanticResult& semanticResult,
            LangLevel sourceLevel = LangLevel::Eight);

        std::vector<semantic::LocatedClassFile> assemble();
    };
} // javac

#endif //CPPJAVAC_BYTECODEASSEMBLER_H
