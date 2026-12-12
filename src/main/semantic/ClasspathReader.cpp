//
// Created by NHCM on 2026/12/8.
//

#include "ClasspathReader.h"

#include <stdexcept>

#include "main/bytecode/ClassFileReader.h"
#include "main/tool/FileIoTool.h"

namespace javac::semantic
{
    ClasspathReader::ClasspathReader(const std::vector<Path>& classpaths)
    : classpaths(classpaths)
    {

    }

    const LocatedClassFile* ClasspathReader::readClass(ustr_view internalName)
    {
        const auto entry = classFiles.find(ustr(internalName));
        if (const auto* cached = entry == classFiles.end() ? nullptr : entry->second.get())
        {
            return cached;
        }

        if (!isValidJvmInternalClassName(internalName)
            || internalName.find_first_of(u"\\:") != ustr_view::npos
            || internalName.find(u'\0') != ustr_view::npos)
        {
            return nullptr;
        }

        const Path relativePath(fs::path(ustr(internalName) + u".class"));
        const auto utf8Name = relativePath.generic_u8string();
        const std::string entryName(utf8Name.begin(), utf8Name.end());

        const auto makeResult = [&](const Path& path, bc::ClassFile file) -> const LocatedClassFile*
        {
            if (file.getClassName() != internalName)
            {
                throw std::runtime_error("Class name mismatch for " + entryName + " in " + path.string());
            }
            auto located = makeUniq<LocatedClassFile>(path, smove(file));
            return classFiles.try_emplace(ustr(internalName), smove(located)).first->second.get();
        };

        for (const auto& path : classpaths)
        {
            if (fs::is_directory(path.fsPath()))
            {
                const Path candidate = path / relativePath;
                if (fs::is_regular_file(candidate.fsPath()))
                {
                    return makeResult(candidate, bc::ClassFileReader(candidate).read());
                }
            }
            else if (path.extension() == ".jar" && fs::is_regular_file(path.fsPath()))
            {
                if (const auto bytes = FileIOTool::readZipEntry(path, entryName))
                {
                    return makeResult(path, bc::ClassFileReader(*bytes).read());
                }
            }
        }
        return nullptr;
    }
} // javac
