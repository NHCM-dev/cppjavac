#include "Parser.h"

#include <algorithm>
#include <utility>

#include "ParserException.h"

namespace javac::ast
{
    using lex::SymbolType;
    using lex::Token;
    using lex::TokenType;

    std::vector<Annotation> Parser::parseAnnotations()
    {
        std::vector<Annotation> annotations;
        while (canBeAnnotation())
        {
            annotations.push_back(parseAnnotation());
        }
        return annotations;
    }

    Annotation Parser::parseAnnotation()
    {
        Annotation annotation;
        annotation.range = expectSymbol(SymbolType::AtSign).range;

        const auto& firstName = expectIdentifier();
        annotation.name = firstName.content;
        annotation.range->end = firstName.range.end;
        while (matchSymbol(SymbolType::Dot))
        {
            const auto& part = expectIdentifier();
            annotation.name += u'.';
            annotation.name += part.content;
            annotation.range->end = part.range.end;
        }

        if (matchSymbol(SymbolType::LParen))
        {
            if (checkIdentifier() && peek(1).symbol == SymbolType::Assign)
            {
                do
                {
                    annotation.arguments.push_back(parseAnnotationArg());
                } while (matchSymbol(SymbolType::Comma));
            }
            else if (!checkSymbol(SymbolType::RParen))
            {
                AnnotationArg arg;
                arg.value = parseElementValue();
                arg.range = arg.value->range;
                annotation.arguments.push_back(smove(arg));
            }

            annotation.range->end = expectSymbol(SymbolType::RParen).range.end;
        }

        return annotation;
    }

    uptr<Expr> Parser::parseElementValue()
    {
        if (checkSymbol(SymbolType::AtSign))
        {
            return makeUniq<Annotation>(parseAnnotation());
        }

        if (checkSymbol(SymbolType::LBrace))
        {
            return parseElementArray();
        }

        return parseElementExpr();
    }

    uptr<Expr> Parser::parseElementArray()
    {
        auto arrayInitializer = makeUniq<ArrayInitializerExpr>();
        arrayInitializer->range = expectSymbol(SymbolType::LBrace).range;
        if (!checkSymbol(SymbolType::RBrace) && !matchSymbol(SymbolType::Comma))
        {
            do
            {
                arrayInitializer->elements.push_back(parseElementValue());
            } while (matchSymbol(SymbolType::Comma) && !checkSymbol(SymbolType::RBrace));
        }
        arrayInitializer->range->end = expectSymbol(SymbolType::RBrace).range.end;
        return arrayInitializer;
    }

    static bool isQualifiedName(const Expr& expr, ustr* name = nullptr)
    {
        if (const auto* identifier = dynamic_cast<const NameExpr*>(&expr))
        {
            if (name)
            {
                *name = identifier->name;
            }
            return true;
        }
        const auto* field = dynamic_cast<const MemberAccessExpr*>(&expr);
        if (!field || !isQualifiedName(*field->receiver, name))
        {
            return false;
        }
        if (name)
        {
            *name += u'.';
            *name += field->name;
        }
        return true;
    }

    static bool canBeConstant(const Expr& expr, bool annotationElement)
    {
        if (const auto* paren = dynamic_cast<const ParenExpr*>(&expr))
        {
            return canBeConstant(*paren->expression, annotationElement);
        }
        if (const auto* unary = dynamic_cast<const UnaryExpr*>(&expr))
        {
            return canBeConstant(*unary->operand, annotationElement);
        }
        if (const auto* binary = dynamic_cast<const BinaryExpr*>(&expr))
        {
            return !dynamic_cast<const AssignExpr*>(binary)
                && canBeConstant(*binary->left, annotationElement)
                && canBeConstant(*binary->right, annotationElement);
        }
        if (const auto* conditional = dynamic_cast<const ConditionalExpr*>(&expr))
        {
            return canBeConstant(*conditional->condition, annotationElement)
                && canBeConstant(*conditional->whenTrue, annotationElement)
                && canBeConstant(*conditional->whenFalse, annotationElement);
        }
        if (const auto* cast = dynamic_cast<const CastExpr*>(&expr))
        {
            return cast->additionalBounds.empty() && canBeConstant(*cast->value, annotationElement);
        }
        return isQualifiedName(expr) || dynamic_cast<const IntExpr*>(&expr)
            || dynamic_cast<const LongExpr*>(&expr) || dynamic_cast<const FloatExpr*>(&expr)
            || dynamic_cast<const DoubleExpr*>(&expr) || dynamic_cast<const CharExpr*>(&expr)
            || dynamic_cast<const StringExpr*>(&expr) || dynamic_cast<const BooleanExpr*>(&expr)
            || (annotationElement && dynamic_cast<const ClassLiteralExpr*>(&expr));
    }

    uptr<Expr> Parser::parseElementExpr()
    {
        uptr<Expr> value = parseConditionalOperand(false);
        if (!canBeConstant(*value, true))
        {
            throw ParsingError(ParserExceptionType::InvalidConstantExpression,
                ParserErrorFormat::InvalidConstantExpression, value->range);
        }
        return value;
    }

    template<typename Number>
    static Number expectNumberLiteral(std::expected<Number, jcutils::NumberLiteralError> value, const Token& token)
    {
        if (value)
        {
            return *value;
        }
        if (value.error() == jcutils::NumberLiteralError::OutOfRange)
        {
            throw ParsingError(ParserExceptionType::OutOfRangeNumberLiteral, ParserErrorFormat::OutOfRangeNumberLiteral,
                token, {token});
        }
        throw ParsingError(ParserExceptionType::InvalidNumberLiteral, ParserErrorFormat::InvalidNumberLiteral,
            token, {token});
    }

