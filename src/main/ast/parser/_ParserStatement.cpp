#include "Parser.h"

#include <utility>

#include "ParserException.h"

namespace javac::ast
{
    using lex::SymbolType;
    using lex::Token;

    uptr<ExprStatement> Parser::parseExprStatement()
    {
        const auto start = tokenPointer;
        auto statement = makeUniq<ExprStatement>();
        statement->expression = parseStatementExpression();
        expectSymbol(SymbolType::Semicolon);
        statement->range = rangeFrom(start);
        return statement;
    }

    uptr<DeclStatement> Parser::parseVarDeclStatement()
    {
        auto statement = makeUniq<DeclStatement>();
        statement->declaration = makeUniq<VariableDecl>(parseVariableDecl());
        statement->range = statement->declaration->range;
        return statement;
    }

    bool Parser::checkVariableDecl()
    {
        if (checkStructureBinding())
            return true;
        if (startsNewExpression())
        {
            return false;
        }
        if (checkIdentifier() && peek(1).symbol >= SymbolType::Assign
            && peek(1).symbol <= SymbolType::UnsignedRightShiftAssign)
        {
            return false;
        }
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

    uptr<ConstructorCallStatement> Parser::parseConstructorCallStatement()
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

    uptr<BlockStatement> Parser::parseBlock(bool constructorBody)
    {
        auto blockStatement = makeUniq<BlockStatement>();
        blockStatement->range = expectSymbol(SymbolType::LBrace).range;

        while (!isAtEnd() && !checkSymbol(SymbolType::RBrace))
        {
            const auto start = tokenPointer;
            try
            {
                if (constructorBody && lookAhead([this]
                {
                    ConstructorCallStatement statement;
                    return parseConstructorCallPrefix(statement);
                }))
                {
                    blockStatement->statements.push_back(parseConstructorCallStatement());
                }
                else
                {
                    blockStatement->statements.push_back(parseStatement(jcutils::StatementContext::Block));
                }
            }
            catch (const ParsingError& error)
            {
                noticeError(error);
                recover(start, RecoveryContext::Statement, &error);
            }
        }

        blockStatement->range->end = expectClosingBrace().range.end;
        return blockStatement;
    }

    uptr<Statement> Parser::parseStatement(jcutils::StatementContext context)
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

        if (checkIdentifier() && peek(1).symbol == SymbolType::Colon)
        {
            return parseLabeledStatement();
        }
        if (checkKeyword() && checkIdentifier())
        {
            const auto next = peek(1).symbol;
            if ((next >= SymbolType::Assign && next <= SymbolType::UnsignedRightShiftAssign)
                || next == SymbolType::Dot
                || (next == SymbolType::LBracket && peek(2).symbol != SymbolType::RBracket)
                || ((next == SymbolType::PlusPlus || next == SymbolType::MinusMinus)
                    && peek(2).symbol == SymbolType::Semicolon))
            {
                return parseExprStatement();
            }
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
                if (checkStructureBinding(true))
                    return true;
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
            if (checkTypeAlias())
            {
                auto statement = makeUniq<DeclStatement>();
                statement->declaration = parseTypeAlias();
                statement->range = statement->declaration->range;
                return statement;
            }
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
            if (extensionEnabled(JavacExtension::AllowLocalFunctions) && !startsNewExpression() && lookAhead([this]
            {
                parseModifierFlags();
                if (checkSymbol(SymbolType::LAngleBracket))
                    parseGenericParameters();
                parseTypeNode();
                expectIdentifier();
                return checkSymbol(SymbolType::LParen);
            }))
            {
                const auto start = tokenPointer;
                auto modifiers = parseModifierFlags();
                for (const auto& modifier : modifiers)
                {
                    if (modifier.flagType && modifier.flagType != FlagType::Static)
                    {
                        throw ParsingError(ParserExceptionType::ModifierNotAllowedForMethod,
                            ParserErrorFormat::ModifierNotAllowedForMethod, modifier.range);
                    }
                }
                std::vector<GenericParameter> typeParameters;
                if (checkSymbol(SymbolType::LAngleBracket))
                    typeParameters = parseGenericParameters();
                const Token& returnStart = peek();
                auto returnType = parseTypeNode();
                const Token& name = expectIdentifier();
                auto method = makeUniq<MethodDecl>(parseMethodDecl(smove(modifiers), jcutils::MethodDeclContext::Normal,
                    smove(typeParameters), smove(returnType), returnStart, name));
                if (method->receiverParam)
                {
                    throw ParsingError(ParserExceptionType::ReceiverParameterNotAllowed,
                        ParserErrorFormat::ReceiverParameterNotAllowed, method->receiverParam->range);
                }
                auto statement = makeUniq<DeclStatement>();
                method->range = statement->range = rangeFrom(start);
                statement->declaration = smove(method);
                return statement;
            }
            if (checkVariableDecl() || (checkKeyword() && !checkIdentifier() && flagTypeFromKeyword(*peek().keyword)))
            {
                return parseVarDeclStatement();
            }
        }
        return parseExprStatement();
    }

