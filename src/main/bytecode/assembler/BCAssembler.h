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
    class BCAssembler
    {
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


        class InstAssembler
        {
            friend class BCAssembler;

            enum class ValueKind { Int, Long, Float, Double, Reference };

            struct Local
            {
                uint16_t slot;
                ValueKind kind;
            };

            BCAssembler& assembler;
            const semantic::SemanticResult& semantics;
            ClassFileGenerator& generator;

            HexGenerator hexGen;
            std::unordered_map<semantic::SymbolId, Local> locals;
            uint16_t stackDepth = 0;
            uint16_t maxStack = 0;
            uint16_t maxLocals = 0;
            std::vector<AttributeInfo> attributes;
            std::vector<ExceptionTable> exceptionTables;

            explicit InstAssembler(BCAssembler& assembler, ClassFileGenerator& generator, bool isStatic);

            [[nodiscard]] ValueKind valueKind(semantic::TypeId type) const;
            [[nodiscard]] static uint16_t slotWidth(ValueKind kind) noexcept;
            void allocateLocal(semantic::SymbolId symbol);
            [[nodiscard]] const Local& local(semantic::SymbolId symbol) const;
            void loadLocal(semantic::SymbolId symbol);
            void storeLocal(semantic::SymbolId symbol);
            void emitLocalAccess(const Local& local, bool store);

            void updateStack(uint16_t popped, uint16_t pushed);
            // Stack effects are measured in JVM slots. For example, ladd pops four and pushes two.
            void emit(Opcode opcode, uint16_t popped = 0, uint16_t pushed = 0,
                std::span<const uint8_t> operands = {});
            void emitU2(Opcode opcode, uint16_t operand, uint16_t popped, uint16_t pushed);
            [[nodiscard]] std::size_t position() const noexcept;
            [[nodiscard]] const ByteArray& bytes() const noexcept;



            void processVarDecl(const ast::VariableDecl* varDecl);
            void processExprStatement(const ast::ExprStatement* exprStatement);
            void processConstructorCallStatement(const ast::ConstructorCallStatement* stmt);
            void processBlock(const ast::BlockStatement* block);
        };
    public:
        BCAssembler(const std::map<Path, ast::ParserResult>& parserResults,
            const semantic::SemanticResult& semanticResult,
            LangLevel sourceLevel = LangLevel::Eight);

        std::map<Path, ClassFile> assemble();
    };
} // javac

#endif //CPPJAVAC_BYTECODEASSEMBLER_H
