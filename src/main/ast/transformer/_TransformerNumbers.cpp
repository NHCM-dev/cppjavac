#include "ASTTransformer.h"
#include "TypedLoweringWalker.h"

#include <utility>

namespace javac
{
    class NumberConversionLowering : public TypedLoweringWalker
    {
    public:
        enum class Phase { Context, Operators };

        NumberConversionLowering(semantic::SemanticResult& semantics, Phase phase)
            : TypedLoweringWalker(semantics), phase(phase) {}

    protected:
        const Phase phase;
        TypeId returnType = TypeId::Invalid;
        TypeId yieldType = TypeId::Invalid;

        [[nodiscard]] TypeId expressionType(const ast::Expr& node) const;
        [[nodiscard]] const semantic::DeclaredType* declaredType(TypeId type) const;
        [[nodiscard]] opt<PrimitiveType> wrapperPrimitive(TypeId type) const;
        [[nodiscard]] opt<PrimitiveType> operandPrimitive(TypeId type) const;
        void binaryOperands(ast::BinaryExpr& binary, TypeId result);
        void lvalue(uptr<ast::Expr>& expr);
        TypeId runtimeReadType(const ast::Expr& expr) const;
        void update(uptr<ast::Expr>& expr, uptr<ast::Expr> target, uptr<ast::Expr> right,
            ast::AssignOp op, bool postfix);
        void wrap(uptr<ast::Expr>& expr, ast::ConversionKind kind, TypeId target);
        void convert(uptr<ast::Expr>& expr, TypeId target);
        [[nodiscard]] bool needsCheckCast(TypeId runtime, TypeId resolved) const;
        void arguments(const ast::ASTNode& call, std::vector<uptr<ast::Expr>>& args) override;
        void arrayInitializer(ast::ArrayInitializerExpr& init, TypeId type);
        void expression(uptr<ast::Expr>& expr) override;
        void expression(uptr<ast::Expr>& expr, TypeId target, Phase targetPhase = Phase::Context);
        void operatorOperand(uptr<ast::Expr>& expr, PrimitiveType target);
        void condition(uptr<ast::Expr>& expr) override;
        void arrayIndex(uptr<ast::Expr>& expr) override;
        void statement(ast::Statement* node) override;
        void declaration(ast::Decl& node) override;
    };

    semantic::TypeId NumberConversionLowering::expressionType(const ast::Expr& node) const
    {
        const auto* info = semantics.findExpression(node);
        return info ? info->type : TypeId::Invalid;
    }

    const semantic::DeclaredType* NumberConversionLowering::declaredType(TypeId type) const
    {
        const auto* record = semantics.findType(type);
        return record ? std::get_if<semantic::DeclaredType>(record) : nullptr;
    }

    opt<PrimitiveType> NumberConversionLowering::wrapperPrimitive(TypeId type) const
    {
        if (const auto* declared = declaredType(erasureBound(type)))
            return unboxedPrimitiveType(semantics.requireTypeSymbol(declared->declaration).canonicalName);
        return std::nullopt;
    }

    opt<PrimitiveType> NumberConversionLowering::operandPrimitive(TypeId type) const
    {
        const auto* record = semantics.findType(type);
        if (const auto* primitive = record ? std::get_if<PrimitiveType>(record) : nullptr)
            return *primitive;
        return wrapperPrimitive(type);
    }

    void NumberConversionLowering::lvalue(uptr<ast::Expr>& expr)
    {
        if (auto* paren = dynamic_cast<ast::ParenExpr*>(expr.get()))
            lvalue(paren->expression);
        else
            LoweringWalker::expression(expr);
    }

    semantic::TypeId NumberConversionLowering::runtimeReadType(const ast::Expr& expr) const
    {
        const auto* value = ast::unparenthesizedExpr(&expr);
        if (const auto symbol = semantics.findReferenceId(*value))
            if (const auto* variable = semantics.findVariable(*symbol))
                return variable->type;
        if (const auto* access = dynamic_cast<const ast::ArrayAccessExpr*>(value))
        {
            const auto* type = semantics.findType(erasureBound(expressionType(*access->arrayExpr)));
            if (const auto* array = type ? std::get_if<semantic::ArrayType>(type) : nullptr)
                return array->component;
        }
        return TypeId::Invalid;
    }

