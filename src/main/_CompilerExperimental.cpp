//
// Created by NHCM on 2026/11/26.
//

#include "Compiler.h"
#include "bytecode/ClassFileReader.h"
#include "lexer/Lexer.h"
#include "tool/EncodingTool.h"
#include "tool/FileIoTool.h"
#include "tool/compiler/ASTRenderTool.h"
#include "tool/compiler/ClassFileRenderTool.h"
#include "tool/compiler/JavaSourceRenderTool.h"
#include "tool/compiler/SymbolicASTRenderTool.h"
#include "tool/compiler/TokenStreamRenderTool.h"
#include "util/ExceptionUtil.h"
#include "util/MathUtil.h"
#include "util/PrintUtil.h"

namespace javac
{
    bool Compiler::inspect()
    {
        if (!analyzeSources() || !lower())
        {
            return false;
        }
        if (compilerConfig.noOutput)
        {
            return true;
        }

        bool hasError = false;
        const auto& ast = compileRtData->symbolicAST;
        const auto save = [&](const Path& file, const char* extension, const std::string& output)
        {
            const auto* bytes = reinterpret_cast<const std::byte*>(output.data());
            const Path destination = getWritePath(file, extension);
            if (!putFileToWrite(destination, ByteArray(bytes, bytes + output.size())))
            {
                noticeError("Duplicate symbolic AST output path: " + destination.string());
                hasError = true;
            }
        };
        for (const auto& [file, unit] : ast.units)
        {
            save(file, "sast", SymbolicASTRenderTool::render(file, unit, ast));
        }
        for (const auto& [file, source] : JavaSourceRenderTool::render(ast))
        {
            save(file, "sast.java", source);
        }
        return !hasError;
    }

    bool Compiler::classFileDeprecated()
    {
        bool hasError = false;
        for (const auto& path : compileRtData->filesToCompile)
        {
            const auto displayPath = path.string();
            logVerbose("Analyzing class file \"" + displayPath + "\"");

            try
            {
                bc::ClassFileReader analyzer(path);
                const auto output = ClassFileRenderTool::render(path, analyzer.read());
                const auto* bytes = reinterpret_cast<const std::byte*>(output.data());
                const auto destination = getWritePath(path, "classdump");
                if (!putFileToWrite(destination, ByteArray(bytes, bytes + output.size())))
                {
                    noticeError("Duplicate class file output path: " + destination.string());
                    hasError = true;
                }
            }
            catch (const bc::bytecode_exception& error)
            {
                noticeError(displayPath + ": byte " + std::to_string(error.offset) + ": "
                    + std::string(bc::classFileErrorMessage(error.type)));
                hasError = true;
            }
            catch (const std::ios_base::failure& error)
            {
                noticeError(displayPath + ": " + error.what());
                hasError = true;
            }
        }
        return !hasError;
    }

    bool Compiler::lexDeprecated()
    {
        const auto startedAt = jcutils::getMSTime();
        std::size_t tokenized = 0;
        bool hasError = false;
        for (const auto& source : compileRtData->sourceCodes)
        {
            const Path& path = source.first;
            const ustr_view sourceCode = source.second;
            std::function errorCallback = [&](uptr<lex::Token>& token)
            {
                const auto message = lex::invalidTokenStr(token->invalidReason.value());
                jcutils::printDiagnostic(jcutils::DiagnosticSeverity::Error, path, message,
                    token->range, sourceCode);
                compileRtData->errors.emplace_back(message);
            };

            lex::TokenStream tokenStream;
            try
            {
                lex::Lexer lexer(sourceCode, compilerConfig.extensions, compilerConfig.sourceLangLevel);
                tokenStream = lexer.lex(&errorCallback, true, true);
            }
            catch (const std::invalid_argument& error)
            {
                noticeError(path.string() + ": " + error.what());
                hasError = true;
                continue;
            }

            ++tokenized;
            hasError |= !tokenStream.invalidTokens.empty();
            const auto output = TokenStreamRenderTool::renderListing(sourceCode, tokenStream);
            const auto* bytes = reinterpret_cast<const std::byte*>(output.data());
            const Path destination = getWritePath(path, "javal");
            if (!putFileToWrite(destination, ByteArray(bytes, bytes + output.size() * sizeof(char16_t))))
            {
                noticeError("Duplicate lexer output path: " + destination.string());
                hasError = true;
            }
        }

        logVerboseDuration("Tokenized " + std::to_string(tokenized) + " source file(s)", startedAt);
        return !hasError;
    }

    bool Compiler::parseDeprecated()
    {
        lex();
        parse();
        if (!compileRtData->errors.empty())
        {
            return false;
        }
        bool hasError = false;
        for (const auto& [file, result] : compileRtData->parserResults)
        {
            const std::string output = ASTRenderTool::render(file, result.compilationUnit);
            const auto* bytes = reinterpret_cast<const std::byte*>(output.data());
            const Path destination = getWritePath(file, "ast");
            if (!putFileToWrite(destination, ByteArray(bytes, bytes + output.size())))
            {
                noticeError("Duplicate AST output path: " + destination.string());
                hasError = true;
            }
        }
        return !hasError;
    }
}
