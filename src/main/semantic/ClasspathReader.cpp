//
// Created by NHCM on 2026/12/8.
//

#include "ClasspathReader.h"

#include <algorithm>
#include "main/util/DataUtil.h"
#include "main/util/MathUtil.h"
#include "main/util/PrintUtil.h"
#include <cctype>
#include <charconv>
#include <stdexcept>
#include <set>
#include <ranges>
#include <regex>
#include <span>
#include <cstdlib>

#include "main/bytecode/ClassFileReader.h"
#include "main/tool/EncodingTool.h"

namespace javac::semantic
{
    static std::string displayPath(Path path)
    {
        path.make_preferred();
        return path.string();
    }

    opt<Path> ClasspathReader::runtimeArchive(const Path& home)
    {
        for (const Path& archive : {
                 home / Path("lib/modules"),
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
            if (auto archive = runtimeArchive(Path{fs::path(javaHome)}))
                return archive;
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
            if (end == decltype(directories)::npos)
            {
                break;
            }
            directories.remove_prefix(end + 1);
        }
        return std::nullopt;
    }

    bool ClasspathReader::loadPlatformSignatures(const Path& archive)
    {
        if (!fs::is_regular_file(archive.fsPath()))
        {
            return false;
        }
        const auto& entries = archiveReader(archive).entries();
        // ct.sym uses one base-36 digit per release, with uppercase letters starting at Java 10.
        constexpr std::string_view releaseCodes = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ";
        if (release >= releaseCodes.size())
            return false;
        const char version = releaseCodes[release];
        const auto selected = [version](std::string_view entry)
        {
            return entry.substr(0, entry.find('/')).find(version) != std::string_view::npos;
        };
        // Early JDKs stored pre-module signatures directly under the release section.
        const bool flatLayout = release == 8 && std::ranges::any_of(entries, [&](const std::string& entry)
        {
            return selected(entry) && entry.substr(entry.find('/') + 1) == "java/lang/Object.sig";
        });
        const Path base = release == 8 ? archive : archive / Path("java.base");
        for (const std::string& entry : entries)
        {
            if (!entry.ends_with(".sig") || !selected(entry))
            {
                continue;
            }
            const auto sectionEnd = entry.find('/');
            if (sectionEnd == std::string::npos)
            {
                continue;
            }
            std::string_view name(entry);
            name.remove_prefix(sectionEnd + 1);
            Path container = archive;
            if (!flatLayout)
            {
                const auto moduleEnd = name.find('/');
                if (moduleEnd == std::string_view::npos)
                {
                    continue;
                }
                if (release >= 9)
                {
                    container = archive / Path(name.substr(0, moduleEnd));
                }
                name.remove_prefix(moduleEnd + 1);
            }
            platformSignatures[container].try_emplace(std::string(name), entry);
        }
        const auto found = platformSignatures.find(base);
        if (found == platformSignatures.end() || !found->second.contains("java/lang/Object.sig")
            || (release >= 9 && !found->second.contains("module-info.sig")))
        {
            platformSignatures.clear();
            return false;
        }
        signatureArchive = archive;
        if (release == 8)
        {
            classpaths.insert(classpaths.begin(), archive);
        }
        return true;
    }

    opt<ByteArray> ClasspathReader::readPlatformSignature(const Path& container, const std::string& name)
    {
        const auto& signatures = platformSignatures.at(container);
        if (const auto entry = signatures.find(name); entry != signatures.end())
        {
            return archiveReader(*signatureArchive).readEntry(entry->second);
        }
        return std::nullopt;
    }

    ClasspathReader::ClasspathReader(const std::vector<Path>& classpaths, const std::vector<Path>& modulePaths,
                                     unsigned release, bool useReleasePlatform,
                                     std::function<void(std::string_view)> logVerbose)
    : logVerbose(smove(logVerbose)), classpaths(classpaths), release(release), runtime(findRuntimeArchive())
    {
        const auto startedAt = this->logVerbose ? jcutils::getMSTime() : 0;
        if (this->logVerbose)
        {
            for (const Path& path : classpaths)
                this->logVerbose("Classpath entry \"" + displayPath(path) + "\"");
        }
        if (useReleasePlatform)
        {
            if (!runtime)
            {
                throw std::runtime_error("Could not locate a JDK for --release " + std::to_string(release));
            }
            Path home = runtime->parent_path().parent_path();
            if (home.filename() == "jre")
            {
                home = home.parent_path();
            }
            if (!loadPlatformSignatures(home / Path("lib/ct.sym")))
            {
                const Path metadata = home / Path("release");
                const std::regex version("(^|\n)JAVA_VERSION=\""
                    + std::string(release == 8 ? "(1\\.)?" : "") + std::to_string(release) + R"(([."+-]))");
                if (!fs::is_regular_file(metadata.fsPath())
                    || !std::regex_search(FileIOTool::readUtf8(metadata), version))
                {
                    throw std::runtime_error("JDK at " + home.string() + " has no platform signatures for --release "
                        + std::to_string(release));
                }
            }
        }
        if (runtime && !signatureArchive)
        {
            if (runtime->filename() == "modules")
            {
                runtimeImage.emplace(*runtime);
                for (const ustr& name : runtimeImage->moduleNames())
                    imageModules.emplace(*runtime / Path(fs::path(name)), name);
            }
            else
            {
                this->classpaths.push_back(*runtime);
            }
        }
        if (this->logVerbose)
        {
            if (const auto& platform = signatureArchive ? signatureArchive : runtime)
                this->logVerbose("JDK platform \"" + displayPath(*platform) + "\"");
        }
        for (std::size_t i = 0; i < this->classpaths.size(); ++i)
            indexClasspath(i);

