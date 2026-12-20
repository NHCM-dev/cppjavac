#include "InstAssembler.h"

#include <algorithm>
#include <limits>
#include <utility>

#include "main/bytecode/assembler/BCAssembler.h"
#include "main/tool/EncodingTool.h"

namespace javac::bc
{
    InstAssembler::InstAssembler(BCAssembler& assembler, ClassFileGenerator& generator, bool isStatic)
        : assembler(assembler), generator(generator), maxLocals(isStatic ? 0 : 1)
    {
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
        {
            throw std::logic_error("Local variable already has a slot");
        }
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
        emitLocalAccess(local(symbol), true);
    }

    void InstAssembler::emitLocalAccess(const Local& variable, bool store)
    {
        const auto kind = static_cast<uint8_t>(variable.kind);
        // JVM load/store families both follow the Int, Long, Float, Double, Reference order.
        const auto base = static_cast<uint8_t>(store ? Opcode::ISTORE : Opcode::ILOAD);
        const auto compact = static_cast<uint8_t>(store ? Opcode::ISTORE_0 : Opcode::ILOAD_0);
        const auto opcode = static_cast<Opcode>(base + kind);
        const uint16_t width = slotWidth(variable.kind);
        const uint16_t popped = store ? width : 0;
        const uint16_t pushed = store ? 0 : width;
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
    }

    void InstAssembler::pushInt(jint value)
    {
        switch (value)
        {
            case -1:
                return emit(Opcode::ICONST_M1, 0, 1);
            case 0:
                return emit(Opcode::ICONST_0, 0, 1);
            case 1:
                return emit(Opcode::ICONST_1, 0, 1);
            case 2:
                return emit(Opcode::ICONST_2, 0, 1);
            case 3:
                return emit(Opcode::ICONST_3, 0, 1);
            case 4:
                return emit(Opcode::ICONST_4, 0, 1);
            case 5:
                return emit(Opcode::ICONST_5, 0, 1);
            default:
                if (value >= -128 && value <= 127)
                {
                    return emit(Opcode::BIPUSH, 0, 1, static_cast<uint8_t>(value));
                }
                if (value >= -32768 && value <= 32767)
                {
                    return emitU2(Opcode::SIPUSH, 0, 1, static_cast<uint16_t>(value));
                }
                uint16_t index = generator.addInteger(value);
                if (index > 255)
                {
                    return emitU2(Opcode::LDC_W, 0, 1, index);
                }
                return emit(Opcode::LDC, 0, 1, static_cast<uint8_t>(index));
        }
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
    }

    InstAssembler::LabelId InstAssembler::makeLabel()
    {
        const LabelId id{labels.size()};
        labels.emplace_back();
        return id;
    }

    void InstAssembler::bindLabel(LabelId id)
    {
        auto& label = labels.at(id.index);
        if (label.pc)
            throw std::logic_error("Bytecode label already bound");
        if (reachable && label.incomingDepth && *label.incomingDepth != stackDepth)
            throw std::logic_error("Different operand stack depths at bytecode label");
        if (reachable)
            label.incomingDepth = stackDepth;
        if (label.incomingDepth)
        {
            stackDepth = *label.incomingDepth;
            reachable = true;
        }
        label.pc = position();
    }

    void InstAssembler::markUnreachable() noexcept
    {
        reachable = false;
    }

    void InstAssembler::emitJump(LabelId target)
    {
        if (!reachable)
            throw std::logic_error("Jump emitted from unreachable bytecode");
        auto& label = labels.at(target.index);
        if ((label.pc && !label.incomingDepth) || (label.incomingDepth && *label.incomingDepth != stackDepth))
            throw std::logic_error("Invalid operand stack at jump target");
        label.incomingDepth = stackDepth;
        jumpFixups.push_back({position(), target, true});
        emit(Opcode::GOTO_W, 0, 0, uint8_t{0}, uint8_t{0}, uint8_t{0}, uint8_t{0});
        markUnreachable();
    }

