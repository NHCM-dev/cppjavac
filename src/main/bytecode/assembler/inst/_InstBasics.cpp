#include "InstAssembler.h"

#include <algorithm>
#include <limits>
#include <utility>

#include "main/bytecode/assembler/BCAssembler.h"
#include "main/tool/EncodingTool.h"
#include "main/util/DataUtil.h"

namespace javac::bc
{
    InstAssembler::InstAssembler(BCAssembler& assembler, ClassFileGenerator& generator, semantic::SymbolId declaringClass,
        ustr_view receiverClass, bool constructor, bool wideBranches, bool guardConstantEdges)
        : assembler(assembler), generator(generator), maxLocals(receiverClass.empty() ? 0 : 1),
          wideBranches(wideBranches), declaringClass(declaringClass), guardConstantEdges(guardConstantEdges)
    {
        if (!receiverClass.empty())
        {
            receiverType = objectFrameType(receiverClass);
            initializedLocals.push_back(constructor ? FrameValue{VerificationTypeTag::UninitializedThis} : receiverType);
        }
    }

    bool InstAssembler::optimize(JavacOptimization optimization) const
    {
        return assembler.optimizations.contains(optimization);
    }

    void InstAssembler::requireVerifiableConstantEdges() const
    {
        if (emittedConstantEdge && !guardConstantEdges)
            throw ConstantEdgeNeedsGuard{};
    }

    InstAssembler::ValueKind InstAssembler::valueKind(semantic::TypeId type) const
    {
        const auto& record = assembler.requireType(type);
        if (const auto* primitive = std::get_if<PrimitiveType>(&record))
        {
            return valueKind(*primitive);
        }
        return ValueKind::Reference;
    }

    InstAssembler::ValueKind InstAssembler::valueKind(PrimitiveType type)
    {
        switch (type)
        {
            case PrimitiveType::Long: return ValueKind::Long;
            case PrimitiveType::Double: return ValueKind::Double;
            case PrimitiveType::Float: return ValueKind::Float;
            default: return ValueKind::Int;
        }
    }

    uint16_t InstAssembler::slotWidth(ValueKind kind) noexcept
    {
        return kind == ValueKind::Long || kind == ValueKind::Double ? 2 : 1;
    }

    void InstAssembler::allocateLocal(semantic::SymbolId symbol)
    {
        if (locals.contains(symbol))
            return;
        locals.emplace(symbol, reserveLocal(valueKind(assembler.requireVariable(symbol).type)));
    }

    InstAssembler::Local InstAssembler::reserveLocal(ValueKind kind)
    {
        const auto width = slotWidth(kind);
        if (width > std::numeric_limits<uint16_t>::max() - maxLocals)
        {
            throw std::length_error("Method exceeds JVM local slot limit");
        }
        const Local result{maxLocals, kind};
        maxLocals += width;
        return result;
    }

    const InstAssembler::Local& InstAssembler::local(semantic::SymbolId symbol) const
    {
        return locals.at(symbol);
    }

    void InstAssembler::loadLocal(semantic::SymbolId symbol)
    {
        emitLocalAccess(local(symbol), false);
    }

    void InstAssembler::storeLocal(semantic::SymbolId symbol)
    {
        if (local(symbol).kind == ValueKind::Reference)
            coerceReference(assembler.getClassName(assembler.requireVariable(symbol).type));
        emitLocalAccess(local(symbol), true);
        markLocalInitialized(symbol);
        updateLocalAnnotationRanges();
    }

    void InstAssembler::markLocalInitialized(semantic::SymbolId symbol)
    {
        setLocalType(local(symbol), frameType(assembler.requireVariable(symbol).type));
    }

    void InstAssembler::setLocalType(const Local& variable, FrameValue type)
    {
        const auto slot = variable.slot;
        if (initializedLocals.size() <= slot)
            initializedLocals.resize(slot + 1);
        initializedLocals[slot] = type;
    }

    void InstAssembler::emitLocalAccess(const Local& variable, bool store)
    {
        if (!store && (variable.slot >= initializedLocals.size()
            || initializedLocals[variable.slot].tag == VerificationTypeTag::Top))
            requireVerifiableConstantEdges();
        const auto kind = static_cast<uint8_t>(variable.kind);
        // JVM load/store families both follow the Int, Long, Float, Double, Reference order.
        const auto base = static_cast<uint8_t>(store ? Opcode::ISTORE : Opcode::ILOAD);
        const auto compact = static_cast<uint8_t>(store ? Opcode::ISTORE_0 : Opcode::ILOAD_0);
        const auto opcode = static_cast<Opcode>(base + kind);
        const uint16_t width = slotWidth(variable.kind);
        const uint16_t popped = store ? width : 0;
        const uint16_t pushed = store ? 0 : width;
        if (store)
            setLocalType(variable, operandStack.at(stackDepth - width));
        if (variable.slot <= 3)
        {
            emit(static_cast<Opcode>(compact + kind * 4 + variable.slot), popped, pushed);
        }
        else if (variable.slot <= std::numeric_limits<uint8_t>::max())
        {
            const auto operand = static_cast<uint8_t>(variable.slot);
            emit(opcode, popped, pushed, operand);
        }
        else
        {
            updateStack(popped, pushed);
            hexGen.writeU1(static_cast<uint8_t>(Opcode::WIDE));
            hexGen.writeU1(static_cast<uint8_t>(opcode));
            hexGen.writeU2(variable.slot);
        }
        if (!store)
            setStackType(variable.kind, initializedLocals.at(variable.slot));
    }

