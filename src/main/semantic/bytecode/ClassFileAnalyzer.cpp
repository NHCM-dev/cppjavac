//
// Created by Lpixel on 2026/12/2.
//

#include "ClassFileAnalyzer.h"

#include <expected>

#include "main/tool/FileIoTool.h"

namespace javac::semantic
{
    ClassFileAnalyzer::ClassFileAnalyzer(const Path& filePath)
    {
        if (!std::filesystem::exists(filePath))
        {
            throw std::unexpected("\"" + filePath.string() + "\" does not exist");
        }
        fileData = FileIOTool::readBytes(filePath);
        reader = HexReader(fileData);
    }

    ClassFileResult ClassFileAnalyzer::process()
    {
        if (reader.readU4() != MAGIC_NUMBER)
        {
            throw std::unexpected("Invalid class file");
        }

        ClassFileResult result{};

        result.minorVersion = reader.readU2();
        result.majorVersion = reader.readU2();
        result.constantPoolCount = reader.readU2();

        if (result.constantPoolCount != 0)
        {
            
        }

        return result;
    }
} // javac