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
#include "ast/transformer/ASTTransformer.h"
#include "ast/parser/Parser.h"
#include "bytecode/assembler/BCAssembler.h"
#include "bytecode/assembler/ClassFileGenerator.h"
#include "jni/HeaderFilesGenerator.h"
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
            if (verbose())
            {
                jcutils::printDebugCustom("Assembling bytecode");
            }
            const auto reportError = [this](const Path& file, const std::exception& error)
            {
                noticeError(file.string() + ": " + error.what());
            };
            bc::BCAssembler assembler(compileRtData->symbolicAST, std::nullopt, compilerConfig.debugs);
            for (auto& [path, classFile] : assembler.assemble(reportError))
            {
                try
                {
                    if (!putFileToWrite(outputPath() / path, bc::ClassFileGenerator(smove(classFile)).generate()))
                    {
                        noticeError("Duplicate class output: " + path.string());
                    }
                }
                catch (const std::exception& error)
                {
                    reportError(path, error);
                }
            }
            if (compileRtData->errors.empty() && !compilerConfig.includePath.empty())
            {
                try
                {
                    HeaderFilesGenerator generator(compilerConfig.includePath, compileRtData->symbolicAST);
                    for (const auto& [path, bytes] : generator.generate(assembler))
                    {
                        if (!putFileToWrite(path, bytes))
                        {
                            noticeError("Duplicate JNI header output: " + path.string());
                        }
                    }
                }
                catch (const std::exception& error)
                {
                    noticeError(error.what());
                }
            }
        }
        catch (const std::exception& error)
        {
            noticeError(error.what(), "bytecode");
            return false;
        }
        return compileRtData->errors.empty();
    }

    bool Compiler::analyzeSources()
    {
        lex();
        parse();
        if (!compileRtData->parserResults.empty())
        {
            analyze();
        }
        return compileRtData->errors.empty();
    }

    void Compiler::lex()
    {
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

            try
            {
                lex::Lexer lexer(sourceCode, compilerConfig.extensions, compilerConfig.sourceLangLevel);
                compileRtData->tokenStreams.emplace(path, lexer.lex(&errorCallback));
            }
            catch (const std::invalid_argument& error)
            {
                noticeError(displayPath + ": " + error.what(), LEXER);
            }
        }
    }

    void Compiler::parse()
    {
        for (auto& [file, tokenStream] : compileRtData->tokenStreams)
        {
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

            ast::Parser parser = {smove(tokenStream), file, compilerConfig.extensions, compilerConfig.sourceLangLevel};
            compileRtData->parserResults.emplace(file, parser.parse(&errorCallback));
        }
    }

    void Compiler::analyze()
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
                if (related != result.sourceUnits.end() && compileRtData->sourceCodes.contains(related->second.file))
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
                compilerConfig.sourceLangLevel, compilerConfig.useReleasePlatform);
            compileRtData->semanticResult = analyzer.analyze(&errorCallback);
        }
        catch (const std::exception& error)
        {
            noticeError(error.what(), SEMANTIC);
        }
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
            ASTTransformer transformer(smove(compileRtData->parserResults), smove(compileRtData->semanticResult),
                compilerConfig.targetLangLevel);
            auto lowered = transformer.lower();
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

    void Compiler::transformToUtf16()
    {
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
                continue;
            }
            catch (const std::ios_base::failure& error)
            {
                noticeError(error.what());
                continue;
            }

            compileRtData->sourceCodes.emplace(file, smove(source));
        }

    }

    bool Compiler::writeOutput()
    {
        bool error = false;
        for (const auto& path2Bytes : compileRtData->filesToWrite)
        {
            int result = FileIOTool::writeFile(path2Bytes.first, path2Bytes.second);
            switch (result)
            {
                case -1:
                    error = true;
                    noticeError("Failed to open or create file \"" + path2Bytes.first.string() + "\"");
                    break;
                case -2:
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
                    noticeError("Unknown error while writing to file \"" + path2Bytes.first.string() + "\"");
                    break;
            }
        }
        return !error;
    }

    void Compiler::preProcess()
    {
        const bool readsClassFiles = compilerConfig.action == JavacAction::ClassFile;
        const Path inputExtension = readsClassFiles ? ".class" : ".java";
        for (const Path& path : compilerConfig.srcPaths)
        {
            try
            {
                const Path absolutePath = absolute(path);
                const auto status = fs::status(absolutePath);
                if (!exists(status))
                {
                    noticeError("File or directory not found: " + absolutePath.string());
                    continue;
                }
                if (is_regular_file(status) && absolutePath.extension() == inputExtension)
                {
                    if (compileRtData->filesToCompile.insert(absolutePath).second && verbose())
                    {
                        jcutils::printDebugCustom("Adding file \"" + absolutePath.string() + "\"");
                    }
                }
                else if (is_directory(status))
                {
                    if (verbose())
                    {
                        jcutils::printDebugCustom("Scanning directory \"" + absolutePath.string() + "\"");
                    }
                    for (const auto& entry : fs::recursive_directory_iterator(absolutePath))
                    {
                        const Path entryPath = entry.path();
                        if (entryPath.extension() == inputExtension && entry.is_regular_file()
                            && compileRtData->filesToCompile.insert(entryPath).second)
                        {
                            addParentPath(entryPath, absolutePath);
                            if (verbose())
                            {
                                jcutils::printDebugCustom("Adding file \"" + entryPath.string() + "\"");
                            }
                        }
                    }
                }
            }
            catch (const fs::filesystem_error& error)
            {
                noticeError(error.what());
            }
        }
        if (compileRtData->filesToCompile.empty())
        {
            if (compileRtData->errors.empty())
            {
                noticeError("Missing files");
            }
            return;
        }
        if (verbose())
        {
            jcutils::printInfoCustom("Scanned and found " + std::to_string(compileRtData->filesToCompile.size()) + " file(s) to compile", VERBOSE);
        }
        if (!readsClassFiles)
        {
            transformToUtf16();
        }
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

    bool Compiler::run() try
    {
        startTime = jcutils::getMSTime();

        bool hasError = false;

        preProcess();
        const bool hasInput = compilerConfig.action == JavacAction::ClassFile
            ? !compileRtData->filesToCompile.empty() : !compileRtData->sourceCodes.empty();
        if (!hasInput)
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
                hasError |= !lexDeprecated();
                break;
            }
            case JavacAction::Parser:
            {
                jcutils::printNoteCustom("This Parser Abstract Syntax Tree test feature is deprecated, consider using \"--inspect\" instead");
                hasError |= !parseDeprecated();
                break;
            }
            case JavacAction::ClassFile:
            {
                jcutils::printNoteCustom("This Class file dump analyze feature is deprecated, consider using \"--inspect\" instead");
                hasError |= !classFileDeprecated();
                break;
            }
            default:
            {
                jcutils::printFatalErrorCustom("Unknown compiler starting action, this should not happen");
                return false;
            }
        }

        if (hasError || !compileRtData->errors.empty())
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

        jcutils::printSuccessBy("Finished compiling, time took: " + std::to_string((endTime - startTime)) + "ms");

        return true;
    }
    catch (const std::exception& error)
    {
        noticeError(error.what());
        printTerminate();
        return false;
    }
} // javac