    InstAssembler::FrameValue InstAssembler::objectFrameType(ustr_view name)
    {
        return {VerificationTypeTag::Object, generator.addClass(name)};
    }

    InstAssembler::FrameValue InstAssembler::frameType(semantic::TypeId type)
    {
        constexpr VerificationTypeTag tags[] = {VerificationTypeTag::Integer, VerificationTypeTag::Long,
            VerificationTypeTag::Float, VerificationTypeTag::Double};
        const auto kind = valueKind(type);
        if (kind != ValueKind::Reference)
            return {tags[static_cast<std::size_t>(kind)]};
        if (const auto* special = std::get_if<semantic::SpecialType>(&assembler.requireType(type));
            special && *special == semantic::SpecialType::Null)
            return {VerificationTypeTag::Null};
        return objectFrameType(assembler.getClassName(type));
    }

    void InstAssembler::setStackType(ValueKind kind, FrameValue type)
    {
        operandStack.at(stackDepth - slotWidth(kind)) = type;
    }

    void InstAssembler::initializeReceiver()
    {
        initializedLocals.at(0) = receiverType;
        for (auto& value : operandStack)
            if (value.tag == VerificationTypeTag::UninitializedThis)
                value = receiverType;
    }

    void InstAssembler::updateStack(Opcode opcode, uint16_t popped, uint16_t pushed)
    {
        if (popped > stackDepth)
            throw std::logic_error("JVM operand stack underflow");
        if (opcode >= Opcode::DUP && opcode <= Opcode::DUP2_X2)
        {
            // DUP instructions copy the one or two top slots below the remaining popped slots.
            const uint16_t width = pushed - popped;
            if (width > std::numeric_limits<uint16_t>::max() - stackDepth)
                throw std::length_error("Method exceeds JVM operand stack limit");
            const auto first = operandStack.end() - width;
            const std::vector<FrameValue> copy(first, operandStack.end());
            operandStack.insert(operandStack.end() - popped, copy.begin(), copy.end());
            stackDepth += width;
            maxStack = std::max(maxStack, stackDepth);
            return;
        }
        updateStack(popped, pushed);
        if (opcode == Opcode::ACONST_NULL)
            setStackType(ValueKind::Reference, {VerificationTypeTag::Null});
    }

    void InstAssembler::updateStack(uint16_t popped, uint16_t pushed)
    {
        if (popped > stackDepth)
        {
            throw std::logic_error("JVM operand stack underflow");
        }
        const uint32_t depth = static_cast<uint32_t>(stackDepth) - popped + pushed;
        if (depth > std::numeric_limits<uint16_t>::max())
        {
            throw std::length_error("Method exceeds JVM operand stack limit");
        }
        operandStack.resize(stackDepth - popped);
        operandStack.resize(depth);
        stackDepth = static_cast<uint16_t>(depth);
        maxStack = std::max(maxStack, stackDepth);
    }

    void InstAssembler::emitU2(Opcode opcode, uint16_t popped, uint16_t pushed, uint16_t operand)
    {
        emit(opcode, popped, pushed, static_cast<uint8_t>(operand >> 8), static_cast<uint8_t>(operand));
    }

    std::size_t InstAssembler::position() const noexcept
    {
        return hexGen.position();
    }

    const ByteArray& InstAssembler::bytes() const noexcept
    {
        return hexGen.bytes();
    }

    void InstAssembler::pushThis()
    {
        emit(Opcode::ALOAD_0, 0, 1);
        setStackType(ValueKind::Reference, initializedLocals.at(0));
    }

    const semantic::TypeSymbol& InstAssembler::memberOwner(const symbolic::Symbol& member,
        semantic::TypeId qualifyingType) const
    {
        const auto& declaring = assembler.requireSymbol(member.owner);
        const auto& owner = std::get<semantic::TypeSymbol>(declaring.data);
        if (qualifyingType != semantic::TypeId::Invalid && !jcutils::contains(declaring.modifiers, FlagType::Public)
            && !jcutils::contains(member.modifiers, FlagType::Private))
        {
            const auto erased = assembler.eraseTypeVariable(qualifyingType);
            const auto* qualifier = erased ? std::get_if<semantic::DeclaredType>(&assembler.requireType(*erased)) : nullptr;
            if (qualifier)
            {
                const auto& candidate = assembler.requireTypeSymbol(qualifier->declaration);
                if (assembler.isAssignableClass(BCAssembler::internalClassName(candidate), BCAssembler::internalClassName(owner)))
                    return candidate;
            }
        }
        return owner;
    }

    void InstAssembler::pushInt(jint value)
    {
        if (value >= -1 && value <= 5)
        {
            emit(static_cast<Opcode>(static_cast<uint8_t>(Opcode::ICONST_0) + value), 0, 1);
        }
        else if (std::in_range<int8_t>(value))
        {
            emit(Opcode::BIPUSH, 0, 1, static_cast<uint8_t>(value));
        }
        else if (std::in_range<int16_t>(value))
        {
            emitU2(Opcode::SIPUSH, 0, 1, static_cast<uint16_t>(value));
        }
        else
        {
            const auto index = generator.addInteger(value);
            if (std::in_range<uint8_t>(index))
                emit(Opcode::LDC, 0, 1, static_cast<uint8_t>(index));
            else
                emitU2(Opcode::LDC_W, 0, 1, index);
        }
        setStackType(ValueKind::Int, {VerificationTypeTag::Integer});
    }