    void NumberConversionLowering::binaryOperands(ast::BinaryExpr& binary, TypeId result)
    {
        if (const auto* assignment = dynamic_cast<const ast::AssignExpr*>(&binary))
        {
            lvalue(binary.left);
            expression(binary.right, assignment->op == ast::AssignOp::Assign
                ? expressionType(*binary.left) : TypeId::Invalid);
            return;
        }
        if (phase != Phase::Operators)
        {
            expression(binary.left);
            expression(binary.right);
            return;
        }

        TypeId leftTarget = TypeId::Invalid;
        TypeId rightTarget = TypeId::Invalid;
        if (const auto* compare = dynamic_cast<const ast::CompareExpr*>(&binary))
        {
            const TypeId left = expressionType(*binary.left);
            const TypeId right = expressionType(*binary.right);
            const auto a = operandPrimitive(left);
            const auto b = operandPrimitive(right);
            const bool equality = compare->op == ast::CompareOp::Equal || compare->op == ast::CompareOp::NotEqual;
            const auto* leftRecord = semantics.findType(left);
            const auto* rightRecord = semantics.findType(right);
            const bool hasPrimitive = (leftRecord && std::holds_alternative<PrimitiveType>(*leftRecord))
                || (rightRecord && std::holds_alternative<PrimitiveType>(*rightRecord));
            if (a && b && (!equality || hasPrimitive))
            {
                if (*a == PrimitiveType::Boolean && *b == PrimitiveType::Boolean)
                    leftTarget = rightTarget = internType(PrimitiveType::Boolean);
                else if (*a != PrimitiveType::Boolean && *b != PrimitiveType::Boolean)
                    leftTarget = rightTarget = internType(std::max({*a, *b, PrimitiveType::Int}));
            }
        } else if (dynamic_cast<const ast::ShiftExpr*>(&binary))
        {
            leftTarget = result;
            // The JVM shift instruction consumes an int distance. Truncation preserves the masked low bits.
            if (operandPrimitive(expressionType(*binary.right)))
                rightTarget = internType(PrimitiveType::Int);
        } else if (const auto* record = semantics.findType(result);
            record && std::holds_alternative<PrimitiveType>(*record))
        {
            // Arithmetic, bitwise and logical operators have the promoted operand type as their result.
            leftTarget = rightTarget = result;
        }
        expression(binary.left, leftTarget, Phase::Operators);
        expression(binary.right, rightTarget, Phase::Operators);
    }

    void NumberConversionLowering::update(uptr<ast::Expr>& expr, uptr<ast::Expr> target,
        uptr<ast::Expr> right, ast::AssignOp op, bool postfix)
    {
        using enum ast::AssignOp;
        uptr<ast::BinaryExpr> operation;
        switch (op)
        {
            case PlusAssign: case MinusAssign: case StarAssign: case SlashAssign: case PercentAssign:
            {
                auto arithmetic = makeUniq<ast::ArithmeticExpr>();
                constexpr ast::ArithmeticOp operators[]{ast::ArithmeticOp::Add, ast::ArithmeticOp::Minus,
                    ast::ArithmeticOp::Multiply, ast::ArithmeticOp::Divide, ast::ArithmeticOp::Modulo};
                arithmetic->op = operators[static_cast<unsigned>(op) - static_cast<unsigned>(PlusAssign)];
                operation = smove(arithmetic);
                break;
            }
            case AmpersandAssign: case PipeAssign: case CaretAssign:
            {
                auto bitwise = makeUniq<ast::BitwiseExpr>();
                constexpr ast::BitwiseOp operators[]{ast::BitwiseOp::And, ast::BitwiseOp::Or, ast::BitwiseOp::Xor};
                bitwise->op = operators[static_cast<unsigned>(op) - static_cast<unsigned>(AmpersandAssign)];
                operation = smove(bitwise);
                break;
            }
            case LeftShiftAssign: case RightShiftAssign: case UnsignedRightShiftAssign:
            {
                auto shift = makeUniq<ast::ShiftExpr>();
                constexpr ast::ShiftOp operators[]{ast::ShiftOp::Left, ast::ShiftOp::Right, ast::ShiftOp::UnsignedRight};
                shift->op = operators[static_cast<unsigned>(op) - static_cast<unsigned>(LeftShiftAssign)];
                operation = smove(shift);
                break;
            }
            case Assign:
                throw std::logic_error("Simple assignment is not a read-modify-write");
        }

        auto original = semantics.expressions.extract(expr.get());
        const TypeId type = original.mapped().type;
        const auto leftPrimitive = operandPrimitive(type);
        TypeId operationType = type;
        if (leftPrimitive)
        {
            if (*leftPrimitive == PrimitiveType::Boolean)
                operationType = internType(PrimitiveType::Boolean);
            else if (dynamic_cast<const ast::ShiftExpr*>(operation.get()))
                operationType = internType(std::max(*leftPrimitive, PrimitiveType::Int));
            else
                operationType = internType(std::max({*leftPrimitive, operandPrimitive(expressionType(*right)).value(),
                    PrimitiveType::Int}));
        }

        auto oldValue = makeUniq<ast::UpdateValueExpr>();
        oldValue->range = target->range;
        semantics.expressions.emplace(oldValue.get(), semantic::ExpressionInfo{.type = type});
        operation->left = smove(oldValue);
        if (const auto runtime = runtimeReadType(*target);
            runtime != TypeId::Invalid && needsCheckCast(runtime, type))
            wrap(operation->left, ast::ConversionKind::CheckCast, type);
        operation->right = smove(right);
        operation->range = expr->range;
        semantics.expressions.emplace(operation.get(), semantic::ExpressionInfo{.type = operationType});

        auto result = makeUniq<ast::UpdateExpr>();
        result->range = expr->range;
        result->target = smove(target);
        result->value = smove(operation);
        result->returnOldValue = postfix;
        original.key() = result.get();
        semantics.expressions.insert(smove(original));
        expr = smove(result);
        auto& lowered = static_cast<ast::UpdateExpr&>(*expr);
        lvalue(lowered.target);
        expression(lowered.value);
        convert(lowered.value, type);
    }

