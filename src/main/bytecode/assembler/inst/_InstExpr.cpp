//
// Created by NHCM on 2026/12/20.
//

#include <cmath>

#include "InstAssembler.h"
#include "main/bytecode/assembler/BCAssembler.h"
#include "main/tool/EncodingTool.h"
#include "main/util/DataUtil.h"

namespace javac::bc
{
    namespace
    {
        using assembler_detail::ArrayInstructions;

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

    void InstAssembler::pushOrProcessExpr(const symbolic::Expr& expression)
    {
        const auto depth = stackDepth;
        emitExpression(BCAssembler::unparenthesized(expression));
        if (stackDepth > depth && expression.type != semantic::TypeId::Invalid)
        {
            const auto kind = valueKind(expression.type);
            const auto current = operandStack.at(depth);
            if (current.tag == VerificationTypeTag::Top)
                setStackType(kind, frameType(expression.type));
        }
    }

    void InstAssembler::emitExpression(const symbolic::Expr& value)
    {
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
            return pushString(str->value);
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
            if (initializer->collectionConstructor)
                return pushCollectionInitializer(*initializer);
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
            const auto literalType = classLit->literalType->type;
            const auto& record = assembler.requireType(literalType);
            const auto* primitive = std::get_if<PrimitiveType>(&record);
            if (primitive || assembler.isVoid(literalType))
            {
                ustr owner = u"java/lang/Void";
                if (primitive)
                {
                    for (const auto& [type, name] : primitiveWrappers)
                        if (type == *primitive)
                            owner = name;
                    std::ranges::replace(owner, u'.', u'/');
                }
                return emitU2(Opcode::GETSTATIC, 0, 1, generator.addFieldRef(owner, u"TYPE", u"Ljava/lang/Class;"));
            }
            const auto classIndex = generator.addClass(assembler.getClassName(literalType));
            if (classIndex <= UINT8_MAX)
                return emit(Opcode::LDC, 0, 1, static_cast<uint8_t>(classIndex));
            return emitU2(Opcode::LDC_W, 0, 1, classIndex);
        }
        if (const auto* instanceOf = dynamic_cast<const symbolic::InstanceOfExpr*>(&value))
        {
            if (instanceOf->pattern)
            {
                const auto failure = makeLabel(), end = makeLabel();
                branchIfFalse(value, failure);
                pushInt(1);
                emitJump(end);
                bindLabel(failure);
                pushInt(0);
                return bindLabel(end);
            }
            pushOrProcessExpr(*instanceOf->value);
            const auto classIndex = generator.addClass(assembler.getClassName(instanceOf->testType->type));
            assembler.collectTypeAnnotations(codeTypeAnnotations,
                {TypeAnnotationKind::InstanceOf, static_cast<uint16_t>(position())}, instanceOf->testType.get());
            return emitU2(Opcode::INSTANCEOF, 1, 1, classIndex);
        }
        if (const auto* conditional = dynamic_cast<const symbolic::ConditionalExpr*>(&value))
        {
            const auto onFalse = makeLabel();
            const auto end = makeLabel();
            const auto kind = valueKind(value.type);
            const auto type = frameType(value.type);
            branchIfFalse(*conditional->condition, onFalse);
            if (reachable)
            {
                pushOrProcessExpr(*conditional->whenTrue);
                if (type.tag == VerificationTypeTag::Object)
                    coerceReference(assembler.getClassName(value.type));
                setStackType(kind, type);
                emitJump(end);
            }
            bindLabel(onFalse);
            if (reachable)
            {
                pushOrProcessExpr(*conditional->whenFalse);
                if (type.tag == VerificationTypeTag::Object)
                    coerceReference(assembler.getClassName(value.type));
                setStackType(kind, type);
            }
            return bindLabel(end);
        }
        if (dynamic_cast<const symbolic::LogicalExpr*>(&value) || dynamic_cast<const symbolic::CompareExpr*>(&value))
        {
            const auto onFalse = makeLabel();
            const auto end = makeLabel();
            branchIfFalse(value, onFalse);
            if (reachable)
            {
                pushInt(1);
                emitJump(end);
            }
            bindLabel(onFalse);
            if (reachable)
                pushInt(0);
            return bindLabel(end);
        }
        if (const auto* sw = dynamic_cast<const symbolic::SwitchExpr*>(&value))
            return pushSwitchExpr(*sw);