    uptr<ReturnStatement> Parser::parseReturnStatement()
    {
        uptr<ReturnStatement> statement = makeUniq<ReturnStatement>();

        statement->range = expectKeyword(RETURN).range;

        if (!checkSymbol(SymbolType::Semicolon) && !checkSymbol(SymbolType::RBrace) && !isAtEnd())
        {
            statement->value = parseValue();
        }

        statement->range->end = expectSymbol(SymbolType::Semicolon).range.end;

        return statement;
    }

    uptr<IfStatement> Parser::parseIfStatement()
    {
        uptr<IfStatement> statement = makeUniq<IfStatement>();

        statement->range = expectKeyword(IF).range;

        expectSymbol(SymbolType::LParen);
        statement->condition = parseValue();
        expectSymbol(SymbolType::RParen);

        statement->thenBranch = parseStatement(jcutils::StatementContext::Embedded);
        if (matchKeyword(ELSE))
        {
            statement->elseBranch = parseStatement(jcutils::StatementContext::Embedded);
        }

        const uptr<Statement>& lastBranch = statement->elseBranch
            ? statement->elseBranch
            : statement->thenBranch;
        statement->range->end = lastBranch->range->end;
        return statement;
    }

    uptr<WhileStatement> Parser::parseWhileStatement()
    {
        uptr<WhileStatement> statement = makeUniq<WhileStatement>();

        statement->range = expectKeyword(WHILE).range;

        expectSymbol(SymbolType::LParen);
        statement->condition = parseValue();
        expectSymbol(SymbolType::RParen);

        statement->body = parseStatement(jcutils::StatementContext::Embedded);
        statement->range->end = statement->body->range->end;

        return statement;
    }

    uptr<DoWhileStatement> Parser::parseDoWhileStatement()
    {
        uptr<DoWhileStatement> statement = makeUniq<DoWhileStatement>();

        statement->range = expectKeyword(DO).range;

        statement->body = parseStatement(jcutils::StatementContext::Embedded);
        expectKeyword(WHILE);

        expectSymbol(SymbolType::LParen);
        statement->condition = parseValue();
        expectSymbol(SymbolType::RParen);

        statement->range->end = expectSymbol(SymbolType::Semicolon).range.end;

        return statement;
    }

    uptr<ForStatement> Parser::parseForStatement()
    {
        uptr<ForStatement> statement = makeUniq<ForStatement>();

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

    uptr<EnhancedForStatement> Parser::parseEnhancedForStatement()
    {
        uptr<EnhancedForStatement> statement = makeUniq<EnhancedForStatement>();

        statement->range = expectKeyword(FOR).range;

        expectSymbol(SymbolType::LParen);

        statement->variableDecl = parseVariableDecl({}, false, jcutils::VariableDeclContext::EnhancedFor);
        expectSymbol(SymbolType::Colon);
        statement->iterableExpr = parseValue();
        expectSymbol(SymbolType::RParen);

        statement->body = parseStatement(jcutils::StatementContext::Embedded);
        statement->range->end = statement->body->range->end;
        if (statement->variableDecl.declarators.size() > 1)
        {
            auto bindings = makeUniq<VariableDecl>(smove(statement->variableDecl));
            auto& temporary = bindings->declarators.front();
            auto& iteration = statement->variableDecl;
            iteration = VariableDecl{};
            iteration.range = bindings->range;
            iteration.type.objectType = ObjectType::Inferred;
            iteration.type.range = bindings->type.range;
            auto& element = iteration.declarators.emplace_back();
            element.name = temporary.name + u"-element";
            element.range = temporary.range;
            auto reference = makeUniq<NameExpr>();
            reference->name = element.name;
            reference->range = temporary.range;
            temporary.initializer = smove(reference);

            auto declaration = makeUniq<DeclStatement>();
            declaration->range = bindings->range;
            declaration->declaration = smove(bindings);
            auto body = makeUniq<BlockStatement>();
            body->range = statement->body->range;
            body->statements.push_back(smove(declaration));
            body->statements.push_back(smove(statement->body));
            statement->body = smove(body);
        }

        return statement;
    }


    uptr<SwitchStatement> Parser::parseSwitchStatement()
    {
        uptr<SwitchStatement> statement = makeUniq<SwitchStatement>();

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
        opt<Token> switchSeparator;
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
                        uptr<Statement> child = parseStatement(jcutils::StatementContext::Block);
                        branch.range->end = child->range->end;
                        branch.statements.push_back(smove(child));
                    }
                    catch (const ParsingError& error)
                    {
                        noticeError(error);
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
            cases.push_back(smove(branch));
        }

        range.end = expectClosingBrace().range.end;
        return cases;
    }