    void NumberConversionLowering::wrap(uptr<ast::Expr>& expr, ast::ConversionKind kind, TypeId target)
    {
        auto conversion = makeUniq<ast::ConversionExpr>();
        conversion->kind = kind;
        conversion->range = expr->range;
        conversion->value = smove(expr);
        semantics.expressions.emplace(conversion.get(), semantic::ExpressionInfo{.type = target, .targetType = target});
        expr = smove(conversion);
    }

    void NumberConversionLowering::convert(uptr<ast::Expr>& expr, TypeId target)
    {
        const TypeId source = expressionType(*expr);
        const auto* from = semantics.findType(source);
        const auto* to = semantics.findType(target);
        if (!from || !to || source == target)
            return;
        const auto* sourcePrimitive = std::get_if<PrimitiveType>(from);
        const auto* targetPrimitive = std::get_if<PrimitiveType>(to);
        if (sourcePrimitive && targetPrimitive)
        {
            if (*sourcePrimitive != *targetPrimitive)
                wrap(expr, ast::ConversionKind::Primitive, target);
        } else if (sourcePrimitive)
        {
            const PrimitiveType primitive = wrapperPrimitive(target).value_or(*sourcePrimitive);
            const auto wrapper = semantics.classes.find(ustr(boxedPrimitiveName(primitive)));
            if (wrapper == semantics.classes.end())
                throw std::logic_error("Missing wrapper type for boxing conversion");
            if (primitive != *sourcePrimitive)
                wrap(expr, ast::ConversionKind::Primitive, internType(primitive));
            wrap(expr, ast::ConversionKind::Box, internType(semantic::DeclaredType{.declaration = wrapper->second}));
        } else if (targetPrimitive)
        {
            if (const auto primitive = wrapperPrimitive(source))
            {
                wrap(expr, ast::ConversionKind::Unbox, internType(*primitive));
                if (*primitive != *targetPrimitive)
                    wrap(expr, ast::ConversionKind::Primitive, target);
            }
        }
    }

    bool NumberConversionLowering::needsCheckCast(TypeId runtime, TypeId resolved) const
    {
        if (runtime == resolved)
            return false;
        runtime = erasureBound(runtime);
        resolved = erasureBound(resolved);
        const auto* want = semantics.findType(resolved);
        const auto* have = semantics.findType(runtime);
        if (const auto* declared = want ? std::get_if<semantic::DeclaredType>(want) : nullptr)
        {
            const auto* erased = have ? std::get_if<semantic::DeclaredType>(have) : nullptr;
            return (!erased || erased->declaration != declared->declaration)
                && semantics.requireTypeSymbol(declared->declaration).canonicalName != JAVA_LANG_OBJECT;
        }
        if (const auto* array = want ? std::get_if<semantic::ArrayType>(want) : nullptr)
        {
            const auto* erased = have ? std::get_if<semantic::ArrayType>(have) : nullptr;
            return !erased || needsCheckCast(erased->component, array->component);
        }
        return false;
    }