    uptr<Expr> Parser::parseBasicLiteral(bool negative)
    {
        const Token& token = peek();
        switch (token.tokenType)
        {
            case TokenType::IntegerLiteral:
            {
                const auto number = expectNumberLiteral(
                    jcutils::int64FromString(negative ? u"-" + token.content : token.content), token);

                if (jcutils::int64IsLong(number, token.content))
                {
                    LongExpr longExpr;
                    longExpr.value = number;
                    longExpr.range = advance().range;
                    return makeUniq<LongExpr>(longExpr);
                }
                IntExpr intExpr;
                intExpr.value = static_cast<int32_t>(number);
                intExpr.range = advance().range;
                return makeUniq<IntExpr>(intExpr);
            }
            case TokenType::FloatLiteral:
            {
                if (jcutils::is32Float(token.content))
                {
                    FloatExpr floatExpr;
                    floatExpr.value = expectNumberLiteral(jcutils::floatFromString(token.content), token);
                    floatExpr.range = advance().range;
                    return makeUniq<FloatExpr>(floatExpr);
                }

                DoubleExpr doubleExpr;
                doubleExpr.value = expectNumberLiteral(jcutils::doubleFromString(token.content), token);
                doubleExpr.range = advance().range;
                return makeUniq<DoubleExpr>(doubleExpr);
            }
            case TokenType::StringLiteral:
            {
                StringExpr stringExpr;
                stringExpr.value = token.content;
                stringExpr.textBlock = token.range.begin.line != token.range.end.line;
                stringExpr.range = advance().range;
                return makeUniq<StringExpr>(stringExpr);
            }
            case TokenType::CharacterLiteral:
            {
                CharExpr charExpr;
                charExpr.value = token.content.front();
                charExpr.range = advance().range;
                return makeUniq<CharExpr>(charExpr);
            }
            case TokenType::BooleanLiteral:
            {
                BooleanExpr boolExpr;
                boolExpr.value = jcutils::boolFromString(token.content);
                boolExpr.range = advance().range;
                return makeUniq<BooleanExpr>(boolExpr);
            }
            case TokenType::NullLiteral:
            {
                NullExpr nullExpr;
                nullExpr.range = advance().range;
                return makeUniq<NullExpr>(nullExpr);
            }
            default:
            {
                throw ParsingError(ParserExceptionType::NotLiteral, ParserErrorFormat::NotLiteral, token, {token});
            }
        }
    }

    uptr<ClassLiteralExpr> Parser::parseClassLiteral()
    {
        const auto start = tokenPointer;
        TypeNode node;

        const auto finishType = [this, &node, start]
        {
            node.range = rangeFrom(start);
            if (node.objectType != ObjectType::Void)
            {
                auto dimensions = parseArrayDimension(false);
                if (!dimensions.empty())
                {
                    TypeNode array;
                    array.objectType = ObjectType::Array;
                    array.elementType = makeUniq<TypeNode>(smove(node));
                    array.range = SourceRange{array.elementType->range->begin, dimensions.back().range->end};
                    array.dimensions = smove(dimensions);
                    node = smove(array);
                }
            }

            expectSymbol(SymbolType::Dot);
            expectKeyword(CLASS);
            auto literal = makeUniq<ClassLiteralExpr>();
            literal->type = smove(node);
            literal->range = rangeFrom(start);
            return literal;
        };

        const auto settlePrimitive = [&node](PrimitiveType type)
        {
            node.objectType = ObjectType::Primitive;
            node.primitiveType = type;
        };

        if (matchKeyword(VOID))
        {
            node.objectType = ObjectType::Void;
            return finishType();
        }
        if (matchKeyword(BOOLEAN))
        {
            settlePrimitive(PrimitiveType::Boolean);
            return finishType();
        }
        if (matchKeyword(BYTE))
        {
            settlePrimitive(PrimitiveType::Byte);
            return finishType();
        }
        if (matchKeyword(SHORT))
        {
            settlePrimitive(PrimitiveType::Short);
            return finishType();
        }
        if (matchKeyword(CHAR))
        {
            settlePrimitive(PrimitiveType::Char);
            return finishType();
        }
        if (matchKeyword(INT))
        {
            settlePrimitive(PrimitiveType::Int);
            return finishType();
        }
        if (matchKeyword(LONG))
        {
            settlePrimitive(PrimitiveType::Long);
            return finishType();
        }
        if (matchKeyword(FLOAT))
        {
            settlePrimitive(PrimitiveType::Float);
            return finishType();
        }
        if (matchKeyword(DOUBLE))
        {
            settlePrimitive(PrimitiveType::Double);
            return finishType();
        }

        while (true)
        {
            if (checkKeyword() && !checkIdentifier())
            {
                throw ParsingError(ParserExceptionType::KeywordInClassLiteral,
                    ParserErrorFormat::KeywordInClassLiteral, peek(), {peek()});
            }

            TypeNamePart namePart;
            const auto& name = expectIdentifier();
            namePart.name = name.content;
            namePart.range = name.range;

            if (checkSymbol(SymbolType::LAngleBracket))
            {
                throw ParsingError(ParserExceptionType::GenericInClassLiteral,
                    ParserErrorFormat::GenericInClassLiteral, peek());
            }

            node.nameParts.push_back(smove(namePart));
            if (!checkSymbol(SymbolType::Dot) || peek(1).keyword == CLASS)
            {
                const auto* keyword = findKeywordUtf16(name.content);
                if (keyword && keyword->isSupported(sourceLangLevel)
                    && (*keyword == VAR || *keyword == YIELD || *keyword == RECORD
                        || *keyword == SEALED || *keyword == PERMITS))
                {
                    throw ParsingError(ParserExceptionType::KeywordInClassLiteral,
                        ParserErrorFormat::KeywordInClassLiteral, name, {name});
                }
                break;
            }
            advance();
        }

        return finishType();
    }

    uptr<Expr> Parser::parseStatementExpression()
    {
        uptr<Expr> expression = parseValue();
        if (!dynamic_cast<const AssignExpr*>(expression.get())
            && !dynamic_cast<const IncDecExpr*>(expression.get())
            && !dynamic_cast<const CallExpr*>(expression.get())
            && !dynamic_cast<const NewExpr*>(expression.get()))
        {
            throw ParsingError(ParserExceptionType::ExpectStatementExpression,
                ParserErrorFormat::ExpectStatementExpression, expression->range);
        }
        return expression;
    }

    uptr<Expr> Parser::parseVariableInitializer()
    {
        if (checkSymbol(SymbolType::LBrace))
        {
            return parseArrayInitializerExpr();
        }
        return parseValue();
    }

    uptr<Expr> Parser::parseConstantValue()
    {
        uptr<Expr> value = parseConditionalOperand(false);
        if (!canBeConstant(*value, false))
        {
            throw ParsingError(ParserExceptionType::InvalidConstantExpression,
                ParserErrorFormat::InvalidConstantExpression, value->range);
        }
        return value;
    }

    uptr<Expr> Parser::parseValue()
    {
        return parseAssignExpr();
    }

    bool Parser::checkLambda() const
    {
        if (!langLevelMeet(LangLevel::Eight))
        {
            return false;
        }
        if (checkIdentifier() || (allowUnnamedVariables() && checkKeyword(UNDERSCORE)))
        {
            return peek(1).symbol == SymbolType::Arrow;
        }
        if (!checkSymbol(SymbolType::LParen))
        {
            return false;
        }

        size_t depth = 1;
        for (size_t offset = 1; peek(offset).tokenType != TokenType::EndOfFile; ++offset)
        {
            const auto symbol = peek(offset).symbol;
            if (symbol == SymbolType::LParen)
            {
                ++depth;
            }
            else if (symbol == SymbolType::RParen && --depth == 0)
            {
                return peek(offset + 1).symbol == SymbolType::Arrow;
            }
        }
        return false;
    }

