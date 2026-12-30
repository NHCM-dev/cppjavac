//
// Created by NHCM on 2026/12/15.
//

#ifndef CPPJAVAC_INSTASSEMBLER_H
#define CPPJAVAC_INSTASSEMBLER_H

#include "main/core/def/Optimization.h"

#include <concepts>
#include <stdexcept>
#include <unordered_map>

#include "main/bytecode/assembler/BCAssembler.h"

namespace javac::bc
{
    namespace assembler_detail
    {
        struct ArrayInstructions
        {
            Opcode load;
            Opcode store;
            uint8_t primitiveCode; // NEWARRAY atype. Zero denotes a reference component.
        };
    }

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
            semantic::TypeId type = semantic::TypeId::Invalid;
            const symbolic::Symbol* readAccessor = nullptr;
            const symbolic::Symbol* writeAccessor = nullptr;
        };

        BCAssembler& assembler;
        ClassFileGenerator& generator;

        HexGenerator hexGen;
        struct FrameValue
        {
            VerificationTypeTag tag = VerificationTypeTag::Top;
            uint16_t operand = 0;
            bool operator==(const FrameValue&) const = default;
        };
        std::vector<FrameValue> operandStack;
        FrameValue receiverType;
        semantic::TypeId returnType = semantic::TypeId::Invalid;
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
            std::size_t operandPc;
        };
        struct Label
        {
            opt<std::size_t> pc;
            opt<uint16_t> incomingDepth;
            std::vector<FrameValue> locals;
            std::vector<FrameValue> stack;
        };
        std::vector<Label> labels;
        std::vector<JumpFixup> jumpFixups;
        struct JumpTarget
        {
            LabelId label;
            std::size_t cleanupDepth;
        };
        struct GotoRegion
        {
            std::vector<symbolic::NodeId> targets;
            std::vector<FrameValue> locals;
            std::vector<FrameValue> stack;
        };
        struct YieldTarget
        {
            JumpTarget destination;
            Local result;
            FrameValue type;
        };
        struct Exit
        {
            opt<JumpTarget> target;
            opt<Local> value;
        };
        struct Cleanup
        {
            const symbolic::BlockStatement* block;
            opt<Local> monitor;
            std::vector<std::pair<LabelId, Exit>> exits;
        };
        std::unordered_map<symbolic::NodeId, JumpTarget> breakTargets;
        std::unordered_map<symbolic::NodeId, JumpTarget> continueTargets;
        std::unordered_map<symbolic::NodeId, YieldTarget> yieldTargets;
        std::unordered_map<symbolic::NodeId, JumpTarget> gotoTargets;
        std::vector<Cleanup> cleanups;
        std::vector<LabelId> handlerLabels;
        bool reachable = true;
        std::vector<FrameValue> initializedLocals;
        std::vector<AttributeInfo> attributes;
        std::vector<ExceptionTable> exceptionTables;
        std::vector<TypeAnnotationEntry> codeTypeAnnotations;
        struct AnnotatedLocal
        {
            uint16_t slot;
            std::vector<TypeAnnotationEntry> annotations;
            opt<std::size_t> start;
            std::vector<TypeAnnotationRange> ranges;
        };
        std::vector<AnnotatedLocal> annotatedLocals;
        std::vector<LineNumberEntry> lines;
        std::vector<LocalVariableEntry> debugLocals;
        std::vector<LocalVariableEntry> debugGenericLocals;
        std::vector<semantic::SymbolId> activeDebugLocals;
        std::vector<std::size_t> debugLocalStarts;
        bool wideBranches;
        const semantic::SymbolId declaringClass;
        const bool guardConstantEdges;
        bool emittedConstantEdge = false;
        struct WideBranchRequired {};
        struct ConstantEdgeNeedsGuard {};

        explicit InstAssembler(BCAssembler& assembler, ClassFileGenerator& generator, semantic::SymbolId declaringClass,
            ustr_view receiverClass, bool constructor, bool wideBranches, bool guardConstantEdges);
        [[nodiscard]] bool optimize(JavacOptimization optimization) const;
        void requireVerifiableConstantEdges() const;

        [[nodiscard]] ValueKind valueKind(semantic::TypeId type) const;
        [[nodiscard]] static ValueKind valueKind(PrimitiveType type);
        [[nodiscard]] static uint16_t slotWidth(ValueKind kind) noexcept;
        void allocateLocal(semantic::SymbolId symbol);
        [[nodiscard]] Local reserveLocal(ValueKind kind);
        [[nodiscard]] const Local& local(semantic::SymbolId symbol) const;
        void loadLocal(semantic::SymbolId symbol);
        void storeLocal(semantic::SymbolId symbol);
        void markLocalInitialized(semantic::SymbolId symbol);
        void setLocalType(const Local& local, FrameValue type);
        void emitLocalAccess(const Local& local, bool store);

        [[nodiscard]] FrameValue objectFrameType(ustr_view name);
        [[nodiscard]] FrameValue frameType(semantic::TypeId type);
        void setStackType(ValueKind kind, FrameValue type);
        void initializeReceiver();
        void updateStack(Opcode opcode, uint16_t popped, uint16_t pushed);
        void updateStack(uint16_t popped, uint16_t pushed);
        // Stack effects are measured in JVM slots. For example, ladd pops four and pushes two.
        template<std::same_as<uint8_t>... Bytes>
        void emit(Opcode opcode, uint16_t popped = 0, uint16_t pushed = 0, Bytes... operands)
        {
            if (isVariableLengthOpcode(opcode) || operandCounts(opcode) != sizeof...(operands))
            {
                throw std::invalid_argument("Incorrect operands for JVM instruction");
            }
            updateStack(opcode, popped, pushed);
            hexGen.writeU1(static_cast<uint8_t>(opcode));
            (hexGen.writeU1(operands), ...);
        }
        void emitU2(Opcode opcode, uint16_t popped, uint16_t pushed, uint16_t operand);
        [[nodiscard]] std::size_t position() const noexcept;
        [[nodiscard]] const ByteArray& bytes() const noexcept;

        // === Control flows ===
        // Create a destination before its bytecode position is known.
        [[nodiscard]] LabelId makeLabel();
        // Bind to the current PC and merge incoming paths with fallthrough.
        void bindLabel(LabelId label);
        // Unconditional jump ends fallthrough. A conditional branch keeps it reachable.
        void emitJump(LabelId target);
        void emitBranch(Opcode opcode, LabelId target);
        // Consume a boolean condition and preserve short-circuit evaluation.
        void branchIfTrue(const symbolic::Expr& expr, LabelId target);
        void branchIfFalse(const symbolic::Expr& expr, LabelId target);
        void branchCondition(const symbolic::Expr& expr, LabelId target, bool whenTrue);
        void branchConditionValue(const symbolic::Expr& expr, LabelId target, bool whenTrue);
        void rejectImpossibleBranch();
        void branchCompare(const symbolic::CompareExpr& expr, LabelId target, bool whenTrue);
        // Patch offsets and serialize verifier frames after all targets are bound.
        void finishJumps();
        void recordLine(const symbolic::Node& node);
        void recordDebugLocal(semantic::SymbolId symbol);
        void finishDebugScope(std::size_t start);
        void finishDebugInfo(ustr_view receiverClass);
        void collectTypeArguments(TypeAnnotationKind kind, std::size_t pc,
            std::span<const uptr<symbolic::TypeNode>> arguments);
        void trackLocalAnnotations(const symbolic::VariableDecl& declaration, const symbolic::VariableDeclarator& declarator);
        void updateLocalAnnotationRanges();
        void closeLocalAnnotationRange(AnnotatedLocal& local);
        void finishLocalAnnotationScope(std::size_t start);
        void mergeLabel(Label& label, uint16_t depth);
        void markUnreachable() noexcept;
        void matchPattern(const symbolic::Pattern& pattern, Local value, semantic::TypeId source, LabelId failure, bool component = false);
        void emitSwitch(const symbolic::SwitchBody& body, const std::vector<LabelId>& cases, LabelId fallback);
        void emitExceptionHandler(std::size_t start, std::size_t end, const std::vector<FrameValue>& locals,
            FrameValue stack, std::span<const uint16_t> catchTypes);
        // ======


        void pushThis();
        void pushInt(jint value);
        [[nodiscard]] const semantic::TypeSymbol& memberOwner(const symbolic::Symbol& member,
            semantic::TypeId qualifyingType) const;
        uint16_t pushArguments(std::span<const uptr<symbolic::Expr>> arguments,
            const semantic::ExecutableSymbol& executable, uint16_t consumed);



        void processVarDecl(const symbolic::VariableDecl& declaration);


        void processReturnStatement(const symbolic::ReturnStatement& stmt);
        void processExprStatement(const symbolic::ExprStatement& statement);
        void processConstructorCallStatement(const symbolic::ConstructorCallStatement& statement);
        void processIfStatement(const symbolic::IfStatement& statement);
        void processSwitchStatement(const symbolic::SwitchStatement& statement);
        void processWhileStatement(const symbolic::WhileStatement& statement);
        void processDoWhileStatement(const symbolic::DoWhileStatement& statement);
        void processForStatement(const symbolic::ForStatement& statement);
        void processTryStatement(const symbolic::TryStatement& statement);
        void processSynchronizedStatement(const symbolic::SynchronizedStatement& statement);
        void routeExit(const Exit& exit);
        void emitCleanup(const Cleanup& cleanup);
        void finishCleanup();
        void discardExpression(const symbolic::Expr& expression);
        void processSwitchCases(const symbolic::SwitchBody& body, LabelId end, const YieldTarget* yield = nullptr);
        void pushSwitchExpr(const symbolic::SwitchExpr& expr);
        void processBreakStatement(const symbolic::BreakStatement& statement);
        void processContinueStatement(const symbolic::ContinueStatement& statement);
        void processStatement(const symbolic::Statement& statement);
        void registerGotoTargets(const symbolic::Statement& statement, GotoRegion& region);
        void processPlainStatement(const symbolic::Statement& statement, const GotoRegion& region);
        void processBlockContents(const symbolic::BlockStatement& block, const GotoRegion& region,
            bool methodBody = false);
        void processLabeledStatement(const symbolic::LabeledStatement& statement, const GotoRegion* region = nullptr);
        void bindGotoLabel(const symbolic::LabeledStatement& statement, const GotoRegion& region);

        void pushOrProcessExpr(const symbolic::Expr& expression);
        void emitExpression(const symbolic::Expr& expression);

        void pushNewExpr(const symbolic::NewExpr& expression);

        void processAssignExpr(const symbolic::AssignExpr& expr, bool keepResult = true);
        void processUpdateExpr(const symbolic::UpdateExpr& expr, bool keepResult = true);
        bool tryEmitIntIncrement(const symbolic::UpdateExpr& expr, const AssignmentTarget& target);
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
        void pushCollectionInitializer(const symbolic::ArrayInitializerExpr& expr);

        void pushNameGetExpr(const symbolic::NameExpr& nameExpr);
        void pushMemberGetExpr(const symbolic::MemberAccessExpr& memberExpr);

        void pushNumber(const symbolic::Expr& expr);
        void pushString(ustr_view value);
        void pushConstant(const ConstantValue& value);
        [[nodiscard]] bool useConstantField(const symbolic::Symbol& symbol) const;

        void pushConversionExpr(const symbolic::ConversionExpr& conversion);
        void pushCastExpr(const symbolic::CastExpr& cast);
        void emitPrimitiveConversion(PrimitiveType fromType, PrimitiveType toType);
        void emitBox(PrimitiveType type, ustr_view className);
        void emitUnbox(PrimitiveType type, ustr_view className);
        void emitCheckCast(ustr_view className);
        void coerceReference(ustr_view className);



        void pushOrProcessCallExpr(const symbolic::CallExpr& call);

        void processBlock(const symbolic::BlockStatement& block, bool methodBody = false);

    };
}

#endif //CPPJAVAC_INSTASSEMBLER_H