    uint16_t InstAssembler::pushArguments(std::span<const uptr<symbolic::Expr>> arguments, const semantic::ExecutableSymbol& executable,
        uint16_t consumed)
    {
        std::size_t parameter = 0;
        const auto push = [&](const symbolic::Expr& argument, semantic::TypeId formal)
        {
            const auto width = slotWidth(valueKind(formal));
            if (width > std::numeric_limits<uint16_t>::max() - consumed)
                throw std::length_error("Method invocation exceeds JVM argument slot limit");
            const auto depth = stackDepth;
            pushOrProcessExpr(argument);
            if (stackDepth != depth + width)
                throw std::logic_error("Argument did not produce the expected operand stack slots");
            if (valueKind(formal) == ValueKind::Reference)
                coerceReference(assembler.getClassName(formal));
            consumed += width;
        };

        bool hasEnclosingParameter = executable.externalEnclosingParameter != semantic::TypeId::Invalid;
        for (const auto& argument : arguments)
        {
            if (hasEnclosingParameter)
            {
                push(*argument, executable.externalEnclosingParameter);
                hasEnclosingParameter = false;
                continue;
            }
            if (parameter == executable.parameters.size())
                throw std::logic_error("Too many arguments in symbolic AST invocation");
            push(*argument, assembler.requireVariable(executable.parameters[parameter++]).type);
        }
        if (hasEnclosingParameter || parameter != executable.parameters.size())
            throw std::logic_error("Missing arguments in symbolic AST invocation");
        return consumed;
    }


    void InstAssembler::emitFieldAccessor(const symbolic::Symbol& accessor, uint16_t popped, uint16_t pushed)
    {
        const auto& method = std::get<semantic::ExecutableSymbol>(accessor.data);
        const auto& owner = assembler.requireTypeSymbol(accessor.owner);
        const bool isInterface = owner.kind == semantic::TypeDeclarationKind::Interface
            || owner.kind == semantic::TypeDeclarationKind::Annotation;
        const uint16_t methodRef = generator.addMethodRef(
            BCAssembler::internalClassName(owner), accessor.name, assembler.getDescriptor(method), isInterface);
        emitU2(Opcode::INVOKESTATIC, popped, pushed, methodRef);
    }

    void InstAssembler::emitPrimitiveConversion(PrimitiveType fromType, PrimitiveType toType)
    {
        if (fromType == toType)
        {
            return;
        }

        if (fromType == PrimitiveType::Boolean || toType == PrimitiveType::Boolean)
        {
            throw std::logic_error("Cannot convert between boolean and a numeric primitive");
        }

        const auto fromKind = valueKind(fromType);
        const auto toKind = valueKind(toType);
        if (fromKind != toKind)
        {
            Opcode opcode;
            switch (fromKind)
            {
                case ValueKind::Int:
                    if (toKind == ValueKind::Long)
                        opcode = Opcode::I2L;
                    else if (toKind == ValueKind::Float)
                        opcode = Opcode::I2F;
                    else
                        opcode = Opcode::I2D;
                    break;
                case ValueKind::Long:
                    if (toKind == ValueKind::Int)
                        opcode = Opcode::L2I;
                    else if (toKind == ValueKind::Float)
                        opcode = Opcode::L2F;
                    else
                        opcode = Opcode::L2D;
                    break;
                case ValueKind::Float:
                    if (toKind == ValueKind::Int)
                        opcode = Opcode::F2I;
                    else if (toKind == ValueKind::Long)
                        opcode = Opcode::F2L;
                    else
                        opcode = Opcode::F2D;
                    break;
                case ValueKind::Double:
                    if (toKind == ValueKind::Int)
                        opcode = Opcode::D2I;
                    else if (toKind == ValueKind::Long)
                        opcode = Opcode::D2L;
                    else
                        opcode = Opcode::D2F;
                    break;
                default: return;
            }
            emit(opcode, slotWidth(fromKind), slotWidth(toKind));
        }

        // A JVM int slot also holds byte, short and char. Narrow it after converting to int.
        switch (toType)
        {
            case PrimitiveType::Byte:
                return emit(Opcode::I2B, 1, 1);
            case PrimitiveType::Char:
                return emit(Opcode::I2C, 1, 1);
            case PrimitiveType::Short:
                if (fromType != PrimitiveType::Byte)
                    emit(Opcode::I2S, 1, 1);
                return;
            default: return;
        }
    }

    void InstAssembler::emitBox(PrimitiveType type, ustr_view className)
    {
        const ustr descriptor = u"(" + ustr(1, primitiveDescriptorCode(type)) + u")L" + ustr(className) + u";";
        const uint16_t methodRef = generator.addMethodRef(className, u"valueOf", descriptor);
        emitU2(Opcode::INVOKESTATIC, slotWidth(valueKind(type)), 1, methodRef);
    }

    void InstAssembler::emitUnbox(PrimitiveType type, ustr_view className)
    {
        const ustr descriptor = u"()" + ustr(1, primitiveDescriptorCode(type));
        const auto methodName = std::string(keywordFromPrimitiveType(type).getString()) + "Value";
        const uint16_t methodRef = generator.addMethodRef(
            className, EncodingTool::utf8ToUtf16(methodName), descriptor);
        emitU2(Opcode::INVOKEVIRTUAL, 1, slotWidth(valueKind(type)), methodRef);
    }

    void InstAssembler::emitCheckCast(ustr_view className)
    {
        emitU2(Opcode::CHECKCAST, 1, 1, generator.addClass(className));
        setStackType(ValueKind::Reference, objectFrameType(className));
    }

