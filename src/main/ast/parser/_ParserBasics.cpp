//
// Created by NHCM on 2026/11/24.
//

#include "Parser.h"

#include <algorithm>

#include "ParserException.h"
#include "main/util/DataUtil.h"

namespace javac::ast
{
    using lex::findSymbol;
    using lex::symbolSpelling;
    using lex::SymbolType;
    using lex::Token;
    using lex::TokenType;

    bool Parser::canStartRecoveryUnit(RecoveryContext context)
    {
        if (context == RecoveryContext::TopLevel || context == RecoveryContext::TypeMember
            || context == RecoveryContext::Header)
        {
            if (checkTypeDecl() || lookAhead([this, context]
            {
                parseModifierFlags();
                return checkTypeDecl() || (context != RecoveryContext::TypeMember
                    && (checkKeyword(MODULE) || checkKeyword(OPEN)));
            }))
            {
                return true;
            }
            if (context != RecoveryContext::TypeMember)
            {
                return checkKeyword(IMPORT) || checkKeyword(MODULE) || checkKeyword(OPEN);
            }
            return checkVariableDecl() || (checkKeyword() && flagTypeFromKeyword(*peek().keyword))
                || (checkIdentifier() && peek(1).symbol == SymbolType::LParen)
                || checkSymbol(SymbolType::LAngleBracket) || checkSymbol(SymbolType::LBrace);
        }
        if (context == RecoveryContext::ModuleDirective)
        {
            return checkKeyword(REQUIRES) || checkKeyword(EXPORTS) || checkKeyword(OPENS)
                || checkKeyword(USES) || checkKeyword(PROVIDES);
        }
        if (checkTypeDecl() || checkVariableDecl() || checkSymbol(SymbolType::LBrace)
            || checkSymbol(SymbolType::PlusPlus) || checkSymbol(SymbolType::MinusMinus)
            || checkKeyword(THIS) || checkKeyword(SUPER) || checkKeyword(NEW) || checkKeyword(RETURN)
            || checkKeyword(THROW) || checkKeyword(IF) || checkKeyword(FOR) || checkKeyword(WHILE)
            || checkKeyword(DO) || checkKeyword(SWITCH) || checkKeyword(TRY) || checkKeyword(SYNCHRONIZED)
            || checkKeyword(BREAK) || checkKeyword(CONTINUE) || checkKeyword(ASSERT) || checkKeyword(GOTO)
            || checkKeyword(YIELD))
        {
            return true;
        }

        const auto next = peek(1).symbol;
        return checkIdentifier() && (next == SymbolType::LParen || next == SymbolType::Dot
            || next == SymbolType::LBracket || next == SymbolType::Colon || next == SymbolType::PlusPlus
            || next == SymbolType::MinusMinus || (next >= SymbolType::Assign && next <= SymbolType::UnsignedRightShiftAssign));
    }

