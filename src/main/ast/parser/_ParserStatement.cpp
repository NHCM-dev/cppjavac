#include "Parser.h"

#include <utility>

#include "ParserException.h"

namespace javac::ast
{
    using lex::SymbolType;
    using lex::Token;

    Uptr<ExprStatement> Parser::parseExprStatement()
    {
        const auto start = tokenPointer;
        auto statement = makeUniq<ExprStatement>();
        statement->expression = parseStatementExpression();
        expectSymbol(SymbolType::Semicolon);
        statement->range = rangeFrom(start);
        return statement;
    }

    Uptr<DeclStatement> Parser::parseVarDeclStatement()
    {
        auto statement = makeUniq<DeclStatement>();
        statement->declaration = makeUniq<VariableDecl>(parseVariableDecl());
        statement->range = statement->declaration->range;
        return statement;
    }

    bool Parser::checkVariableDecl()
    {
        if (canBeAnnotation() || checkKeyword(FINAL) || checkKeyword(VOID)
            || (checkKeyword() && primitiveTypeFromKeyword(*peek().keyword)))
        {
            return true;
        }
        return checkIdentifier() && lookAhead([this]
        {
            parseTypeNode();
            return checkIdentifier() || (allowUnnamedVariables() && checkKeyword(UNDERSCORE));
        });
    }

    bool Parser::parseConstructorCallPrefix(ConstructorCallStatement& statement)
    {
        const bool unqualified = (checkKeyword(THIS) || checkKeyword(SUPER))
            && peek(1).symbol == SymbolType::LParen;
        if (!unqualified && !checkSymbol(SymbolType::LAngleBracket))
        {
            statement.qualifier = parseArithmeticOperand(true);
            if (!matchSymbol(SymbolType::Dot))
            {
                return false;
            }
        }
        if (checkSymbol(SymbolType::LAngleBracket))
        {
            statement.typeArguments = parseExplicitTypeArgs();
        }
        statement.isSuper = checkKeyword(SUPER);
        if ((!statement.isSuper && (statement.qualifier || !checkKeyword(THIS)))
            || peek(1).symbol != SymbolType::LParen)
        {
            return false;
        }
        advance();
        return true;
    }

    Uptr<ConstructorCallStatement> Parser::parseConstructorCallStatement()
    {
        const auto start = tokenPointer;
        auto statement = makeUniq<ConstructorCallStatement>();
        if (!parseConstructorCallPrefix(*statement))
        {
            throw ParsingError(ParserExceptionType::InvalidConstructorInvocation,
                ParserErrorFormat::InvalidConstructorInvocation, peek());
        }
        statement->arguments = parseArguments();
        expectSymbol(SymbolType::Semicolon);
        statement->range = rangeFrom(start);
        return statement;
    }

    Uptr<BlockStatement> Parser::parseBlock(bool constructorBody)
    {
        auto blockStatement = makeUniq<BlockStatement>();
        blockStatement->range = expectSymbol(SymbolType::LBrace).range;

        bool allowConstructorCall = constructorBody;
        while (!isAtEnd() && !checkSymbol(SymbolType::RBrace))
        {
            const auto start = tokenPointer;
            try
            {
                if (allowConstructorCall && lookAhead([this]
                {
                    ConstructorCallStatement statement;
                    return parseConstructorCallPrefix(statement);
                }))
                {
                    allowConstructorCall = false;
                    blockStatement->statements.push_back(parseConstructorCallStatement());
                }
                else
                {
                    blockStatement->statements.push_back(parseStatement(jcutils::StatementContext::Block));
                }
            }
            catch (const ParsingError& error)
            {
                recordError(error);
                recover(start, RecoveryContext::Statement, &error);
            }
            allowConstructorCall &= langLevelMeet(LangLevel::TwentyFive);
        }

        blockStatement->range->end = expectSymbol(SymbolType::RBrace).range.end;
        return blockStatement;
    }

