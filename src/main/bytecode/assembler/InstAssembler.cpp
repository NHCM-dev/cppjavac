//
// Created by NHCM on 2026/12/14.
//

#include "InstAssembler.h"

#include "BCAssembler.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

#include "main/tool/EncodingTool.h"
#include "main/util/DataUtil.h"

namespace javac::bc
{
    namespace
    {
        struct ArrayInstructions
        {
            Opcode load;
            Opcode store;
            uint8_t primitiveCode; // NEWARRAY atype. Zero denotes a reference component.
        };

        ArrayInstructions arrayInstructions(const semantic::TypeRecord& component)
        {
            const auto* primitive = std::get_if<PrimitiveType>(&component);
            if (!primitive)
            {
                return {Opcode::AALOAD, Opcode::AASTORE, 0};
            }
            switch (*primitive)
            {
                case PrimitiveType::Boolean: return {
                    Opcode::BALOAD, Opcode::BASTORE,
                    static_cast<uint8_t>(AType::BOOLEAN)
                };
                case PrimitiveType::Char: return {
                    Opcode::CALOAD, Opcode::CASTORE,
                    static_cast<uint8_t>(AType::CHAR)
                };
                case PrimitiveType::Float: return {
                    Opcode::FALOAD, Opcode::FASTORE,
                    static_cast<uint8_t>(AType::FLOAT)
                };
                case PrimitiveType::Double: return {
                    Opcode::DALOAD, Opcode::DASTORE,
                    static_cast<uint8_t>(AType::DOUBLE)
                };
                case PrimitiveType::Byte: return {
                    Opcode::BALOAD, Opcode::BASTORE,
                    static_cast<uint8_t>(AType::BYTE)
                };
                case PrimitiveType::Short: return {
                    Opcode::SALOAD, Opcode::SASTORE,
                    static_cast<uint8_t>(AType::SHORT)
                };
                case PrimitiveType::Int: return {
                    Opcode::IALOAD, Opcode::IASTORE,
                    static_cast<uint8_t>(AType::INT)
                };
                case PrimitiveType::Long: return {
                    Opcode::LALOAD, Opcode::LASTORE,
                    static_cast<uint8_t>(AType::LONG)
                };
            }
            throw std::logic_error("Unsupported array component type");
        }
    }

    using symbolic::Dispatch;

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

    void InstAssembler::processVarDecl(const symbolic::VariableDecl& declaration)
    {
        for (const auto& declarator : declaration.declarators)
        {
            allocateLocal(declarator->symbol->id);
            if (declarator->initializer)
            {
                pushOrProcessExpr(*declarator->initializer);
                storeLocal(declarator->symbol->id);
            }
        }
    }