        const auto discover = [&](const Path& candidate)
        {
            if (const opt<bc::ClassFile> file = readModule(candidate))
            {
                if (const auto descriptor = file->getModuleDescriptor())
                {
                    moduleArchives.try_emplace(ustr(descriptor->name), candidate);
                }
            }
            else if (candidate.extension() == ".jar" && fs::is_regular_file(candidate.fsPath()))
            {
                std::string name = manifestAttribute(candidate, "automatic-module-name");
                if (name.empty())
                {
                    name = candidate.stem().string();
                    static const std::regex version(R"(-[0-9]+(\.|$))");
                    std::smatch match;
                    if (std::regex_search(name, match, version))
                    {
                        name.resize(match.position());
                    }
                    static const std::regex separators("[^A-Za-z0-9]+");
                    name = std::regex_replace(name, separators, ".");
                    if (name.starts_with('.'))
                    {
                        name.erase(0, 1);
                    }
                    if (name.ends_with('.'))
                    {
                        name.pop_back();
                    }
                }
                static const std::regex qualified(R"([A-Za-z_$][A-Za-z0-9_$]*(\.[A-Za-z_$][A-Za-z0-9_$]*)*)");
                if (std::regex_match(name, qualified))
                {
                    const ustr module = EncodingTool::utf8ToUtf16(name);
                    if (moduleArchives.try_emplace(module, candidate).second)
                    {
                        automaticModules.emplace(module, candidate);
                    }
                }
            }
        };
        for (const Path& path : modulePaths)
        {
            if (this->logVerbose)
                this->logVerbose("Scanning module path \"" + displayPath(path) + "\"");
            if (fs::is_regular_file(path.fsPath()) || fs::is_regular_file((path / Path("module-info.class")).fsPath()))
            {
                discover(path);
            }
            else if (fs::is_directory(path.fsPath()))
            {
                std::vector<Path> candidates;
                for (const fs::directory_entry& entry : fs::directory_iterator(path.fsPath()))
                {
                    candidates.emplace_back(entry.path());
                }
                std::ranges::sort(candidates);
                for (const Path& candidate : candidates)
                {
                    discover(candidate);
                }
            }
        }
        if (this->logVerbose)
            this->logVerbose("Initialized classpath and module path (" + std::to_string(moduleArchives.size())
                + " external module(s))" + jcutils::verboseDurationSuffix(jcutils::getMSTime() - startedAt));
    }

    opt<LocatedModule> ClasspathReader::loadModule(ustr_view name)
    {
        const auto startedAt = logVerbose ? jcutils::getMSTime() : 0;
        opt<Path> path = addRuntimeModule(name);
        if (!path)
        {
            const auto archive = moduleArchives.find(ustr(name));
            if (archive == moduleArchives.end())
                return std::nullopt;
            path = archive->second;
            appendClasspath(*path);
        }
        auto descriptor = readModule(*path);
        if (logVerbose)
            logVerbose("Loading module " + EncodingTool::utf16ToUtf8(name) + " from \"" + displayPath(*path)
                + "\"" + jcutils::verboseDurationSuffix(jcutils::getMSTime() - startedAt));
        return LocatedModule{smove(*path), smove(descriptor)};
    }

    std::vector<ustr> ClasspathReader::runtimeModuleNames() const
    {
        if (signatureArchive)
        {
            std::vector<ustr> names;
            if (release >= 9)
            {
                for (const auto& [path, signatures] : platformSignatures)
                {
                    if (signatures.contains("module-info.sig"))
                    {
                        names.push_back(path.filename().u16string());
                    }
                }
            }
            return names;
        }
        if (runtimeImage)
            return runtimeImage->moduleNames();

        std::vector<ustr> names;
        if (runtime && runtime->extension() == ".jmod")
        {
            for (const auto& entry : fs::directory_iterator(runtime->parent_path()))
            {
                if (entry.path().extension() == ".jmod" && entry.is_regular_file())
                    names.push_back(entry.path().stem().u16string());
            }
            std::ranges::sort(names);
        }
        return names;
    }

    opt<Path> ClasspathReader::addRuntimeModule(ustr_view name)
    {
        if (!runtime || name.find_first_of(u"/\\:") != ustr_view::npos)
        {
            return std::nullopt;
        }
        if (signatureArchive)
        {
            const Path archive = *signatureArchive / Path(fs::path(name));
            const auto found = platformSignatures.find(archive);
            if (found == platformSignatures.end() || !found->second.contains("module-info.sig"))
            {
                return std::nullopt;
            }
            appendClasspath(archive);
            return archive;
        }
        if (runtimeImage)
        {
            const Path archive = *runtime / Path(fs::path(name));
            if (!imageModules.contains(archive))
                return std::nullopt;
            appendClasspath(archive);
            return archive;
        }
        if (runtime->extension() != ".jmod")
            return std::nullopt;
        const Path archive = runtime->parent_path() / Path(fs::path(ustr(name) + u".jmod"));
        if (!fs::is_regular_file(archive.fsPath()))
        {
            return std::nullopt;
        }
        appendClasspath(archive);
        return archive;
    }

    static std::string_view packagePath(std::string_view entry)
    {
        const auto slash = entry.rfind('/');
        return slash == std::string_view::npos ? std::string_view{} : entry.substr(0, slash);
    }

    void ClasspathReader::indexClasspath(std::size_t index)
    {
        const auto addPackage = [&](std::string_view entry)
        {
            auto& roots = platformPackages[packagePath(entry)];
            if (roots.empty() || roots.back() != index)
                roots.push_back(index);
        };
        const Path& path = classpaths[index];
        if (const auto image = imageModules.find(path); image != imageModules.end())
        {
            for (const auto& entry : runtimeImage->classNames(image->second))
                addPackage(entry);
        }
        else if (const auto platform = platformSignatures.find(path); platform != platformSignatures.end())
        {
            for (const auto& entry : std::views::keys(platform->second))
                addPackage(entry);
        }
        else
            otherRoots.push_back(index);
    }

    void ClasspathReader::appendClasspath(const Path& path)
    {
        if (!jcutils::contains(classpaths, path))
        {
            classpaths.push_back(path);
            indexClasspath(classpaths.size() - 1);
            // Only unqualified lookups and those restricted to the new root can change.
            for (auto& [root, cache] : classFiles)
                if (root.empty() || root == path)
                    std::erase_if(cache, [](const auto& entry) { return !entry.second; });
        }
    }

    ZipArchive& ClasspathReader::archiveReader(const Path& archive)
    {
        const auto startedAt = logVerbose ? jcutils::getMSTime() : 0;
        const auto [entry, inserted] = archives.try_emplace(archive, archive, archive.extension() == ".jmod" ? 4 : 0);
        if (logVerbose && inserted)
            logVerbose("Opened archive \"" + displayPath(archive) + "\""
                + jcutils::verboseDurationSuffix(jcutils::getMSTime() - startedAt));
        return entry->second;
    }

    std::string ClasspathReader::manifestAttribute(const Path& archive, std::string_view name)
    {
        const auto [entry, inserted] = manifests.try_emplace(archive);
        if (inserted)
        {
            if (const opt<ByteArray> bytes = archiveReader(archive).readEntry("META-INF/MANIFEST.MF"))
            {
                entry->second.assign(reinterpret_cast<const char*>(bytes->data()), bytes->size());
            }
        }
        std::string_view remaining = entry->second;
        std::string header;
        std::string value;
        while (!remaining.empty())
        {
            const std::size_t end = remaining.find_first_of("\r\n");
            const std::string_view line = remaining.substr(0, end);
            if (end == std::string_view::npos)
            {
                remaining = {};
            }
            else
            {
                const bool crlf = remaining.substr(end).starts_with("\r\n");
                remaining.remove_prefix(end + (crlf ? 2 : 1));
            }
            if (line.starts_with(' '))
            {
                value += line.substr(1);
                continue;
            }
            if (header == name)
            {
                return value;
            }
            if (line.empty())
            {
                break;
            }
            const std::size_t colon = line.find(": ");
            if (colon == std::string_view::npos)
            {
                continue;
            }
            header = line.substr(0, colon);
            std::ranges::transform(header, header.begin(), [](unsigned char ch) { return std::tolower(ch); });
            value = line.substr(colon + 2);
        }
        return header == name ? value : std::string{};
    }

    bool ClasspathReader::isMultiRelease(const Path& archive)
    {
        const auto known = multiReleaseArchives.find(archive);
        if (known != multiReleaseArchives.end())
        {
            return known->second;
        }
        std::string enabled = manifestAttribute(archive, "multi-release");
        std::ranges::transform(enabled, enabled.begin(), [](unsigned char ch) { return std::tolower(ch); });
        return multiReleaseArchives.try_emplace(archive, enabled == "true").first->second;
    }

    opt<ByteArray> ClasspathReader::readJarEntry(const Path& archive, const std::string& entry)
    {
        ZipArchive& reader = archiveReader(archive);
        if (release >= 9 && isMultiRelease(archive))
        {
            for (unsigned level = release; level >= 9; --level)
            {
                if (opt<ByteArray> bytes = reader.readEntry("META-INF/versions/" + std::to_string(level) + "/" + entry))
                {
                    return bytes;
                }
            }
        }
        return reader.readEntry(entry);
    }

    opt<bc::ClassFile> ClasspathReader::readModule(const Path& archive)
    {
        if (platformSignatures.contains(archive))
        {
            if (const auto bytes = readPlatformSignature(archive, "module-info.sig"))
            {
                return bc::ClassFileReader(*bytes).read();
            }
            return std::nullopt;
        }
        if (const auto image = imageModules.find(archive); image != imageModules.end())
        {
            if (const auto bytes = runtimeImage->readClass(image->second, "module-info.class"))
                return bc::ClassFileReader(*bytes).read();
            return std::nullopt;
        }
        if (fs::is_directory(archive.fsPath()))
        {
            const Path descriptor = archive / Path("module-info.class");
            if (fs::is_regular_file(descriptor.fsPath()))
            {
                return bc::ClassFileReader(descriptor).read();
            }
            return std::nullopt;
        }
        const bool jmod = archive.extension() == ".jmod";
        if (!jmod && archive.extension() != ".jar")
        {
            return std::nullopt;
        }
        const opt<ByteArray> bytes = jmod ? archiveReader(archive).readEntry("classes/module-info.class")
                                         : readJarEntry(archive, "module-info.class");
        if (bytes)
        {
            return bc::ClassFileReader(*bytes).read();
        }
        return std::nullopt;
    }

    std::vector<ustr> ClasspathReader::readModulePackages(const Path& archive)
    {
        std::set<ustr> packages;
        const auto addClass = [&](ustr_view name)
        {
            constexpr ustr_view prefix = u"META-INF/versions/";
            if (name.starts_with(prefix))
            {
                if (release < 9 || !isMultiRelease(archive))
                    return;
                name.remove_prefix(prefix.size());
                const auto delimiter = name.find(u'/');
                if (delimiter == ustr_view::npos || delimiter == 0 || name.front() == u'0')
                    return;
                const auto version = EncodingTool::utf16ToUtf8(name.substr(0, delimiter));
                const char* end = version.data() + version.size();
                unsigned level = 0;
                const auto parsed = std::from_chars(version.data(), end, level);
                if (parsed.ptr != end || parsed.ec != std::errc{} || level < 9 || level > release)
                    return;
                name.remove_prefix(delimiter + 1);
            }
            const std::size_t slash = name.rfind(u'/');
            if (slash != ustr_view::npos && name.ends_with(u".class") && !name.starts_with(u"META-INF/"))
            {
                packages.emplace(name.substr(0, slash));
            }
        };
        if (const auto platform = platformSignatures.find(archive); platform != platformSignatures.end())
        {
            for (const auto& [name, entry] : platform->second)
            {
                if (const auto slash = name.rfind('/'); slash != std::string::npos)
                {
                    packages.emplace(EncodingTool::utf8ToUtf16(name.substr(0, slash)));
                }
            }
        }
        else if (fs::is_directory(archive.fsPath()))
        {
            for (const fs::directory_entry& entry : fs::recursive_directory_iterator(archive.fsPath()))
            {
                if (entry.is_regular_file())
                {
                    addClass(entry.path().lexically_relative(archive.fsPath()).generic_u16string());
                }
            }
        }
        else if (archive.extension() == ".jar")
        {
            for (const std::string& entry : archiveReader(archive).entries())
            {
                addClass(EncodingTool::utf8ToUtf16(entry));
            }
        }
        return {packages.begin(), packages.end()};
    }

    const LocatedClassFile* ClasspathReader::readClass(ustr_view internalName, const Path& preferred)
    {
        auto& cache = classFiles[preferred];
        if (const auto entry = cache.find(internalName); entry != cache.end())
            return entry->second.get();
        if (!preferred.empty())
        {
            // Member loading asks for the same class again with its known origin.
            const auto& unqualified = classFiles[Path{}];
            if (const auto entry = unqualified.find(internalName); entry != unqualified.end() && entry->second
                && entry->second->container == preferred)
                return entry->second.get();
        }

        if (!isValidJvmInternalClassName(internalName)
            || internalName.find_first_of(u"\\:") != ustr_view::npos
            || internalName.find(u'\0') != ustr_view::npos)
        {
            return nullptr;
        }

        const std::string entryName = EncodingTool::utf16ToUtf8(internalName) + ".class";
        const auto startedAt = logVerbose ? jcutils::getMSTime() : 0;

        const auto read = [&](const Path& path, const Path& container, const auto& input,
                              opt<std::string> archiveEntry = std::nullopt) -> const LocatedClassFile*
        {
            try
            {
                auto file = bc::ClassFileReader(input).read();
                if (file.getClassName() != internalName)
                    throw std::runtime_error("Class name mismatch for " + entryName + " in " + path.string());
                if (logVerbose)
                    logVerbose("Loaded class " + entryName + " from \"" + displayPath(path) + "\""
                        + jcutils::verboseDurationSuffix(jcutils::getMSTime() - startedAt));
                auto located = makeUniq<LocatedClassFile>(path, smove(file), container, smove(archiveEntry));
                return cache.try_emplace(ustr(internalName), smove(located)).first->second.get();
            } catch (const bc::bytecode_exception& error)
            {
                throw std::runtime_error(path.string() + ": " + entryName + ", byte " + std::to_string(error.offset)
                    + ": " + std::string(bc::classFileErrorMessage(error.type)));
            }
        };

        // Merge the candidate platform modules with ordinary roots in classpath order.
        std::span<const std::size_t> platformRoots;
        if (const auto found = platformPackages.find(packagePath(entryName)); found != platformPackages.end())
            platformRoots = found->second;
        std::span<const std::size_t> ordinaryRoots = otherRoots;
        while (!platformRoots.empty() || !ordinaryRoots.empty())
        {
            auto& roots = ordinaryRoots.empty() || (!platformRoots.empty() && platformRoots.front() < ordinaryRoots.front())
                ? platformRoots : ordinaryRoots;
            const auto& path = classpaths[roots.front()];
            roots = roots.subspan(1);
            if (!preferred.empty() && path != preferred)
            {
                continue;
            }
            if (const auto platform = platformSignatures.find(path); platform != platformSignatures.end())
            {
                const std::string name = entryName.substr(0, entryName.size() - 6) + ".sig";
                if (const auto entry = platform->second.find(name); entry != platform->second.end())
                {
                    if (const auto bytes = archiveReader(*signatureArchive).readEntry(entry->second))
                    {
                        return read(*signatureArchive, path, *bytes, entry->second);
                    }
                }
                continue;
            }
            if (const auto image = imageModules.find(path); image != imageModules.end())
            {
                if (const auto bytes = runtimeImage->readClass(image->second, entryName))
                    return read(*runtime, path, *bytes, path.filename().string() + "/" + entryName);
                continue;
            }
            const auto archive = archives.find(path);
            if (archive == archives.end() && fs::is_directory(path.fsPath()))
            {
                const Path candidate = path / Path(fs::path(ustr(internalName) + u".class"));
                if (fs::is_regular_file(candidate.fsPath()))
                {
                    return read(candidate, path, candidate);
                }
            } else if (archive != archives.end() || ((path.extension() == ".jar" || path.extension() == ".jmod")
                && fs::is_regular_file(path.fsPath())))
            {
                const bool jmod = path.extension() == ".jmod";
                // A JMOD starts with a four-byte header before its ZIP payload.
                const std::string archiveEntry = jmod ? "classes/" + entryName : entryName;
                const opt<ByteArray> bytes = jmod ? archiveReader(path).readEntry(archiveEntry)
                                                 : readJarEntry(path, entryName);
                if (bytes)
                {
                    return read(path, path, *bytes, archiveEntry);
                }
            }
        }
        cache.try_emplace(ustr(internalName), nullptr);
        return nullptr;
    }
} // javac