    Uptr<Statement> Parser::parseStatement(jcutils::StatementContext context)
    {
        if (checkSymbol(SymbolType::LBrace))
        {
            return parseBlock();
        }

        if (checkSymbol(SymbolType::Semicolon))
        {
            auto statement = makeUniq<EmptyStatement>();
            statement->range = advance().range;
            return statement;
        }

        if (checkKeyword(THROW))            return parseThrowStatement();
        if (checkKeyword(RETURN))           return parseReturnStatement();
        if (checkKeyword(IF))               return parseIfStatement();
        if (checkKeyword(WHILE))            return parseWhileStatement();
        if (checkKeyword(DO))               return parseDoWhileStatement();
        if (checkKeyword(SWITCH))           return parseSwitchStatement();
        if (checkKeyword(CONTINUE))         return parseContinueStatement();
        if (checkKeyword(GOTO))             return parseGotoStatement();
        if (checkKeyword(ASSERT))           return parseAssertStatement();
        if (checkKeyword(BREAK))            return parseBreakStatement();
        if (checkKeyword(SYNCHRONIZED))     return parseSynchronizedStatement();
        if (checkKeyword(TRY))              return parseTryStatement();

        if (checkKeyword(FOR))
        {
            if (peek(1).symbol != SymbolType::LParen)
            {
                throw ParsingError(ParserExceptionType::ExpectLParenAfterFor,
                    ParserErrorFormat::ExpectLParenAfterFor, peek(1));
            }
            if (lookAhead([this]
            {
                advance(); // for
                advance(); // (
                parseModifierFlags();
                parseTypeNode();
                if (!(allowUnnamedVariables() && matchKeyword(UNDERSCORE)))
                {
                    expectIdentifier();
                }
                parseArrayDimension();
                return checkSymbol(SymbolType::Colon);
            }))
            {
                return parseEnhancedForStatement();
            }
            return parseForStatement();
        }

        if (checkIdentifier() && peek(1).symbol == SymbolType::Colon)
        {
            return parseLabeledStatement();
        }

        if (langLevelMeet(LangLevel::Fourteen) && checkKeyword(YIELD) && lookAhead([this]
        {
            advance();
            parseValue();
            return checkSymbol(SymbolType::Semicolon);
        }))
        {
            return parseYieldStatement();
        }

        if (context == jcutils::StatementContext::Block)
        {
            if (checkTypeDecl() || lookAhead([this]
            {
                parseModifierFlags();
                return checkTypeDecl();
            }))
            {
                auto statement = makeUniq<DeclStatement>();
                statement->declaration = parseTypeDecl(parseModifierFlags(), jcutils::ClassDeclContext::Local);
                statement->range = statement->declaration->range;
                return statement;
            }
            if (checkVariableDecl() || (checkKeyword() && !checkIdentifier() && flagTypeFromKeyword(*peek().keyword)))
            {
                return parseVarDeclStatement();
            }
        }
        return parseExprStatement();
    }

    Uptr<ReturnStatement> Parser::parseReturnStatement()
    {
        Uptr<ReturnStatement> statement = makeUniq<ReturnStatement>();

        statement->range = expectKeyword(RETURN).range;

        if (!checkSymbol(SymbolType::Semicolon) && !checkSymbol(SymbolType::RBrace) && !isAtEnd())
        {
            statement->value = parseValue();
        }

        statement->range->end = expectSymbol(SymbolType::Semicolon).range.end;

        return statement;
    }

    Uptr<IfStatement> Parser::parseIfStatement()
    {
        Uptr<IfStatement> statement = makeUniq<IfStatement>();

        statement->range = expectKeyword(IF).range;

        expectSymbol(SymbolType::LParen);
        statement->condition = parseValue();
        expectSymbol(SymbolType::RParen);

        statement->thenBranch = parseStatement(jcutils::StatementContext::Embedded);
        if (matchKeyword(ELSE))
        {
            statement->elseBranch = parseStatement(jcutils::StatementContext::Embedded);
        }

        const Uptr<Statement>& lastBranch = statement->elseBranch
            ? statement->elseBranch
            : statement->thenBranch;
        statement->range->end = lastBranch->range->end;
        return statement;
    }

    Uptr<WhileStatement> Parser::parseWhileStatement()
    {
        Uptr<WhileStatement> statement = makeUniq<WhileStatement>();

        statement->range = expectKeyword(WHILE).range;

        expectSymbol(SymbolType::LParen);
        statement->condition = parseValue();
        expectSymbol(SymbolType::RParen);

        statement->body = parseStatement(jcutils::StatementContext::Embedded);
        statement->range->end = statement->body->range->end;

        return statement;
    }