        pushNumber(value);
    }

    void InstAssembler::pushSwitchExpr(const symbolic::SwitchExpr& expr)
    {
        const auto fallback = makeLabel();
        const auto end = makeLabel();
        const YieldTarget target{{end, cleanups.size()}, reserveLocal(valueKind(expr.type)), frameType(expr.type)};
        yieldTargets.emplace(expr.id, target);
        processSwitchCases(expr, fallback, &target);
        yieldTargets.erase(expr.id);
        bindLabel(fallback);
        if (reachable)
        {
            constexpr ustr_view type = u"java/lang/IncompatibleClassChangeError";
            emitU2(Opcode::NEW, 0, 1, generator.addClass(type));
            emit(Opcode::DUP, 1, 2);
            emitU2(Opcode::INVOKESPECIAL, 1, 0, generator.addMethodRef(type, INIT_METHOD, u"()V"));
            emit(Opcode::ATHROW, 1);
            markUnreachable();
        }
        bindLabel(end);
        emitLocalAccess(target.result, false);
    }

    void InstAssembler::pushNewExpr(const symbolic::NewExpr& expression)
    {
        auto& symbol = *BCAssembler::requireInvocation(expression).target;
        auto& constructor = std::get<semantic::ExecutableSymbol>(symbol.data);
        auto& owner = assembler.requireTypeSymbol(symbol.owner);
        auto className = BCAssembler::internalClassName(owner);

        const auto newPc = static_cast<uint16_t>(position());
        assembler.collectTypeAnnotations(codeTypeAnnotations, {TypeAnnotationKind::New, newPc}, expression.classType.get());
        for (const auto& entry : expression.anonymousTypeAnnotations)
            codeTypeAnnotations.push_back({{TypeAnnotationKind::New, newPc}, entry.path, entry.annotation.get()});
        collectTypeArguments(TypeAnnotationKind::ConstructorTypeArgument, newPc, expression.typeArguments);
        if (const auto& reference = expression.loweredReference)
        {
            // This allocation is the instruction that represents the lowered method reference.
            using enum TypeAnnotationKind;
            assembler.collectTypeAnnotations(codeTypeAnnotations,
                {reference->constructor ? ConstructorReference : MethodReference, newPc}, reference->qualifier.get());
            collectTypeArguments(reference->constructor ? ConstructorReferenceTypeArgument : MethodReferenceTypeArgument,
                newPc, reference->arguments);
        }
        const uint16_t classIndex = generator.addClass(className);
        emitU2(Opcode::NEW, 0, 1, classIndex);
        const FrameValue uninitialized{VerificationTypeTag::Uninitialized, newPc};
        setStackType(ValueKind::Reference, uninitialized);
        emit(Opcode::DUP, 1, 2);

        uint16_t consumed = 1;
        if (std::ranges::is_sorted(expression.argumentParameterOrder))
        {
            consumed = pushArguments(expression.arguments, constructor, consumed);
        }
        else
        {
            // Preserve source evaluation order and reload the values in constructor parameter order.
            std::vector<Local> arguments(expression.arguments.size());
            for (std::size_t i = 0; i < expression.arguments.size(); ++i)
            {
                const auto parameter = i < expression.argumentParameterOrder.size()
                    ? expression.argumentParameterOrder[i] : i;
                const auto formal = assembler.requireVariable(constructor.parameters.at(parameter)).type;
                const auto kind = valueKind(formal);
                const auto temporary = reserveLocal(kind);
                pushOrProcessExpr(*expression.arguments[i]);
                if (kind == ValueKind::Reference)
                    coerceReference(assembler.getClassName(formal));
                emitLocalAccess(temporary, true);
                arguments[parameter] = temporary;
            }
            for (const auto& argument : arguments)
            {
                emitLocalAccess(argument, false);
                consumed += slotWidth(argument.kind);
            }
        }

        uint16_t methodRef = generator.addMethodRef(
            className,
            INIT_METHOD,
            assembler.getDescriptor(constructor));
        emitU2(Opcode::INVOKESPECIAL, consumed, 0, methodRef);
        setStackType(ValueKind::Reference, objectFrameType(className));
    }