    uptr<ThrowStatement> Parser::parseThrowStatement()
    {
        auto statement = makeUniq<ThrowStatement>();

        statement->range = expectKeyword(THROW).range;
        statement->value = parseValue();
        statement->range->end = expectSymbol(SymbolType::Semicolon).range.end;

        return statement;
    }

    uptr<LabeledStatement> Parser::parseLabeledStatement()
    {
        uptr<LabeledStatement> statement = makeUniq<LabeledStatement>();

        const Token& label = expectIdentifier();
        statement->range = label.range;
        statement->label = label.content;

        expectSymbol(SymbolType::Colon);
        statement->statement = parseStatement(jcutils::StatementContext::Embedded);
        statement->range->end = statement->statement->range->end;

        return statement;
    }

    uptr<ContinueStatement> Parser::parseContinueStatement()
    {
        uptr<ContinueStatement> statement = makeUniq<ContinueStatement>();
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

    uptr<GotoStatement> Parser::parseGotoStatement()
    {
        if (!extensionEnabled(JavacExtension::AllowGoto) && checkKeyword(GOTO))
        {
            throw ParsingError(ParserExceptionType::GotoIsReserved, ParserErrorFormat::GotoIsReserved, peek());
        }

        uptr<GotoStatement> statement = makeUniq<GotoStatement>();
        statement->range = expectKeyword(GOTO).range;

        const Token& label = expectIdentifier();
        statement->label = label.content;
        statement->range->end = label.range.end;

        statement->range->end = expectSymbol(SymbolType::Semicolon).range.end;

        return statement;
    }

    uptr<AssertStatement> Parser::parseAssertStatement()
    {
        uptr<AssertStatement> statement = makeUniq<AssertStatement>();

        statement->range = expectKeyword(ASSERT).range;

        statement->condition = parseValue();

        if (matchSymbol(SymbolType::Colon))
        {
            statement->message = parseValue();
        }

        statement->range->end = expectSymbol(SymbolType::Semicolon).range.end;

        return statement;
    }

    uptr<BreakStatement> Parser::parseBreakStatement()
    {
        uptr<BreakStatement> statement = makeUniq<BreakStatement>();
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

    uptr<SynchronizedStatement> Parser::parseSynchronizedStatement()
    {
        uptr<SynchronizedStatement> statement = makeUniq<SynchronizedStatement>();

        statement->range = expectKeyword(SYNCHRONIZED).range;

        expectSymbol(SymbolType::LParen);
        statement->monitorExpr = parseValue();
        expectSymbol(SymbolType::RParen);

        statement->body = parseBlock();
        statement->range->end = statement->body->range->end;

        return statement;
    }

    uptr<TryStatement> Parser::parseTryStatement()
    {
        uptr<TryStatement> statement = makeUniq<TryStatement>();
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
                noticeError(error);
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

    uptr<YieldStatement> Parser::parseYieldStatement()
    {
        uptr<YieldStatement> statement = makeUniq<YieldStatement>();
        statement->range = expectKeyword(YIELD).range;

        statement->value = parseValue();

        statement->range->end = expectSymbol(SymbolType::Semicolon).range.end;

        return statement;
    }
} // javac::ast