    void InstAssembler::emitBranch(Opcode opcode, LabelId target)
    {
        if (!reachable)
            throw std::logic_error("Branch emitted from unreachable bytecode");
        uint16_t popped;
        switch (opcode)
        {
            case Opcode::IFEQ: case Opcode::IFNE: case Opcode::IFLT:
            case Opcode::IFGE: case Opcode::IFGT: case Opcode::IFLE:
            case Opcode::IFNULL: case Opcode::IFNONNULL:
                popped = 1;
                break;
            case Opcode::IF_ICMPEQ: case Opcode::IF_ICMPNE: case Opcode::IF_ICMPLT:
            case Opcode::IF_ICMPGE: case Opcode::IF_ICMPGT: case Opcode::IF_ICMPLE:
            case Opcode::IF_ACMPEQ: case Opcode::IF_ACMPNE:
                popped = 2;
                break;
            default:
                throw std::invalid_argument("Expected a conditional JVM branch opcode");
        }
        if (stackDepth < popped)
            throw std::logic_error("JVM operand stack underflow");
        const uint16_t depth = stackDepth - popped;
        auto& label = labels.at(target.index);
        if ((label.pc && !label.incomingDepth) || (label.incomingDepth && *label.incomingDepth != depth))
            throw std::logic_error("Invalid operand stack at branch target");
        label.incomingDepth = depth;
        jumpFixups.push_back({position(), target, false});
        emitU2(opcode, popped, 0, 0);
    }

    void InstAssembler::branchIfTrue(const symbolic::Expr& expr, LabelId target)
    {
        const auto& value = BCAssembler::unparenthesized(expr);
        if (const auto* logical = dynamic_cast<const symbolic::LogicalExpr*>(&value))
        {
            if (logical->op == ast::LogicalOp::Or)
            {
                branchIfTrue(*logical->left, target);
                return branchIfTrue(*logical->right, target);
            }
            const auto skip = makeLabel();
            branchIfFalse(*logical->left, skip);
            branchIfTrue(*logical->right, target);
            return bindLabel(skip);
        }
        if (const auto* unary = dynamic_cast<const symbolic::UnaryExpr*>(&value);
            unary && unary->op == ast::UnaryOp::Not)
            return branchIfFalse(*unary->operand, target);
        pushOrProcessExpr(value);
        emitBranch(Opcode::IFNE, target);
    }

    void InstAssembler::branchIfFalse(const symbolic::Expr& expr, LabelId target)
    {
        const auto& value = BCAssembler::unparenthesized(expr);
        if (const auto* logical = dynamic_cast<const symbolic::LogicalExpr*>(&value))
        {
            if (logical->op == ast::LogicalOp::And)
            {
                branchIfFalse(*logical->left, target);
                return branchIfFalse(*logical->right, target);
            }
            const auto skip = makeLabel();
            branchIfTrue(*logical->left, skip);
            branchIfFalse(*logical->right, target);
            return bindLabel(skip);
        }
        if (const auto* unary = dynamic_cast<const symbolic::UnaryExpr*>(&value);
            unary && unary->op == ast::UnaryOp::Not)
            return branchIfTrue(*unary->operand, target);
        pushOrProcessExpr(value);
        emitBranch(Opcode::IFEQ, target);
    }

    void InstAssembler::finishJumps()
    {
        for (const auto& fixup : jumpFixups)
        {
            const auto target = labels.at(fixup.target.index).pc;
            if (!target || *target >= position())
                throw std::logic_error("Branch target must identify an instruction");
            const auto delta = static_cast<int64_t>(*target) - static_cast<int64_t>(fixup.opcodePc);
            if (fixup.wide)
            {
                if (!std::in_range<int32_t>(delta))
                    throw std::length_error("Wide branch offset exceeds the JVM limit");
                hexGen.writeU4At(fixup.opcodePc + 1, static_cast<uint32_t>(delta));
            }
            else
            {
                if (!std::in_range<int16_t>(delta))
                    throw std::length_error("Conditional branch offset exceeds the JVM limit");
                hexGen.writeU2At(fixup.opcodePc + 1, static_cast<uint16_t>(delta));
            }
        }
        jumpFixups.clear();
    }
}
