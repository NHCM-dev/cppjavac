//
// Created by NHCM on 2026/12/24.
//

#ifndef CPPJAVAC_HEADERFILESGENERATOR_H
#define CPPJAVAC_HEADERFILESGENERATOR_H
#include <map>

#include "main/core/DataDef.h"
#include "main/semantic/semanticdefs/SymbolicAST.h"

namespace javac
{
    namespace bc { class BCAssembler; }

    class HeaderFilesGenerator
    {
        Path outputDir;
        const symbolic::SymbolicAST& ast;

    public:
        HeaderFilesGenerator(const Path& outputDir, const symbolic::SymbolicAST& ast);

        [[nodiscard]] std::map<Path, ByteArray> generate(const bc::BCAssembler& assembler) const;
    };
} // javac

#endif //CPPJAVAC_HEADERFILESGENERATOR_H
