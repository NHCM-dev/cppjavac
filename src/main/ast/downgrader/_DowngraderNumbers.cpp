#include "ASTDowngrader.h"

#include <algorithm>
#include <limits>
#include <stdexcept>
#include <type_traits>

namespace javac
{
    class NumberConversionLowering
    {
    public:
        enum class Phase { Context, Operators };

    private:
        using TypeId = semantic::TypeId;
        semantic::SemanticResult& semantics;
        const Phase phase;
        uint32_t lastTypeId = 0;

        template<class Record>
        TypeId internType(Record record);
        [[nodiscard]] TypeId expressionType(const ast::Expr& node) const;
        [[nodiscard]] const semantic::DeclaredType* declaredType(TypeId type) const;
        [[nodiscard]] TypeId erasureBound(TypeId type) const;
        [[nodiscard]] opt<PrimitiveType> wrapperPrimitive(TypeId type) const;
        [[nodiscard]] opt<PrimitiveType> operandPrimitive(TypeId type) const;
        void binaryOperands(ast::BinaryExpr& binary, TypeId result);
        void wrap(uptr<ast::Expr>& expr, ast::ConversionKind kind, TypeId target);
        void convert(uptr<ast::Expr>& expr, TypeId target);
        [[nodiscard]] bool needsCheckCast(TypeId runtime, TypeId resolved) const;
        void arguments(const ast::ASTNode& call, std::vector<uptr<ast::Expr>>& args);
        void arrayInitializer(ast::ArrayInitializerExpr& init, TypeId type);
        void switchCases(std::vector<ast::SwitchCase>& cases, TypeId returnType, TypeId yieldType, TypeId ruleType);
        void expression(uptr<ast::Expr>& expr, TypeId target = TypeId::Invalid,
            Phase targetPhase = Phase::Context);
        void operatorOperand(uptr<ast::Expr>& expr, PrimitiveType target);
        void statement(ast::Statement* node, TypeId returnType = TypeId::Invalid, TypeId yieldType = TypeId::Invalid);
        void declaration(ast::Decl& node);

    public:
        NumberConversionLowering(semantic::SemanticResult& semantics, Phase phase)
            : semantics(semantics), phase(phase) {}
        void lower(ast::ParserResult& parserResult);
    };

    template<class Record>
    semantic::TypeId NumberConversionLowering::internType(Record record)
    {
        for (const auto& [id, type] : semantics.types)
        {
            if (const auto* existing = std::get_if<Record>(&type))
            {
                if constexpr (std::is_same_v<Record, PrimitiveType>)
                {
                    if (*existing == record)
                        return id;
                } else if (existing->declaration == record.declaration && existing->arguments.empty()
                    && existing->enclosingType == TypeId::Invalid && !existing->isRaw)
                {
                    return id;
                }
            }
        }
        if (lastTypeId == std::numeric_limits<uint32_t>::max())
            throw std::length_error("No semantic type IDs available for conversion");
        const TypeId id{++lastTypeId};
        semantics.types.emplace(id, record);
        return id;
    }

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

