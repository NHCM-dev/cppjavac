//
// Created by NHCM on 2026/11/26.
//

#include "Compiler.h"
#include "util/FileUtil.h"
#include "util/MathUtil.h"
#include "util/PrintUtil.h"

namespace javac
{
    void Compiler::printTerminate()
    {
        jcutils::printFatalErrorBy("Compiler terminated." + errsWarnsStr());
    }

    void Compiler::noticeError(const std::string& error)
    {
        compileRtData->errors.push_back(error);
        jcutils::printErrorBy(error);
    }
    void Compiler::noticeWarning(const std::string& warning)
    {
        if (!compilerConfig.nowarn)
        {
            compileRtData->warnings.push_back(warning);
            jcutils::printWarningBy(warning);
        }
    }

    size_t Compiler::errsWarnsCount()
    {
        return compileRtData->errors.size() + compileRtData->warnings.size();
    }

    std::string Compiler::errsWarnsStr()
    {
        size_t errorCount = compileRtData->errors.size();
        size_t warningCount = compileRtData->warnings.size();
        std::string errorAndWarning = " ";
        if (errorCount != 0)
        {
            errorAndWarning += std::to_string(errorCount) + " error" + (errorCount > 1 ? "s" : "") + " generated";
        }
        if (warningCount != 0)
        {
            if (errorCount != 0)
            {
                errorAndWarning += " and ";
            }
            errorAndWarning += std::to_string(warningCount) + " warning" + (warningCount > 1 ? "s" : "") + " generated";
        }
        if (errorAndWarning == " ")
        {
            return {};
        }
        return errorAndWarning;
    }

    bool Compiler::addParentPath(const Path& sourcePath, const Path& parentPath)
    {
        return compileRtData->addParentPath(sourcePath, parentPath);
    }

    Path* Compiler::getParentPath(const Path& sourceFilePath)
    {
        return compileRtData->getParentPath(sourceFilePath);
    }

    Path& Compiler::outputPath()
    {
        return compilerConfig.outputDir;
    }

    TextEncoding& Compiler::encoding()
    {
        return compilerConfig.encoding;
    }

    bool Compiler::putFileToWrite(const Path& filePath, const ByteArray& data)
    {
        return compileRtData->filesToWrite.try_emplace(fs::absolute(filePath), data).second;
    }

    Path Compiler::getWritePath(const Path& filePath)
    {
        Path writePath = jcutils::joinAbsolutePath(outputPath(), filePath.filename());
        Path* parentPath = getParentPath(filePath);
        if (parentPath)
        {
            writePath = jcutils::joinAbsolutePath(outputPath(), jcutils::getRelativePath(filePath, *parentPath));
        }
        return writePath;
    }
    Path Compiler::getWritePath(const Path& filePath, const std::string& newExtension)
    {
        return jcutils::changeExtension(getWritePath(filePath), newExtension);
    }

    void Compiler::logVerbose(std::string_view message) const
    {
        if (verbose())
            jcutils::printCustom(message, VERBOSE);
    }

    void Compiler::logVerboseDuration(std::string_view message, uint64_t startedAt) const
    {
        if (verbose())
            logVerbose(std::string(message) + " in " + std::to_string(jcutils::getMSTime() - startedAt) + " ms");
    }

    bool Compiler::verbose() const
    {
        return compilerConfig.verbose;
    }
}
