//
// Created by NHCM on 2026/11/22.
//

#ifndef JAVACOMPILER_LEXER_H
#define JAVACOMPILER_LEXER_H

#include "LexerDef.h"
#include "main/core/def/Extension.h"

#include <cstddef>
#include <functional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace javac::lex
{
    class Lexer
    {
        ustr sourceCode;
        std::set<JavacExtension> extensions;
        std::vector<Token> tokens;
        std::vector<uptr<Token>> invalidTokens;
        ustr tokenBuffer;

        std::size_t offset = 0;
        std::size_t line = 1;
        std::size_t column = 0;

        bool needEndString = false;
        bool needEndChar = false;
        bool needEndComment = false;
        bool isEscaping = false;

        TokenType needEndCommentType = TokenType::Invalid;

        // Compiler extensions
        bool keywordIdentifiers;
        bool numericStart;
        LangLevel sourceLangLevel;


        std::function<void(uptr<Token>& errorToken)>* callback = nullptr;
    public:
        Lexer(ustr_view sourceCode, std::set<JavacExtension> extensions = {},
            LangLevel sourceLangLevel = LangLevel::Eight);

        /**
         * Tokenize java source code and generate a struct contains vector of tokens and references of invalid tokens
         * @throws std::invalid_argument for malformed Unicode escapes before tokenization
         * @param spaceAndLine Process and produce space and new line tokens
         * @param comment Process and produce comment tokens
         * @return return a vector of tokens
         */
        TokenStream lex(std::function<void(uptr<Token>& errorToken)>* errorCallback, bool spaceAndLine = false, bool comment = false);
    };
} // javac::lex

#endif //JAVACOMPILER_LEXER_H