    void InstAssembler::coerceReference(ustr_view className)
    {
        const auto value = operandStack.back();
        if (value.tag == VerificationTypeTag::Object)
        {
            const auto runtimeClass = generator.getClassFile().classNameAt(value.operand).value();
            if (!assembler.isAssignableClass(runtimeClass, className))
                emitCheckCast(className);
        }
    }

    InstAssembler::LabelId InstAssembler::makeLabel()
    {
        const LabelId id{labels.size()};
        labels.emplace_back();
        return id;
    }

    void InstAssembler::mergeLabel(Label& label, uint16_t depth)
    {
        if (!label.incomingDepth)
        {
            label.incomingDepth = depth;
            label.locals = initializedLocals;
            label.stack.assign(operandStack.begin(), operandStack.begin() + depth);
            return;
        }
        if (*label.incomingDepth != depth)
            throw std::logic_error("Different operand stack depths at bytecode label");
        if (!std::equal(label.stack.begin(), label.stack.end(), operandStack.begin()))
            throw std::logic_error("Different operand stack types at bytecode label");

        // A local is usable at the join only when initialized on every incoming path.
        for (std::size_t slot = 0; slot < label.locals.size(); ++slot)
        {
            const auto incoming = slot < initializedLocals.size() ? initializedLocals[slot] : FrameValue{};
            if (label.locals[slot].tag != VerificationTypeTag::Top && label.locals[slot] != incoming)
            {
                if (label.pc)
                {
                    requireVerifiableConstantEdges();
                    throw std::logic_error("Backward branch changes the bound label's local state");
                }
                label.locals[slot] = {};
            }
        }
    }

    void InstAssembler::bindLabel(LabelId id)
    {
        auto& label = labels.at(id.index);
        if (label.pc)
            throw std::logic_error("Bytecode label already bound");
        if (reachable)
            mergeLabel(label, stackDepth);
        if (label.incomingDepth)
        {
            stackDepth = *label.incomingDepth;
            initializedLocals = label.locals;
            operandStack = label.stack;
            reachable = true;
        }
        label.pc = position();
        updateLocalAnnotationRanges();
    }

    void InstAssembler::markUnreachable() noexcept
    {
        reachable = false;
    }

    void InstAssembler::collectTypeArguments(TypeAnnotationKind kind, std::size_t pc,
        std::span<const uptr<symbolic::TypeNode>> arguments)
    {
        for (std::size_t i = 0; i < arguments.size(); ++i)
            assembler.collectTypeAnnotations(codeTypeAnnotations,
                {kind, static_cast<uint16_t>(pc), static_cast<uint8_t>(i)}, arguments[i].get());
    }

    void InstAssembler::trackLocalAnnotations(const symbolic::VariableDecl& declaration,
        const symbolic::VariableDeclarator& declarator)
    {
        const auto id = declarator.symbol->id;
        const auto kind = assembler.requireVariable(id).kind == semantic::VariableKind::Resource
            ? TypeAnnotationKind::Resource : TypeAnnotationKind::Local;
        AnnotatedLocal tracked{.slot = local(id).slot};
        assembler.collectTypeAnnotations(tracked.annotations, {kind}, declaration.declaredType.get(),
            declarator.dimensions, declaration.modifiers);
        if (!tracked.annotations.empty())
            annotatedLocals.push_back(smove(tracked));
    }

    void InstAssembler::closeLocalAnnotationRange(AnnotatedLocal& local)
    {
        if (local.start && *local.start < position())
        {
            if (!std::in_range<uint16_t>(position()))
                throw std::length_error("Type annotation local range exceeds the JVM limit");
            local.ranges.push_back({static_cast<uint16_t>(*local.start),
                static_cast<uint16_t>(position() - *local.start), local.slot});
        }
        local.start.reset();
    }

    void InstAssembler::updateLocalAnnotationRanges()
    {
        for (auto& local : annotatedLocals)
        {
            if (reachable && local.slot < initializedLocals.size()
                && initializedLocals[local.slot].tag != VerificationTypeTag::Top)
            {
                if (!local.start)
                    local.start = position();
            }
            else if (local.start)
                closeLocalAnnotationRange(local);
        }
    }

    void InstAssembler::finishLocalAnnotationScope(std::size_t start)
    {
        for (std::size_t i = start; i < annotatedLocals.size(); ++i)
        {
            auto& local = annotatedLocals[i];
            closeLocalAnnotationRange(local);
            if (local.ranges.empty())
                continue;
            for (auto& annotation : local.annotations)
            {
                annotation.target.ranges = local.ranges;
                codeTypeAnnotations.push_back(smove(annotation));
            }
        }
        annotatedLocals.resize(start);
    }

    void InstAssembler::emitJump(LabelId target)
    {
        if (!reachable)
            throw std::logic_error("Jump emitted from unreachable bytecode");
        auto& label = labels.at(target.index);
        if (label.pc && !label.incomingDepth)
            throw std::logic_error("Backward jump enters a block without an emitted entry frame");
        mergeLabel(label, stackDepth);
        jumpFixups.push_back({position(), target, true, position() + 1});
        emit(Opcode::GOTO_W, 0, 0, uint8_t{0}, uint8_t{0}, uint8_t{0}, uint8_t{0});
        markUnreachable();
    }