    semantic::TypeId NumberConversionLowering::erasureBound(TypeId type) const
    {
        // Type variables and captures have at most one leftmost erasure bound.
        for (std::size_t i = 0; i < semantics.types.size(); ++i)
        {
            const auto* record = semantics.findType(type);
            if (!record)
                return TypeId::Invalid;
            if (const auto* variable = std::get_if<semantic::TypeVariable>(record))
            {
                const auto& bounds = semantics.requireTypeParameter(variable->declaration).upperBounds;
                type = bounds.empty() ? TypeId::Invalid : bounds.front();
            } else if (const auto* capture = std::get_if<semantic::CapturedType>(record))
            {
                type = capture->upperBound;
            } else if (const auto* intersection = std::get_if<semantic::IntersectionType>(record))
            {
                type = intersection->bounds.empty() ? TypeId::Invalid : intersection->bounds.front();
            } else
            {
                return type;
            }
        }
        return TypeId::Invalid;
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

    void NumberConversionLowering::switchCases(std::vector<ast::SwitchCase>& cases, TypeId returnType, TypeId yieldType,
        TypeId ruleType)
    {
        for (auto& arm : cases)
        {
            for (auto& label : arm.labels)
            {
                for (auto& value : label.caseExprs)
                    expression(value);
                if (label.guardExpr)
                    operatorOperand(label.guardExpr, PrimitiveType::Boolean);
            }
            expression(arm.ruleExpr, ruleType);
            statement(arm.ruleStatement.get(), returnType, yieldType);
            for (auto& child : arm.statements)
                statement(child.get(), returnType, yieldType);
        }
    }

    void NumberConversionLowering::operatorOperand(uptr<ast::Expr>& expr, PrimitiveType target)
    {
        expression(expr, phase == Phase::Operators ? internType(target) : TypeId::Invalid, Phase::Operators);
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
            expression(call->callee);
            arguments(*call, call->arguments);
            if (const auto bound = semantics.findExecutableCall(*call);
                phase == Phase::Context && bound && needsCheckCast(bound->executable.returnType, type))
            {
                wrap(expr, ast::ConversionKind::CheckCast, type);
            }
        } else if (auto* paren = dynamic_cast<ast::ParenExpr*>(expr.get()))
        {
            expression(paren->expression);
        } else if (auto* binary = dynamic_cast<ast::BinaryExpr*>(expr.get()))
        {
            binaryOperands(*binary, type);
        } else if (auto* member = dynamic_cast<ast::MemberAccessExpr*>(expr.get()))
        {
            expression(member->receiver);
        } else if (auto* access = dynamic_cast<ast::ArrayAccessExpr*>(expr.get()))
        {
            expression(access->arrayExpr);
            operatorOperand(access->indexExpr, PrimitiveType::Int);
        } else if (auto* conditional = dynamic_cast<ast::ConditionalExpr*>(expr.get()))
        {
            operatorOperand(conditional->condition, PrimitiveType::Boolean);
            expression(conditional->whenTrue, type, Phase::Operators);
            expression(conditional->whenFalse, type, Phase::Operators);
        } else if (auto* creation = dynamic_cast<ast::NewExpr*>(expr.get()))
        {
            expression(creation->qualifier);
            arguments(*creation, creation->arguments);
            if (creation->members)
                for (auto& member : *creation->members)
                    declaration(*member);
        } else if (auto* array = dynamic_cast<ast::NewArrayExpr*>(expr.get()))
        {
            for (auto& dimension : array->dimensions)
                if (dimension.sizeExpr)
                    operatorOperand(dimension.sizeExpr, PrimitiveType::Int);
            if (array->initializer)
                arrayInitializer(*array->initializer, type);
        } else if (auto* initializer = dynamic_cast<ast::ArrayInitializerExpr*>(expr.get()))
        {
            arrayInitializer(*initializer, target != TypeId::Invalid ? target : type);
        } else if (auto* cast = dynamic_cast<ast::CastExpr*>(expr.get()))
        {
            expression(cast->value);
        } else if (auto* instanceOf = dynamic_cast<ast::InstanceOfExpr*>(expr.get()))
        {
            expression(instanceOf->value);
        } else if (auto* unary = dynamic_cast<ast::UnaryExpr*>(expr.get()))
        {
            expression(unary->operand, type, Phase::Operators);
        } else if (auto* inc = dynamic_cast<ast::IncDecExpr*>(expr.get()))
        {
            expression(inc->operand);
        } else if (auto* lambda = dynamic_cast<ast::LambdaExpr*>(expr.get()))
        {
            expression(lambda->exprBody);
            statement(lambda->blockBody.get());
        } else if (auto* ref = dynamic_cast<ast::MethodRefExpr*>(expr.get()))
        {
            expression(ref->exprQualifier);
        } else if (auto* selection = dynamic_cast<ast::SwitchExpr*>(expr.get()))
        {
            expression(selection->selectorExpr);
            switchCases(selection->cases, TypeId::Invalid, type, type);
        }
        if (phase == targetPhase && target != TypeId::Invalid)
            convert(expr, target);
    }