    Uptr<DoWhileStatement> Parser::parseDoWhileStatement()
    {
        Uptr<DoWhileStatement> statement = makeUniq<DoWhileStatement>();

        statement->range = expectKeyword(DO).range;

        statement->body = parseStatement(jcutils::StatementContext::Embedded);
        expectKeyword(WHILE);

        expectSymbol(SymbolType::LParen);
        statement->condition = parseValue();
        expectSymbol(SymbolType::RParen);

        statement->range->end = expectSymbol(SymbolType::Semicolon).range.end;

        return statement;
    }

    Uptr<ForStatement> Parser::parseForStatement()
    {
        Uptr<ForStatement> statement = makeUniq<ForStatement>();

        statement->range = expectKeyword(FOR).range;

        expectSymbol(SymbolType::LParen);
        if (!checkSymbol(SymbolType::Semicolon))
        {
            if (checkVariableDecl())
            {
                statement->initializerDecl = parseVariableDecl({}, false);
            }
            else
            {
                do
                {
                    statement->initializerExprs.push_back(parseStatementExpression());
                } while (matchSymbol(SymbolType::Comma));
            }
        }
        expectSymbol(SymbolType::Semicolon);

        if (matchSymbol(SymbolType::Semicolon))
        {
            goto FORUPDATE;
        }

        {
            // Expression
            statement->condition = parseValue();
        }

        expectSymbol(SymbolType::Semicolon);

        FORUPDATE:
        if (matchSymbol(SymbolType::RParen))
        {
            goto END;
        }

        {
            // ForUpdate
            do
            {
                statement->updateExprs.push_back(parseStatementExpression());
            } while (matchSymbol(SymbolType::Comma));
        }

        expectSymbol(SymbolType::RParen);

        END:
        statement->body = parseStatement(jcutils::StatementContext::Embedded);
        statement->range->end = statement->body->range->end;

        return statement;
    }

    Uptr<EnhancedForStatement> Parser::parseEnhancedForStatement()
    {
        Uptr<EnhancedForStatement> statement = makeUniq<EnhancedForStatement>();

        statement->range = expectKeyword(FOR).range;

        expectSymbol(SymbolType::LParen);

        statement->variableDecl = parseVariableDecl({}, false, jcutils::VariableDeclContext::EnhancedFor);
        expectSymbol(SymbolType::Colon);
        statement->iterableExpr = parseValue();
        expectSymbol(SymbolType::RParen);

        statement->body = parseStatement(jcutils::StatementContext::Embedded);
        statement->range->end = statement->body->range->end;

        return statement;
    }


    Uptr<SwitchStatement> Parser::parseSwitchStatement()
    {
        Uptr<SwitchStatement> statement = makeUniq<SwitchStatement>();

        statement->range = expectKeyword(SWITCH).range;

        expectSymbol(SymbolType::LParen);
        statement->selectorExpr = parseValue();
        expectSymbol(SymbolType::RParen);
        statement->cases = parseSwitchCases(*statement->range);
        return statement;
    }