    void Parser::recover(size_t start, RecoveryContext context, const ParsingError* error)
    {
        const size_t failedAt = tokenPointer;
        tokenPointer = start;
        typeCloseRemainder.reset();

        const bool enclosingBrace = context != RecoveryContext::TopLevel && context != RecoveryContext::Header;
        const bool statement = context == RecoveryContext::Statement || context == RecoveryContext::SwitchGroup;
        const auto expectedSymbol = [&](SymbolType symbol)
        {
            return error && error->type == ParserExceptionType::ExpectSymbol && !error->stringAsArgument.empty()
                && error->stringAsArgument.front() == symbolSpelling(symbol);
        };
        const bool missingSemicolon = expectedSymbol(SymbolType::Semicolon);
        const bool missingClosingParen = expectedSymbol(SymbolType::RParen);
        const bool missingOpeningBrace = expectedSymbol(SymbolType::LBrace);
        const bool missingTypeName = context == RecoveryContext::TopLevel && error
            && error->type == ParserExceptionType::ExpectIdentifier;
        size_t braces = 0;
        size_t parens = 0;
        size_t brackets = 0;
        size_t pendingDo = 0;
        bool sawIf = false;
        bool sawTry = false;

        const auto continuesStatement = [&]
        {
            return statement && ((sawIf && checkKeyword(ELSE)) || (sawTry && (checkKeyword(CATCH) || checkKeyword(FINALLY)))
                || (pendingDo > 0 && checkKeyword(WHILE)));
        };
        while (!isAtEnd())
        {
            const bool atSurface = braces == 0 && parens == 0 && brackets == 0;
            if (braces == 0 && tokenPointer > start && tokenPointer >= failedAt)
            {
                if ((context == RecoveryContext::SwitchGroup && (checkKeyword(CASE) || checkKeyword(DEFAULT)))
                    || (context == RecoveryContext::CatchClause && (checkKeyword(CATCH) || checkKeyword(FINALLY))))
                {
                    return;
                }
                if (atSurface && !continuesStatement())
                {
                    if ((context == RecoveryContext::Header || (tokenPointer == failedAt
                        && (missingSemicolon || missingOpeningBrace || missingTypeName)))
                        && canStartRecoveryUnit(context))
                    {
                        return;
                    }
                }
            }

            // Semicolons inside headers, arguments and nested bodies belong to the failed construct.
            const auto symbol = peek().symbol;
            bool boundary = false;
            if (symbol == SymbolType::RBrace)
            {
                if (braces == 0)
                {
                    if (!enclosingBrace)
                    {
                        advance();
                    }
                    return;
                }
                --braces;
                boundary = braces == 0 && parens == 0 && brackets == 0;
            }
            else if (symbol == SymbolType::LBrace)
            {
                // A block can begin where a malformed header omitted its closing parenthesis.
                if (braces == 0 && parens == 1 && brackets == 0 && tokenPointer >= failedAt
                    && (context == RecoveryContext::CatchClause || (missingClosingParen && tokenPointer == failedAt)))
                {
                    parens = 0;
                }
                ++braces;
            }
            else if (braces == 0)
            {
                if (symbol == SymbolType::LParen)       ++parens;
                else if (symbol == SymbolType::RParen && parens > 0) --parens;
                else if (symbol == SymbolType::LBracket) ++brackets;
                else if (symbol == SymbolType::RBracket && brackets > 0) --brackets;
                else if (atSurface && symbol == SymbolType::Semicolon) boundary = true;
                else if (statement && atSurface)
                {
                    sawIf |= checkKeyword(IF);
                    sawTry |= checkKeyword(TRY);
                    pendingDo += checkKeyword(DO);
                }
            }

            advance();
            if (boundary && continuesStatement())
            {
                if (checkKeyword(WHILE))
                {
                    --pendingDo;
                }
                continue;
            }
            if (boundary && symbol == SymbolType::RBrace)
            {
                // An initializer or anonymous body can be followed by more of the same declaration or expression.
                const auto next = peek().symbol;
                if (next == SymbolType::Comma || next == SymbolType::Dot || next == SymbolType::DoubleColon
                    || next == SymbolType::LBracket || next == SymbolType::Question || next == SymbolType::Plus
                    || next == SymbolType::Minus || next == SymbolType::Star || next == SymbolType::Slash
                    || next == SymbolType::Percent || next == SymbolType::AmpersandAmpersand || next == SymbolType::PipePipe)
                {
                    continue;
                }
            }
            if (boundary && (tokenPointer > failedAt || (symbol == SymbolType::RBrace && tokenPointer == failedAt)))
            {
                return;
            }
        }
    }

    SourceRange Parser::rangeFrom(size_t start) const
    {
        const auto begin = tokens().at(start).range.begin;
        SourceRange range{begin, tokenPointer > start ? tokens().at(tokenPointer - 1).range.end : begin};
        if (typeCloseRemainder && typeCloseRemainder->first == tokenPointer)
        {
            range.end = typeCloseRemainder->second.range.begin;
        }
        return range;
    }

    ustr Parser::parseQualifiedName()
    {
        ustr name = expectIdentifier().content;
        while (matchSymbol(SymbolType::Dot))
        {
            name += u'.';
            name += expectIdentifier().content;
        }
        return name;
    }

    CompilationUnitType Parser::decideType(const Path& filePath)
    {
        std::string fileName = filePath.filename().string();
        if (fileName == "module-info.java")
        {
            return CompilationUnitType::Modular;
        }
        return CompilationUnitType::Ordinary;
    }

    const std::vector<Token>& Parser::tokens() const
    {
        return this->inputStream.tokens;
    }

    bool Parser::extensionEnabled(JavacExtension extension) const
    {
        return jcutils::contains(extensions, extension);
    }

    bool Parser::canBeAnnotation() const
    {
        return checkSymbol(SymbolType::AtSign) && peek(1).keyword != INTERFACE;
    }

    bool Parser::langLevelMeet(LangLevel targetLangLevel) const
    {
        return static_cast<uint8_t>(sourceLangLevel) >= static_cast<uint8_t>(targetLangLevel);
    }

    bool Parser::allowUnnamedVariables() const
    {
        return langLevelMeet(static_cast<LangLevel>(22));
    }

