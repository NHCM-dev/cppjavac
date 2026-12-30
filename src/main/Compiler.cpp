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
#include "bytecode/JarBuilder.h"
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
            logVerbose("Skipping bytecode, JAR and JNI header generation because --no-output is enabled");
            return true;
        }

        try
        {
            const auto assemblyStart = jcutils::getMSTime();
            logVerbose("Assembling bytecode for target Java "
                + std::to_string(static_cast<unsigned>(compilerConfig.targetLangLevel)));

            const auto reportError = [this](const Path& file, const std::exception& error)
            {
                noticeError(file.string() + ": " + error.what());
            };
            bc::BCAssembler assembler(compileRtData->symbolicAST, std::nullopt, compilerConfig.debugs,
                compilerConfig.optimizations);
            auto classes = assembler.assemble(reportError);
            if (compilerConfig.action == JavacAction::Jar)
            {
                if (!compileRtData->errors.empty())
                    return false;
                const Path output = outputPath() / compilerConfig.jar.output;
                if (fs::exists(output))
                {
                    for (const auto& file : compileRtData->filesToCompile)
                        if (fs::equivalent(file, output))
                            throw std::runtime_error("JAR output would overwrite source: " + output.string());
                }
                logVerboseDuration("Assembled " + std::to_string(classes.size()) + " class file(s)", assemblyStart);
                const auto jarStart = jcutils::getMSTime();
                auto bytes = bc::buildJar(compilerConfig, output, classes,
                    [this](const std::string& message) { logVerbose(message); });
                logVerboseDuration("Built JAR " + output.string() + " (" + std::to_string(bytes.size()) + " bytes)", jarStart);
                if (!putFileToWrite(output, smove(bytes)))
                    noticeError("Duplicate JAR output: " + output.string());
            }
            else
            {
                for (auto& [path, classFile] : classes)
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
                logVerboseDuration("Queued " + std::to_string(compileRtData->filesToWrite.size()) + " class file(s)",
                    assemblyStart);
            }
            if (compileRtData->errors.empty() && !compilerConfig.includePath.empty())
            {
                try
                {
                    const auto headerStart = jcutils::getMSTime();
                    logVerbose("Generating JNI headers in \"" + compilerConfig.includePath.string() + "\"");
                    HeaderFilesGenerator generator(compilerConfig.includePath, compileRtData->symbolicAST);
                    const auto headers = generator.generate(assembler);
                    for (const auto& [path, bytes] : headers)
                    {
                        if (!putFileToWrite(path, bytes))
                        {
                            noticeError("Duplicate JNI header output: " + path.string());
                        }
                    }
                    logVerboseDuration("Generated " + std::to_string(headers.size()) + " JNI header(s)", headerStart);
                }
                catch (const std::exception& error)
                {
                    noticeError(error.what());
                }
            }
        }
        catch (const std::out_of_range&)
        {
            noticeError("Internal compiler error during bytecode generation (missing binding or invalid index)");
            return false;
        }
        catch (const std::exception& error)
        {
            noticeError(error.what());
            return false;
        }
        return compileRtData->errors.empty();
    }

    bool Compiler::analyzeSources()
    {
        logVerbose("Processing Java " + std::to_string(static_cast<unsigned>(compilerConfig.sourceLangLevel))
            + " sources" + (compilerConfig.useReleasePlatform ? " with the selected release platform" : ""));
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
        const auto startedAt = jcutils::getMSTime();
        for (const auto& source : compileRtData->sourceCodes)
        {
            const Path& path = source.first;
            const ustr_view sourceCode = source.second;
            const std::string displayPath = path.string();

            logVerbose("Lexing file \"" + displayPath + "\"");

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
                const bool docs = compilerConfig.warnings.enabled(Warning::DepAnn)
                    || compilerConfig.warnings.enabled(Warning::Deprecation)
                    || compilerConfig.warnings.enabled(Warning::DanglingDocComments);
                auto stream = lexer.lex(&errorCallback, false, docs);
                if (docs)
                    for (const auto& token : stream.tokens)
                        if (token.tokenType == lex::TokenType::JavadocComment)
                            compileRtData->docComments[path].push_back(token.range);
                compileRtData->tokenStreams.emplace(path, smove(stream));
            }
            catch (const std::invalid_argument& error)
            {
                noticeError(displayPath + ": " + error.what());
            }
        }
        logVerboseDuration("Tokenized " + std::to_string(compileRtData->tokenStreams.size())
            + " source file(s)", startedAt);
    }

    void Compiler::parse()
    {
        const auto startedAt = jcutils::getMSTime();
        for (auto& [file, tokenStream] : compileRtData->tokenStreams)
        {
            const std::string displayPath = file.string();

            logVerbose("Parsing file \"" + displayPath + "\"");

            std::function errorCallback = [&](ast::ParsingError& error)
            {
                auto message = error.message();
                jcutils::printDiagnostic(jcutils::DiagnosticSeverity::Error, file, message, error.range, compileRtData->sourceCodes.at(file));
                compileRtData->errors.push_back(smove(message));
            };

            ast::Parser parser = {smove(tokenStream), file, compilerConfig.extensions, compilerConfig.sourceLangLevel};
            compileRtData->parserResults.emplace(file, parser.parse(&errorCallback));
        }
        logVerboseDuration("Built " + std::to_string(compileRtData->parserResults.size())
            + " syntax tree(s)", startedAt);
    }

    void Compiler::analyze()
    {
        const auto startedAt = jcutils::getMSTime();
        logVerbose("Running semantic analysis with " + std::to_string(compilerConfig.classPaths.size())
            + " classpath and " + std::to_string(compilerConfig.modulePaths.size()) + " module-path entries");

        std::function errorCallback = [&](semantic::SemanticError& error, semantic::SemanticResult& result)
        {
            const std::string message = error.message(result);
            const auto unit = result.sourceUnits.find(error.unit);
            if (unit == result.sourceUnits.end() || !compileRtData->sourceCodes.contains(unit->second.file))
            {
                noticeError(message);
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
            std::function<void(std::string_view)> dependencyLog;
            if (verbose())
                dependencyLog = [this](std::string_view message) { logVerbose(message); };
            semantic::SemanticAnalyzer analyzer(
                compileRtData->parserResults,
                compilerConfig.classPaths,
                compilerConfig.modulePaths,
                compilerConfig.sourceLangLevel, compilerConfig.useReleasePlatform, smove(dependencyLog),
                compilerConfig.hasExtension(JavacExtension::AllowUncheckedThrows),
                compilerConfig.hasExtension(JavacExtension::AllowImplicitNewCollection),
                compilerConfig.hasExtension(JavacExtension::AllowImplicitNewArray),
                compilerConfig.hasExtension(JavacExtension::AllowStructureBinding),
                compilerConfig.hasExtension(JavacExtension::AllowImplicitNewRecord),
                compilerConfig.hasExtension(JavacExtension::AllowVariableShadowing));
            compileRtData->semanticResult = analyzer.analyze(&errorCallback);
            if (compileRtData->errors.empty())
                semantic::checkWarnings(compilerConfig, *compileRtData, analyzer.takeApiMetadata());
            logVerboseDuration("Semantic analysis recorded "
                + std::to_string(compileRtData->semanticResult.symbols.size()) + " symbol(s)", startedAt);
        }
        catch (const std::out_of_range&)
        {
            noticeError("Internal compiler error during semantic analysis (missing binding or invalid index)");
        }
        catch (const std::exception& error)
        {
            noticeError(error.what());
        }
    }

    bool Compiler::lower()
    {
        logVerbose("Lowering " + std::to_string(compileRtData->parserResults.size())
                + " source file(s)");

        try
        {
            const auto loweringStart = jcutils::getMSTime();
            ASTTransformer transformer(smove(compileRtData->parserResults), smove(compileRtData->semanticResult),
                compilerConfig.targetLangLevel, compilerConfig.optimizations);
            auto lowered = transformer.lower();
            logVerboseDuration("Finished lowering", loweringStart);
            const auto bindingStart = jcutils::getMSTime();
            logVerbose("Binding the lowered AST");
            compileRtData->symbolicAST = SemanticBinder::bind(smove(lowered));
            logVerboseDuration("Bound " + std::to_string(compileRtData->symbolicAST.units.size())
                + " compilation unit(s)", bindingStart);
            return true;
        }
        catch (const std::out_of_range&)
        {
            noticeError("Internal compiler error during lowering or symbol binding (missing binding or invalid index)");
            return false;
        }
        catch (const std::exception& error)
        {
            noticeError(error.what());
            return false;
        }
    }

    void Compiler::transformToUtf16()
    {
        const auto startedAt = jcutils::getMSTime();
        for (const auto& file : compileRtData->filesToCompile)
        {
            const std::string displayPath = file.string();

            logVerbose("Decoding source file \"" + displayPath + "\" into UTF16 encoding");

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
        logVerboseDuration("Decoded " + std::to_string(compileRtData->sourceCodes.size())
            + " source file(s)", startedAt);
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
                    logVerbose("Wrote \"" + path2Bytes.first.string() + "\" ("
                        + std::to_string(path2Bytes.second.size()) + " bytes)");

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
        const auto scanStart = jcutils::getMSTime();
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
                    if (compileRtData->filesToCompile.insert(absolutePath).second)
                    {
                        logVerbose("Adding file \"" + absolutePath.string() + "\"");
                    }
                }
                else if (is_directory(status))
                {
                    logVerbose("Scanning directory \"" + absolutePath.string() + "\"");

                    for (const auto& entry : fs::recursive_directory_iterator(absolutePath))
                    {
                        const Path entryPath = entry.path();
                        if (entryPath.extension() == inputExtension && entry.is_regular_file()
                            && compileRtData->filesToCompile.insert(entryPath).second)
                        {
                            addParentPath(entryPath, absolutePath);
                            logVerbose("Adding file \"" + entryPath.string() + "\"");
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
            return;
        }
        logVerboseDuration("Discovered " + std::to_string(compileRtData->filesToCompile.size()) + " input file(s)",
            scanStart);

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

        const auto writeStart = jcutils::getMSTime();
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
            jcutils::printNoteBy("Did not save " + std::to_string(compileRtData->filesToWrite.size()) + " file(s) because --no-output option is enabled");
        } else
        {
            logVerboseDuration("Saved " + std::to_string(compileRtData->filesToWrite.size()) + " output file(s)",
                writeStart);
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
            if (compileRtData->errors.empty())
                jcutils::printErrorBy("Missing files");
            else
                printTerminate();
            return false;
        }

        switch (compilerConfig.action)
        {
            case JavacAction::Compile:
            case JavacAction::Jar:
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
                jcutils::printNoteBy("This Lexer token test feature is deprecated, consider using \"--inspect\" instead");
                hasError |= !lexDeprecated();
                break;
            }
            case JavacAction::Parser:
            {
                jcutils::printNoteBy("This Parser Abstract Syntax Tree test feature is deprecated, consider using \"--inspect\" instead");
                hasError |= !parseDeprecated();
                break;
            }
            case JavacAction::ClassFile:
            {
                jcutils::printNoteBy("This Class file dump analyze feature is deprecated, consider using \"--inspect\" instead");
                hasError |= !classFileDeprecated();
                break;
            }
            default:
            {
                jcutils::printFatalErrorBy("Unknown compiler starting action, this should not happen");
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