    std::vector<SwitchCase> Parser::parseSwitchCases(SourceRange& range, bool expression)
    {
        expectSymbol(SymbolType::LBrace);
        std::vector<SwitchCase> cases;
        const bool allowArrow = langLevelMeet(LangLevel::Fourteen);
        std::optional<Token> switchSeparator;
        while (checkKeyword(CASE) || checkKeyword(DEFAULT))
        {
            SwitchCase branch;
            do
            {
                branch.labels.push_back(parseSwitchLabel());
                const Token& separator = peek();
                if (!checkSymbol(SymbolType::Colon) && !(allowArrow && checkSymbol(SymbolType::Arrow)))
                {
                    if (allowArrow)
                    {
                        throw ParsingError(ParserExceptionType::ExpectColonOrArrow,
                            ParserErrorFormat::ExpectColonOrArrow, separator);
                    }
                    throw ParsingError(ParserExceptionType::ExpectColon,
                        ParserErrorFormat::ExpectColon, separator);
                }
                if (switchSeparator && switchSeparator->symbol != separator.symbol)
                {
                    throw ParsingError(ParserExceptionType::ArrowColonMixUseInSwitch,
                        ParserErrorFormat::ArrowColonMixUseInSwitch, separator.range, {*switchSeparator, separator});
                }

                if (!switchSeparator)
                {
                    switchSeparator.emplace(separator);
                }
                advance();
                if (!branch.range)
                {
                    branch.range = branch.labels.front().range;
                }
                branch.range->end = separator.range.end;
            } while (switchSeparator->symbol == SymbolType::Colon && (checkKeyword(CASE) || checkKeyword(DEFAULT)));

            if (switchSeparator->symbol == SymbolType::Colon)
            {
                while (!isAtEnd() && !checkSymbol(SymbolType::RBrace) && !checkKeyword(CASE) && !checkKeyword(DEFAULT))
                {
                    const auto start = tokenPointer;
                    try
                    {
                        Uptr<Statement> child = parseStatement(jcutils::StatementContext::Block);
                        branch.range->end = child->range->end;
                        branch.statements.push_back(std::move(child));
                    }
                    catch (const ParsingError& error)
                    {
                        recordError(error);
                        recover(start, RecoveryContext::SwitchGroup, &error);
                        branch.range->end = rangeFrom(start).end;
                    }
                }
            }
            else if (checkSymbol(SymbolType::LBrace))
            {
                branch.ruleStatement = parseBlock();
                branch.range->end = branch.ruleStatement->range->end;
            }
            else if (checkKeyword(THROW))
            {
                branch.ruleStatement = parseThrowStatement();
                branch.range->end = branch.ruleStatement->range->end;
            }
            else
            {
                branch.ruleExpr = expression ? parseValue() : parseStatementExpression();
                branch.range->end = expectSymbol(SymbolType::Semicolon).range.end;
            }
            cases.push_back(std::move(branch));
        }

        range.end = expectSymbol(SymbolType::RBrace).range.end;
        return cases;
    }

    Uptr<ThrowStatement> Parser::parseThrowStatement()
    {
        auto statement = makeUniq<ThrowStatement>();

        statement->range = expectKeyword(THROW).range;
        statement->value = parseValue();
        statement->range->end = expectSymbol(SymbolType::Semicolon).range.end;

        return statement;
    }

    Uptr<LabeledStatement> Parser::parseLabeledStatement()
    {
        Uptr<LabeledStatement> statement = makeUniq<LabeledStatement>();

        const Token& label = expectIdentifier();
        statement->range = label.range;
        statement->label = label.content;

        expectSymbol(SymbolType::Colon);
        statement->statement = parseStatement(jcutils::StatementContext::Embedded);
        statement->range->end = statement->statement->range->end;

        return statement;
    }

    Uptr<ContinueStatement> Parser::parseContinueStatement()
    {
        Uptr<ContinueStatement> statement = makeUniq<ContinueStatement>();
        statement->range = expectKeyword(CONTINUE).range;

        if (checkIdentifier())
        {
            const Token& label = expectIdentifier();
            statement->label = label.content;
            statement->range->end = label.range.end;
        }

        statement->range->end = expectSymbol(SymbolType::Semicolon).range.end;

        return statement;
    }

    Uptr<GotoStatement> Parser::parseGotoStatement()
    {
        if (!extensionEnabled(JavacExtension::AllowGoto) && checkKeyword(GOTO))
        {
            throw ParsingError(ParserExceptionType::GotoIsReserved, ParserErrorFormat::GotoIsReserved, peek());
        }

        Uptr<GotoStatement> statement = makeUniq<GotoStatement>();
        statement->range = expectKeyword(GOTO).range;

        const Token& label = expectIdentifier();
        statement->label = label.content;
        statement->range->end = label.range.end;

        statement->range->end = expectSymbol(SymbolType::Semicolon).range.end;

        return statement;
    }

    Uptr<AssertStatement> Parser::parseAssertStatement()
    {
        Uptr<AssertStatement> statement = makeUniq<AssertStatement>();

        statement->range = expectKeyword(ASSERT).range;

        statement->condition = parseValue();

        if (matchSymbol(SymbolType::Colon))
        {
            statement->message = parseValue();
        }

        statement->range->end = expectSymbol(SymbolType::Semicolon).range.end;

        return statement;
    }

