//
// Created by NHCM on 2026/11/24.
//

#include "Parser.h"

#include <algorithm>

#include "ParserException.h"

namespace javac
{
    void Parser::recover(size_t start, bool leaveClosingBrace)
    {
        const size_t failedAt = tokenPointer;
        tokenPointer = start;
        typeCloseRemainder.reset();

        size_t braces = 0;
        while (!isAtEnd())
        {
            if (matchSymbol(SymbolType::LBrace))
            {
                ++braces;
            }
            else if (checkSymbol(SymbolType::RBrace))
            {
                if (braces == 0 && leaveClosingBrace)
                {
                    return;
                }
                advance();
                if (braces == 0 || --braces == 0)
                {
                    return;
                }
            }
            else if (braces == 0 && checkSymbol(SymbolType::Semicolon) && tokenPointer >= failedAt)
            {
                advance();
                return;
            }
            else
            {
                advance();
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

    std::u16string Parser::parseQualifiedName()
    {
        std::u16string name = expectIdentifier().content;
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

    void Parser::expectTypeClose()
    {
        if (matchSymbol(SymbolType::RAngleBracket))
        {
            return;
        }

        const Token& token = peek();
        if (token.symbol && token.content.size() > 1 && token.content.front() == u'>')
        {
            if (const auto symbol = findSymbol(std::u16string_view(token.content).substr(1)))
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
                typeCloseRemainder.emplace(tokenPointer, std::move(remainder));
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
