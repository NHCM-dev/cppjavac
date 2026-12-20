//
// Created by NHCM on 2026/12/13.
//

#ifndef CPPJAVAC_BYTECODEASSEMBLER_H
#define CPPJAVAC_BYTECODEASSEMBLER_H
#include <map>

#include "ClassFileGenerator.h"
#include "main/core/DataDef.h"
#include "../../semantic/semanticdefs/SymbolicAST.h"

namespace javac::bc
{
    class InstAssembler;

    class BCAssembler
    {
        friend class InstAssembler;

        const LangLevel targetLevel;
        const symbolic::SymbolicAST& ast;

        std::map<Path, ClassFile> results;


        [[nodiscard]] const symbolic::Symbol& requireSymbol(semantic::SymbolId id) const;
        [[nodiscard]] const semantic::TypeRecord& requireType(semantic::TypeId id) const;
        [[nodiscard]] const semantic::TypeSymbol& requireTypeSymbol(semantic::SymbolId id) const;
        [[nodiscard]] const semantic::VariableSymbol& requireVariable(semantic::SymbolId id) const;
        [[nodiscard]] static const symbolic::Expr& unparenthesized(const symbolic::Expr& node);
        [[nodiscard]] static const symbolic::Invocation& requireInvocation(const symbolic::Invocable& node);
        [[nodiscard]] bool isVoid(semantic::TypeId type) const;

        static ustr internalClassName(const semantic::TypeSymbol& type);
        [[nodiscard]] opt<semantic::TypeId> eraseTypeVariable(semantic::TypeId type) const;
        [[nodiscard]] ustr getClassName(semantic::TypeId type) const;
        [[nodiscard]] ustr getDescriptor(semantic::TypeId type) const;
        // Uses the declared formal parameters. Lowering adds any synthetic parameters.
        [[nodiscard]] ustr getDescriptor(const semantic::ExecutableSymbol& executable) const;
        [[nodiscard]] opt<AttributeInfo> makeExceptionsAttribute(const semantic::ExecutableSymbol& executable,
            ClassFileGenerator& generator) const;

        AttributeInfo generateCodes(const symbolic::MethodDecl& method, ClassFileGenerator& generator);
        void processField(const symbolic::FieldDecl& field, ClassFileGenerator& generator);
        void processMethod(const symbolic::MethodDecl& method, ClassFileGenerator& generator);
        void processConstructor(const symbolic::ConstructorDecl& constructor, ClassFileGenerator& generator);
        void processInitializer(const symbolic::InitializerDecl& initializer, ClassFileGenerator& generator);
        void processType(const symbolic::TypeDecl& typeDecl);
        void processCompilationUnit(const symbolic::CompilationUnit& compilationUnit);
    public:
        explicit BCAssembler(const symbolic::SymbolicAST& ast, opt<LangLevel> target = std::nullopt);

        std::map<Path, ClassFile> assemble();
    };
} // javac

#endif //CPPJAVAC_BYTECODEASSEMBLER_H
