//
// Created by NHCM on 2026/12/15.
//

#ifndef CPPJAVAC_INSTASSEMBLER_H
#define CPPJAVAC_INSTASSEMBLER_H

#include <unordered_map>

#include "main/ast/astdefs/Expressions.h"
#include "main/ast/astdefs/Statements.h"
#include "main/bytecode/defs/BytecodeDef.h"
#include "main/semantic/semanticdefs/SemanticResult.h"
#include "main/tool/HexGenerator.h"

namespace javac::bc
{
    class BCAssembler;
    class ClassFileGenerator;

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




        void pushThis();





        void processVarDecl(const ast::VariableDecl* varDecl);
        void processExprStatement(const ast::ExprStatement* exprStatement);
        void processConstructorCallStatement(const ast::ConstructorCallStatement* stmt);
        void pushOrProcessExpr(const ast::Expr* expr);
        void pushOrProcessCallExpr(const ast::CallExpr* expr);
        void processBlock(const ast::BlockStatement* block);
    };
}

#endif //CPPJAVAC_INSTASSEMBLER_H