    void InstAssembler::processAssignExpr(const symbolic::AssignExpr& expr, bool keepResult)
    {
        if (expr.op != ast::AssignOp::Assign)
        {
            throw std::logic_error("Compound assignment must be lowered before bytecode generation");
        }

        const auto target = prepareAssignmentTarget(*expr.left);
        pushOrProcessExpr(*expr.right);
        writeAssignmentTarget(target, keepResult);
    }

    bool InstAssembler::tryEmitIntIncrement(const symbolic::UpdateExpr& expr, const AssignmentTarget& target)
    {
        const auto* primitive = std::get_if<PrimitiveType>(&assembler.requireType(target.type));
        if (!primitive || *primitive != PrimitiveType::Int)
            return false;

        const auto* arithmetic = dynamic_cast<const symbolic::ArithmeticExpr*>(expr.value.get());
        if (!arithmetic || (arithmetic->op != ast::ArithmeticOp::Add && arithmetic->op != ast::ArithmeticOp::Minus))
            return false;

        const auto* oldValue = dynamic_cast<const symbolic::UpdateValueExpr*>(arithmetic->left.get());
        const auto* amount = dynamic_cast<const symbolic::IntExpr*>(arithmetic->right.get());
        if (!oldValue || oldValue->updateTarget != expr.id || !amount)
            return false;

        const auto slot = local(target.local).slot;
        if (slot >= initializedLocals.size() || initializedLocals[slot].tag == VerificationTypeTag::Top)
            requireVerifiableConstantEdges();
        const auto delta = arithmetic->op == ast::ArithmeticOp::Add
            ? static_cast<jlong>(amount->value) : -static_cast<jlong>(amount->value);
        if (slot > std::numeric_limits<uint8_t>::max()
            || delta < std::numeric_limits<int8_t>::min() || delta > std::numeric_limits<int8_t>::max())
            return false;

        emit(Opcode::IINC, 0, 0, static_cast<uint8_t>(slot), static_cast<uint8_t>(delta));
        return true;
    }

    void InstAssembler::processUpdateExpr(const symbolic::UpdateExpr& expr, bool keepResult)
    {
        const auto target = prepareAssignmentTarget(*expr.target);
        // The lowered operation reads its old value as the left operand, before
        // evaluating the right operand. A discarded primitive local update can read it directly.
        if (!keepResult && target.local != semantic::SymbolId::Invalid && target.kind != ValueKind::Reference)
        {
            if (tryEmitIntIncrement(expr, target))
                return;
            if (!updateValues.emplace(expr.id, local(target.local)).second)
            {
                throw std::logic_error("Duplicate active update expression");
            }
            pushOrProcessExpr(*expr.value);
            updateValues.erase(expr.id);
            writeAssignmentTarget(target, false);
            return;
        }
        if (target.addressSlots != 0)
        {
            // Keep the receiver or array/index pair below the copy consumed by the read.
            emit(target.addressSlots == 2 ? Opcode::DUP2 : Opcode::DUP,
                target.addressSlots, 2 * target.addressSlots);
        }
        readAssignmentTarget(target);
        setStackType(target.kind, frameType(expr.target->type));

        // The lowered RHS may itself contain updates. Each old value has its own slot.
        const auto oldValue = reserveLocal(target.kind);
        emitLocalAccess(oldValue, true);
        if (!updateValues.emplace(expr.id, oldValue).second)
        {
            throw std::logic_error("Duplicate active update expression");
        }
        pushOrProcessExpr(*expr.value);
        updateValues.erase(expr.id);

        writeAssignmentTarget(target, keepResult && !expr.returnOldValue);
        if (keepResult && expr.returnOldValue)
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
            return {.load = instructions.load, .store = instructions.store, .addressSlots = 2,
                .kind = valueKind(component), .type = component};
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
            return {.local = symbol.id, .kind = kind, .type = variable.type};
        }