    bool Parser::checkCast()
    {
        return lookAhead([this]
        {
            std::vector<TypeNode> bounds;
            const auto type = parseCastType(bounds);
            const Token& next = peek();
            if (next.symbol == SymbolType::Plus || next.symbol == SymbolType::Minus
                || next.symbol == SymbolType::PlusPlus || next.symbol == SymbolType::MinusMinus)
            {
                return type.objectType == ObjectType::Primitive;
            }
            return next.canBeIdentifier || next.tokenType == TokenType::IntegerLiteral
                || next.tokenType == TokenType::FloatLiteral || next.tokenType == TokenType::StringLiteral
                || next.tokenType == TokenType::CharacterLiteral || next.tokenType == TokenType::BooleanLiteral
                || next.tokenType == TokenType::NullLiteral || next.keyword == NEW || next.keyword == THIS
                || next.keyword == SUPER || next.keyword == SWITCH || next.keyword == VOID
                || (next.keyword && primitiveTypeFromKeyword(*next.keyword)) || next.symbol == SymbolType::AtSign
                || next.symbol == SymbolType::LParen || next.symbol == SymbolType::Bang || next.symbol == SymbolType::Tilde;
        });
    }

    bool Parser::checkClassLiteral() const
    {
        if (checkKeyword(VOID) || (checkKeyword() && primitiveTypeFromKeyword(*peek().keyword)))
        {
            return true;
        }
        if (!checkIdentifier())
        {
            return false;
        }

        size_t offset = 1;
        while (peek(offset).symbol == SymbolType::Dot && peek(offset + 1).canBeIdentifier
            && peek(offset + 1).keyword != CLASS)
        {
            offset += 2;
        }
        while (peek(offset).symbol == SymbolType::LBracket && peek(offset + 1).symbol == SymbolType::RBracket)
        {
            offset += 2;
        }
        return peek(offset).symbol == SymbolType::Dot && peek(offset + 1).keyword == CLASS;
    }

    uptr<Expr> Parser::parseArithmeticExpr()
    {
        uptr<Expr> left = parseMultiplicativeExpr();
        while (checkSymbol(SymbolType::Plus) || checkSymbol(SymbolType::Minus))
        {
            const ArithmeticOp op = advance().symbol == SymbolType::Plus
                ? ArithmeticOp::Add : ArithmeticOp::Minus;
            uptr<ArithmeticExpr> expr = makeUniq<ArithmeticExpr>();
            expr->op = op;
            expr->left = smove(left);
            expr->right = parseMultiplicativeExpr();
            expr->range = SourceRange{expr->left->range->begin, expr->right->range->end};
            left = smove(expr);
        }
        return left;
    }

    uptr<Expr> Parser::parseUnaryExpr()
    {
        if (checkSymbol(SymbolType::PlusPlus) || checkSymbol(SymbolType::MinusMinus))
        {
            return parseIncDecExpr();
        }

        const auto start = tokenPointer;
        UnaryOp op;
        if (matchSymbol(SymbolType::Plus))
        {
            op = UnaryOp::Plus;
        }
        else if (matchSymbol(SymbolType::Minus))
        {
            // The two minimum decimal literals are only legal as operands of unary minus.
            if (peek().tokenType == TokenType::IntegerLiteral)
            {
                auto spelling = peek().content;
                std::erase(spelling, u'_');
                if (spelling == u"2147483648" || spelling == u"9223372036854775808L"
                    || spelling == u"9223372036854775808l")
                {
                    auto literal = parseBasicLiteral(true);
                    literal->range = rangeFrom(start);
                    return literal;
                }
            }
            op = UnaryOp::Minus;
        }
        else if (matchSymbol(SymbolType::Bang))
        {
            op = UnaryOp::Not;
        }
        else if (matchSymbol(SymbolType::Tilde))
        {
            op = UnaryOp::Complement;
        }
        else
        {
            if (checkSymbol(SymbolType::LParen) && checkCast())
            {
                return parseCastExpr();
            }
            uptr<Expr> value = parseArithmeticOperand();
            if (checkSymbol(SymbolType::PlusPlus) || checkSymbol(SymbolType::MinusMinus))
            {
                return parseIncDecExpr(smove(value));
            }
            return value;
        }

        uptr<UnaryExpr> expr = makeUniq<UnaryExpr>();
        expr->op = op;
        expr->operand = parseUnaryExpr();
        expr->range = rangeFrom(start);
        return expr;
    }

    uptr<Expr> Parser::parseMultiplicativeExpr()
    {
        uptr<Expr> left = parseUnaryExpr();
        while (checkSymbol(SymbolType::Star)
            || checkSymbol(SymbolType::Slash)
            || checkSymbol(SymbolType::Percent))
        {
            const SymbolType symbol = *advance().symbol;
            ArithmeticOp op = ArithmeticOp::Modulo;
            if (symbol == SymbolType::Star)
            {
                op = ArithmeticOp::Multiply;
            }
            else if (symbol == SymbolType::Slash)
            {
                op = ArithmeticOp::Divide;
            }

            uptr<ArithmeticExpr> expr = makeUniq<ArithmeticExpr>();
            expr->op = op;
            expr->left = smove(left);
            expr->right = parseUnaryExpr();
            expr->range = SourceRange{expr->left->range->begin, expr->right->range->end};
            left = smove(expr);
        }
        return left;
    }

