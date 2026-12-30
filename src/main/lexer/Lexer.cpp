//
// Created by NHCM on 2026/11/22.
//

#include "Lexer.h"

#include <algorithm>
#include <utility>

#include "main/util/MathUtil.h"

namespace javac::lex
{
    static ustr translateUnicodeEscapes(ustr_view input,
        std::vector<std::size_t>& sourceOffsets, std::vector<std::size_t>& invalidEscapes)
    {
        constexpr ustr_view hexDigits = u"0123456789abcdefABCDEF";
        ustr translated;
        translated.reserve(input.size());
        sourceOffsets.reserve(input.size());
        bool oddBackslashes = false;
        for (std::size_t offset = 0; offset < input.size();)
        {
            const std::size_t start = offset;
            char16_t ch = input[offset++];
            if (ch == u'\\' && !oddBackslashes && offset < input.size() && input[offset] == u'u')
            {
                while (offset < input.size() && input[offset] == u'u')
                {
                    ++offset;
                }
                ch = 0;
                for (int digit = 0; digit < 4; ++digit)
                {
                    const auto value = offset < input.size() ? hexDigits.find(input[offset]) : hexDigits.npos;
                    if (value == hexDigits.npos)
                    {
                        // Keep the first non-hex character for the normal lexer.
                        invalidEscapes.push_back(translated.size());
                        ch = u'\uffff';
                        break;
                    }
                    ch = static_cast<char16_t>((ch << 4) | (value < 16 ? value : value - 6));
                    ++offset;
                }
                // A translated backslash does not carry over raw backslash parity.
                oddBackslashes = false;
            }
            else
            {
                oddBackslashes = ch == u'\\' && !oddBackslashes;
            }
            translated.push_back(ch);
            sourceOffsets.push_back(start);
        }
        return translated;
    }

    // Text blocks normalize line endings and strip incidental whitespace before
    // interpreting escapes. The final (possibly blank) line includes the closing indent.
    static opt<ustr> decodeTextBlock(ustr_view body)
    {
        std::vector<ustr_view> lines;
        size_t indent = body.size();
        constexpr ustr_view spaces = u" \t\f";
        for (;;)
        {
            const auto end = body.find_first_of(u"\r\n");
            auto line = body.substr(0, end);
            const auto first = line.find_first_not_of(spaces);
            if (first != line.npos || end == body.npos)
                indent = std::min(indent, std::min(first, line.size()));
            lines.push_back(line);
            if (end == body.npos) break;
            body.remove_prefix(end + (body.substr(end).starts_with(u"\r\n") ? 2 : 1));
        }
        ustr result;
        for (size_t i = 0; i < lines.size(); ++i)
        {
            auto line = lines[i];
            line.remove_prefix(std::min(line.size(), indent));
            line = line.substr(0, line.find_last_not_of(spaces) + 1);
            bool continued = false;
            for (size_t j = 0; j < line.size(); ++j)
            {
                const auto ch = line[j];
                if (ch != u'\\') result += ch;
                else if (++j == line.size()) continued = true;
                else if (line[j] >= u'0' && line[j] <= u'7')
                {
                    auto n = line[j] - u'0';
                    const size_t limit = j + (n <= 3 ? 3 : 2);
                    while (j + 1 < line.size() && j + 1 < limit && line[j+1] >= u'0' && line[j+1] <= u'7')
                        n = 8 * n + line[++j] - u'0';
                    result += static_cast<char16_t>(n);
                }
                else
                {
                    constexpr ustr_view escapes = u"btnfr\"'\\s";
                    constexpr ustr_view values = u"\b\t\n\f\r\"'\\ ";
                    const auto pos = escapes.find(line[j]);
                    if (pos == escapes.npos) return std::nullopt;
                    result += values[pos];
                }
            }
            if (!continued && i + 1 < lines.size()) result += u'\n';
        }
        return result;
    }

    Lexer::Lexer(ustr_view sourceCode, std::set<JavacExtension> extensions,
        LangLevel sourceLangLevel)
        : sourceCode(sourceCode), extensions(smove(extensions)), sourceLangLevel(sourceLangLevel)
    {
        keywordIdentifiers = this->extensions.contains(JavacExtension::AllowKeywordIdentifiers);
        numericStart = this->extensions.contains(JavacExtension::AllowNumericStartIdentifiers);
    }

