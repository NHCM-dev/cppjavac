//
// Created by NHCM on 2026/11/28.
//

#include "Parser.h"

#include <algorithm>
#include <functional>
#include <utility>

#include "main/tool/compiler/RenderText.h"

namespace javac::ast
{
    using lex::findSymbol;
    using lex::Token;
    using lex::TokenType;

    ParsingError::ParsingError(ParserExceptionType type, std::string_view formatString,
        std::optional<SourceRange> range, std::vector<Token> involvedTokens,
        std::vector<Token> tokenAsArgument, std::vector<std::string> stringAsArgument)
        : type(type), range(range), formatString(formatString), involvedTokens(std::move(involvedTokens)),
          tokenAsArgument(std::move(tokenAsArgument)), stringAsArgument(std::move(stringAsArgument))
    {
    }

    ParsingError::ParsingError(ParserExceptionType type, std::string_view formatString, const Token& token,
        std::vector<Token> tokenAsArgument, std::vector<std::string> stringAsArgument)
        : ParsingError(type, formatString, token.range, {token}, std::move(tokenAsArgument), std::move(stringAsArgument))
    {
    }

    std::string ParsingError::message() const
    {
        std::string result;
        std::size_t tokenIndex = 0;
        std::size_t stringIndex = 0;
        for (std::size_t i = 0; i < formatString.size(); ++i)
        {
            const char current = formatString[i];
            if (current == '%' && i + 1 < formatString.size())
            {
                const char next = formatString[i + 1];
                if (next == 't' && tokenIndex < tokenAsArgument.size())
                {
                    const Token& token = tokenAsArgument[tokenIndex++];
                    if (token.tokenType == TokenType::EndOfFile)
                    {
                        result += ParserErrorFormat::EndOfFile;
                    }
                    else
                    {
                        result += render::quoteUtf16(token.content, token.tokenType == TokenType::StringLiteral ? '"' : '\'');
                    }
                    ++i;
                    continue;
                }
                if (next == 's' && stringIndex < stringAsArgument.size())
                {
                    result += stringAsArgument[stringIndex++];
                    ++i;
                    continue;
                }
                if (next == '%')
                {
                    ++i;
                }
            }
            result += current;
        }
        return result;
    }

    std::vector<Token> Parser::tokensInRange(const SourceRange& range) const
    {
        const auto begin = range.begin.offsetInFile;
        const auto end = range.end.offsetInFile;
        const auto& input = tokens();
        if (end < begin)
        {
            return {};
        }
        if (begin == end)
        {
            if (!input.empty() && input.back().range.begin.offsetInFile == begin)
            {
                return {input.back()};
            }
            return {};
        }

        const auto first = std::ranges::partition_point(input, [begin](const Token& token)
        {
            return token.range.end.offsetInFile <= begin;
        });
        const auto last = std::ranges::lower_bound(first, input.end(), end, std::less{}, [](const Token& token)
        {
            return token.range.begin.offsetInFile;
        });
        std::vector<Token> result;
        for (auto it = first; it != last; ++it)
        {
            auto token = *it;
            if (token.symbol)
            {
                // Generic closers can occupy only part of a lexer symbol such as '>>='.
                const auto start = begin > token.range.begin.offsetInFile ? range.begin : token.range.begin;
                const auto finish = end < token.range.end.offsetInFile ? range.end : token.range.end;
                if (start.offsetInFile != token.range.begin.offsetInFile || finish.offsetInFile != token.range.end.offsetInFile)
                {
                    const auto spelling = std::u16string_view(token.content).substr(
                        start.column - token.range.begin.column, finish.column - start.column);
                    if (const auto symbol = findSymbol(spelling))
                    {
                        token.content = std::u16string(spelling);
                        token.symbol = symbol;
                        token.range = SourceRange{start, finish};
                    }
                }
            }
            result.push_back(std::move(token));
        }
        return result;
    }

    void Parser::checkModifierConflicts(const std::vector<ModifierFlag>& modifiers,
        jcutils::ModifierDeclaration declaration)
    {
        if (const auto conflict = jcutils::findModifierConflict(modifiers, declaration))
        {
            std::vector<Token> involvedTokens;
            if (conflict->relatedRange)
            {
                involvedTokens = tokensInRange(*conflict->relatedRange);
            }
            if (conflict->range)
            {
                for (auto& token : tokensInRange(*conflict->range))
                {
                    involvedTokens.push_back(std::move(token));
                }
            }
            switch (conflict->type)
            {
                case ParserExceptionType::DuplicateModifier:
                    throw ParsingError(ParserExceptionType::DuplicateModifier,
                        ParserErrorFormat::DuplicateModifier, conflict->range, std::move(involvedTokens));
                case ParserExceptionType::ConflictingAccessModifiers:
                    throw ParsingError(ParserExceptionType::ConflictingAccessModifiers,
                        ParserErrorFormat::ConflictingAccessModifiers, conflict->range, std::move(involvedTokens));
                case ParserExceptionType::ConflictingClassModifiers:
                    throw ParsingError(ParserExceptionType::ConflictingClassModifiers,
                        ParserErrorFormat::ConflictingClassModifiers, conflict->range, std::move(involvedTokens));
                case ParserExceptionType::ConflictingFieldModifiers:
                    throw ParsingError(ParserExceptionType::ConflictingFieldModifiers,
                        ParserErrorFormat::ConflictingFieldModifiers, conflict->range, std::move(involvedTokens));
                case ParserExceptionType::ConflictingMethodModifiers:
                    throw ParsingError(ParserExceptionType::ConflictingMethodModifiers,
                        ParserErrorFormat::ConflictingMethodModifiers, conflict->range, std::move(involvedTokens));
                default:
                    break;
            }
        }
    }

    void Parser::recordError(ParsingError error)
    {
        if (error.involvedTokens.empty() && error.range)
        {
            error.involvedTokens = tokensInRange(*error.range);
        }
        errors.push_back(std::move(error));
    }
} // javac::ast