    const Token& Parser::peek(std::size_t offset) const
    {
        if (offset == 0 && typeCloseRemainder && typeCloseRemainder->first == tokenPointer)
        {
            return typeCloseRemainder->second;
        }
        return tokenPointer + offset < tokens().size() ? tokens().at(tokenPointer + offset) : tokens().back();
    }
    const Token& Parser::advance()
    {
        if (tokenPointer + 1 >= tokens().size())
        {
            return tokens().back();
        }
        const auto& token = peek();
        ++tokenPointer;
        return token;
    }
    bool Parser::isAtEnd() const
    {
        if (tokenPointer >= tokens().size())
        {
            return true;
        }
        return peek().tokenType == TokenType::EndOfFile;
    }

    bool Parser::checkSymbol(SymbolType type) const
    {
        return peek().symbol.has_value() && peek().symbol.value() == type;
    }
    bool Parser::matchSymbol(SymbolType type)
    {
        if (checkSymbol(type))
        {
            advance();
            return true;
        }
        return false;
    }

    const Token& Parser::expectSymbol(SymbolType type)
    {
        if (checkSymbol(type))
        {
            return advance();
        }
        throw ParsingError(ParserExceptionType::ExpectSymbol, ParserErrorFormat::ExpectSymbol,
            peek(), {peek()}, {std::string(symbolSpelling(type))});
    }

    const Token& Parser::expectClosingBrace()
    {
        if (isAtEnd())
        {
            // Keep the parsed body when its closing brace is missing at EOF.
            noticeError(ParsingError(ParserExceptionType::ExpectSymbol, ParserErrorFormat::ExpectSymbol,
                peek(), {peek()}, {std::string(symbolSpelling(SymbolType::RBrace))}));
            return peek();
        }
        return expectSymbol(SymbolType::RBrace);
    }

    void Parser::expectTypeClose()
    {
        if (matchSymbol(SymbolType::RAngleBracket))
        {
            return;
        }

        const Token& token = peek();
        if (token.symbol && token.content.size() > 1 && token.content.front() == u'>')
        {
            if (const auto symbol = findSymbol(ustr_view(token.content).substr(1)))
            {
                auto remainder = token;
                remainder.content.erase(0, 1);
                remainder.symbol = symbol;
                auto& begin = remainder.range.begin;
                ++begin.column;
                const auto& offsets = inputStream.sourceOffsets;
                if (offsets.empty())
                {
                    ++begin.offsetInFile;
                }
                else
                {
                    const auto next = std::upper_bound(offsets.begin(), offsets.end(), begin.offsetInFile);
                    begin.offsetInFile = next == offsets.end() ? remainder.range.end.offsetInFile : *next;
                }
                typeCloseRemainder.emplace(tokenPointer, smove(remainder));
                return;
            }
        }

        throw ParsingError(ParserExceptionType::ExpectSymbol, ParserErrorFormat::ExpectSymbol,
            token, {token}, {std::string(symbolSpelling(SymbolType::RAngleBracket))});
    }

    bool Parser::checkKeyword() const
    {
        return peek().keyword.has_value();
    }

    bool Parser::checkKeyword(const JavaKeyword& keyword) const
    {
        return checkKeyword() && peek().keyword.value() == keyword;
    }

    bool Parser::matchKeyword(const JavaKeyword& keyword)
    {
        if (checkKeyword(keyword))
        {
            advance();
            return true;
        }
        return false;
    }

    const Token& Parser::expectKeyword(const JavaKeyword& keyword)
    {
        if (checkKeyword(keyword))
        {
            return advance();
        }
        throw ParsingError(ParserExceptionType::ExpectKeyword, ParserErrorFormat::ExpectKeyword,
            peek(), {peek()}, {std::string(keyword.getString())});
    }

    bool Parser::checkIdentifier() const
    {
        return peek().canBeIdentifier;
    }

    bool Parser::startsNewExpression(size_t offset)
    {
        const auto& token = peek(offset);
        if (token.keyword != NEW)
        {
            return false;
        }
        // With keyword identifiers enabled, a creation expression still needs a type.
        return !token.canBeIdentifier || lookAhead([this, offset]
        {
            for (size_t index = 0; index <= offset; ++index)
            {
                advance();
            }
            if (checkSymbol(SymbolType::LAngleBracket))
            {
                parseExplicitTypeArgs();
            }
            parseTypeNode({}, nullptr, true, false);
            return checkSymbol(SymbolType::LParen) || checkSymbol(SymbolType::LBracket) || canBeAnnotation();
        });
    }

    bool Parser::matchIdentifier()
    {
        if (checkIdentifier())
        {
            advance();
            return true;
        }
        return false;
    }

    const Token& Parser::expectIdentifier()
    {
        if (checkIdentifier())
        {
            return advance();
        }
        throw ParsingError(ParserExceptionType::ExpectIdentifier, ParserErrorFormat::ExpectIdentifier,
            peek(), {peek()});
    }
}