    uptr<Expr> Parser::parseArithmeticOperand(bool constructorQualifier)
    {
        const auto start = tokenPointer;
        uptr<Expr> value;
        if (checkSymbol(SymbolType::LBrace) && (extensionEnabled(JavacExtension::AllowImplicitNewArray)
            || extensionEnabled(JavacExtension::AllowImplicitNewCollection)
            || extensionEnabled(JavacExtension::AllowImplicitNewRecord)
            || extensionEnabled(JavacExtension::AllowStructureBinding)))
        {
            auto array = parseArrayInitializerExpr();
            array->implicitCreation = true;
            value = smove(array);
        }
        else if (startsNewExpression())
        {
            const bool classCreation = lookAhead([this]
            {
                advance();
                if (checkSymbol(SymbolType::LAngleBracket))
                {
                    return true;
                }
                parseTypeNode({}, nullptr, true, false);
                return checkSymbol(SymbolType::LParen);
            });
            if (classCreation)
            {
                value = parseNewExpr(nullptr);
            }
            else
            {
                value = parseNewArrayExpr();
            }
        }
        else if (langLevelMeet(LangLevel::Eight) && (checkIdentifier() || canBeAnnotation()
            || (checkKeyword() && primitiveTypeFromKeyword(*peek().keyword))) && lookAhead([this]
        {
            const auto type = parseTypeNode();
            return (type.objectType != ObjectType::Class || hasTypeAnnotations(type)) && checkSymbol(SymbolType::DoubleColon);
        }))
        {
            return parseMethodRefExpr(nullptr, parseTypeNode());
        }
        else if (checkClassLiteral())
        {
            value = parseClassLiteral();
        }
        else if (checkSymbol(SymbolType::LParen))
        {
            value = parseParenExpr();
        }
        else if (langLevelMeet(LangLevel::Fourteen) && checkKeyword(SWITCH)
            && (!checkIdentifier() || peek(1).symbol == SymbolType::LParen))
        {
            value = parseSwitchExpr();
        }
        else if (checkKeyword(THIS))
        {
            value = parseThisExpr();
        }
        else if (checkKeyword(SUPER))
        {
            value = parseSuperExpr();
        }
        else if (checkIdentifier())
        {
            value = parseNameExpr();
        }
        else
        {
            value = parseBasicLiteral();
        }

        for (;;)
        {
            value->range = rangeFrom(start);
            if (checkSymbol(SymbolType::Dot))
            {
                if (constructorQualifier && lookAhead([this]
                {
                    advance();
                    if (checkSymbol(SymbolType::LAngleBracket))
                    {
                        parseExplicitTypeArgs();
                    }
                    return checkKeyword(SUPER) && peek(1).symbol == SymbolType::LParen;
                }))
                {
                    return value;
                }
                if (startsNewExpression(1))
                {
                    advance();
                    value = parseNewExpr(smove(value));
                }
                else if (peek(1).keyword == THIS || peek(1).keyword == SUPER)
                {
                    ustr qualifier;
                    if (!isQualifiedName(*value, &qualifier))
                    {
                        throw ParsingError(ParserExceptionType::UnsupportedExpression,
                            ParserErrorFormat::InvalidQualifiedThisOrSuper, value->range);
                    }
                    advance();
                    if (checkKeyword(THIS))
                    {
                        value = parseThisExpr(smove(qualifier));
                    }
                    else
                    {
                        value = parseSuperExpr(smove(qualifier));
                    }
                }
                else if (peek(1).symbol == SymbolType::LAngleBracket)
                {
                    advance();
                    auto typeArguments = parseExplicitTypeArgs();
                    auto field = makeUniq<MemberAccessExpr>();
                    field->receiver = smove(value);
                    field->name = expectIdentifier().content;
                    field->range = rangeFrom(start);
                    value = parseCallExpr(smove(field), smove(typeArguments));
                }
                else
                {
                    value = parseMemberAccessExpr(smove(value));
                }
            }
            else if (checkSymbol(SymbolType::LParen)
                && (dynamic_cast<const NameExpr*>(value.get()) || dynamic_cast<const MemberAccessExpr*>(value.get())))
            {
                value = parseCallExpr(smove(value));
            }
            else if (checkSymbol(SymbolType::LBracket))
            {
                value = parseArrayAccessExpr(smove(value));
            }
            else if (checkSymbol(SymbolType::DoubleColon) && langLevelMeet(LangLevel::Eight))
            {
                return parseMethodRefExpr(smove(value));
            }
            else
            {
                if (dynamic_cast<const SuperExpr*>(value.get()))
                {
                    throw ParsingError(ParserExceptionType::UnsupportedExpression,
                        ParserErrorFormat::ExpectSuperSuffix, peek());
                }
                return value;
            }
        }
    }

    uptr<IncDecExpr> Parser::parseIncDecExpr(uptr<Expr> value)
    {
        const auto start = tokenPointer;
        IncDecOp op;
        if (matchSymbol(SymbolType::PlusPlus))
        {
            op = IncDecOp::PlusPlus;
        }
        else if (matchSymbol(SymbolType::MinusMinus))
        {
            op = IncDecOp::MinusMinus;
        }
        else
        {
            throw ParsingError(ParserExceptionType::ExpectIncDecSymbol,
                ParserErrorFormat::ExpectIncDecSymbol, peek());
        }

        uptr<IncDecExpr> expr = makeUniq<IncDecExpr>();
        expr->op = op;
        expr->isPostfix = static_cast<bool>(value);
        expr->operand = expr->isPostfix ? smove(value) : parseUnaryExpr();
        expr->range = rangeFrom(start);
        if (expr->isPostfix)
        {
            expr->range->begin = expr->operand->range->begin;
        }
        return expr;
    }

    uptr<Expr> Parser::parseAssignExpr(bool allowLambda)
    {
        if (allowLambda && checkLambda())
        {
            return parseLambdaExpr();
        }
        uptr<Expr> left = parseConditionalOperand(allowLambda);
        const opt<SymbolType> symbol = peek().symbol;
        if (!symbol)
        {
            return left;
        }
        AssignOp op;
        switch (*symbol)
        {
            case SymbolType::Assign: op = AssignOp::Assign; break;
            case SymbolType::PlusAssign: op = AssignOp::PlusAssign; break;
            case SymbolType::MinusAssign: op = AssignOp::MinusAssign; break;
            case SymbolType::StarAssign: op = AssignOp::StarAssign; break;
            case SymbolType::SlashAssign: op = AssignOp::SlashAssign; break;
            case SymbolType::PercentAssign: op = AssignOp::PercentAssign; break;
            case SymbolType::AmpersandAssign: op = AssignOp::AmpersandAssign; break;
            case SymbolType::PipeAssign: op = AssignOp::PipeAssign; break;
            case SymbolType::CaretAssign: op = AssignOp::CaretAssign; break;
            case SymbolType::LeftShiftAssign: op = AssignOp::LeftShiftAssign; break;
            case SymbolType::RightShiftAssign: op = AssignOp::RightShiftAssign; break;
            case SymbolType::UnsignedRightShiftAssign: op = AssignOp::UnsignedRightShiftAssign; break;
            default: return left;
        }

        const Expr* target = left.get();
        while (const auto* paren = dynamic_cast<const ParenExpr*>(target))
        {
            target = paren->expression.get();
        }
        if (!dynamic_cast<const NameExpr*>(target)
            && !dynamic_cast<const MemberAccessExpr*>(target)
            && !dynamic_cast<const ArrayAccessExpr*>(target))
        {
            throw ParsingError(ParserExceptionType::InvalidAssignmentTarget,
                ParserErrorFormat::InvalidAssignmentTarget, left->range);
        }
        advance();

        uptr<AssignExpr> expr = makeUniq<AssignExpr>();
        expr->op = op;
        expr->left = smove(left);
        expr->right = parseAssignExpr(allowLambda);
        expr->range = SourceRange{expr->left->range->begin, expr->right->range->end};
        return expr;
    }

