//
// Created by NHCM on 2026/12/15.
//

#ifndef CPPJAVAC_INSTASSEMBLER_H
#define CPPJAVAC_INSTASSEMBLER_H

#include <concepts>
#include <stdexcept>
#include <unordered_map>

#include "main/bytecode/defs/BytecodeDef.h"
#include "../../../semantic/semanticdefs/SymbolicAST.h"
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

        struct AssignmentTarget
        {
            semantic::SymbolId local = semantic::SymbolId::Invalid;
            Opcode load = Opcode::NOP;
            Opcode store = Opcode::NOP;
            uint16_t fieldRef = 0;
            uint16_t addressSlots = 0;
            ValueKind kind = ValueKind::Int;
            const symbolic::Symbol* readAccessor = nullptr;
            const symbolic::Symbol* writeAccessor = nullptr;
        };

        BCAssembler& assembler;
        ClassFileGenerator& generator;

        HexGenerator hexGen;
        std::unordered_map<semantic::SymbolId, Local> locals;
        std::unordered_map<symbolic::NodeId, Local> updateValues;
        uint16_t stackDepth = 0;
        uint16_t maxStack = 0;
        uint16_t maxLocals = 0;
        struct LabelId { std::size_t index; };
        struct JumpFixup
        {
            std::size_t opcodePc;
            LabelId target;
            bool wide;
        };
        struct Label
        {
            opt<std::size_t> pc;
            opt<uint16_t> incomingDepth;
        };
        std::vector<Label> labels;
        std::vector<JumpFixup> jumpFixups;
        bool reachable = true;
        std::vector<AttributeInfo> attributes;
        std::vector<ExceptionTable> exceptionTables;

        explicit InstAssembler(BCAssembler& assembler, ClassFileGenerator& generator, bool isStatic);

        [[nodiscard]] ValueKind valueKind(semantic::TypeId type) const;
        [[nodiscard]] static ValueKind valueKind(PrimitiveType type);
        [[nodiscard]] static uint16_t slotWidth(ValueKind kind) noexcept;
        void allocateLocal(semantic::SymbolId symbol);
        [[nodiscard]] Local reserveLocal(ValueKind kind);
        [[nodiscard]] const Local& local(semantic::SymbolId symbol) const;
        void loadLocal(semantic::SymbolId symbol);
        void storeLocal(semantic::SymbolId symbol);
        void emitLocalAccess(const Local& local, bool store);

        void updateStack(uint16_t popped, uint16_t pushed);
        // Stack effects are measured in JVM slots. For example, ladd pops four and pushes two.
        template<std::same_as<uint8_t>... Bytes>
        void emit(Opcode opcode, uint16_t popped = 0, uint16_t pushed = 0, Bytes... operands)
        {
            if (isVariableLengthOpcode(opcode) || operandCounts(opcode) != sizeof...(operands))
            {
                throw std::invalid_argument("Incorrect operands for JVM instruction");
            }
            updateStack(popped, pushed);
            hexGen.writeU1(static_cast<uint8_t>(opcode));
            (hexGen.writeU1(operands), ...);
        }
        void emitU2(Opcode opcode, uint16_t popped, uint16_t pushed, uint16_t operand);
        [[nodiscard]] std::size_t position() const noexcept;
        [[nodiscard]] const ByteArray& bytes() const noexcept;

        [[nodiscard]] LabelId makeLabel();
        void bindLabel(LabelId label);
        void emitJump(LabelId target);
        void emitBranch(Opcode opcode, LabelId target);
        void branchIfTrue(const symbolic::Expr& expr, LabelId target);
        void branchIfFalse(const symbolic::Expr& expr, LabelId target);
        void finishJumps();
        void markUnreachable() noexcept;



        void pushThis();
        void pushInt(jint value);
        uint16_t pushArguments(std::span<const uptr<symbolic::Expr>> arguments,
            const semantic::ExecutableSymbol& executable, uint16_t consumed);



        void processVarDecl(const symbolic::VariableDecl& declaration);


        void processReturnStatement(const symbolic::ReturnStatement& stmt);
        void processExprStatement(const symbolic::ExprStatement& statement);
        void processConstructorCallStatement(const symbolic::ConstructorCallStatement& statement);
        void processIfStatement(const symbolic::IfStatement& statement);
        void processSwitchStatement(const symbolic::SwitchStatement& statement);
        void processWhileStatement(const symbolic::WhileStatement& statement);
        void processBreakStatement(const symbolic::BreakStatement& statement);
        void processContinueStatement(const symbolic::ContinueStatement& statement);

        void pushOrProcessExpr(const symbolic::Expr& expression);

        void pushNewExpr(const symbolic::NewExpr& expression);

        void processAssignExpr(const symbolic::AssignExpr& expr);
        void processUpdateExpr(const symbolic::UpdateExpr& expr);
        [[nodiscard]] AssignmentTarget prepareAssignmentTarget(const symbolic::Expr& expression);
        void readAssignmentTarget(const AssignmentTarget& target);
        void writeAssignmentTarget(const AssignmentTarget& target, bool keepResult);
        void emitFieldAccessor(const symbolic::Symbol& accessor, uint16_t popped, uint16_t pushed);

        void pushArithmeticExpr(const symbolic::ArithmeticExpr& expr);
        void pushUnaryExpr(const symbolic::UnaryExpr& expr);
        void pushBitwiseExpr(const symbolic::BitwiseExpr& expr);
        void pushShiftExpr(const symbolic::ShiftExpr& expr);

        void pushArrayLength(const symbolic::ArrayLength& expr);
        void pushArrayGetExpr(const symbolic::ArrayAccessExpr& expr);
        void pushNewArrayExpr(const symbolic::NewArrayExpr& expr);
        void pushArrayInitializerExpr(const symbolic::ArrayInitializerExpr& expr, semantic::TypeId arrayType);
        void emitNewArray(semantic::TypeId component);

        void pushNameGetExpr(const symbolic::NameExpr& nameExpr);
        void pushMemberGetExpr(const symbolic::MemberAccessExpr& memberExpr);

        void pushNumber(const symbolic::Expr& expr);

        void pushConversionExpr(const symbolic::ConversionExpr& conversion);
        void pushCastExpr(const symbolic::CastExpr& cast);
        void emitPrimitiveConversion(PrimitiveType fromType, PrimitiveType toType);
        void emitBox(PrimitiveType type, ustr_view className);
        void emitUnbox(PrimitiveType type, ustr_view className);
        void emitCheckCast(ustr_view className);



        void pushOrProcessCallExpr(const symbolic::CallExpr& call);

        bool processBlock(const symbolic::BlockStatement& block, semantic::TypeId returnType);

    };
}

#endif //CPPJAVAC_INSTASSEMBLER_H