    void InstAssembler::processExprStatement(const symbolic::ExprStatement& statement)
    {
        const auto depth = stackDepth;
        pushOrProcessExpr(*statement.expression);
        if (stackDepth == depth + 1)
            emit(Opcode::POP, 1);
        else if (stackDepth == depth + 2)
            emit(Opcode::POP2, 2);
        else if (stackDepth != depth)
            throw std::logic_error("Unexpected expression statement stack effect");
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

    void InstAssembler::processConstructorCallStatement(const symbolic::ConstructorCallStatement& statement)
    {
        const auto& symbol = *BCAssembler::requireInvocation(statement).target;
        const auto& constructor = std::get<semantic::ExecutableSymbol>(symbol.data);
        const auto& owner = assembler.requireTypeSymbol(symbol.owner);
        if (statement.qualifier)
            throw std::logic_error("Qualified constructor invocation bytecode is not implemented");

        const uint16_t methodRef = generator.addMethodRef(
            BCAssembler::internalClassName(owner), INIT_METHOD, assembler.getDescriptor(constructor));
        pushThis();
        emitU2(Opcode::INVOKESPECIAL, pushArguments(statement.arguments, constructor, 1), 0, methodRef);
    }

    void InstAssembler::pushOrProcessExpr(const symbolic::Expr& expression)
    {
        const symbolic::Expr& value = BCAssembler::unparenthesized(expression);
        if (const auto* call = dynamic_cast<const symbolic::CallExpr*>(&value))
        {
            return pushOrProcessCallExpr(*call);
        }
        if (dynamic_cast<const symbolic::ThisExpr*>(&value))
        {
            return pushThis();
        }
        if (const auto* name = dynamic_cast<const symbolic::NameExpr*>(&value))
        {
            return pushNameGetExpr(*name);
        }
        if (const auto* memberAccess = dynamic_cast<const symbolic::MemberAccessExpr*>(&value))
        {
            return pushMemberGetExpr(*memberAccess);
        }
        if (dynamic_cast<const symbolic::NullExpr*>(&value))
        {
            return emit(Opcode::ACONST_NULL, 0, 1);
        }
        if (const auto* str = dynamic_cast<const symbolic::StringExpr*>(&value))
        {
            uint16_t index = generator.addString(str->value);
            if (index > 255)
            {
                return emitU2(Opcode::LDC_W, 0, 1, index);
            }
            return emit(Opcode::LDC, 0, 1, static_cast<uint8_t>(index));
        }
        if (const auto* conversion = dynamic_cast<const symbolic::ConversionExpr*>(&value))
        {
            return pushConversionExpr(*conversion);
        }
        if (const auto* cast = dynamic_cast<const symbolic::CastExpr*>(&value))
        {
            return pushCastExpr(*cast);
        }
        if (const auto* arithmetic = dynamic_cast<const symbolic::ArithmeticExpr*>(&value))
        {
            return pushArithmeticExpr(*arithmetic);
        }
        if (const auto* unary = dynamic_cast<const symbolic::UnaryExpr*>(&value))
        {
            return pushUnaryExpr(*unary);
        }
        if (const auto* bitwise = dynamic_cast<const symbolic::BitwiseExpr*>(&value))
        {
            return pushBitwiseExpr(*bitwise);
        }
        if (const auto* shift = dynamic_cast<const symbolic::ShiftExpr*>(&value))
        {
            return pushShiftExpr(*shift);
        }
        if (const auto* length = dynamic_cast<const symbolic::ArrayLength*>(&value))
        {
            return pushArrayLength(*length);
        }
        if (const auto* access = dynamic_cast<const symbolic::ArrayAccessExpr*>(&value))
        {
            return pushArrayGetExpr(*access);
        }
        if (const auto* array = dynamic_cast<const symbolic::NewArrayExpr*>(&value))
        {
            return pushNewArrayExpr(*array);
        }
        if (const auto* initializer = dynamic_cast<const symbolic::ArrayInitializerExpr*>(&value))
        {
            return pushArrayInitializerExpr(*initializer, initializer->type);
        }
        if (const auto* assign = dynamic_cast<const symbolic::AssignExpr*>(&value))
        {
            return processAssignExpr(*assign);
        }

        if (const auto* update = dynamic_cast<const symbolic::UpdateExpr*>(&value))
        {
            return processUpdateExpr(*update);
        }
        if (const auto* oldValue = dynamic_cast<const symbolic::UpdateValueExpr*>(&value))
        {
            const auto found = updateValues.find(oldValue->updateTarget);
            if (found == updateValues.end())
            {
                throw std::logic_error("Update value has no active assignment target");
            }
            return emitLocalAccess(found->second, false);
        }
        if (const auto* newExpr = dynamic_cast<const symbolic::NewExpr*>(&value))
        {
            return pushNewExpr(*newExpr);
        }
        if (const auto* classLit = dynamic_cast<const symbolic::ClassLiteralExpr*>(&value))
        {
            uint16_t classIndex = generator.addClass(assembler.getClassName(classLit->type));
            return emitU2(Opcode::LDC, 1, 1, classIndex);
        }
        if (const auto* instanceOf = dynamic_cast<const symbolic::InstanceOfExpr*>(&value))
        {
            pushOrProcessExpr(*instanceOf->value);
            uint16_t classIndex = generator.addClass(assembler.getClassName(instanceOf->type));
            return emitU2(Opcode::INSTANCEOF, 0, 1, classIndex);
        }

        pushNumber(value);
    }

    void InstAssembler::pushNewExpr(const symbolic::NewExpr& expression)
    {
        auto& symbol = *BCAssembler::requireInvocation(expression).target;
        auto& constructor = std::get<semantic::ExecutableSymbol>(symbol.data);
        auto& owner = assembler.requireTypeSymbol(symbol.owner);
        auto className = BCAssembler::internalClassName(owner);

        uint16_t classIndex = generator.addClass(className);
        emitU2(Opcode::NEW, 0, 1, classIndex);
        emit(Opcode::DUP, 1, 2);

        const uint16_t consumed = pushArguments(expression.arguments, constructor, 1);

        uint16_t methodRef = generator.addMethodRef(
            className,
            INIT_METHOD,
            assembler.getDescriptor(constructor));
        emitU2(Opcode::INVOKESPECIAL, consumed, 0, methodRef);
    }

    void InstAssembler::processAssignExpr(const symbolic::AssignExpr& expr)
    {
        if (expr.op != ast::AssignOp::Assign)
        {
            throw std::logic_error("Compound assignment must be lowered before bytecode generation");
        }

        const auto target = prepareAssignmentTarget(*expr.left);
        pushOrProcessExpr(*expr.right);
        writeAssignmentTarget(target, true);
    }

    void InstAssembler::processUpdateExpr(const symbolic::UpdateExpr& expr)
    {
        const auto target = prepareAssignmentTarget(*expr.target);
        if (target.addressSlots != 0)
        {
            // Keep the receiver or array/index pair below the copy consumed by the read.
            emit(target.addressSlots == 2 ? Opcode::DUP2 : Opcode::DUP,
                target.addressSlots, 2 * target.addressSlots);
        }
        readAssignmentTarget(target);

        // The lowered RHS may itself contain updates. Each old value has its own slot.
        const auto oldValue = reserveLocal(target.kind);
        emitLocalAccess(oldValue, true);
        if (!updateValues.emplace(expr.id, oldValue).second)
        {
            throw std::logic_error("Duplicate active update expression");
        }
        pushOrProcessExpr(*expr.value);
        updateValues.erase(expr.id);

        writeAssignmentTarget(target, !expr.returnOldValue);
        if (expr.returnOldValue)
        {
            emitLocalAccess(oldValue, false);
        }
    }

    InstAssembler::AssignmentTarget InstAssembler::prepareAssignmentTarget(const symbolic::Expr& expression)
    {
        const auto& target = BCAssembler::unparenthesized(expression);
        if (const auto* array = dynamic_cast<const symbolic::ArrayAccessExpr*>(&target))
        {
            const auto component = std::get<semantic::ArrayType>(assembler.requireType(array->arrayExpr->type)).component;
            const auto instructions = arrayInstructions(assembler.requireType(component));
            pushOrProcessExpr(*array->arrayExpr);
            pushOrProcessExpr(*array->indexExpr);
            return {.load = instructions.load, .store = instructions.store, .addressSlots = 2, .kind = valueKind(component)};
        }

        const auto* reference = dynamic_cast<const symbolic::ValueReferenceExpr*>(&target);
        if (!reference || !reference->reference)
        {
            throw std::logic_error("Unsupported assignment target in symbolic AST");
        }
        const auto& symbol = *reference->reference;
        const auto& variable = std::get<semantic::VariableSymbol>(symbol.data);
        const auto kind = valueKind(variable.type);
        const auto* member = dynamic_cast<const symbolic::MemberAccessExpr*>(&target);
        if (!member && variable.kind != semantic::VariableKind::Field
            && variable.kind != semantic::VariableKind::RecordComponent
            && variable.kind != semantic::VariableKind::EnumConstant)
        {
            return {.local = symbol.id, .kind = kind};
        }

        const bool isStatic = variable.kind == semantic::VariableKind::EnumConstant
            || jcutils::contains(symbol.modifiers, FlagType::Static);
        if (member)
        {
            const auto& receiver = BCAssembler::unparenthesized(*member->receiver);
            if (dynamic_cast<const symbolic::TypeReference*>(&receiver))
            {
                if (!isStatic)
                {
                    throw std::logic_error("Instance field assignment requires an object receiver");
                }
            }
            else
            {
                if (dynamic_cast<const symbolic::SuperExpr*>(&receiver))
                {
                    pushThis();
                }
                else
                {
                    pushOrProcessExpr(receiver);
                }
                if (isStatic)
                {
                    emit(Opcode::POP, 1, 0);
                }
            }
        }
        else if (!isStatic)
        {
            pushThis();
        }

        const auto& owner = assembler.requireTypeSymbol(symbol.owner);
        const uint16_t fieldRef = generator.addFieldRef(
            BCAssembler::internalClassName(owner), symbol.name, assembler.getDescriptor(variable.type));
        return {.load = isStatic ? Opcode::GETSTATIC : Opcode::GETFIELD,
            .store = isStatic ? Opcode::PUTSTATIC : Opcode::PUTFIELD, .fieldRef = fieldRef,
            .addressSlots = static_cast<uint16_t>(isStatic ? 0 : 1), .kind = kind,
            .readAccessor = reference->readAccessor, .writeAccessor = reference->writeAccessor};
    }

    void InstAssembler::readAssignmentTarget(const AssignmentTarget& target)
    {
        const auto width = slotWidth(target.kind);
        if (target.local != semantic::SymbolId::Invalid)
        {
            return loadLocal(target.local);
        }
        if (target.readAccessor)
        {
            return emitFieldAccessor(*target.readAccessor, target.addressSlots, width);
        }
        if (target.fieldRef)
        {
            return emitU2(target.load, target.addressSlots, width, target.fieldRef);
        }
        emit(target.load, target.addressSlots, width);
    }

    void InstAssembler::writeAssignmentTarget(const AssignmentTarget& target, bool keepResult)
    {
        const auto width = slotWidth(target.kind);
        const auto consumed = static_cast<uint16_t>(target.addressSlots + width);
        if (target.writeAccessor)
        {
            // The lowered setter returns the assigned value.
            emitFieldAccessor(*target.writeAccessor, consumed, width);
            if (!keepResult)
            {
                emit(width == 2 ? Opcode::POP2 : Opcode::POP, width);
            }
            return;
        }

        if (keepResult)
        {
            const Opcode duplicate[] = {Opcode::DUP, Opcode::DUP_X1, Opcode::DUP_X2};
            const Opcode duplicateWide[] = {Opcode::DUP2, Opcode::DUP2_X1, Opcode::DUP2_X2};
            emit((width == 2 ? duplicateWide : duplicate)[target.addressSlots], consumed, consumed + width);
        }
        if (target.local != semantic::SymbolId::Invalid)
        {
            return storeLocal(target.local);
        }
        if (target.fieldRef)
        {
            return emitU2(target.store, consumed, 0, target.fieldRef);
        }
        emit(target.store, consumed, 0);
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

    void InstAssembler::pushArrayLength(const symbolic::ArrayLength& expr)
    {
        pushOrProcessExpr(*expr.receiver);
        emit(Opcode::ARRAYLENGTH, 1, 1);
    }

    void InstAssembler::pushArrayGetExpr(const symbolic::ArrayAccessExpr& expr)
    {
        const auto component = std::get<semantic::ArrayType>(assembler.requireType(expr.arrayExpr->type)).component;
        const auto instructions = arrayInstructions(assembler.requireType(component));
        pushOrProcessExpr(*expr.arrayExpr);
        pushOrProcessExpr(*expr.indexExpr);
        emit(instructions.load, 2, slotWidth(valueKind(component)));
    }

    void InstAssembler::emitNewArray(semantic::TypeId component)
    {
        const auto instructions = arrayInstructions(assembler.requireType(component));
        if (instructions.primitiveCode)
        {
            return emit(Opcode::NEWARRAY, 1, 1, instructions.primitiveCode);
        }
        emitU2(Opcode::ANEWARRAY, 1, 1, generator.addClass(assembler.getClassName(component)));
    }

    void InstAssembler::pushNewArrayExpr(const symbolic::NewArrayExpr& expr)
    {
        if (expr.initializer)
        {
            return pushArrayInitializerExpr(*expr.initializer, expr.type);
        }

        std::size_t sized = 0;
        for (const auto& dimension : expr.dimensions)
        {
            if (!dimension->sizeExpr)
            {
                break;
            }
            ++sized;
        }
        if (sized == 0 || sized > std::numeric_limits<uint8_t>::max())
        {
            throw std::logic_error("Invalid number of sized array dimensions");
        }
        for (std::size_t i = 0; i < sized; ++i)
        {
            pushOrProcessExpr(*expr.dimensions[i]->sizeExpr);
        }

        if (sized == 1)
        {
            const auto component = std::get<semantic::ArrayType>(assembler.requireType(expr.type)).component;
            return emitNewArray(component);
        }

        const auto classIndex = generator.addClass(assembler.getClassName(expr.type));
        const auto count = static_cast<uint8_t>(sized);
        emit(Opcode::MULTIANEWARRAY, count, 1, static_cast<uint8_t>(classIndex >> 8),
            static_cast<uint8_t>(classIndex), count);
    }

    void InstAssembler::pushArrayInitializerExpr(const symbolic::ArrayInitializerExpr& expr, semantic::TypeId arrayType)
    {
        const auto component = std::get<semantic::ArrayType>(assembler.requireType(arrayType)).component;
        const auto instructions = arrayInstructions(assembler.requireType(component));
        const auto width = slotWidth(valueKind(component));
        if (expr.elements.size() > static_cast<std::size_t>(std::numeric_limits<jint>::max()))
        {
            throw std::length_error("Array initializer exceeds the JVM array length limit");
        }
        pushInt(static_cast<jint>(expr.elements.size()));
        emitNewArray(component);
        for (std::size_t i = 0; i < expr.elements.size(); ++i)
        {
            emit(Opcode::DUP, 1, 2);
            pushInt(static_cast<jint>(i));
            if (const auto* nested = dynamic_cast<const symbolic::ArrayInitializerExpr*>(expr.elements[i].get()))
            {
                pushArrayInitializerExpr(*nested, component);
            }
            else
            {
                pushOrProcessExpr(*expr.elements[i]);
            }
            emit(instructions.store, 2 + width, 0);
        }
    }

    void InstAssembler::pushArithmeticExpr(const symbolic::ArithmeticExpr& expr)
    {
        pushOrProcessExpr(*expr.left);
        pushOrProcessExpr(*expr.right);
        PrimitiveType type = std::get<PrimitiveType>(assembler.requireType(expr.left->type));

        bool isInt = type == PrimitiveType::Int
        || type == PrimitiveType::Byte
        || type == PrimitiveType::Char
        || type == PrimitiveType::Short;

        switch (expr.op)
        {
            case ast::ArithmeticOp::Add:
            {
                if (isInt) return emit(Opcode::IADD, 2, 1);
                switch (type)
                {
                    case PrimitiveType::Long:
                        return emit(Opcode::LADD, 4, 2);
                    case PrimitiveType::Float:
                        return emit(Opcode::FADD, 2, 1);
                    case PrimitiveType::Double:
                        return emit(Opcode::DADD, 4, 2);
                    default: {}
                }
                break;
            }
            case ast::ArithmeticOp::Minus:
            {
                if (isInt) return emit(Opcode::ISUB, 2, 1);
                switch (type)
                {
                    case PrimitiveType::Long:
                        return emit(Opcode::LSUB, 4, 2);
                    case PrimitiveType::Float:
                        return emit(Opcode::FSUB, 2, 1);
                    case PrimitiveType::Double:
                        return emit(Opcode::DSUB, 4, 2);
                    default: {}
                }
                break;
            }
            case ast::ArithmeticOp::Multiply:
            {
                if (isInt) return emit(Opcode::IMUL, 2, 1);
                switch (type)
                {
                    case PrimitiveType::Long:
                        return emit(Opcode::LMUL, 4, 2);
                    case PrimitiveType::Float:
                        return emit(Opcode::FMUL, 2, 1);
                    case PrimitiveType::Double:
                        return emit(Opcode::DMUL, 4, 2);
                    default: {}
                }
                break;
            }
            case ast::ArithmeticOp::Divide:
            {
                if (isInt) return emit(Opcode::IDIV, 2, 1);
                switch (type)
                {
                    case PrimitiveType::Long:
                        return emit(Opcode::LDIV, 4, 2);
                    case PrimitiveType::Float:
                        return emit(Opcode::FDIV, 2, 1);
                    case PrimitiveType::Double:
                        return emit(Opcode::DDIV, 4, 2);
                    default: {}
                }
                break;
            }
            case ast::ArithmeticOp::Modulo:
            {
                if (isInt) return emit(Opcode::IREM, 2, 1);
                switch (type)
                {
                    case PrimitiveType::Long:
                        return emit(Opcode::LREM, 4, 2);
                    case PrimitiveType::Float:
                        return emit(Opcode::FREM, 2, 1);
                    case PrimitiveType::Double:
                        return emit(Opcode::DREM, 4, 2);
                    default: {}
                }
                break;
            }
        }
    }

    void InstAssembler::pushUnaryExpr(const symbolic::UnaryExpr& expr)
    {
        const auto type = std::get<PrimitiveType>(assembler.requireType(expr.type));
        const auto kind = valueKind(type);
        const auto width = slotWidth(kind);
        pushOrProcessExpr(*expr.operand);
        switch (expr.op)
        {
            case ast::UnaryOp::Plus:
                return;
            case ast::UnaryOp::Minus:
            {
                // INEG, LNEG, FNEG and DNEG follow ValueKind order.
                const auto opcode = static_cast<Opcode>(static_cast<uint8_t>(Opcode::INEG) + static_cast<uint8_t>(kind));
                return emit(opcode, width, width);
            }
            case ast::UnaryOp::Not:
                emit(Opcode::ICONST_1, 0, 1);
                return emit(Opcode::IXOR, 2, 1);
            case ast::UnaryOp::Complement:
                if (kind == ValueKind::Long)
                {
                    emitU2(Opcode::LDC2_W, 0, 2, generator.addLong(-1));
                    return emit(Opcode::LXOR, 4, 2);
                }
                emit(Opcode::ICONST_M1, 0, 1);
                return emit(Opcode::IXOR, 2, 1);
        }
        throw std::logic_error("Unsupported unary operator");
    }

    void InstAssembler::pushBitwiseExpr(const symbolic::BitwiseExpr& expr)
    {
        const auto kind = valueKind(expr.type);
        if (kind != ValueKind::Int && kind != ValueKind::Long)
        {
            throw std::logic_error("Bitwise expression requires integer or boolean operands");
        }

        Opcode opcode;
        switch (expr.op)
        {
            case ast::BitwiseOp::And: opcode = kind == ValueKind::Long ? Opcode::LAND : Opcode::IAND; break;
            case ast::BitwiseOp::Or: opcode = kind == ValueKind::Long ? Opcode::LOR : Opcode::IOR; break;
            case ast::BitwiseOp::Xor: opcode = kind == ValueKind::Long ? Opcode::LXOR : Opcode::IXOR; break;
            default: throw std::logic_error("Unsupported bitwise operator");
        }

        const auto width = slotWidth(kind);
        pushOrProcessExpr(*expr.left);
        pushOrProcessExpr(*expr.right);
        emit(opcode, 2 * width, width);
    }

    void InstAssembler::pushShiftExpr(const symbolic::ShiftExpr& expr)
    {
        const auto kind = valueKind(expr.type);
        if ((kind != ValueKind::Int && kind != ValueKind::Long) || valueKind(expr.right->type) != ValueKind::Int)
        {
            throw std::logic_error("Shift expression requires an integer value and int distance");
        }

        Opcode opcode;
        switch (expr.op)
        {
            case ast::ShiftOp::Left: opcode = kind == ValueKind::Long ? Opcode::LSHL : Opcode::ISHL; break;
            case ast::ShiftOp::Right: opcode = kind == ValueKind::Long ? Opcode::LSHR : Opcode::ISHR; break;
            case ast::ShiftOp::UnsignedRight: opcode = kind == ValueKind::Long ? Opcode::LUSHR : Opcode::IUSHR; break;
            default: throw std::logic_error("Unsupported shift operator");
        }

        const auto width = slotWidth(kind);
        pushOrProcessExpr(*expr.left);
        pushOrProcessExpr(*expr.right);
        emit(opcode, width + 1, width);
    }

    void InstAssembler::pushNameGetExpr(const symbolic::NameExpr& nameExpr)
    {
        auto var = std::get<semantic::VariableSymbol>(nameExpr.reference->data);
        switch (var.kind)
        {
            case semantic::VariableKind::Field:
            case semantic::VariableKind::EnumConstant:
            case semantic::VariableKind::RecordComponent:
            {
                const auto& field = *nameExpr.reference;
                const auto& owner = assembler.requireTypeSymbol(field.owner);
                uint16_t fieldRef = generator.addFieldRef(
                    BCAssembler::internalClassName(owner),
                    field.name,
                    assembler.getDescriptor(var.type));
                uint16_t width = slotWidth(valueKind(var.type));
                if (var.kind == semantic::VariableKind::EnumConstant
                    || jcutils::contains(field.modifiers, FlagType::Static))
                {
                    emitU2(Opcode::GETSTATIC, 0, width, fieldRef);
                }
                else
                {
                    pushThis();
                    emitU2(Opcode::GETFIELD, 1, width, fieldRef);
                }
                return;
            }
            default:
                return loadLocal(nameExpr.reference->id);
        }
    }

    void InstAssembler::pushMemberGetExpr(const symbolic::MemberAccessExpr& memberExpr)
    {
        const auto& field = *memberExpr.reference;
        const auto var = std::get<semantic::VariableSymbol>(field.data);

        const auto& receiver = BCAssembler::unparenthesized(*memberExpr.receiver);
        const bool isStatic = var.kind == semantic::VariableKind::EnumConstant
            || jcutils::contains(field.modifiers, FlagType::Static);
        const bool isTypeReceiver = dynamic_cast<const symbolic::TypeReference*>(&receiver) != nullptr;
        const uint16_t width = slotWidth(valueKind(var.type));

        if (!isTypeReceiver)
        {
            if (dynamic_cast<const symbolic::SuperExpr*>(&receiver))
            {
                pushThis();
            } else
            {
                pushOrProcessExpr(receiver);
            }

            if (isStatic)
            {
                emit(Opcode::POP, 1, 0);
            }
        }

        if (const auto* accessor = memberExpr.readAccessor)
        {
            const auto& method = std::get<semantic::ExecutableSymbol>(accessor->data);
            const auto& owner = assembler.requireTypeSymbol(accessor->owner);
            const bool isInterface = owner.kind == semantic::TypeDeclarationKind::Interface
                || owner.kind == semantic::TypeDeclarationKind::Annotation;
            const uint16_t methodRef = generator.addMethodRef(
                BCAssembler::internalClassName(owner),
                accessor->name,
                assembler.getDescriptor(method),
                isInterface);
            emitU2(Opcode::INVOKESTATIC, isStatic ? 0 : 1, width, methodRef);
            return;
        }

        const auto& owner = assembler.requireTypeSymbol(field.owner);
        const uint16_t fieldRef = generator.addFieldRef(
            BCAssembler::internalClassName(owner),
            field.name,
            assembler.getDescriptor(var.type));
        if (isStatic)
        {
            emitU2(Opcode::GETSTATIC, 0, width, fieldRef);
        } else
        {
            emitU2(Opcode::GETFIELD, 1, width, fieldRef);
        }
    }

    void InstAssembler::pushNumber(const symbolic::Expr& expr)
    {


        if (const auto* boolean = dynamic_cast<const symbolic::BooleanExpr*>(&expr))
        {
            if (boolean->value)
            {
                return emit(Opcode::ICONST_1, 0, 1);
            }
            return emit(Opcode::ICONST_0, 0, 1);
        }

        if (const auto* integer = dynamic_cast<const symbolic::IntExpr*>(&expr))
        {
            return pushInt(integer->value);
        }
        if (const auto* integer = dynamic_cast<const symbolic::ByteExpr*>(&expr))
        {
            return pushInt(integer->value);
        }
        if (const auto* integer = dynamic_cast<const symbolic::ShortExpr*>(&expr))
        {
            return pushInt(integer->value);
        }
        if (const auto* integer = dynamic_cast<const symbolic::CharExpr*>(&expr))
        {
            return pushInt(integer->value);
        }

        if (const auto* floatN = dynamic_cast<const symbolic::FloatExpr*>(&expr))
        {
            if (floatN->value == 0.0f && !std::signbit(floatN->value))
            {
                return emit(Opcode::FCONST_0, 0, 1);
            }
            if (floatN->value == 1.0f)
            {
                return emit(Opcode::FCONST_1, 0, 1);
            }
            if (floatN->value == 2.0f)
            {
                return emit(Opcode::FCONST_2, 0, 1);
            }
            uint16_t index = generator.addFloat(floatN->value);
            if (index > 255)
            {
                return emitU2(Opcode::LDC_W, 0, 1, index);
            }
            return emit(Opcode::LDC, 0, 1, static_cast<uint8_t>(index));
        }
        if (const auto* doubleN = dynamic_cast<const symbolic::DoubleExpr*>(&expr))
        {
            if (doubleN->value == 0.0 && !std::signbit(doubleN->value))
            {
                return emit(Opcode::DCONST_0, 0, 2);
            }
            if (doubleN->value == 1.0)
            {
                return emit(Opcode::DCONST_1, 0, 2);
            }
            uint16_t index = generator.addDouble(doubleN->value);
            return emitU2(Opcode::LDC2_W, 0, 2, index);
        }

        if (const auto* longN = dynamic_cast<const symbolic::LongExpr*>(&expr))
        {
            if (longN->value == 0L)
            {
                return emit(Opcode::LCONST_0, 0, 2);
            }
            if (longN->value == 1L)
            {
                return emit(Opcode::LCONST_1, 0, 2);
            }
            uint16_t index = generator.addLong(longN->value);
            return emitU2(Opcode::LDC2_W, 0, 2, index);
        }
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

    void InstAssembler::pushConversionExpr(const symbolic::ConversionExpr& conversion)
    {
        pushOrProcessExpr(*conversion.value);
        const auto source = conversion.value->type;
        const auto target = conversion.type;
        switch (conversion.conversion)
        {
            case ast::ConversionKind::Primitive:
                return emitPrimitiveConversion(std::get<PrimitiveType>(assembler.requireType(source)),
                    std::get<PrimitiveType>(assembler.requireType(target)));
            case ast::ConversionKind::Box:
                return emitBox(std::get<PrimitiveType>(assembler.requireType(source)), assembler.getClassName(target));
            case ast::ConversionKind::Unbox:
                return emitUnbox(std::get<PrimitiveType>(assembler.requireType(target)), assembler.getClassName(source));
            case ast::ConversionKind::CheckCast:
                return emitCheckCast(assembler.getClassName(target));
            case ast::ConversionKind::RequireNonNull:
            {
                const auto className = assembler.getClassName(target);
                const uint16_t methodRef = generator.addMethodRef(
                    u"java/util/Objects",
                    u"requireNonNull",
                    u"(Ljava/lang/Object;)Ljava/lang/Object;");
                emitU2(Opcode::INVOKESTATIC, 1, 1, methodRef);
                if (className != JVM_OBJECT_CLASS)
                {
                    emitCheckCast(className);
                }
            }
        }
    }

    void InstAssembler::pushCastExpr(const symbolic::CastExpr& cast)
    {
        const auto source = cast.value->type;
        const auto target = cast.castType->type;
        const auto* fromPrimitive = std::get_if<PrimitiveType>(&assembler.requireType(source));
        const auto* toPrimitive = std::get_if<PrimitiveType>(&assembler.requireType(target));

        pushOrProcessExpr(*cast.value);
        if (fromPrimitive && toPrimitive)
        {
            return emitPrimitiveConversion(*fromPrimitive, *toPrimitive);
        }

        const auto wrapperClass = [](PrimitiveType type)
        {
            ustr name(boxedPrimitiveName(type));
            std::ranges::replace(name, u'.', u'/');
            return name;
        };
        if (fromPrimitive)
        {
            emitBox(*fromPrimitive, wrapperClass(*fromPrimitive));
        }
        else if (toPrimitive)
        {
            const auto sourceClass = assembler.getClassName(source);
            auto sourceName = sourceClass;
            std::ranges::replace(sourceName, u'/', u'.');
            if (const auto unboxed = unboxedPrimitiveType(sourceName))
            {
                emitUnbox(*unboxed, sourceClass);
                return emitPrimitiveConversion(*unboxed, *toPrimitive);
            }

            const auto wrapper = wrapperClass(*toPrimitive);
            emitCheckCast(wrapper);
            return emitUnbox(*toPrimitive, wrapper);
        }

        // Leave the erasure of the first bound as the JVM verifier's result type.
        for (const auto& bound : cast.additionalBounds)
        {
            emitCheckCast(assembler.getClassName(bound->type));
        }
        emitCheckCast(assembler.getClassName(target));
    }

    void InstAssembler::pushOrProcessCallExpr(const symbolic::CallExpr& call)
    {
        const auto& invocation = BCAssembler::requireInvocation(call);
        const auto& symbol = *invocation.target;
        const auto& method = std::get<semantic::ExecutableSymbol>(symbol.data);
        const auto& owner = assembler.requireTypeSymbol(symbol.owner);
        if (invocation.dispatch == Dispatch::ArrayConstructor)
            throw std::logic_error("Array constructor dispatch is not a method call");

        const auto& callee = BCAssembler::unparenthesized(*call.callee);
        const auto* member = dynamic_cast<const symbolic::MemberAccessExpr*>(&callee);
        const auto* receiver = member && member->receiver ? &BCAssembler::unparenthesized(*member->receiver) : nullptr;
        const bool isStatic = invocation.dispatch == Dispatch::Static;
        if (!isStatic)
        {
            if (!receiver || dynamic_cast<const symbolic::SuperExpr*>(receiver))
                pushThis();
            else
            {
                const auto depth = stackDepth;
                pushOrProcessExpr(*receiver);
                if (stackDepth != depth + 1)
                    throw std::logic_error("Method receiver did not produce a reference");
            }
        }
        else if (receiver && !dynamic_cast<const symbolic::TypeReference*>(receiver))
        {
            throw std::logic_error("Static method calls through value expressions are not implemented");
        }

        const uint16_t argsToPop = pushArguments(call.arguments, method, isStatic ? 0 : 1);
        const uint16_t pushed = assembler.isVoid(method.returnType) ? 0 : slotWidth(valueKind(method.returnType));
        const bool isInterface = owner.kind == semantic::TypeDeclarationKind::Interface
            || owner.kind == semantic::TypeDeclarationKind::Annotation;
        const uint16_t methodRef = generator.addMethodRef(BCAssembler::internalClassName(owner),
            symbol.name, assembler.getDescriptor(method), isInterface);
        switch (invocation.dispatch)
        {
            case Dispatch::Static: emitU2(Opcode::INVOKESTATIC, argsToPop, pushed, methodRef); break;
            case Dispatch::Special: emitU2(Opcode::INVOKESPECIAL, argsToPop, pushed, methodRef); break;
            case Dispatch::Virtual: emitU2(Opcode::INVOKEVIRTUAL, argsToPop, pushed, methodRef); break;
            case Dispatch::Interface:
            {
                if (argsToPop > std::numeric_limits<uint8_t>::max())
                    throw std::length_error("Interface invocation exceeds the JVM argument slot limit");
                emit(Opcode::INVOKEINTERFACE, argsToPop, pushed, static_cast<uint8_t>(methodRef >> 8),
                    static_cast<uint8_t>(methodRef), static_cast<uint8_t>(argsToPop), uint8_t{0});
                break;
            }
            default: throw std::logic_error("Unsupported method dispatch");
        }
    }

    bool InstAssembler::processBlock(const symbolic::BlockStatement& block, semantic::TypeId returnType)
    {
        for (const auto& statement : block.statements)
        {
            if (dynamic_cast<const symbolic::EmptyStatement*>(statement.get()))
            {
                emit(Opcode::NOP);
                continue;
            }
            if (const auto* nested = dynamic_cast<const symbolic::BlockStatement*>(statement.get()))
            {
                if (processBlock(*nested, returnType))
                {
                    return true;
                }
                continue;
            }
            if (const auto* local = dynamic_cast<const symbolic::DeclStatement*>(statement.get()))
            {
                const auto* declaration = dynamic_cast<const symbolic::VariableDecl*>(local->declaration.get());
                if (!declaration)
                {
                    throw std::logic_error("Local declaration bytecode is not implemented");
                }
                processVarDecl(*declaration);
                continue;
            }
            if (const auto* expression = dynamic_cast<const symbolic::ExprStatement*>(statement.get()))
            {
                processExprStatement(*expression);
                continue;
            }
            if (const auto* call = dynamic_cast<const symbolic::ConstructorCallStatement*>(statement.get()))
            {
                processConstructorCallStatement(*call);
                continue;
            }
            if (const auto* returned = dynamic_cast<const symbolic::ReturnStatement*>(statement.get()))
            {
                if (returned->value)
                {
                    constexpr Opcode returns[] = {Opcode::IRETURN, Opcode::LRETURN, Opcode::FRETURN,
                        Opcode::DRETURN, Opcode::ARETURN};
                    const auto kind = valueKind(returnType);
                    pushOrProcessExpr(*returned->value);
                    emit(returns[static_cast<std::size_t>(kind)], slotWidth(kind));
                }
                else
                {
                    emit(Opcode::RETURN);
                }
                return true;
            }
            throw std::logic_error("Statement bytecode is not implemented for symbolic node @"
                + std::to_string(static_cast<std::uint32_t>(statement->id)));
        }
        return false;
    }
}