    uptr<Expr> Parser::parseConditionalOperand(bool allowLambda)
    {
        // An arrow after a case value or guard ends the switch label.
        parser_detail::RestoreCastLambda restore{allowCastLambda, std::exchange(allowCastLambda, allowLambda)};

        uptr<Expr> condition = parseBinaryExpr();
        if (checkSymbol(SymbolType::Question))
        {
            return parseConditionalExpr(smove(condition), allowLambda);
        }
        return condition;
    }

    uptr<Expr> Parser::parseBinaryExpr()
    {
        uptr<Expr> left = parseLogicalAndExpr();
        while (matchSymbol(SymbolType::PipePipe))
        {
            const LogicalOp op = LogicalOp::Or;
            uptr<LogicalExpr> expr = makeUniq<LogicalExpr>();
            expr->op = op;
            expr->left = smove(left);
            expr->right = parseLogicalAndExpr();
            expr->range = SourceRange{expr->left->range->begin, expr->right->range->end};
            left = smove(expr);
        }
        return left;
    }

    uptr<Expr> Parser::parseLogicalAndExpr()
    {
        uptr<Expr> left = parseBitwiseExpr();
        while (matchSymbol(SymbolType::AmpersandAmpersand))
        {
            const LogicalOp op = LogicalOp::And;
            uptr<LogicalExpr> expr = makeUniq<LogicalExpr>();
            expr->op = op;
            expr->left = smove(left);
            expr->right = parseBitwiseExpr();
            expr->range = SourceRange{expr->left->range->begin, expr->right->range->end};
            left = smove(expr);
        }
        return left;
    }

    uptr<Expr> Parser::parseBitwiseExpr()
    {
        uptr<Expr> left = parseBitwiseXorExpr();
        while (matchSymbol(SymbolType::Pipe))
        {
            const BitwiseOp op = BitwiseOp::Or;
            uptr<BitwiseExpr> expr = makeUniq<BitwiseExpr>();
            expr->op = op;
            expr->left = smove(left);
            expr->right = parseBitwiseXorExpr();
            expr->range = SourceRange{expr->left->range->begin, expr->right->range->end};
            left = smove(expr);
        }
        return left;
    }

    uptr<Expr> Parser::parseBitwiseXorExpr()
    {
        uptr<Expr> left = parseBitwiseAndExpr();
        while (matchSymbol(SymbolType::Caret))
        {
            const BitwiseOp op = BitwiseOp::Xor;
            uptr<BitwiseExpr> expr = makeUniq<BitwiseExpr>();
            expr->op = op;
            expr->left = smove(left);
            expr->right = parseBitwiseAndExpr();
            expr->range = SourceRange{expr->left->range->begin, expr->right->range->end};
            left = smove(expr);
        }
        return left;
    }

    uptr<Expr> Parser::parseBitwiseAndExpr()
    {
        uptr<Expr> left = parseCompareExpr();
        while (matchSymbol(SymbolType::Ampersand))
        {
            const BitwiseOp op = BitwiseOp::And;
            uptr<BitwiseExpr> expr = makeUniq<BitwiseExpr>();
            expr->op = op;
            expr->left = smove(left);
            expr->right = parseCompareExpr();
            expr->range = SourceRange{expr->left->range->begin, expr->right->range->end};
            left = smove(expr);
        }
        return left;
    }

    uptr<Expr> Parser::parseCompareExpr()
    {
        uptr<Expr> left = parseRelationalExpr();
        for (;;)
        {
            const opt<SymbolType> symbol = peek().symbol;
            if (!symbol)
            {
                return left;
            }
            CompareOp op;
            switch (*symbol)
            {
                case SymbolType::EqualEqual: op = CompareOp::Equal; break;
                case SymbolType::BangEqual: op = CompareOp::NotEqual; break;
                default: return left;
            }
            advance();
            uptr<CompareExpr> expr = makeUniq<CompareExpr>();
            expr->op = op;
            expr->left = smove(left);
            expr->right = parseRelationalExpr();
            expr->range = SourceRange{expr->left->range->begin, expr->right->range->end};
            left = smove(expr);
        }
    }

    uptr<Expr> Parser::parseRelationalExpr()
    {
        uptr<Expr> left = parseShiftExpr();
        for (;;)
        {
            if (checkKeyword(INSTANCEOF))
            {
                left = parseInstanceOfExpr(smove(left));
                continue;
            }
            const opt<SymbolType> symbol = peek().symbol;
            if (!symbol)
            {
                return left;
            }
            CompareOp op;
            switch (*symbol)
            {
                case SymbolType::LAngleBracket: op = CompareOp::Less; break;
                case SymbolType::LessEqual: op = CompareOp::LessEqual; break;
                case SymbolType::RAngleBracket: op = CompareOp::Greater; break;
                case SymbolType::GreaterEqual: op = CompareOp::GreaterEqual; break;
                default: return left;
            }
            advance();
            uptr<CompareExpr> expr = makeUniq<CompareExpr>();
            expr->op = op;
            expr->left = smove(left);
            expr->right = parseShiftExpr();
            expr->range = SourceRange{expr->left->range->begin, expr->right->range->end};
            left = smove(expr);
        }
    }

    uptr<Expr> Parser::parseShiftExpr()
    {
        uptr<Expr> left = parseArithmeticExpr();
        for (;;)
        {
            const opt<SymbolType> symbol = peek().symbol;
            if (!symbol)
            {
                return left;
            }
            ShiftOp op;
            switch (*symbol)
            {
                case SymbolType::LeftShift: op = ShiftOp::Left; break;
                case SymbolType::RightShift: op = ShiftOp::Right; break;
                case SymbolType::UnsignedRightShift: op = ShiftOp::UnsignedRight; break;
                default: return left;
            }
            advance();
            uptr<ShiftExpr> expr = makeUniq<ShiftExpr>();
            expr->op = op;
            expr->left = smove(left);
            expr->right = parseArithmeticExpr();
            expr->range = SourceRange{expr->left->range->begin, expr->right->range->end};
            left = smove(expr);
        }
    }

