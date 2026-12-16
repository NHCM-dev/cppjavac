//
// Created by NHCM on 2026/12/13.
//

#ifndef CPPJAVAC_BYTECODEASSEMBLER_H
#define CPPJAVAC_BYTECODEASSEMBLER_H
#include <map>

#include "ClassFileGenerator.h"
#include "main/ast/parser/Parser.h"
#include "main/core/DataDef.h"
#include "main/semantic/ClasspathReader.h"
#include "main/semantic/semanticdefs/SemanticResult.h"

namespace javac::bc
{
    class InstAssembler;

    class BCAssembler
    {
        friend class InstAssembler;

        const LangLevel targetLevel;
        const std::map<Path, ast::ParserResult>& parserResults;
        const semantic::SemanticResult& semantics;

        std::map<Path, ClassFile> results;


        static ustr internalClassName(const semantic::TypeSymbol& type);
        [[nodiscard]] opt<semantic::TypeId> eraseTypeVariable(semantic::TypeId type) const;
        [[nodiscard]] ustr getClassName(semantic::TypeId type) const;
        ustr getClassName(const ast::TypeNode& node) const;
        [[nodiscard]] ustr getDescriptor(semantic::TypeId type) const;
        // Uses the declared formal parameters. Lowering adds any synthetic parameters.
        [[nodiscard]] ustr getDescriptor(const semantic::ExecutableSymbol& executable) const;
        [[nodiscard]] opt<AttributeInfo> makeExceptionsAttribute(const semantic::ExecutableSymbol& executable,
            ClassFileGenerator& generator) const;




        AttributeInfo generateCodes(const ast::MethodDecl* method, ClassFileGenerator& generator);






        void processField(const ast::FieldDecl* field, ClassFileGenerator& generator);
        void processMethod(const ast::MethodDecl* method, ClassFileGenerator& generator);
        void processConstructor(const ast::ConstructorDecl* constructor, ClassFileGenerator& generator);
        void processInitializer(const ast::InitializerDecl* initializer, ClassFileGenerator& generator);

        void processType(const ast::TypeDecl& typeDecl);
        void processCompilationUnit(const ast::CompilationUnit& compilationUnit);
    public:
        BCAssembler(const std::map<Path, ast::ParserResult>& parserResults,
            const semantic::SemanticResult& semanticResult,
            LangLevel sourceLevel = LangLevel::Eight);

        std::map<Path, ClassFile> assemble();
    };
} // javac

#endif //CPPJAVAC_BYTECODEASSEMBLER_H