    void InstAssembler::emitBranch(Opcode opcode, LabelId target)
    {
        if (!reachable)
            throw std::logic_error("Branch emitted from unreachable bytecode");
        Opcode inverse;
        switch (opcode)
        {
            case Opcode::IFEQ: inverse = Opcode::IFNE; break;
            case Opcode::IFNE: inverse = Opcode::IFEQ; break;
            case Opcode::IFLT: inverse = Opcode::IFGE; break;
            case Opcode::IFGE: inverse = Opcode::IFLT; break;
            case Opcode::IFGT: inverse = Opcode::IFLE; break;
            case Opcode::IFLE: inverse = Opcode::IFGT; break;
            case Opcode::IFNULL: inverse = Opcode::IFNONNULL; break;
            case Opcode::IFNONNULL: inverse = Opcode::IFNULL; break;
            case Opcode::IF_ICMPEQ: inverse = Opcode::IF_ICMPNE; break;
            case Opcode::IF_ICMPNE: inverse = Opcode::IF_ICMPEQ; break;
            case Opcode::IF_ICMPLT: inverse = Opcode::IF_ICMPGE; break;
            case Opcode::IF_ICMPGE: inverse = Opcode::IF_ICMPLT; break;
            case Opcode::IF_ICMPGT: inverse = Opcode::IF_ICMPLE; break;
            case Opcode::IF_ICMPLE: inverse = Opcode::IF_ICMPGT; break;
            case Opcode::IF_ACMPEQ: inverse = Opcode::IF_ACMPNE; break;
            case Opcode::IF_ACMPNE: inverse = Opcode::IF_ACMPEQ; break;
            default:
                throw std::invalid_argument("Expected a conditional JVM branch opcode");
        }
        const uint16_t popped = opcode >= Opcode::IF_ICMPEQ && opcode <= Opcode::IF_ACMPNE ? 2 : 1;
        const auto pc = position();
        emitU2(wideBranches ? inverse : opcode, popped, 0, 0);
        if (!wideBranches)
        {
            mergeLabel(labels.at(target.index), stackDepth);
            jumpFixups.push_back({pc, target, false, pc + 1});
            return;
        }
        const auto fallthrough = makeLabel();
        mergeLabel(labels.at(fallthrough.index), stackDepth);
        jumpFixups.push_back({pc, fallthrough, false, pc + 1});
        emitJump(target);
        bindLabel(fallthrough);
    }

    void InstAssembler::branchIfTrue(const symbolic::Expr& expr, LabelId target)
    {
        branchCondition(expr, target, true);
    }

    void InstAssembler::branchIfFalse(const symbolic::Expr& expr, LabelId target)
    {
        branchCondition(expr, target, false);
    }

    void InstAssembler::branchCondition(const symbolic::Expr& expr, LabelId target, bool whenTrue)
    {
        if (!reachable)
            return;
        const auto& value = BCAssembler::unparenthesized(expr);
        const auto* constant = value.constantValue ? std::get_if<jboolean>(&*value.constantValue) : nullptr;
        if (!constant)
            return branchConditionValue(value, target, whenTrue);

        const bool taken = *constant == whenTrue;
        if (optimize(JavacOptimization::ControlFlow))
        {
            if (taken)
                emitJump(target);
            return;
        }
        if (!guardConstantEdges)
        {
            emittedConstantEdge = true;
            return branchConditionValue(value, target, whenTrue);
        }

        // Evaluation stays in the bytecode. A verifier-only edge must not join a path
        // where Java permits a different local state or requires abrupt completion.
        if (taken)
        {
            branchConditionValue(value, target, whenTrue);
            rejectImpossibleBranch();
        }
        else
        {
            const auto impossible = makeLabel();
            const auto next = makeLabel();
            branchConditionValue(value, impossible, whenTrue);
            if (reachable)
                emitJump(next);
            bindLabel(impossible);
            rejectImpossibleBranch();
            bindLabel(next);
        }
    }

    void InstAssembler::rejectImpossibleBranch()
    {
        if (!reachable)
            return;
        emit(Opcode::ACONST_NULL, 0, 1);
        emit(Opcode::ATHROW, 1);
        markUnreachable();
    }

    void InstAssembler::branchConditionValue(const symbolic::Expr& value, LabelId target, bool whenTrue)
    {
        if (const auto* test = dynamic_cast<const symbolic::InstanceOfExpr*>(&value); test && test->pattern)
        {
            // Branch directly so stack-map frames retain bindings only on the successful edge.
            const auto saved = reserveLocal(ValueKind::Reference);
            pushOrProcessExpr(*test->value);
            emitLocalAccess(saved, true);
            const auto failure = whenTrue ? makeLabel() : target;
            matchPattern(*test->pattern, saved, test->value->type, failure);
            if (whenTrue)
            {
                emitJump(target);
                bindLabel(failure);
            }
            return;
        }
        if (const auto* compare = dynamic_cast<const symbolic::CompareExpr*>(&value))
            return branchCompare(*compare, target, whenTrue);
        if (const auto* logical = dynamic_cast<const symbolic::LogicalExpr*>(&value))
        {
            if ((logical->op == ast::LogicalOp::Or) == whenTrue)
            {
                branchCondition(*logical->left, target, whenTrue);
                return branchCondition(*logical->right, target, whenTrue);
            }
            const auto skip = makeLabel();
            branchCondition(*logical->left, skip, !whenTrue);
            branchCondition(*logical->right, target, whenTrue);
            return bindLabel(skip);
        }
        if (const auto* conditional = dynamic_cast<const symbolic::ConditionalExpr*>(&value))
        {
            const auto onFalse = makeLabel();
            const auto done = makeLabel();
            branchIfFalse(*conditional->condition, onFalse);
            branchCondition(*conditional->whenTrue, target, whenTrue);
            if (reachable)
                emitJump(done);
            bindLabel(onFalse);
            branchCondition(*conditional->whenFalse, target, whenTrue);
            return bindLabel(done);
        }
        if (const auto* unary = dynamic_cast<const symbolic::UnaryExpr*>(&value);
            unary && unary->op == ast::UnaryOp::Not)
            return branchCondition(*unary->operand, target, !whenTrue);
        pushOrProcessExpr(value);
        emitBranch(whenTrue ? Opcode::IFNE : Opcode::IFEQ, target);
    }