    uptr<ConditionalExpr> Parser::parseConditionalExpr(uptr<Expr> condition, bool allowLambda)
    {
        uptr<ConditionalExpr> expr = makeUniq<ConditionalExpr>();

        expr->condition = smove(condition);

        expectSymbol(SymbolType::Question);
        expr->whenTrue = parseAssignExpr(allowLambda);
        expectSymbol(SymbolType::Colon);
        expr->whenFalse = allowLambda && checkLambda() ? parseLambdaExpr() : parseConditionalOperand(allowLambda);
        expr->range = SourceRange{expr->condition->range->begin, expr->whenFalse->range->end};

        return expr;
    }


    uptr<NameExpr> Parser::parseNameExpr()
    {
        uptr<NameExpr> expr = makeUniq<NameExpr>();
        const auto& name = expectIdentifier();
        expr->name = name.content;
        expr->range = name.range;
        return expr;
    }

    uptr<ParenExpr> Parser::parseParenExpr()
    {
        uptr<ParenExpr> expr = makeUniq<ParenExpr>();

        expr->range = expectSymbol(SymbolType::LParen).range;
        if (checkSymbol(SymbolType::RParen))
        {
            throw ParsingError(ParserExceptionType::UnsupportedExpression,
                ParserErrorFormat::ExpectParenthesizedExpression, peek());
        }
        expr->expression = parseValue();
        expr->range->end = expectSymbol(SymbolType::RParen).range.end;

        return expr;
    }

    uptr<ThisExpr> Parser::parseThisExpr(ustr qualifier)
    {
        uptr<ThisExpr> expr = makeUniq<ThisExpr>();
        expr->range = expectKeyword(THIS).range;
        expr->qualifier = smove(qualifier);
        return expr;
    }

    uptr<SuperExpr> Parser::parseSuperExpr(ustr qualifier)
    {
        uptr<SuperExpr> expr = makeUniq<SuperExpr>();
        expr->range = expectKeyword(SUPER).range;
        expr->qualifier = smove(qualifier);
        return expr;
    }

    uptr<MemberAccessExpr> Parser::parseMemberAccessExpr(uptr<Expr> receiver)
    {
        uptr<MemberAccessExpr> expr = makeUniq<MemberAccessExpr>();

        expr->receiver = smove(receiver);

        expectSymbol(SymbolType::Dot);

        const Token& name = expectIdentifier();
        expr->name = name.content;
        expr->range = SourceRange{expr->receiver->range->begin, name.range.end};

        return expr;
    }

    uptr<ArrayAccessExpr> Parser::parseArrayAccessExpr(uptr<Expr> arrayExpr)
    {
        uptr<ArrayAccessExpr> expr = makeUniq<ArrayAccessExpr>();

        expr->arrayExpr = smove(arrayExpr);

        expectSymbol(SymbolType::LBracket);

        expr->indexExpr = parseValue();

        expr->range = SourceRange{expr->arrayExpr->range->begin, expectSymbol(SymbolType::RBracket).range.end};

        return expr;
    }

    std::vector<uptr<Expr>> Parser::parseArguments()
    {
        std::vector<uptr<Expr>> arguments;
        expectSymbol(SymbolType::LParen);
        if (!checkSymbol(SymbolType::RParen))
        {
            do
            {
                arguments.push_back(parseValue());
            } while (matchSymbol(SymbolType::Comma));
        }
        expectSymbol(SymbolType::RParen);
        return arguments;
    }

    std::vector<TypeNode> Parser::parseExplicitTypeArgs()
    {
        std::vector<TypeNode> arguments;
        expectSymbol(SymbolType::LAngleBracket);
        do
        {
            TypeNode argument = parseTypeNode();
            if (!jcutils::canGeneric(argument))
            {
                throw ParsingError(ParserExceptionType::InvalidExactGeneric,
                    ParserErrorFormat::InvalidExactGeneric, argument.range);
            }
            arguments.push_back(smove(argument));
        } while (matchSymbol(SymbolType::Comma));
        expectTypeClose();
        return arguments;
    }

    uptr<CallExpr> Parser::parseCallExpr(uptr<Expr> callee, std::vector<TypeNode> typeArguments)
    {
        uptr<CallExpr> expr = makeUniq<CallExpr>();
        const auto start = tokenPointer;
        expr->callee = smove(callee);
        expr->typeArguments = smove(typeArguments);
        expr->arguments = parseArguments();
        expr->range = SourceRange{expr->callee->range->begin, rangeFrom(start).end};
        return expr;
    }

    uptr<NewExpr> Parser::parseNewExpr(uptr<Expr> qualifier)
    {
        const auto start = tokenPointer;
        expectKeyword(NEW);

        uptr<NewExpr> expr = makeUniq<NewExpr>();
        expr->qualifier = smove(qualifier);
        if (checkSymbol(SymbolType::LAngleBracket))
        {
            expr->typeArguments = parseExplicitTypeArgs();
        }

        const Token typeStart = peek();
        expr->type = parseTypeNode({}, nullptr, expr->typeArguments.empty(), false);
        if (!jcutils::isActualClass(expr->type) || (expr->qualifier && expr->type.nameParts.size() != 1))
        {
            throw ParsingError(ParserExceptionType::InvalidClassInstanceCreationType,
                ParserErrorFormat::InvalidClassInstanceCreationType, typeStart);
        }
        for (const auto& part : expr->type.nameParts)
        {
            for (const auto& argument : part.typeArguments)
            {
                if (argument.genericType != GenericType::Exact)
                {
                    throw ParsingError(ParserExceptionType::InvalidClassInstanceCreationType,
                        ParserErrorFormat::InvalidClassInstanceCreationType, typeStart);
                }
            }
        }

        expr->arguments = parseArguments();
        if (checkSymbol(SymbolType::LBrace))
        {
            if (!langLevelMeet(LangLevel::Nine) && expr->type.nameParts.back().diamond)
            {
                throw ParsingError(ParserExceptionType::InvalidClassInstanceCreationType,
                    ParserErrorFormat::InvalidClassInstanceCreationType, typeStart);
            }
            parseTypeBody(expr->members.emplace(), {},
                jcutils::ClassDeclContext::Anonymous, jcutils::MethodDeclContext::Normal);
        }
        expr->range = rangeFrom(start);
        if (expr->qualifier)
        {
            expr->range->begin = expr->qualifier->range->begin;
        }
        return expr;
    }

