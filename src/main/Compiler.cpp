//
// Created by NHCM on 2026/11/22.
//

#include "Compiler.h"

#include <stdexcept>
#include <utility>

#include "cppjavac.h"
#include "core/JavacConfig.h"
#include "lexer/Lexer.h"
#include "ast/parser/Parser.h"
#include "tool/EncodingTool.h"
#include "tool/FileIoTool.h"
#include "util/ExceptionUtil.h"
#include "util/MathUtil.h"
#include "util/PrintUtil.h"

namespace javac
{
    Compiler::Compiler()
        : compilerConfig(*config)
    {
        compileRtData = new CompileRtData();
    }

    bool Compiler::compile()
    {
        jcutils::printErrorCustom("Compile is not implemented");
        return false;
    }
    bool Compiler::inspect()
    {
        jcutils::printErrorCustom("Inspect is not implemented");
        return false;
    }

    bool Compiler::lex()
    {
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

            lex::TokenStream tokenStream;
            try
            {

                lex::Lexer lexer(sourceCode, compilerConfig.extensions, compilerConfig.sourceLangLevel);
                tokenStream = lexer.lex();
            }
            catch (const std::invalid_argument& error)
            {
                noticeError(displayPath + ": " + error.what(), LEXER);
                hasError = true;
                continue;
            }

            hasError |= reportInvalidTokens(path, sourceCode, tokenStream);

            compileRtData->tokenStreams.emplace(path, std::move(tokenStream));
        }