    void NumberConversionLowering::statement(ast::Statement* node, TypeId returnType,
        TypeId yieldType)
    {
        const auto visit = [&](ast::Statement* child) { statement(child, returnType, yieldType); };
        if (auto* block = dynamic_cast<ast::BlockStatement*>(node))
        {
            for (auto& child : block->statements)
                visit(child.get());
        } else if (auto* decl = dynamic_cast<ast::DeclStatement*>(node))
        {
            declaration(*decl->declaration);
        } else if (auto* expr = dynamic_cast<ast::ExprStatement*>(node))
        {
            expression(expr->expression);
        } else if (auto* call = dynamic_cast<ast::ConstructorCallStatement*>(node))
        {
            expression(call->qualifier);
            arguments(*call, call->arguments);
        } else if (auto* ret = dynamic_cast<ast::ReturnStatement*>(node))
        {
            expression(ret->value, returnType);
        } else if (auto* yield = dynamic_cast<ast::YieldStatement*>(node))
        {
            expression(yield->value, yieldType);
        } else if (auto* branch = dynamic_cast<ast::IfStatement*>(node))
        {
            operatorOperand(branch->condition, PrimitiveType::Boolean);
            visit(branch->thenBranch.get());
            visit(branch->elseBranch.get());
        } else if (auto* loop = dynamic_cast<ast::WhileStatement*>(node))
        {
            operatorOperand(loop->condition, PrimitiveType::Boolean);
            visit(loop->body.get());
        } else if (auto* loop = dynamic_cast<ast::DoWhileStatement*>(node))
        {
            visit(loop->body.get());
            operatorOperand(loop->condition, PrimitiveType::Boolean);
        } else if (auto* loop = dynamic_cast<ast::ForStatement*>(node))
        {
            if (loop->initializerDecl)
                declaration(*loop->initializerDecl);
            for (auto& expr : loop->initializerExprs)
                expression(expr);
            if (loop->condition)
                operatorOperand(loop->condition, PrimitiveType::Boolean);
            for (auto& expr : loop->updateExprs)
                expression(expr);
            visit(loop->body.get());
        } else if (auto* loop = dynamic_cast<ast::EnhancedForStatement*>(node))
        {
            expression(loop->iterableExpr);
            visit(loop->body.get());
        } else if (auto* labeled = dynamic_cast<ast::LabeledStatement*>(node))
        {
            visit(labeled->statement.get());
        } else if (auto* selection = dynamic_cast<ast::SwitchStatement*>(node))
        {
            expression(selection->selectorExpr);
            switchCases(selection->cases, returnType, yieldType, TypeId::Invalid);
        } else if (auto* guarded = dynamic_cast<ast::TryStatement*>(node))
        {
            for (auto& resource : guarded->resources)
            {
                if (resource.resourceDecl)
                    declaration(*resource.resourceDecl);
                expression(resource.referenceExpr);
            }
            visit(guarded->tryBlock.get());
            for (auto& handler : guarded->catches)
                visit(handler.body.get());
            visit(guarded->finallyBlock.get());
        } else if (auto* thrown = dynamic_cast<ast::ThrowStatement*>(node))
        {
            expression(thrown->value);
        } else if (auto* sync = dynamic_cast<ast::SynchronizedStatement*>(node))
        {
            expression(sync->monitorExpr);
            visit(sync->body.get());
        } else if (auto* check = dynamic_cast<ast::AssertStatement*>(node))
        {
            operatorOperand(check->condition, PrimitiveType::Boolean);
            expression(check->message);
        }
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
        } else if (auto* method = dynamic_cast<ast::MethodDecl*>(&node))
        {
            const auto id = semantics.requireDeclarationId(*method);
            statement(method->body.get(), semantics.requireExecutable(id).returnType);
        } else if (auto* constructor = dynamic_cast<ast::ConstructorDecl*>(&node))
        {
            statement(constructor->body.get());
        } else if (auto* initializer = dynamic_cast<ast::InitializerDecl*>(&node))
        {
            statement(initializer->body.get());
        } else if (auto* constant = dynamic_cast<ast::EnumConstantDecl*>(&node))
        {
            arguments(*constant, constant->constructorArgs);
            if (constant->members)
                for (auto& member : *constant->members)
                    declaration(*member);
        } else if (auto* type = dynamic_cast<ast::TypeDecl*>(&node))
        {
            if (auto* enumType = dynamic_cast<ast::EnumDecl*>(type))
                for (auto& constant : enumType->constants)
                    declaration(constant);
            for (auto& member : type->members)
                declaration(*member);
        }
    }

    void NumberConversionLowering::lower(ast::ParserResult& parserResult)
    {
        lastTypeId = 0;
        for (const auto& entry : semantics.types)
            lastTypeId = std::max(lastTypeId, static_cast<uint32_t>(entry.first));

        for (auto& topLevel : parserResult.compilationUnit.decls)
        {
            declaration(*topLevel);
        }
    }

    void ASTDowngrader::castAndBoxNumbers(ast::ParserResult& parserResult)
    {
        NumberConversionLowering(semantics, NumberConversionLowering::Phase::Context).lower(parserResult);
    }

    void ASTDowngrader::promoteOperatorOperands(ast::ParserResult& parserResult)
    {
        NumberConversionLowering(semantics, NumberConversionLowering::Phase::Operators).lower(parserResult);
    }
}