    void NumberConversionLowering::arguments(const ast::ASTNode& call, std::vector<uptr<ast::Expr>>& args)
    {
        const auto* binding = semantics.findInvocation(call);
        const std::size_t count = binding ? binding->signature.parameterTypes.size() : 0;
        for (std::size_t i = 0; i < args.size(); ++i)
        {
            TypeId target = TypeId::Invalid;
            if (count && binding->usesVariableArity && i >= count - 1)
            {
                const auto& array = std::get<semantic::ArrayType>(semantics.requireType(
                    binding->signature.parameterTypes.back()));
                target = array.component;
            } else if (i < count)
            {
                target = binding->signature.parameterTypes[i];
            }
            expression(args[i], target);
        }
    }

    void NumberConversionLowering::arrayInitializer(ast::ArrayInitializerExpr& init, TypeId type)
    {
        if (const auto* info = semantics.findExpression(init); info && info->collectionInitializer)
        {
            const auto types = info->collectionInitializer->elementTypes;
            if (info->collectionInitializer->insertion == semantic::SymbolId::Invalid)
            {
                for (std::size_t i = 0; i < types.size(); ++i)
                    expression(init.elements[i], types[i]);
                return;
            }
            for (auto& element : init.elements)
            {
                if (types.size() == 1)
                    expression(element, types.front());
                else
                {
                    auto& entry = static_cast<ast::ArrayInitializerExpr&>(*element);
                    for (std::size_t i = 0; i < types.size(); ++i)
                        expression(entry.elements[i], types[i]);
                }
            }
            return;
        }
        const auto* record = semantics.findType(type);
        const auto* array = record ? std::get_if<semantic::ArrayType>(record) : nullptr;
        for (auto& element : init.elements)
            expression(element, array ? array->component : TypeId::Invalid);
    }

    void NumberConversionLowering::operatorOperand(uptr<ast::Expr>& expr, PrimitiveType target)
    {
        expression(expr, phase == Phase::Operators ? internType(target) : TypeId::Invalid, Phase::Operators);
    }

    void NumberConversionLowering::condition(uptr<ast::Expr>& expr)
    {
        operatorOperand(expr, PrimitiveType::Boolean);
    }

    void NumberConversionLowering::arrayIndex(uptr<ast::Expr>& expr)
    {
        operatorOperand(expr, PrimitiveType::Int);
    }

    void NumberConversionLowering::expression(uptr<ast::Expr>& expr)
    {
        expression(expr, TypeId::Invalid);
    }

