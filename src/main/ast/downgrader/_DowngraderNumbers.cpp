#include "ASTDowngrader.h"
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

    private:
        const Phase phase;
        TypeId returnType = TypeId::Invalid;
        TypeId yieldType = TypeId::Invalid;

        [[nodiscard]] TypeId expressionType(const ast::Expr& node) const;
        [[nodiscard]] const semantic::DeclaredType* declaredType(TypeId type) const;
        [[nodiscard]] opt<PrimitiveType> wrapperPrimitive(TypeId type) const;
        [[nodiscard]] opt<PrimitiveType> operandPrimitive(TypeId type) const;
        void binaryOperands(ast::BinaryExpr& binary, TypeId result);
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

    void NumberConversionLowering::binaryOperands(ast::BinaryExpr& binary, TypeId result)
    {
        if (const auto* assignment = dynamic_cast<const ast::AssignExpr*>(&binary))
        {
            expression(binary.left);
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
            if (const auto distance = operandPrimitive(expressionType(*binary.right)))
                rightTarget = internType(std::max(*distance, PrimitiveType::Int));
        } else if (const auto* record = semantics.findType(result);
            record && std::holds_alternative<PrimitiveType>(*record))
        {
            // Arithmetic, bitwise and logical operators have the promoted operand type as their result.
            leftTarget = rightTarget = result;
        }
        expression(binary.left, leftTarget, Phase::Operators);
        expression(binary.right, rightTarget, Phase::Operators);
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
        if (auto* conversion = dynamic_cast<ast::ConversionExpr*>(expr.get()))
        {
            if (phase == Phase::Operators)
                expression(conversion->value);
        } else if (auto* call = dynamic_cast<ast::CallExpr*>(expr.get()))
        {
            LoweringWalker::expression(expr);
            if (const auto bound = semantics.findExecutableCall(*call);
                phase == Phase::Context && bound && needsCheckCast(bound->executable.returnType, type))
            {
                wrap(expr, ast::ConversionKind::CheckCast, type);
            }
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

    void ASTDowngrader::castAndBoxNumbers(ast::ParserResult& parserResult)
    {
        NumberConversionLowering(semantics, NumberConversionLowering::Phase::Context).walk(parserResult.compilationUnit);
    }

    void ASTDowngrader::promoteOperatorOperands(ast::ParserResult& parserResult)
    {
        NumberConversionLowering(semantics, NumberConversionLowering::Phase::Operators).walk(parserResult.compilationUnit);
    }
}