        const bool isStatic = variable.kind == semantic::VariableKind::EnumConstant
            || jcutils::contains(symbol.modifiers, FlagType::Static);
        const auto qualifier = member ? member->receiver->type
            : target.lookup ? target.lookup->thisType : semantic::TypeId::Invalid;
        const auto owner = BCAssembler::internalClassName(memberOwner(symbol, qualifier));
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
                else
                    coerceReference(owner);
            }
        }
        else if (!isStatic)
        {
            pushThis();
        }

        const uint16_t fieldRef = generator.addFieldRef(
            owner, symbol.name, assembler.getDescriptor(variable.type));
        return {.load = isStatic ? Opcode::GETSTATIC : Opcode::GETFIELD,
            .store = isStatic ? Opcode::PUTSTATIC : Opcode::PUTFIELD, .fieldRef = fieldRef,
            .addressSlots = static_cast<uint16_t>(isStatic ? 0 : 1), .kind = kind,
            .type = variable.type,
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
        if (target.kind == ValueKind::Reference)
            coerceReference(assembler.getClassName(target.type));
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
        const TypeAnnotationTarget target{TypeAnnotationKind::New, static_cast<uint16_t>(position())};
        symbolic::TypePath prefix;
        for (const auto& dimension : expr.dimensions)
        {
            for (const auto& annotation : dimension->annotations)
                codeTypeAnnotations.push_back({target, prefix, annotation.get()});
            prefix.push_back({symbolic::TypePathKind::ArrayElement});
        }
        if (expr.elementType)
        {
            for (const auto& entry : expr.elementType->typeAnnotations)
            {
                auto path = prefix;
                path.insert(path.end(), entry.path.begin(), entry.path.end());
                codeTypeAnnotations.push_back({target, smove(path), entry.annotation.get()});
            }
        }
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

    void InstAssembler::pushCollectionInitializer(const symbolic::ArrayInitializerExpr& expr)
    {
        const auto& constructor = *expr.collectionConstructor;
        const auto className = BCAssembler::internalClassName(assembler.requireTypeSymbol(constructor.owner));
        const auto newPc = static_cast<uint16_t>(position());
        emitU2(Opcode::NEW, 0, 1, generator.addClass(className));
        setStackType(ValueKind::Reference, {VerificationTypeTag::Uninitialized, newPc});
        emit(Opcode::DUP, 1, 2);
        std::uint16_t constructorSlots = 1;
        if (expr.collectionInitialCapacity)
        {
            pushInt(*expr.collectionInitialCapacity);
            ++constructorSlots;
        }
        else if (!expr.collectionInsertion)
        {
            for (const auto& element : expr.elements)
            {
                pushOrProcessExpr(*element);
                constructorSlots += slotWidth(valueKind(element->type));
            }
        }
        emitU2(Opcode::INVOKESPECIAL, constructorSlots, 0, generator.addMethodRef(className, INIT_METHOD,
            assembler.getDescriptor(std::get<semantic::ExecutableSymbol>(constructor.data))));
        setStackType(ValueKind::Reference, objectFrameType(className));
        if (!expr.collectionInsertion)
            return;

        const auto& insertion = *expr.collectionInsertion;
        const auto& executable = std::get<semantic::ExecutableSymbol>(insertion.data);
        const auto owner = BCAssembler::internalClassName(assembler.requireTypeSymbol(insertion.owner));
        const auto method = generator.addMethodRef(owner, insertion.name, assembler.getDescriptor(executable), true);
        const auto arity = executable.parameters.size();
        const auto consumed = static_cast<uint8_t>(arity + 1);
        for (std::size_t i = 0; i < expr.elements.size(); i += arity)
        {
            emit(Opcode::DUP, 1, 2);
            for (std::size_t j = 0; j < arity; ++j)
                pushOrProcessExpr(*expr.elements[i + j]);
            emit(Opcode::INVOKEINTERFACE, consumed, 1, static_cast<uint8_t>(method >> 8),
                static_cast<uint8_t>(method), consumed, uint8_t{0});
            emit(Opcode::POP, 1);
        }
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
        setStackType(ValueKind::Reference, frameType(arrayType));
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
        if (useConstantField(*nameExpr.reference))
            return pushConstant(*std::get<semantic::VariableSymbol>(nameExpr.reference->data).constantValue);
        auto var = std::get<semantic::VariableSymbol>(nameExpr.reference->data);
        switch (var.kind)
        {
            case semantic::VariableKind::Field:
            case semantic::VariableKind::EnumConstant:
            case semantic::VariableKind::RecordComponent:
            {
                const auto& field = *nameExpr.reference;
                const auto thisType = nameExpr.lookup ? nameExpr.lookup->thisType : semantic::TypeId::Invalid;
                const auto& owner = memberOwner(field, thisType);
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
                setStackType(valueKind(var.type), frameType(var.type));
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
        const auto owner = BCAssembler::internalClassName(memberOwner(field, receiver.type));
        const bool constant = useConstantField(field);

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
            else if (constant)
            {
                // An instance field access checks the receiver even when its value is known.
                const auto getClass = generator.addMethodRef(JVM_OBJECT_CLASS, u"getClass", u"()Ljava/lang/Class;");
                emitU2(Opcode::INVOKEVIRTUAL, 1, 1, getClass);
                emit(Opcode::POP, 1);
            }
            else
                coerceReference(owner);
        }

        if (constant)
            return pushConstant(*var.constantValue);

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
            setStackType(valueKind(method.returnType), frameType(method.returnType));
            return;
        }

        const uint16_t fieldRef = generator.addFieldRef(
            owner,
            field.name,
            assembler.getDescriptor(var.type));
        if (isStatic)
        {
            emitU2(Opcode::GETSTATIC, 0, width, fieldRef);
        } else
        {
            emitU2(Opcode::GETFIELD, 1, width, fieldRef);
        }
        setStackType(valueKind(var.type), frameType(var.type));
    }

    bool InstAssembler::useConstantField(const symbolic::Symbol& symbol) const
    {
        const auto* variable = std::get_if<semantic::VariableSymbol>(&symbol.data);
        if (!variable || variable->kind != semantic::VariableKind::Field || !variable->constantValue)
            return false;

        // GETSTATIC on a different class would initialize it. Reading a constant variable must not.
        return symbol.owner != declaringClass || !jcutils::contains(symbol.modifiers, FlagType::Static)
            || optimize(JavacOptimization::ConstantFieldInlining);
    }

    void InstAssembler::pushString(ustr_view value)
    {
        const auto index = generator.addString(value);
        if (index > UINT8_MAX)
            return emitU2(Opcode::LDC_W, 0, 1, index);
        emit(Opcode::LDC, 0, 1, static_cast<uint8_t>(index));
    }

    void InstAssembler::pushConstant(const ConstantValue& value)
    {
        std::visit([&]<class T>(const T& constant)
        {
            if constexpr (std::is_same_v<T, ustr>)
                pushString(constant);
            else if constexpr (std::is_same_v<T, jlong>)
                emitU2(Opcode::LDC2_W, 0, 2, generator.addLong(constant));
            else if constexpr (std::is_same_v<T, jdouble>)
                emitU2(Opcode::LDC2_W, 0, 2, generator.addDouble(constant));
            else if constexpr (std::is_same_v<T, jfloat>)
            {
                const auto index = generator.addFloat(constant);
                if (index > UINT8_MAX)
                    emitU2(Opcode::LDC_W, 0, 1, index);
                else
                    emit(Opcode::LDC, 0, 1, static_cast<uint8_t>(index));
            }
            else
                pushInt(static_cast<jint>(constant));
        }, value);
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
        const auto recordCast = [&]
        {
            const auto pc = static_cast<uint16_t>(position());
            assembler.collectTypeAnnotations(codeTypeAnnotations, {TypeAnnotationKind::Cast, pc, 0}, cast.castType.get());
            for (std::size_t i = 0; i < cast.additionalBounds.size(); ++i)
                assembler.collectTypeAnnotations(codeTypeAnnotations,
                    {TypeAnnotationKind::Cast, pc, static_cast<uint8_t>(i + 1)}, cast.additionalBounds[i].get());
        };
        if (fromPrimitive && toPrimitive)
        {
            emitPrimitiveConversion(*fromPrimitive, *toPrimitive);
            recordCast();
            return;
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
                emitPrimitiveConversion(*unboxed, *toPrimitive);
                return recordCast();
            }

            const auto wrapper = wrapperClass(*toPrimitive);
            emitCheckCast(wrapper);
            emitUnbox(*toPrimitive, wrapper);
            return recordCast();
        }

        // Leave the erasure of the first bound as the JVM verifier's result type.
        for (const auto& bound : cast.additionalBounds)
        {
            emitCheckCast(assembler.getClassName(bound->type));
        }
        recordCast();
        emitCheckCast(assembler.getClassName(target));
    }

    void InstAssembler::pushOrProcessCallExpr(const symbolic::CallExpr& call)
    {
        const auto start = position();
        const auto& invocation = BCAssembler::requireInvocation(call);
        const auto& symbol = *invocation.target;
        const auto& method = std::get<semantic::ExecutableSymbol>(symbol.data);
        if (invocation.dispatch == symbolic::Dispatch::ArrayConstructor)
            throw std::logic_error("Array constructor dispatch is not a method call");

        const auto& callee = BCAssembler::unparenthesized(*call.callee);
        const auto* member = dynamic_cast<const symbolic::MemberAccessExpr*>(&callee);
        const auto* receiver = member && member->receiver ? &BCAssembler::unparenthesized(*member->receiver) : nullptr;
        const bool isStatic = invocation.dispatch == symbolic::Dispatch::Static;
        const auto& owner = invocation.dispatch == symbolic::Dispatch::Special
            ? assembler.requireTypeSymbol(symbol.owner) : memberOwner(symbol, invocation.receiverType);
        const bool arrayClone = receiver && symbol.name == u"clone" && receiver->type != semantic::TypeId::Invalid
            && std::holds_alternative<semantic::ArrayType>(assembler.requireType(receiver->type));
        const auto ownerName = arrayClone ? assembler.getClassName(receiver->type) : BCAssembler::internalClassName(owner);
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
                coerceReference(ownerName);
            }
        }
        else if (receiver && !dynamic_cast<const symbolic::TypeReference*>(receiver))
        {
            if (!dynamic_cast<const symbolic::SuperExpr*>(receiver))
            {
                pushOrProcessExpr(*receiver);
                emit(Opcode::POP, 1);
            }
        }

        const uint16_t argsToPop = pushArguments(call.arguments, method, isStatic ? 0 : 1);
        const uint16_t pushed = assembler.isVoid(method.returnType) ? 0 : slotWidth(valueKind(method.returnType));
        const bool isInterface = owner.kind == semantic::TypeDeclarationKind::Interface
            || owner.kind == semantic::TypeDeclarationKind::Annotation;
        const uint16_t methodRef = generator.addMethodRef(ownerName,
            symbol.name, assembler.getDescriptor(method), isInterface);
        const auto dispatch = invocation.dispatch == symbolic::Dispatch::Static || invocation.dispatch == symbolic::Dispatch::Special
            ? invocation.dispatch : isInterface ? symbolic::Dispatch::Interface : symbolic::Dispatch::Virtual;
        collectTypeArguments(TypeAnnotationKind::MethodTypeArgument, start, call.typeArguments);
        switch (dispatch)
        {
            case symbolic::Dispatch::Static: emitU2(Opcode::INVOKESTATIC, argsToPop, pushed, methodRef); break;
            case symbolic::Dispatch::Special: emitU2(Opcode::INVOKESPECIAL, argsToPop, pushed, methodRef); break;
            case symbolic::Dispatch::Virtual: emitU2(Opcode::INVOKEVIRTUAL, argsToPop, pushed, methodRef); break;
            case symbolic::Dispatch::Interface:
            {
                if (argsToPop > std::numeric_limits<uint8_t>::max())
                    throw std::length_error("Interface invocation exceeds the JVM argument slot limit");
                emit(Opcode::INVOKEINTERFACE, argsToPop, pushed, static_cast<uint8_t>(methodRef >> 8),
                    static_cast<uint8_t>(methodRef), static_cast<uint8_t>(argsToPop), uint8_t{0});
                break;
            }
            default: throw std::logic_error("Unsupported method dispatch");
        }
        if (pushed)
            setStackType(valueKind(method.returnType), frameType(method.returnType));
    }
}