    TokenStream Lexer::lex(std::function<void(uptr<Token>& errorToken)>* errorCallback, bool spaceAndLine, bool comment)
    {
        tokens.clear();
        invalidTokens.clear();
        tokenBuffer.clear();
        offset = 0;
        line = 1;
        column = 0;
        needEndString = false;
        needEndChar = false;
        needEndComment = false;
        isEscaping = false;
        needEndCommentType = TokenType::Invalid;
        this->callback = errorCallback;

        ustr literalValue;
        bool invalidEscape = false;
        std::vector<std::size_t> sourceOffsets;
        std::vector<std::size_t> invalidEscapes;
        ustr translated;
        ustr_view source = sourceCode;
        if (source.find(u"\\u") != ustr_view::npos)
        {
            translated = translateUnicodeEscapes(source, sourceOffsets, invalidEscapes);
            source = translated;
        }
        if (source.ends_with(u'\x001A'))
        {
            source.remove_suffix(1);
        }
        const std::size_t sourceSize = source.size();

        const auto originalOffset = [&](std::size_t index) {
            if (sourceOffsets.empty())
            {
                return index;
            }
            return index < sourceOffsets.size() ? sourceOffsets[index] : sourceCode.size();
        };
        SourceRange tokenRange;
        const auto pushToken = [&](TokenType type, opt<SymbolType> symbol = std::nullopt,
            opt<JavaKeyword> keyword = std::nullopt,
            opt<InvalidTokenType> invalidReason = std::nullopt, bool canBeIdentifier = false) {
            tokens.emplace_back(type, tokenBuffer, tokenRange, symbol, keyword, invalidReason, canBeIdentifier);
            tokenBuffer.clear();
        };

        constexpr ustr_view escapes = u"btnfr\"'\\";
        constexpr ustr_view escapeValues = u"\b\t\n\f\r\"'\\";
        const auto isDecimalDigit = [](char16_t ch) { return ch >= u'0' && ch <= u'9'; };
        const auto isHexDigit = [&](char16_t ch) {
            return isDecimalDigit(ch) || (ch >= u'a' && ch <= u'f') || (ch >= u'A' && ch <= u'F');
        };
        const auto isWhitespace = [](char16_t ch) { return ch == u' ' || ch == u'\t' || ch == u'\f'; };
        const auto reportInvalid = [&](const Token& token) {
            auto invalidToken = makeUniq<Token>(token);
            if (callback)
            {
                (*callback)(invalidToken);
            }
            invalidTokens.push_back(smove(invalidToken));
        };
        const auto pushInvalid = [&](InvalidTokenType reason) {
            pushToken(TokenType::Invalid, std::nullopt, std::nullopt, reason);
            reportInvalid(tokens.back());
        };
        const auto finishComment = [&] {
            if (comment)
            {
                pushToken(needEndCommentType);
            }
            else
            {
                tokenBuffer.clear();
            }
            needEndComment = false;
            needEndCommentType = TokenType::Invalid;
        };

        auto invalidEscapeOffset = invalidEscapes.begin();
        for (; offset < sourceSize; ++offset)
        {
            char16_t currentChar = source[offset];
            if (invalidEscapeOffset != invalidEscapes.end() && offset == *invalidEscapeOffset)
            {
                ++invalidEscapeOffset;
                const SourceRange range{
                    {originalOffset(offset), line, column + 1},
                    {originalOffset(offset + 1), line, column + 2}
                };
                const Token token{
                    .tokenType = TokenType::Invalid,
                    .content = sourceCode.substr(range.begin.offsetInFile, range.end.offsetInFile - range.begin.offsetInFile),
                    .range = range,
                    .invalidReason = InvalidTokenType::InvalidUnicodeEscape
                };
                reportInvalid(token);
                if (!needEndString && !needEndChar && !needEndComment)
                {
                    tokens.push_back(token);
                    ++column;
                    continue;
                }
                currentChar = u' ';
            }
            const char16_t nextChar = offset + 1 < sourceSize ? source[offset + 1] : u'\0';
            const bool newLine = currentChar == u'\n' || currentChar == u'\r';

            if (newLine && needEndComment && needEndCommentType == TokenType::LineComment)
            {
                finishComment();
            }

            if (newLine && (needEndString || needEndChar))
            {
                if (isEscaping)
                {
                    pushInvalid(needEndChar ? InvalidTokenType::NoneFinishEscapeInCharacterLiteral
                                            : InvalidTokenType::NoneFinishEscapeInStringLiteral);
                }
                else
                {
                    pushInvalid(needEndChar ? InvalidTokenType::SwitchLineInCharacterLiteral
                                            : InvalidTokenType::SwitchLineInStringLiteral);
                }
                needEndString = false;
                needEndChar = false;
                isEscaping = false;
            }

            if (tokenBuffer.empty())
            {
                tokenRange.begin = {originalOffset(offset), line, column + 1};
            }
            tokenBuffer += currentChar;
            ++column;
            tokenRange.end = {originalOffset(offset + 1), line, column + 1};

            // The first code unit is already in tokenBuffer.
            const auto appendRest = [&](std::size_t length) {
                tokenBuffer.append(source.substr(offset + 1, length - 1));
                offset += length - 1;
                column += length - 1;
                tokenRange.end = {originalOffset(offset + 1), line, column + 1};
            };

            if (newLine)
            {
                if (currentChar == u'\r' && nextChar == u'\n')
                {
                    appendRest(2);
                }
                ++line;
                column = 0;
                tokenRange.end = {originalOffset(offset + 1), line, 1};
                if (!needEndComment)
                {
                    if (spaceAndLine)
                    {
                        pushToken(TokenType::NewLine);
                    }
                    else
                    {
                        tokenBuffer.clear();
                    }
                }
                continue;
            }

            if (needEndString || needEndChar)
            {
                if (isEscaping)
                {
                    if (currentChar >= u'0' && currentChar <= u'7')
                    {
                        const std::size_t limit = currentChar <= u'3' ? 3 : 2;
                        std::size_t length = 1;
                        char16_t value = currentChar - u'0';
                        while (length < limit && offset + length < sourceSize
                            && source[offset + length] >= u'0' && source[offset + length] <= u'7')
                        {
                            value = static_cast<char16_t>(value * 8 + (source[offset + length] - u'0'));
                            ++length;
                        }
                        appendRest(length);
                        literalValue += value;
                    }
                    else if (currentChar == u's' && static_cast<int>(sourceLangLevel) >= 15)
                    {
                        literalValue += u' ';
                    }
                    else if (const auto index = escapes.find(currentChar); index != escapes.npos)
                    {
                        literalValue += escapeValues[index];
                    }
                    else
                    {
                        invalidEscape = true;
                    }
                    isEscaping = false;
                    continue;
                }
                if (currentChar == u'\\')
                {
                    isEscaping = true;
                    continue;
                }
                if (currentChar == (needEndChar ? u'\'' : u'"'))
                {
                    if (invalidEscape)
                    {
                        pushInvalid(InvalidTokenType::InvalidEscapeSequence);
                    }
                    else if (needEndChar && literalValue.size() != 1)
                    {
                        pushInvalid(literalValue.empty() ? InvalidTokenType::EmptyCharacterLiteral
                                                       : InvalidTokenType::TooLargeCharacterLiteral);
                    }
                    else
                    {
                        tokenBuffer.swap(literalValue);
                        pushToken(needEndChar ? TokenType::CharacterLiteral : TokenType::StringLiteral);
                    }
                    needEndString = false;
                    needEndChar = false;
                    continue;
                }
                literalValue += currentChar;
                continue;
            }

            if (needEndComment)
            {
                if (needEndCommentType != TokenType::LineComment
                    && tokenBuffer.size() >= 4 && tokenBuffer.ends_with(u"*/"))
                {
                    finishComment();
                }
                continue;
            }

            if (isWhitespace(currentChar))
            {
                std::size_t end = offset + 1;
                while (end < sourceSize && isWhitespace(source[end]))
                {
                    ++end;
                }
                appendRest(end - offset);
                if (spaceAndLine)
                {
                    pushToken(TokenType::Whitespace);
                }
                else
                {
                    tokenBuffer.clear();
                }
                continue;
            }

            if (currentChar == u'"' || currentChar == u'\'')
            {
                if (static_cast<int>(sourceLangLevel) >= 15 && source.substr(offset).starts_with(u"\"\"\""))
                {
                    auto cursor = offset + 3;
                    while (cursor < sourceSize && isWhitespace(source[cursor])) ++cursor;
                    if (cursor < sourceSize && (source[cursor] == u'\n' || source[cursor] == u'\r'))
                    {
                        cursor += source.substr(cursor).starts_with(u"\r\n") ? 2 : 1;
                        ++line;
                        column = 0;
                        const auto begin = cursor;
                        bool escaped = false;
                        while (cursor < sourceSize && (escaped || !source.substr(cursor).starts_with(u"\"\"\"")))
                        {
                            const auto ch = source[cursor++];
                            escaped = !escaped && ch == u'\\';
                            if (ch == u'\r' || ch == u'\n')
                            {
                                if (ch == u'\r' && cursor < sourceSize && source[cursor] == u'\n') ++cursor;
                                ++line;
                                column = 0;
                            }
                            else ++column;
                        }
                        const bool closed = cursor < sourceSize;
                        auto value = decodeTextBlock(source.substr(begin, cursor - begin));
                        const auto end = closed ? cursor + 3 : cursor;
                        if (closed) column += 3;
                        tokenRange.end = {originalOffset(end), line, column + 1};
                        const bool badUnicode = invalidEscapeOffset != invalidEscapes.end() && *invalidEscapeOffset < end;
                        while (invalidEscapeOffset != invalidEscapes.end() && *invalidEscapeOffset < end)
                            ++invalidEscapeOffset;
                        if (badUnicode) pushInvalid(InvalidTokenType::InvalidUnicodeEscape);
                        else if (!closed) pushInvalid(InvalidTokenType::NoneFinishStringLiteral);
                        else if (!value) pushInvalid(InvalidTokenType::InvalidEscapeSequence);
                        else
                        {
                            tokenBuffer = smove(*value);
                            pushToken(TokenType::StringLiteral);
                        }
                        offset = end - 1;
                        continue;
                    }
                }
                needEndString = currentChar == u'"';
                needEndChar = currentChar == u'\'';
                literalValue.clear();
                invalidEscape = false;
                continue;
            }

            if (currentChar == u'/' && nextChar == u'/')
            {
                appendRest(2);
                needEndComment = true;
                needEndCommentType = TokenType::LineComment;
                continue;
            }

            if (currentChar == u'/' && nextChar == u'*')
            {
                needEndComment = true;
                needEndCommentType = offset + 2 < sourceSize && source[offset + 2] == u'*'
                    ? TokenType::JavadocComment : TokenType::BlockComment;
                appendRest(2);
                continue;
            }

            const auto remaining = source.substr(offset);
            if (isDecimalDigit(currentChar) || (currentChar == u'.' && isDecimalDigit(nextChar)))
            {
                const bool hex = currentChar == u'0' && (nextChar == u'x' || nextChar == u'X');
                const bool binary = currentChar == u'0' && (nextChar == u'b' || nextChar == u'B');
                std::size_t length = hex || binary ? 2 : 0;
                const auto scanDigits = [&](bool useHex) {
                    while (length < remaining.size() && (remaining[length] == u'_'
                        || (useHex ? isHexDigit(remaining[length]) : isDecimalDigit(remaining[length]))))
                    {
                        ++length;
                    }
                };

                scanDigits(hex);
                if (!binary && length < remaining.size() && remaining[length] == u'.')
                {
                    ++length;
                    scanDigits(hex);
                }

                if (length < remaining.size() && !binary
                    && (hex ? (remaining[length] == u'p' || remaining[length] == u'P')
                            : (remaining[length] == u'e' || remaining[length] == u'E')))
                {
                    ++length;
                    if (length < remaining.size() && (remaining[length] == u'+' || remaining[length] == u'-'))
                    {
                        ++length;
                    }
                    scanDigits(false);
                }

                if (length < remaining.size())
                {
                    const char16_t suffix = remaining[length];
                    if (suffix == u'l' || suffix == u'L'
                        || (!binary && ustr_view(u"fFdD").find(suffix) != ustr_view::npos))
                    {
                        ++length;
                    }
                }

                const auto spelling = remaining.substr(0, length);
                const bool integer = jcutils::isInteger(spelling);
                const bool floating = !integer && jcutils::isFloat(spelling);
                const auto wordStart = currentChar == u'.' ? 1 : 0;
                const auto word = remaining.substr(wordStart,
                    numericStart ? getJavaIdentifierLength(remaining.substr(wordStart), true) : 0);

                if (word.size() > length - wordStart || (word.size() == length - wordStart
                    && !integer && !floating && word.find_first_not_of(u"0123456789_") != ustr_view::npos))
                {
                    if (wordStart)
                    {
                        // A leading dot separates a receiver from a digit-starting member name.
                        pushToken(TokenType::Symbol, SymbolType::Dot);
                    }
                    else
                    {
                        appendRest(word.size());
                        pushToken(TokenType::Identifier, std::nullopt, std::nullopt, std::nullopt, true);
                    }
                }
                else
                {
                    appendRest(length);
                    if (integer || floating)
                    {
                        pushToken(integer ? TokenType::IntegerLiteral : TokenType::FloatLiteral);
                    }
                    else
                    {
                        pushInvalid(InvalidTokenType::InvalidNumericLiteral);
                    }
                }
                continue;
            }

            if (const auto length = getJavaIdentifierLength(remaining, numericStart))
            {
                appendRest(length);
                const auto* keyword = findKeywordUtf16(tokenBuffer);
                if (!keyword || !keyword->isSupported(sourceLangLevel))
                {
                    pushToken(TokenType::Identifier, std::nullopt, std::nullopt, std::nullopt, true);
                    continue;
                }

                switch (keyword->getKind())
                {
                    case JavaKeywordKind::Reserved:
                    case JavaKeywordKind::ReservedUnused:
                        pushToken(TokenType::Keyword, std::nullopt, *keyword, std::nullopt, keywordIdentifiers);
                        break;
                    case JavaKeywordKind::Contextual:
                        pushToken(TokenType::Identifier, std::nullopt, *keyword, std::nullopt, true);
                        break;
                    case JavaKeywordKind::BooleanLiteral:
                        pushToken(TokenType::BooleanLiteral, std::nullopt, *keyword);
                        break;
                    case JavaKeywordKind::NullLiteral:
                        pushToken(TokenType::NullLiteral, std::nullopt, *keyword);
                        break;
                }
                continue;
            }

            constexpr std::size_t maxSymbolLength = 4; // >>>=
            const auto symbolText = remaining.substr(0, maxSymbolLength);
            std::size_t length = symbolText.size();
            opt<SymbolType> symbol;
            for (; length > 0; --length)
            {
                symbol = findSymbol(symbolText.substr(0, length));
                if (symbol)
                {
                    break;
                }
            }
            if (symbol)
            {
                appendRest(length);
                pushToken(TokenType::Symbol, symbol);
            }
            else
            {
                pushInvalid(InvalidTokenType::UnknownTokenType);
            }
        }

        if (needEndComment)
        {
            if (needEndCommentType == TokenType::LineComment)
            {
                finishComment();
            }
            else
            {
                pushInvalid(InvalidTokenType::NoneFinishMultiLineComment);
            }
        }
        if (needEndString || needEndChar)
        {
            if (isEscaping)
            {
                pushInvalid(needEndChar ? InvalidTokenType::NoneFinishEscapeInCharacterLiteral
                                        : InvalidTokenType::NoneFinishEscapeInStringLiteral);
            }
            else
            {
                pushInvalid(needEndChar ? InvalidTokenType::NoneFinishCharacterLiteral
                                        : InvalidTokenType::NoneFinishStringLiteral);
            }
        }

        const SourceLocation eof{sourceCode.size(), line, column + 1};
        tokenRange = {eof, eof};
        pushToken(TokenType::EndOfFile);

        return {smove(tokens), smove(invalidTokens), smove(sourceOffsets)};
    }
} // javac::lex
