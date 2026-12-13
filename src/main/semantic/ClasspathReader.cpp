//
// Created by NHCM on 2026/12/8.
//

#include "ClasspathReader.h"

#include <stdexcept>
#include <cstdlib>

#include "main/bytecode/ClassFileReader.h"
#include "main/tool/FileIoTool.h"

namespace javac::semantic
{
    opt<Path> ClasspathReader::runtimeArchive(const Path& home)
    {
        for (const Path& archive : {
                 home / Path("jmods/java.base.jmod"),
                 home / Path("jre/lib/rt.jar"),
                 home / Path("lib/rt.jar")
             })
        {
            std::error_code error;
            if (fs::is_regular_file(archive.fsPath(), error))
            {
                return archive;
            }
        }
        return std::nullopt;
    }

    opt<Path> ClasspathReader::findRuntimeArchive()
    {
        #ifdef _WIN32
        const wchar_t* javaHome = _wgetenv(L"JAVA_HOME");
        const wchar_t* path = _wgetenv(L"PATH");
        constexpr wchar_t separator = L';';
        const Path executable("java.exe");
        #else
        const char* javaHome = std::getenv("JAVA_HOME");
        const char* path = std::getenv("PATH");
        constexpr char separator = ':';
        const Path executable("java");
        #endif
        if (javaHome && *javaHome)
        {
            return runtimeArchive(Path{fs::path(javaHome)});
        }
        if (!path)
        {
            return std::nullopt;
        }

        std::basic_string_view directories(path);
        while (!directories.empty())
        {
            const std::size_t end = directories.find(separator);
            const Path directory{fs::path(directories.substr(0, end))};
            if (!directory.empty())
            {
                std::error_code error;
                const fs::path java = fs::canonical((directory / executable).fsPath(), error);
                if (!error)
                {
                    if (const opt<Path> archive = runtimeArchive(Path{java.parent_path().parent_path()}))
                    {
                        return archive;
                    }
                }
            }
            if (end == std::basic_string_view<wchar_t>::npos)
            {
                break;
            }
            directories.remove_prefix(end + 1);
        }
        return std::nullopt;
    }

    ClasspathReader::ClasspathReader(const std::vector<Path>& classpaths)
    : classpaths(classpaths)
    {
        if (const opt<Path> archive = findRuntimeArchive())
        {
            this->classpaths.push_back(*archive);
        }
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
        const auto read = [&](const Path& path, const auto& input) -> const LocatedClassFile*
        {
            try
            {
                return makeResult(path, bc::ClassFileReader(input).read());
            } catch (const bc::bytecode_exception& error)
            {
                throw std::runtime_error(path.string() + ": " + entryName + ", byte " + std::to_string(error.offset)
                    + ": " + std::string(bc::classFileErrorMessage(error.type)));
            }
        };

        for (const auto& path : classpaths)
        {
            if (fs::is_directory(path.fsPath()))
            {
                const Path candidate = path / relativePath;
                if (fs::is_regular_file(candidate.fsPath()))
                {
                    return read(candidate, candidate);
                }
            } else if ((path.extension() == ".jar" || path.extension() == ".jmod") &&
                fs::is_regular_file(path.fsPath()))
            {
                const bool jmod = path.extension() == ".jmod";
                // A JMOD starts with a four-byte header before its ZIP payload.
                if (const auto bytes = FileIOTool::readZipEntry(path, jmod ? "classes/" + entryName : entryName,
                                                                jmod ? 4 : 0))
                {
                    return read(path, *bytes);
                }
            }
        }
        return nullptr;
    }
} // javac