    void InstAssembler::matchPattern(const symbolic::Pattern& pattern, Local value, semantic::TypeId source,
        LabelId failure, bool component)
    {
        const auto* binding = dynamic_cast<const symbolic::TypePattern*>(&pattern);
        const auto* record = dynamic_cast<const symbolic::RecordPattern*>(&pattern);
        if (!binding && !record)
            return;
        const auto type = binding ? binding->declaredType->type : record->declaredType->type;
        const bool reference = value.kind == ValueKind::Reference;
        const bool test = reference && (!component || record || !assembler.isAssignableClass(
            assembler.getClassName(source), assembler.getClassName(type)));
        if (test)
        {
            emitLocalAccess(value, false);
            emitU2(Opcode::INSTANCEOF, 1, 1, generator.addClass(assembler.getClassName(type)));
            emitBranch(Opcode::IFEQ, failure);
        }
        if (binding)
        {
            if (binding->symbol)
            {
                allocateLocal(binding->symbol->id);
                emitLocalAccess(value, false);
                if (test)
                    emitCheckCast(assembler.getClassName(type));
                storeLocal(binding->symbol->id);
            }
            return;
        }
        const auto owner = assembler.getClassName(type);
        for (const auto& child : record->components)
        {
            const auto& accessor = *child->accessor;
            const auto& method = std::get<semantic::ExecutableSymbol>(accessor.data);
            const auto kind = valueKind(method.returnType);
            emitLocalAccess(value, false);
            emitCheckCast(owner);
            emitU2(Opcode::INVOKEVIRTUAL, 1, slotWidth(kind),
                generator.addMethodRef(owner, accessor.name, assembler.getDescriptor(method)));
            setStackType(kind, frameType(method.returnType));
            const auto part = reserveLocal(kind);
            emitLocalAccess(part, true);
            matchPattern(*child, part, method.returnType, failure, true);
        }
    }

    void InstAssembler::emitSwitch(const symbolic::SwitchBody& body, const std::vector<LabelId>& cases, LabelId fallback)
    {
        // Reference switches evaluate the selector once. Test patterns and guards in
        // source order, leaving the successful bindings live at each case entry.
        if (valueKind(body.selectorExpr->type) == ValueKind::Reference)
        {
            const auto selector = reserveLocal(ValueKind::Reference);
            pushOrProcessExpr(*body.selectorExpr);
            emitLocalAccess(selector, true);
            opt<LabelId> onNull;
            for (size_t i = 0; i < cases.size(); ++i)
                for (const auto& label : body.cases[i]->labels)
                {
                    if (label->hasDefault)
                        fallback = cases[i];
                    for (const auto& key : label->caseExprs)
                        if (dynamic_cast<const symbolic::NullExpr*>(key.get()))
                            onNull = cases[i];
                }
            emitLocalAccess(selector, false);
            if (onNull)
                emitBranch(Opcode::IFNULL, *onNull);
            else
            {
                emitU2(Opcode::INVOKEVIRTUAL, 1, 1, generator.addMethodRef(
                    u"java/lang/Object", u"getClass", u"()Ljava/lang/Class;"));
                emit(Opcode::POP, 1);
            }
            for (size_t i = 0; i < cases.size(); ++i)
                for (const auto& label : body.cases[i]->labels)
                {
                    for (const auto& key : label->caseExprs)
                    {
                        if (dynamic_cast<const symbolic::NullExpr*>(key.get()))
                            continue;
                        emitLocalAccess(selector, false);
                        pushOrProcessExpr(*key);
                        if (valueKind(key->type) != ValueKind::Reference)
                        {
                            const auto primitive = std::get<PrimitiveType>(assembler.requireType(key->type));
                            auto name = ustr(boxedPrimitiveName(primitive));
                            std::ranges::replace(name, u'.', u'/');
                            emitBox(primitive, name);
                        }
                        emitU2(Opcode::INVOKEVIRTUAL, 2, 1,
                            generator.addMethodRef(u"java/lang/Object", u"equals", u"(Ljava/lang/Object;)Z"));
                        emitBranch(Opcode::IFNE, cases[i]);
                    }
                    for (const auto& pattern : label->patterns)
                    {
                        const auto next = makeLabel();
                        matchPattern(*pattern, selector, body.selectorExpr->type, next);
                        if (label->guardExpr)
                            branchIfFalse(*label->guardExpr, next);
                        if (reachable)
                            emitJump(cases[i]);
                        bindLabel(next);
                    }
                }
            emitJump(fallback);
            return;
        }
        std::map<jint, LabelId> keys;
        for (std::size_t i = 0; i < cases.size(); ++i)
        {
            for (const auto& label : body.cases[i]->labels)
            {
                if (!label->patterns.empty() || label->guardExpr)
                    throw std::logic_error("Switch patterns must be lowered before bytecode generation");
                if (label->hasDefault)
                    fallback = cases[i];
                for (const auto& expression : label->caseExprs)
                {
                    if (!expression->constantValue)
                        throw std::logic_error("Switch case does not have a constant key");
                    const auto key = std::visit([](const auto& value) -> jint
                    {
                        using T = std::decay_t<decltype(value)>;
                        if constexpr (std::is_integral_v<T> && sizeof(T) <= sizeof(jint))
                            return static_cast<jint>(value);
                        throw std::logic_error("Switch key must be an integer after lowering");
                    }, *expression->constantValue);
                    if (!keys.try_emplace(key, cases[i]).second)
                        throw std::logic_error("Duplicate switch key after lowering");
                }
            }
        }
        pushOrProcessExpr(*body.selectorExpr);
        updateStack(1, 0);
        const auto pc = position();
        hexGen.writeU1(static_cast<uint8_t>(Opcode::LOOKUPSWITCH));
        while (position() % 4)
            hexGen.writeU1(0);
        const auto offset = [&](LabelId target)
        {
            mergeLabel(labels.at(target.index), stackDepth);
            jumpFixups.push_back({pc, target, true, position()});
            hexGen.writeU4(0);
        };
        offset(fallback);
        hexGen.writeU4(static_cast<uint32_t>(keys.size()));
        for (const auto& [key, label] : keys)
        {
            hexGen.writeU4(static_cast<uint32_t>(key));
            offset(label);
        }
        markUnreachable();
    }