    uptr<ArrayInitializerExpr> Parser::parseArrayInitializerExpr()
    {
        uptr<ArrayInitializerExpr> expr = makeUniq<ArrayInitializerExpr>();

        expr->range = expectSymbol(SymbolType::LBrace).range;
        const bool designated = extensionEnabled(JavacExtension::AllowImplicitNewRecord)
            && checkSymbol(SymbolType::Dot);
        if (!checkSymbol(SymbolType::RBrace) && !matchSymbol(SymbolType::Comma))
        {
            do
            {
                if (designated)
                {
                    expectSymbol(SymbolType::Dot);
                    expr->designators.push_back(expectIdentifier().content);
                    expectSymbol(SymbolType::Assign);
                }
                if (checkSymbol(SymbolType::LBrace))
                {
                    expr->elements.push_back(parseArrayInitializerExpr());
                }
                else
                {
                    expr->elements.push_back(parseValue());
                }
            } while (matchSymbol(SymbolType::Comma) && !checkSymbol(SymbolType::RBrace));
        }
        expr->range->end = expectSymbol(SymbolType::RBrace).range.end;

        return expr;
    }

    uptr<ArrayDimensionExpr> Parser::parseArrayDimensionExpr(std::vector<Annotation> annotations)
    {
        uptr<ArrayDimensionExpr> expr = makeUniq<ArrayDimensionExpr>();

        expr->annotations = smove(annotations);

        expr->range = expectSymbol(SymbolType::LBracket).range;
        if (!expr->annotations.empty())
        {
            expr->range->begin = expr->annotations.front().range->begin;
        }
        if (!checkSymbol(SymbolType::RBracket))
        {
            expr->sizeExpr = parseValue();
        }
        expr->range->end = expectSymbol(SymbolType::RBracket).range.end;

        return expr;
    }

    uptr<NewArrayExpr> Parser::parseNewArrayExpr()
    {
        uptr<NewArrayExpr> expr = makeUniq<NewArrayExpr>();

        expr->range = expectKeyword(NEW).range;

        const Token typeStart = peek();
        expr->elementType = parseTypeNode({}, nullptr, false, false);
        if (expr->elementType.objectType != ObjectType::Primitive && !jcutils::isActualClass(expr->elementType))
        {
            throw ParsingError(ParserExceptionType::InvalidArrayCreationType,
                ParserErrorFormat::InvalidArrayCreationType, typeStart);
        }

        bool hasSizedDimension = false;
        bool hasUnsizedDimension = false;
        do
        {
            std::vector<Annotation> annotations = parseAnnotations();
            const Token dimensionStart = peek();
            if (hasUnsizedDimension && checkSymbol(SymbolType::LBracket)
                && peek(1).symbol != SymbolType::RBracket)
            {
                throw ParsingError(ParserExceptionType::SizedDimensionAfterUnsizedDimension,
                    ParserErrorFormat::SizedDimensionAfterUnsizedDimension, dimensionStart);
            }

            uptr<ArrayDimensionExpr> dimension = parseArrayDimensionExpr(smove(annotations));
            hasSizedDimension |= static_cast<bool>(dimension->sizeExpr);
            hasUnsizedDimension |= !dimension->sizeExpr;
            expr->dimensions.push_back(smove(*dimension));
        } while (checkSymbol(SymbolType::LBracket) || canBeAnnotation());

        if (hasSizedDimension)
        {
            if (checkSymbol(SymbolType::LBrace))
            {
                throw ParsingError(ParserExceptionType::ArrayInitializerWithSizedDimension,
                    ParserErrorFormat::ArrayInitializerWithSizedDimension, peek());
            }
        }
        else
        {
            if (!checkSymbol(SymbolType::LBrace))
            {
                throw ParsingError(ParserExceptionType::ExpectArrayInitializer,
                    ParserErrorFormat::ExpectArrayInitializer, peek());
            }
            expr->initializer = parseArrayInitializerExpr();
        }
        expr->range->end = expr->initializer ? expr->initializer->range->end : expr->dimensions.back().range->end;

        return expr;
    }

    TypeNode Parser::parseCastType(std::vector<TypeNode>& additionalBounds)
    {
        expectSymbol(SymbolType::LParen);
        const Token start = peek();
        TypeNode type = parseTypeNode();
        if (type.objectType == ObjectType::Void)
        {
            throw ParsingError(ParserExceptionType::ExpectTypeSpecification,
                ParserErrorFormat::ExpectTypeSpecification, start);
        }
        if (checkSymbol(SymbolType::Ampersand))
        {
            if (!jcutils::isActualClass(type))
            {
                throw ParsingError(ParserExceptionType::ExpectTypeSpecification,
                    ParserErrorFormat::ExpectTypeSpecification, start);
            }
            advance();
            additionalBounds = parseTypeList(ParserExceptionType::ExpectTypeSpecification, SymbolType::Ampersand);
        }
        expectSymbol(SymbolType::RParen);
        return type;
    }

    uptr<CastExpr> Parser::parseCastExpr()
    {
        const auto start = tokenPointer;
        uptr<CastExpr> expr = makeUniq<CastExpr>();
        expr->castType = parseCastType(expr->additionalBounds);
        expr->value = allowCastLambda && expr->castType.objectType != ObjectType::Primitive && checkLambda()
            ? uptr<Expr>(parseLambdaExpr()) : parseUnaryExpr();
        expr->range = rangeFrom(start);
        return expr;
    }

    uptr<InstanceOfExpr> Parser::parseInstanceOfExpr(uptr<Expr> value)
    {
        expectKeyword(INSTANCEOF);
        uptr<InstanceOfExpr> expr = makeUniq<InstanceOfExpr>();
        expr->value = smove(value);
        expr->pattern = parseInstanceOfPattern(&expr->testType, false);
        expr->range = SourceRange{expr->value->range->begin,
            expr->pattern ? expr->pattern->range->end : expr->testType->range->end};
        return expr;
    }