    void NumberConversionLowering::expression(uptr<ast::Expr>& expr, TypeId target, Phase targetPhase)
    {
        if (!expr)
            return;
        const TypeId type = expressionType(*expr);
        const auto checkRead = [&](TypeId runtime)
        {
            if (runtime == TypeId::Invalid || !needsCheckCast(runtime, type))
                return;
            // An erased generic result only needs to satisfy the receiving context.
            // Unboxing and receiver expressions still need the resolved type.
            const auto* context = semantics.findType(target);
            const auto required = context && targetPhase == Phase::Context
                && (std::holds_alternative<semantic::DeclaredType>(*context)
                    || std::holds_alternative<semantic::ArrayType>(*context)) ? target : type;
            if (needsCheckCast(runtime, required))
                wrap(expr, ast::ConversionKind::CheckCast, required);
        };
        if (auto* conversion = dynamic_cast<ast::ConversionExpr*>(expr.get()))
        {
            expression(conversion->value);
        } else if (auto* call = dynamic_cast<ast::CallExpr*>(expr.get()))
        {
            LoweringWalker::expression(expr);
            if (const auto bound = semantics.findExecutableCall(*call); phase == Phase::Context && bound)
                checkRead(bound->executable.returnType);
        } else if (auto* loweredUpdate = dynamic_cast<ast::UpdateExpr*>(expr.get()))
        {
            lvalue(loweredUpdate->target);
            expression(loweredUpdate->value);
        } else if (auto* assignment = dynamic_cast<ast::AssignExpr*>(expr.get());
            phase == Phase::Context && assignment && assignment->op != ast::AssignOp::Assign && type != TypeId::Invalid)
        {
            update(expr, smove(assignment->left), smove(assignment->right), assignment->op, false);
        } else if (auto* increment = dynamic_cast<ast::IncDecExpr*>(expr.get());
            phase == Phase::Context && increment && type != TypeId::Invalid)
        {
            auto one = makeUniq<ast::IntExpr>();
            one->value = 1;
            semantics.expressions.emplace(one.get(), semantic::ExpressionInfo{
                .type = internType(PrimitiveType::Int), .constantValue = jint{1}
            });
            const auto op = increment->op == ast::IncDecOp::PlusPlus ? ast::AssignOp::PlusAssign : ast::AssignOp::MinusAssign;
            update(expr, smove(increment->operand), smove(one), op, increment->isPostfix);
        } else if (auto* binary = dynamic_cast<ast::BinaryExpr*>(expr.get()))
        {
            binaryOperands(*binary, type);
        } else if (auto* conditional = dynamic_cast<ast::ConditionalExpr*>(expr.get()))
        {
            condition(conditional->condition);
            expression(conditional->whenTrue, type, Phase::Operators);
            expression(conditional->whenFalse, type, Phase::Operators);
        } else if (auto* array = dynamic_cast<ast::NewArrayExpr*>(expr.get()))
        {
            for (auto& dimension : array->dimensions)
                arrayIndex(dimension.sizeExpr);
            if (array->initializer)
                arrayInitializer(*array->initializer, type);
        } else if (auto* initializer = dynamic_cast<ast::ArrayInitializerExpr*>(expr.get()))
        {
            arrayInitializer(*initializer, target != TypeId::Invalid ? target : type);
        } else if (auto* unary = dynamic_cast<ast::UnaryExpr*>(expr.get()))
        {
            expression(unary->operand, type, Phase::Operators);
        } else if (dynamic_cast<ast::LambdaExpr*>(expr.get()))
        {
            const auto savedReturn = std::exchange(returnType, TypeId::Invalid);
            const auto savedYield = std::exchange(yieldType, TypeId::Invalid);
            LoweringWalker::expression(expr);
            returnType = savedReturn;
            yieldType = savedYield;
        } else if (auto* selection = dynamic_cast<ast::SwitchExpr*>(expr.get()))
        {
            expression(selection->selectorExpr);
            const auto savedYield = std::exchange(yieldType, type);
            for (auto& arm : selection->cases)
            {
                for (auto& label : arm.labels)
                {
                    for (auto& value : label.caseExprs)
                        expression(value);
                    condition(label.guardExpr);
                }
                expression(arm.ruleExpr, type);
                statement(arm.ruleStatement.get());
                for (auto& child : arm.statements)
                    statement(child.get());
            }
            yieldType = savedYield;
        } else
        {
            LoweringWalker::expression(expr);
            if (phase == Phase::Context)
                checkRead(runtimeReadType(*expr));
        }
        if (phase == targetPhase && target != TypeId::Invalid)
            convert(expr, target);
    }

    void NumberConversionLowering::statement(ast::Statement* node)
    {
        if (auto* ret = dynamic_cast<ast::ReturnStatement*>(node))
            expression(ret->value, returnType);
        else if (auto* yield = dynamic_cast<ast::YieldStatement*>(node))
            expression(yield->value, yieldType);
        else
            LoweringWalker::statement(node);
    }

    void NumberConversionLowering::declaration(ast::Decl& node)
    {
        if (auto* variable = dynamic_cast<ast::VariableDecl*>(&node))
        {
            for (auto& declarator : variable->declarators)
            {
                const auto id = semantics.findDeclarationId(declarator);
                expression(declarator.initializer, id ? semantics.requireVariable(*id).type : TypeId::Invalid);
            }
            return;
        }

        if (auto* method = dynamic_cast<ast::MethodDecl*>(&node))
        {
            const auto id = semantics.requireDeclarationId(*method);
            const auto savedReturn = std::exchange(returnType, semantics.requireExecutable(id).returnType);
            const auto savedYield = std::exchange(yieldType, TypeId::Invalid);
            LoweringWalker::declaration(node);
            returnType = savedReturn;
            yieldType = savedYield;
        } else
        {
            LoweringWalker::declaration(node);
        }
    }

    void ASTTransformer::castAndBoxNumbers(ast::ParserResult& parserResult)
    {
        NumberConversionLowering(semantics, NumberConversionLowering::Phase::Context).walk(parserResult.compilationUnit);
    }

    void ASTTransformer::promoteOperatorOperands(ast::ParserResult& parserResult)
    {
        NumberConversionLowering(semantics, NumberConversionLowering::Phase::Operators).walk(parserResult.compilationUnit);
    }
}