    void InstAssembler::emitExceptionHandler(std::size_t start, std::size_t end,
        const std::vector<FrameValue>& locals, FrameValue stack, std::span<const uint16_t> catchTypes)
    {
        const auto handler = makeLabel();
        auto& label = labels.at(handler.index);
        label.incomingDepth = 1;
        label.locals = locals;
        label.stack = {stack};
        maxStack = std::max<uint16_t>(maxStack, 1);
        handlerLabels.push_back(handler);
        bindLabel(handler);
        if (!std::in_range<uint16_t>(start) || !std::in_range<uint16_t>(end) || !std::in_range<uint16_t>(position()))
            throw std::length_error("Exception handler offset exceeds the JVM limit");
        for (const auto type : catchTypes)
            exceptionTables.push_back({static_cast<uint16_t>(start), static_cast<uint16_t>(end),
                static_cast<uint16_t>(position()), type});
    }


    void InstAssembler::branchCompare(const symbolic::CompareExpr& expr, LabelId target, bool whenTrue)
    {
        const auto op = static_cast<std::size_t>(expr.op);
        constexpr Opcode intBranches[][2] = {
            {Opcode::IF_ICMPNE, Opcode::IF_ICMPEQ}, {Opcode::IF_ICMPEQ, Opcode::IF_ICMPNE},
            {Opcode::IF_ICMPGE, Opcode::IF_ICMPLT}, {Opcode::IF_ICMPGT, Opcode::IF_ICMPLE},
            {Opcode::IF_ICMPLE, Opcode::IF_ICMPGT}, {Opcode::IF_ICMPLT, Opcode::IF_ICMPGE},
        };
        constexpr Opcode resultBranches[][2] = {
            {Opcode::IFNE, Opcode::IFEQ}, {Opcode::IFEQ, Opcode::IFNE},
            {Opcode::IFGE, Opcode::IFLT}, {Opcode::IFGT, Opcode::IFLE},
            {Opcode::IFLE, Opcode::IFGT}, {Opcode::IFLT, Opcode::IFGE},
        };
        const auto kind = valueKind(expr.left->type);
        pushOrProcessExpr(*expr.left);
        pushOrProcessExpr(*expr.right);
        if (kind == ValueKind::Int)
            return emitBranch(intBranches[op][whenTrue], target);
        if (kind == ValueKind::Reference)
        {
            if (expr.op != ast::CompareOp::Equal && expr.op != ast::CompareOp::NotEqual)
                throw std::logic_error("Unsupported reference comparison");
            const bool jumpOnEqual = (expr.op == ast::CompareOp::Equal) == whenTrue;
            return emitBranch(jumpOnEqual ? Opcode::IF_ACMPEQ : Opcode::IF_ACMPNE, target);
        }

        // Pick a NaN result that makes ordering comparisons false.
        const bool nanIsGreater = expr.op == ast::CompareOp::Less || expr.op == ast::CompareOp::LessEqual;
        if (kind == ValueKind::Long)
            emit(Opcode::LCMP, 4, 1);
        else if (kind == ValueKind::Float)
            emit(nanIsGreater ? Opcode::FCMPG : Opcode::FCMPL, 2, 1);
        else
            emit(nanIsGreater ? Opcode::DCMPG : Opcode::DCMPL, 4, 1);
        emitBranch(resultBranches[op][whenTrue], target);
    }