        return !hasError;
    }

    bool Compiler::reportInvalidTokens(const Path& file, ustr_view source, const lex::TokenStream& tokens)
    {
        for (const auto& token : tokens.invalidTokens)
        {
            const auto message = lex::invalidTokenStr(token->invalidReason.value());
            jcutils::printDiagnostic(jcutils::DiagnosticSeverity::Error, file, message,
                token->range, source);
            compileRtData->errors.emplace_back(message);
        }
        return !tokens.invalidTokens.empty();
    }

    bool Compiler::parse()
    {
        bool hasError = false;
        for (auto& [file, tokenStream] : compileRtData->tokenStreams)
        {
            if (!tokenStream.invalidTokens.empty())
            {
                hasError = true;
                continue;
            }

            const std::string displayPath = file.string();

            if (verbose())
            {
                jcutils::printDebugCustom("Parsing file \"" + displayPath + "\"", PARSER);
            }

            ast::ParserResult result;
            try
            {
                ast::Parser parser = {std::move(tokenStream), file, compilerConfig.extensions, compilerConfig.sourceLangLevel};
                result = parser.parse();
            }
            catch (const ast::ParsingError& error)
            {
                result.errors.push_back(error);
            }

            hasError |= reportParsingErrorExperimental(file, compileRtData->sourceCodes.at(file), result);

            compileRtData->parserResults.emplace(file, std::move(result));
        }
        return !hasError;
    }

    bool Compiler::transformToUtf16()
    {
        bool hasError = false;
        for (const auto& file : compileRtData->filesToCompile)
        {
            const std::string displayPath = file.string();

            if (verbose())
            {
                jcutils::printDebugCustom("Decoding source file \"" + displayPath + "\" into UTF16 encoding");
            }

            ustr source;
            try
            {
                source = EncodingTool::decodeToUtf16(FileIOTool::readUtf8(file), encoding());
            }
            catch (const std::invalid_argument& error)
            {
                noticeError(displayPath + ": " + error.what());
                hasError = true;
                continue;
            }
            catch (const std::ios_base::failure& error)
            {
                noticeError(error.what());
                hasError = true;
                continue;
            }

            compileRtData->sourceCodes.emplace(file, std::move(source));
        }

        return !hasError;
    }

    bool Compiler::writeOutput()
    {
        bool error = false;
        for (const auto& path2Bytes : compileRtData->filesToWrite)
        {
            int result = FileIOTool::writeFile(path2Bytes.first, path2Bytes.second);
            switch (result)
            {
                case -2:
                    error = true;
                    noticeError("Failed to open or create file \"" + path2Bytes.first.string() + "\"");
                    break;
                case -1:
                    error = true;
                    noticeError("Failed to write to file \"" + path2Bytes.first.string() + "\"");
                    break;
                case 0:
                    if (verbose())
                    {
                        jcutils::printDebugCustom("Successfully saved file \"" + path2Bytes.first.string() + "\"");
                    }
                    break;
                default:
                    error = true;
                    noticeError("Unknown error occurred when trying to writing to file \"" + path2Bytes.first.string() + "\"");
                    break;
            }
        }
        return !error;
    }

    bool Compiler::preProcess()
    {
        const bool readsClassFiles = compilerConfig.action == JavacAction::ClassFile;
        const Path inputExtension = readsClassFiles ? ".class" : ".java";
        bool hasError = false;
        for (const Path& path : compilerConfig.srcPaths)
        {
            Path absolutePath = absolute(path);
            if (!exists(absolutePath))
            {
                noticeError("File or directory not found: " + absolutePath.string());
                hasError = true;
            } else
            {
                if (is_regular_file(absolutePath) && absolutePath.extension() == inputExtension)
                {
                    if (jcutils::containsOrInsert(compileRtData->filesToCompile, absolutePath))
                    {
                        if (verbose())
                        {
                            jcutils::printDebugCustom("Adding file \"" + absolutePath.string() + "\"");
                        }
                    }
                } else if (is_directory(absolutePath))
                {
                    if (verbose())
                    {
                        jcutils::printDebugCustom("Scanning directory \"" + absolutePath.string() + "\"");
                    }
                    for (const auto& entry : fs::recursive_directory_iterator(absolutePath))
                    {
                        Path entryAbsolutePath = absolute(entry.path());
                        if (is_regular_file(entryAbsolutePath) && entryAbsolutePath.extension() == inputExtension)
                        {
                            if (jcutils::containsOrInsert(compileRtData->filesToCompile, entryAbsolutePath))
                            {
                                addParentPath(entryAbsolutePath, absolutePath);
                                if (verbose())
                                {
                                    jcutils::printDebugCustom("Adding file \"" + entryAbsolutePath.string() + "\"");
                                }
                            }
                        }
                    }
                }
            }
        }
        if (hasError)
        {
            return false;
        }
        if (!readsClassFiles && !transformToUtf16())
        {
            return false;
        }
        if (compileRtData->filesToCompile.empty())
        {
            jcutils::printErrorBy("Missing files");
            return false;
        }
        if (verbose())
        {
            jcutils::printInfoCustom("Scanned and found " + std::to_string(compileRtData->filesToCompile.size()) + " file(s) to compile", VERBOSE);
        }
        return true;
    }

    bool Compiler::postProcess()
    {
        if (errsWarnsCount() > 0)
        {
            jcutils::printWarningBy(errsWarnsStr());
        }

        bool error = false;
        if (!compilerConfig.noOutput)
        {
            if (!writeOutput())
            {
                error = true;
            }
        }
        if (error)
        {
            return false;
        }
        if (compilerConfig.noOutput)
        {
            jcutils::printNoteCustom("Did not save " + std::to_string(compileRtData->filesToWrite.size()) + " file(s) because --no-output option is enabled");
        } else
        {
            if (verbose())
            {
                jcutils::printInfoCustom("Saved " + std::to_string(compileRtData->filesToWrite.size()) + " file(s)", VERBOSE);
            }
        }
        return true;
    }

    bool Compiler::run()
    {
        startTime = jcutils::getMSTime();

        bool hasError = false;

        bool pre = preProcess();
        if (!pre)
        {
            printTerminate();
            return false;
        }

        switch (compilerConfig.action)
        {
            case JavacAction::Compile:
            {
                hasError |= !compile();
                break;
            }
            case JavacAction::Inspect:
            {
                hasError |= !inspect();
                break;
            }
            case JavacAction::Lexer:
            {
                hasError |= !lexExperimental();
                break;
            }
            case JavacAction::Parser:
            {
                hasError |= !parseExperimental();
                break;
            }
            case JavacAction::ClassFile:
            {
                hasError |= !classFileExperimental();
                break;
            }
            default:
            {
                jcutils::printErrorCustom("Unknown compiler starting action, this should not happen");
                return false;
            }
        }

        if (hasError)
        {
            printTerminate();
            return false;
        }

        bool post = postProcess();
        if (!post)
        {
            printTerminate();
            return false;
        }

        endTime = jcutils::getMSTime();

        jcutils::printInfoBy("Finished compiling, time took: " + std::to_string((endTime - startTime)) + "ms");

        return true;
    }
} // javac