    Uptr<BreakStatement> Parser::parseBreakStatement()
    {
        Uptr<BreakStatement> statement = makeUniq<BreakStatement>();
        statement->range = expectKeyword(BREAK).range;

        if (checkIdentifier())
        {
            const Token& label = expectIdentifier();
            statement->label = label.content;
            statement->range->end = label.range.end;
        }

        statement->range->end = expectSymbol(SymbolType::Semicolon).range.end;

        return statement;
    }

    Uptr<SynchronizedStatement> Parser::parseSynchronizedStatement()
    {
        Uptr<SynchronizedStatement> statement = makeUniq<SynchronizedStatement>();

        statement->range = expectKeyword(SYNCHRONIZED).range;

        expectSymbol(SymbolType::LParen);
        statement->monitorExpr = parseValue();
        expectSymbol(SymbolType::RParen);

        statement->body = parseBlock();
        statement->range->end = statement->body->range->end;

        return statement;
    }

    Uptr<TryStatement> Parser::parseTryStatement()
    {
        Uptr<TryStatement> statement = makeUniq<TryStatement>();
        statement->range = expectKeyword(TRY).range;

        if (matchSymbol(SymbolType::LParen))
        {
            do
            {
                statement->resources.push_back(parseTryResource());
            } while (matchSymbol(SymbolType::Semicolon) && !checkSymbol(SymbolType::RParen));
            expectSymbol(SymbolType::RParen);
        }

        statement->tryBlock = parseBlock();
        statement->range->end = statement->tryBlock->range->end;

        const bool hasCatch = checkKeyword(CATCH);
        while (checkKeyword(CATCH))
        {
            const auto start = tokenPointer;
            try
            {
                statement->catches.push_back(parseCatchClause());
                statement->range->end = statement->catches.back().range->end;
            }
            catch (const ParsingError& error)
            {
                recordError(error);
                recover(start, RecoveryContext::CatchClause, &error);
                statement->range->end = rangeFrom(start).end;
            }
        }

        if (matchKeyword(FINALLY))
        {
            statement->finallyBlock = parseBlock();
            statement->range->end = statement->finallyBlock->range->end;
        }
        else if (statement->resources.empty() && !hasCatch)
        {
            throw ParsingError(ParserExceptionType::ExpectCatchOrFinally,
                ParserErrorFormat::ExpectCatchOrFinally, peek());
        }

        return statement;
    }

    TryResource Parser::parseTryResource()
    {
        const auto resourceStart = tokenPointer;
        const Token start = peek();
        if (isAtEnd() || checkSymbol(SymbolType::Semicolon) || checkSymbol(SymbolType::RParen))
        {
            throw ParsingError(ParserExceptionType::ExpectVarDeclarationOrVarReference,
                ParserErrorFormat::ExpectVarDeclarationOrVarReference, start);
        }

        TryResource resource;
        if (checkVariableDecl())
        {
            resource.resourceDecl = parseVariableDecl({}, false, jcutils::VariableDeclContext::TryResource);
        }
        else if (langLevelMeet(LangLevel::Nine))
        {
            resource.referenceExpr = parseValue();
            if (!dynamic_cast<const NameExpr*>(resource.referenceExpr.get())
                && !dynamic_cast<const MemberAccessExpr*>(resource.referenceExpr.get()))
            {
                throw ParsingError(ParserExceptionType::ExpectVarDeclarationOrVarReference,
                    ParserErrorFormat::ExpectVarDeclarationOrVarReference, start);
            }
        }
        else
        {
            throw ParsingError(ParserExceptionType::ExpectVarDeclarationOrVarReference,
                ParserErrorFormat::ExpectVarDeclarationOrVarReference, start);
        }

        if (!checkSymbol(SymbolType::Semicolon) && !checkSymbol(SymbolType::RParen))
        {
            throw ParsingError(ParserExceptionType::ExpectRParenOrSemicolon,
                ParserErrorFormat::ExpectRParenOrSemicolon, peek());
        }
        resource.range = rangeFrom(resourceStart);
        return resource;
    }

    Uptr<YieldStatement> Parser::parseYieldStatement()
    {
        Uptr<YieldStatement> statement = makeUniq<YieldStatement>();
        statement->range = expectKeyword(YIELD).range;

        statement->value = parseValue();

        statement->range->end = expectSymbol(SymbolType::Semicolon).range.end;

        return statement;
    }
} // javac::ast