    uptr<Pattern> Parser::parseInstanceOfPattern(opt<TypeNode>* testType, bool component)
    {
        const auto startIndex = tokenPointer;
        const Token start = peek();
        const bool allowUnnamedPatterns = allowUnnamedVariables();
        if (component && allowUnnamedPatterns && matchKeyword(UNDERSCORE))
        {
            auto pattern = makeUniq<UnnamedPattern>();
            pattern->range = start.range;
            return pattern;
        }

        std::vector<ModifierFlag> modifiers = parseModifierFlags();
        bool hasFinal = false;
        for (const auto& modifier : modifiers)
        {
            if (modifier.flagType)
            {
                if (hasFinal || modifier.flagType != FlagType::Final)
                {
                    throw ParsingError(ParserExceptionType::InvalidPattern,
                        ParserErrorFormat::InvalidPattern, modifier.range);
                }
                hasFinal = true;
            }
        }

        TypeNode type;
        if (checkKeyword(VAR))
        {
            if (!component)
            {
                throw ParsingError(ParserExceptionType::InvalidInstanceOfType,
                    ParserErrorFormat::InvalidInstanceOfType, start);
            }
            type.objectType = ObjectType::Inferred;
            type.range = advance().range;
        }
        else
        {
            type = parseTypeNode();
        }
        if (type.objectType == ObjectType::Void || (!component && !jcutils::canGeneric(type)))
        {
            throw ParsingError(ParserExceptionType::InvalidInstanceOfType,
                ParserErrorFormat::InvalidInstanceOfType, start);
        }

        if (langLevelMeet(LangLevel::TwentyOne) && checkSymbol(SymbolType::LParen))
        {
            if (!modifiers.empty() || !jcutils::isActualClass(type))
            {
                throw ParsingError(ParserExceptionType::InvalidPattern, ParserErrorFormat::InvalidPattern, start);
            }
            for (const auto& part : type.nameParts)
            {
                if (!part.annotations.empty())
                {
                    throw ParsingError(ParserExceptionType::InvalidPattern,
                        ParserErrorFormat::InvalidPattern, start);
                }
            }

            advance();
            uptr<RecordPattern> pattern = makeUniq<RecordPattern>();
            pattern->type = smove(type);
            if (!checkSymbol(SymbolType::RParen))
            {
                do
                {
                    pattern->components.push_back(parseInstanceOfPattern());
                } while (matchSymbol(SymbolType::Comma));
            }
            expectSymbol(SymbolType::RParen);
            pattern->range = rangeFrom(startIndex);
            return pattern;
        }

        const bool unnamedBinding = allowUnnamedPatterns && checkKeyword(UNDERSCORE);
        if (langLevelMeet(LangLevel::Sixteen) && (unnamedBinding || checkIdentifier() || component))
        {
            auto pattern = makeUniq<TypePattern>();
            pattern->modifiers = smove(modifiers);
            pattern->type = smove(type);
            pattern->name = unnamedBinding ? advance().content : expectIdentifier().content;
            if (checkSymbol(SymbolType::LBracket) || canBeAnnotation() || checkSymbol(SymbolType::Assign))
            {
                throw ParsingError(ParserExceptionType::InvalidPattern, ParserErrorFormat::InvalidPattern, peek());
            }
            pattern->range = rangeFrom(startIndex);
            return pattern;
        }

        if (!testType || hasFinal)
        {
            throw ParsingError(ParserExceptionType::InvalidPattern, ParserErrorFormat::InvalidPattern, start);
        }
        attachTypeAnnotations(type, modifiers);
        testType->emplace(smove(type));
        return nullptr;
    }

    uptr<LambdaExpr> Parser::parseLambdaExpr()
    {
        const auto start = tokenPointer;
        uptr<LambdaExpr> expr = makeUniq<LambdaExpr>();

        const auto readInferredParameter = [this, &expr]
        {
            uptr<ParameterDecl> parameter = makeUniq<ParameterDecl>();
            const auto& name = allowUnnamedVariables() && checkKeyword(UNDERSCORE)
                ? advance() : expectIdentifier();
            parameter->name = name.content;
            parameter->range = name.range;
            expr->parameters.push_back(smove(parameter));
        };

        if (!matchSymbol(SymbolType::LParen))
        {
            // x -> ...
            readInferredParameter();
        }
        else if (!matchSymbol(SymbolType::RParen))
        {
            if ((checkIdentifier() || (allowUnnamedVariables() && checkKeyword(UNDERSCORE)))
                && (peek(1).symbol == SymbolType::Comma
                    || peek(1).symbol == SymbolType::RParen))
            {
                // (x) -> ... or (x, y) -> ...
                do
                {
                    readInferredParameter();
                } while (matchSymbol(SymbolType::Comma));

                expectSymbol(SymbolType::RParen);
            }
            else
            {
                // (int x, String y) -> ...
                expr->parameters = parseMethodParameters(nullptr, true);
            }
        }

        expectSymbol(SymbolType::Arrow);
        if (checkSymbol(SymbolType::LBrace))
        {
            expr->blockBody = parseBlock();
        }
        else
        {
            expr->exprBody = parseValue();
        }

        expr->range = rangeFrom(start);
        return expr;
    }

    uptr<MethodRefExpr> Parser::parseMethodRefExpr(uptr<Expr> exprQualifier, opt<TypeNode> typeQualifier)
    {
        const auto startIndex = tokenPointer;
        const Token start = expectSymbol(SymbolType::DoubleColon);
        if (static_cast<bool>(exprQualifier) == typeQualifier.has_value()
            || (typeQualifier && !jcutils::canGeneric(*typeQualifier)))
        {
            throw ParsingError(ParserExceptionType::InvalidMethodReference,
                ParserErrorFormat::InvalidMethodReference, start);
        }

        uptr<MethodRefExpr> expr = makeUniq<MethodRefExpr>();
        expr->exprQualifier = smove(exprQualifier);
        expr->typeQualifier = smove(typeQualifier);

        if (checkSymbol(SymbolType::LAngleBracket))
        {
            expr->typeArguments = parseExplicitTypeArgs();
        }

        if (checkKeyword(NEW))
        {
            if (!expr->typeQualifier)
            {
                if (!isQualifiedName(*expr->exprQualifier))
                {
                    throw ParsingError(ParserExceptionType::InvalidMethodReference,
                        ParserErrorFormat::InvalidMethodReference, expr->exprQualifier->range);
                }
                TypeNode type;
                type.range = expr->exprQualifier->range;
                for (auto& token : tokensInRange(*type.range))
                {
                    if (token.canBeIdentifier)
                    {
                        TypeNamePart part;
                        part.name = smove(token.content);
                        part.range = token.range;
                        type.nameParts.push_back(smove(part));
                    }
                }
                expr->typeQualifier.emplace(smove(type));
                expr->exprQualifier.reset();
            }
            if (expr->typeQualifier->objectType == ObjectType::Array && !expr->typeArguments.empty())
            {
                throw ParsingError(ParserExceptionType::InvalidMethodReference,
                    ParserErrorFormat::InvalidMethodReference, peek());
            }
            advance();
        }
        else
        {
            expr->methodName = expectIdentifier().content;
        }
        const auto& qualifierRange = expr->typeQualifier ? expr->typeQualifier->range : expr->exprQualifier->range;
        expr->range = SourceRange{qualifierRange->begin, rangeFrom(startIndex).end};
        return expr;
    }

    uptr<SwitchExpr> Parser::parseSwitchExpr()
    {
        uptr<SwitchExpr> expr = makeUniq<SwitchExpr>();
        expr->range = expectKeyword(SWITCH).range;
        expectSymbol(SymbolType::LParen);
        expr->selectorExpr = parseValue();
        expectSymbol(SymbolType::RParen);
        expr->cases = parseSwitchCases(*expr->range, true);
        return expr;
    }

} // javac::ast
