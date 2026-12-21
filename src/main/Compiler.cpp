//
// Created by NHCM on 2026/11/22.
//

#include "Compiler.h"

#include <stdexcept>
#include <utility>
#include <algorithm>
#include <tuple>

#include "cppjavac.h"
#include "core/JavacConfig.h"
#include "lexer/Lexer.h"
#include "ast/downgrader/ASTDowngrader.h"
#include "ast/parser/Parser.h"
#include "bytecode/assembler/BCAssembler.h"
#include "bytecode/assembler/ClassFileGenerator.h"
#include "semantic/analyzer/SemanticAnalyzer.h"
#include "semantic/binder/SemanticBinder.h"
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
        if (!analyzeSources() || !lower())
        {
            return false;
        }
        if (compilerConfig.noOutput)
        {
            return true;
        }

        try
        {
            bc::BCAssembler assembler(compileRtData->symbolicAST, std::nullopt, compilerConfig.debugs);
            for (auto& [path, classFile] : assembler.assemble())
            {
                if (!putFileToWrite(outputPath() / path, bc::ClassFileGenerator(smove(classFile)).generate()))
                    throw std::logic_error("Duplicate class output: " + path.string());
            }
            return true;
        }
        catch (const std::exception& error)
        {
            noticeError(error.what(), "bytecode");
            return false;
        }
    }

    bool Compiler::analyzeSources()
    {
        return lex() && parse() && analyze();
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
                tokenStream = lexer.lex(&errorCallback);
            }
            catch (const std::invalid_argument& error)
            {
                noticeError(displayPath + ": " + error.what(), LEXER);
                hasError = true;
                continue;
            }

            hasError |= !tokenStream.invalidTokens.empty();

            compileRtData->tokenStreams.emplace(path, smove(tokenStream));
        }

        return !hasError;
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

            std::function errorCallback = [&](ast::ParsingError& error)
            {
                auto message = error.message();
                jcutils::printDiagnostic(jcutils::DiagnosticSeverity::Error, file, message, error.range, compileRtData->sourceCodes.at(file));
                compileRtData->errors.push_back(smove(message));
            };

            ast::ParserResult result;
            try
            {
                ast::Parser parser = {smove(tokenStream), file, compilerConfig.extensions, compilerConfig.sourceLangLevel};
                result = parser.parse(&errorCallback);
            }
            catch (const ast::ParsingError& error)
            {
                result.errors.push_back(error);
            }

            hasError |= !result.errors.empty();

            compileRtData->parserResults.emplace(file, smove(result));
        }
        return !hasError;
    }

    bool Compiler::analyze()
    {
        if (verbose())
        {
            jcutils::printDebugCustom("Analyzing " + std::to_string(compileRtData->parserResults.size())
                + " source file(s)", SEMANTIC);
        }

        std::function errorCallback = [&](semantic::SemanticError& error, semantic::SemanticResult& result)
        {
            const std::string message = error.message(result);
            const auto unit = result.sourceUnits.find(error.unit);
            if (unit == result.sourceUnits.end() || !compileRtData->sourceCodes.contains(unit->second.file))
            {
                noticeError(message, SEMANTIC);
                return;
            }

            const Path& file = unit->second.file;
            jcutils::printDiagnostic(jcutils::DiagnosticSeverity::Error, file, message, error.range,
                compileRtData->sourceCodes.at(file));
            compileRtData->errors.push_back(message);

            using enum semantic::SemanticErrorKind;
            if (error.kind != DuplicateDeclaration && error.kind != AmbiguousName
                && error.kind != AmbiguousOverload && error.kind != NoApplicableOverload)
            {
                return;
            }
            const std::string_view note = error.kind == DuplicateDeclaration
                ? "conflicting declaration is here" : "candidate declared here";
            for (semantic::SymbolId id : error.involvedSymbols)
            {
                const auto symbol = result.symbols.find(id);
                if (symbol == result.symbols.end())
                {
                    continue;
                }
                const auto* declaration = std::get_if<semantic::SourceDeclaration>(&symbol->second.origin);
                if (!declaration || !declaration->node || !declaration->node->range)
                {
                    continue;
                }
                if (declaration->unit == error.unit && error.range
                    && declaration->node->range->begin.offsetInFile == error.range->begin.offsetInFile)
                {
                    continue;
                }
                const auto related = result.sourceUnits.find(declaration->unit);
                if (related != result.sourceUnits.end())
                {
                    const Path& declarationFile = related->second.file;
                    jcutils::printDiagnostic(jcutils::DiagnosticSeverity::Note, declarationFile, note,
                        declaration->node->range, compileRtData->sourceCodes.at(declarationFile));
                }
            }
        };

        try
        {
            semantic::SemanticAnalyzer analyzer(
                compileRtData->parserResults,
                compilerConfig.classPaths,
                compilerConfig.modulePaths,
                compilerConfig.sourceLangLevel);
            compileRtData->semanticResult = analyzer.analyze(&errorCallback);
        }
        catch (const std::runtime_error& error)
        {
            noticeError(error.what(), SEMANTIC);
            return false;
        }

        return compileRtData->semanticResult.errors.empty();
    }

    bool Compiler::lower()
    {
        std::string_view stage = "lowering";
        if (verbose())
        {
            jcutils::printDebugCustom("Lowering " + std::to_string(compileRtData->parserResults.size())
                + " source file(s)", stage);
        }
        try
        {
            ASTDowngrader downgrader(smove(compileRtData->parserResults), smove(compileRtData->semanticResult),
                compilerConfig.targetLangLevel);
            auto lowered = downgrader.lower();
            stage = "binding";
            if (verbose())
                jcutils::printDebugCustom("Binding the lowered AST", stage);
            compileRtData->symbolicAST = SemanticBinder::bind(lowered);
            return true;
        }
        catch (const std::exception& error)
        {
            noticeError(error.what(), stage);
            return false;
        }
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

            compileRtData->sourceCodes.emplace(file, smove(source));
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
                jcutils::printNoteCustom("This Lexer token test feature is deprecated, consider using \"--inspect\" instead");
                hasError |= !lexExperimental();
                break;
            }
            case JavacAction::Parser:
            {
                jcutils::printNoteCustom("This Parser Abstract Syntax Tree test feature is deprecated, consider using \"--inspect\" instead");
                hasError |= !parseExperimental();
                break;
            }
            case JavacAction::ClassFile:
            {
                jcutils::printNoteCustom("This Class file dump analyze feature is deprecated, consider using \"--inspect\" instead");
                hasError |= !classFileExperimental();
                break;
            }
            default:
            {
                jcutils::printFatalErrorCustom("Unknown compiler starting action, this should not happen");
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
