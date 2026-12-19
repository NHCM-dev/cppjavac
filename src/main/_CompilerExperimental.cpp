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
#include "util/PrintUtil.h"

namespace javac
{
    namespace
    {
        constexpr std::string_view CLASS_FILE = "class-file";

    }

    bool Compiler::inspectExperimental()
    {
        jcutils::printWarningCustom("This inspect feature is currently experimental", "inspect");
        return analyzeSources();
    }


    bool Compiler::symbolicASTExperimental()
    {
        jcutils::printWarningCustom("This symbolic AST feature is currently experimental", "symbolic-ast");
        if (!analyzeSources() || !lower())
            return false;

        bool hasError = false;
        const auto& ast = compileRtData->symbolicAST;
        const auto save = [&](const Path& file, const char* extension, const std::string& output)
        {
            const auto* bytes = reinterpret_cast<const std::byte*>(output.data());
            const Path destination = getWritePath(file, extension);
            if (!putFileToWrite(destination, ByteArray(bytes, bytes + output.size())))
            {
                noticeError("Duplicate symbolic AST output path: " + destination.string(), "binding");
                hasError = true;
            }
        };
        for (const auto& [file, unit] : ast.units)
            save(file, "sast", SymbolicASTRenderTool::render(file, unit, ast));
        for (const auto& [file, source] : JavaSourceRenderTool::render(ast))
            save(file, "sast.java", source);
        return !hasError;
    }

    bool Compiler::classFileExperimental()
    {
        jcutils::printWarningCustom("This class file analysis feature is currently experimental", CLASS_FILE);
        bool hasError = false;
        for (const auto& path : compileRtData->filesToCompile)
        {
            const auto displayPath = path.string();
            if (verbose())
            {
                jcutils::printDebugCustom("Analyzing class file \"" + displayPath + "\"", CLASS_FILE);
            }

            try
            {
                bc::ClassFileReader analyzer(path);
                const auto output = ClassFileRenderTool::render(path, analyzer.read());
                const auto* bytes = reinterpret_cast<const std::byte*>(output.data());
                const auto destination = getWritePath(path, "classdump");
                if (!putFileToWrite(destination, ByteArray(bytes, bytes + output.size())))
                {
                    noticeError("Duplicate class file output path: " + destination.string(), CLASS_FILE);
                    hasError = true;
                }
            }
            catch (const bc::bytecode_exception& error)
            {
                noticeError(displayPath + ": byte " + std::to_string(error.offset) + ": "
                    + std::string(bc::classFileErrorMessage(error.type)), CLASS_FILE);
                hasError = true;
            }
            catch (const std::ios_base::failure& error)
            {
                noticeError(displayPath + ": " + error.what(), CLASS_FILE);
                hasError = true;
            }
        }
        return !hasError;
    }

    bool Compiler::lexExperimental()
    {
        jcutils::printWarningCustom("This lex feature is currently experimental", LEXER);
        bool hasError = false;
        for (const auto& source : compileRtData->sourceCodes)
        {
            const Path& path = source.first;
            const ustr_view sourceCode = source.second;
            const std::string displayPath = path.string();

            if (verbose())
            {
                jcutils::printDebugCustom("Lexing file \"" + displayPath + "\"", LEXER);
            }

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
                noticeError(displayPath + ": " + error.what(), LEXER);
                hasError = true;
                continue;
            }

            hasError |= !tokenStream.invalidTokens.empty();
            const auto output = TokenStreamRenderTool::renderListing(sourceCode, tokenStream);
            const auto* bytes = reinterpret_cast<const std::byte*>(output.data());
            const Path destination = getWritePath(path, "javal");
            if (!putFileToWrite(destination, ByteArray(bytes, bytes + output.size() * sizeof(char16_t))))
            {
                noticeError("Duplicate lexer output path: " + destination.string(), LEXER);
                hasError = true;
            }
        }

        return !hasError;
    }

    bool Compiler::parseExperimental()
    {
        jcutils::printWarningCustom("This parse feature is currently experimental", PARSER);
        bool hasError = !lex();
        hasError |= !parse();
        for (const auto& [file, result] : compileRtData->parserResults)
        {
            if (!result.errors.empty())
            {
                continue;
            }
            const std::string output = ASTRenderTool::render(file, result.compilationUnit);
            const auto* bytes = reinterpret_cast<const std::byte*>(output.data());
            const Path destination = getWritePath(file, "ast");
            if (!putFileToWrite(destination, ByteArray(bytes, bytes + output.size())))
            {
                noticeError("Duplicate AST output path: " + destination.string(), PARSER);
                hasError = true;
            }
        }
        return !hasError;
    }
}