    void InstAssembler::finishJumps()
    {
        std::map<std::size_t, Label> targets;
        const auto addTarget = [&](LabelId id)
        {
            const auto& label = labels.at(id.index);
            const auto target = label.pc;
            if (!target || *target >= position())
                throw std::logic_error("Branch target must identify an instruction");
            const auto [entry, inserted] = targets.try_emplace(*target, label);
            if (!inserted)
            {
                // Adjacent labels can share the same instruction and therefore one verifier frame.
                auto& merged = entry->second;
                if (merged.stack != label.stack)
                    throw std::logic_error("Different operand stacks at the same bytecode offset");
                for (std::size_t slot = 0; slot < merged.locals.size(); ++slot)
                    if (slot >= label.locals.size() || merged.locals[slot] != label.locals[slot])
                        merged.locals[slot] = {};
            }
            return *target;
        };
        for (const auto id : handlerLabels)
            addTarget(id);
        for (const auto& fixup : jumpFixups)
        {
            const auto target = addTarget(fixup.target);
            // The displacement is relative to the opcode, including for backward branches.
            const auto delta = static_cast<int64_t>(target) - static_cast<int64_t>(fixup.opcodePc);
            if (fixup.wide)
            {
                if (!std::in_range<int32_t>(delta))
                    throw std::length_error("Wide branch offset exceeds the JVM limit");
                hexGen.writeU4At(fixup.operandPc, static_cast<uint32_t>(delta));
            }
            else
            {
                if (!std::in_range<int16_t>(delta))
                    throw WideBranchRequired{};
                hexGen.writeU2At(fixup.operandPc, static_cast<uint16_t>(delta));
            }
        }
        jumpFixups.clear();
        if (targets.empty())
            return;

        // Frame spans borrow from this storage until the attribute is serialized.
        std::vector<std::vector<VerificationTypeInfo>> frameLocals;
        std::vector<std::vector<VerificationTypeInfo>> frameStacks;
        std::vector<StackMapFullFrame> frames;
        const auto convert = [](const std::vector<FrameValue>& slots, bool stack)
        {
            std::vector<VerificationTypeInfo> entries;
            for (std::size_t slot = 0; slot < slots.size(); ++slot)
            {
                const auto value = slots[slot];
                if (stack && value.tag == VerificationTypeTag::Top)
                    throw std::logic_error("Missing operand stack type at a branch");
                entries.push_back({value.tag, value.operand});
                if (value.tag == VerificationTypeTag::Long || value.tag == VerificationTypeTag::Double)
                    ++slot;
            }
            if (!stack)
                while (!entries.empty() && entries.back().tag == VerificationTypeTag::Top)
                    entries.pop_back();
            return entries;
        };
        std::size_t nextOffset = 0;
        for (const auto& [pc, label] : targets)
        {
            if (!std::in_range<uint16_t>(pc - nextOffset))
                throw std::length_error("Stack map offset exceeds the JVM limit");
            auto& locals = frameLocals.emplace_back(convert(label.locals, false));
            auto& stack = frameStacks.emplace_back(convert(label.stack, true));
            frames.push_back({static_cast<uint16_t>(pc - nextOffset), locals, stack});
            nextOffset = pc + 1;
        }
        attributes.push_back(generator.makeStackMapTableAttribute(frames));
    }

    void InstAssembler::recordLine(const symbolic::Node& node)
    {
        if (!assembler.debugInfo.contains(DebugInfo::Lines) || !node.range
            || !std::in_range<uint16_t>(position()) || !std::in_range<uint16_t>(node.range->begin.line))
            return;
        const auto pc = static_cast<uint16_t>(position());
        const auto line = static_cast<uint16_t>(node.range->begin.line);
        if (!lines.empty() && lines.back().startPc == pc)
            lines.back().lineNumber = line;
        else if (lines.empty() || lines.back().lineNumber != line)
            lines.push_back({pc, line});
    }

    void InstAssembler::recordDebugLocal(semantic::SymbolId symbol)
    {
        if (!assembler.debugInfo.contains(DebugInfo::Vars))
            return;
        activeDebugLocals.push_back(symbol);
        debugLocalStarts.push_back(position());
    }

    void InstAssembler::finishDebugScope(std::size_t start)
    {
        for (std::size_t i = start; i < activeDebugLocals.size(); ++i)
        {
            const auto pc = debugLocalStarts[i];
            if (pc == position() || !std::in_range<uint16_t>(position()))
                continue;
            const auto id = activeDebugLocals[i];
            const auto& symbol = assembler.requireSymbol(id);
            const auto type = assembler.requireVariable(id).type;
            const auto descriptor = assembler.getDescriptor(type);
            const auto signature = assembler.getSignature(type);
            const LocalVariableEntry entry{static_cast<uint16_t>(pc), static_cast<uint16_t>(position() - pc),
                generator.addUtf8(symbol.name), generator.addUtf8(descriptor), local(id).slot};
            debugLocals.push_back(entry);
            if (signature != descriptor)
            {
                auto generic = entry;
                generic.typeIndex = generator.addUtf8(signature);
                debugGenericLocals.push_back(generic);
            }
        }
        activeDebugLocals.resize(start);
        debugLocalStarts.resize(start);
    }

    void InstAssembler::finishDebugInfo(ustr_view receiverClass)
    {
        if (!lines.empty() && lines.back().startPc == position())
            lines.pop_back();
        if (!lines.empty())
            attributes.push_back(generator.makeLineNumberTableAttribute(lines));
        if (!assembler.debugInfo.contains(DebugInfo::Vars) || !std::in_range<uint16_t>(position()))
            return;
        finishDebugScope(0);
        if (!receiverClass.empty())
            debugLocals.push_back({0, static_cast<uint16_t>(position()), generator.addUtf8(u"this"),
                generator.addUtf8(u"L" + ustr(receiverClass) + u";"), 0});
        if (!debugLocals.empty())
            attributes.push_back(generator.makeLocalVariableTableAttribute(debugLocals));
        if (!debugGenericLocals.empty())
            attributes.push_back(generator.makeLocalVariableTableAttribute(debugGenericLocals, true));
    }
}
