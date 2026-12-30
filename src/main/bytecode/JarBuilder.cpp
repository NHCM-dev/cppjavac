#include "JarBuilder.h"

#include <algorithm>
#include <charconv>
#include <cstring>
#include <ctime>
#include <miniz.h>
#include <set>
#include <span>
#include <stdexcept>

#include "JarManifest.h"
#include "assembler/ClassFileGenerator.h"
#include "main/tool/EncodingTool.h"
#include "main/tool/FileIoTool.h"

namespace javac::bc
{
    constexpr std::string_view manifestName = "META-INF/MANIFEST.MF";

    static std::string upper(std::string value)
    {
        for (char& c : value)
            if (c >= 'a' && c <= 'z')
                c -= 'a' - 'A';
        return value;
    }

    static std::string entryName(std::string name)
    {
        std::ranges::replace(name, '\\', '/');
        if (name.empty() || name.starts_with('/') || name.contains(':') || name.contains('\0')
            || name.size() > 65535 || name.contains("//") || name.ends_with('/'))
            throw std::invalid_argument("Invalid JAR entry: " + name);
        const std::string rooted = "/" + name + "/";
        if (rooted.contains("/../") || rooted.contains("/./"))
            throw std::invalid_argument("Unsafe JAR entry: " + name);
        return name;
    }

    // miniz seeks back to fill the local header so even STORED entries work with JarInputStream.
    class JarWriter
    {
        ByteArray bytes;
        mz_zip_archive zip{};
        unsigned level;
        std::time_t timestamp{};
        std::set<std::string> names;
        std::map<std::string, ByteArray> services;

        static size_t write(void* context, mz_uint64 offset, const void* data, size_t size) noexcept
        {
            auto& output = *static_cast<ByteArray*>(context);
            if (!size || offset > output.size() || size > output.max_size() - offset)
                return 0;
            try
            {
                if (offset + size > output.size())
                    output.resize(static_cast<size_t>(offset) + size);
                std::memcpy(output.data() + offset, data, size);
                return size;
            }
            catch (...)
            {
                return 0;
            }
        }

        static size_t read(void* context, mz_uint64 offset, void* data, size_t size) noexcept
        {
            const auto source = *static_cast<std::span<const std::byte>*>(context);
            if (offset >= source.size())
                return 0;
            size = std::min(size, source.size() - static_cast<size_t>(offset));
            std::memcpy(data, source.data() + offset, size);
            return size;
        }

        void append(const std::string& name, std::span<const std::byte> content)
        {
            if (!names.insert(name).second)
                throw std::runtime_error("Duplicate JAR entry: " + name);
            if (!mz_zip_writer_add_read_buf_callback(&zip, name.c_str(), read, &content, content.size(),
                    &timestamp, nullptr, 0, level | MZ_ZIP_FLAG_WRITE_HEADER_SET_SIZE, nullptr, 0, nullptr, 0))
                throw std::runtime_error("Cannot write JAR entry " + name + ": "
                    + mz_zip_get_error_string(mz_zip_get_last_error(&zip)));
        }

    public:
        explicit JarWriter(unsigned compression) : level(compression)
        {
            // Use a valid, stable DOS timestamp for reproducible builds.
            std::tm epoch{};
            epoch.tm_year = 80;
            epoch.tm_mday = 1;
            epoch.tm_isdst = -1;
            timestamp = std::mktime(&epoch);
            zip.m_pIO_opaque = &bytes;
            zip.m_pWrite = write;
            if (!mz_zip_writer_init(&zip, 0))
                throw std::runtime_error("Cannot initialize JAR writer");
        }

        JarWriter(const JarWriter&) = delete;
        JarWriter& operator=(const JarWriter&) = delete;
        ~JarWriter() { mz_zip_writer_end(&zip); }

        void manifest(const std::string& text)
        {
            append(std::string(manifestName), std::as_bytes(std::span(text)));
        }

        void add(const std::string& name, const ByteArray& content)
        {
            if (upper(name) == manifestName)
                throw std::runtime_error("Reserved JAR entry META-INF/MANIFEST.MF, use -Jmanifest");
            if (name.starts_with("META-INF/services/"))
            {
                auto& merged = services[name];
                if (!merged.empty() && merged.back() != std::byte{'\n'})
                    merged.push_back(std::byte{'\n'});
                merged.insert(merged.end(), content.begin(), content.end());
                return;
            }
            append(name, content);
        }

        ByteArray finish(const JarLog& log)
        {
            for (const auto& [name, data] : services)
                append(name, data);
            if (!mz_zip_writer_finalize_archive(&zip))
                throw std::runtime_error("Cannot finalize JAR");
            log("Packed " + std::to_string(names.size()) + " JAR entries");
            return smove(bytes);
        }
    };

    static bool hasMain(const ClassFile& file, LangLevel target)
    {
        const auto& methods = file.getMethods();
        for (const auto& method : methods)
        {
            if (method.getName(file) != u"main")
                continue;
            const bool args = method.getDescriptor(file) == u"([Ljava/lang/String;)V";
            const bool isStatic = hasFlag(method.accessFlags, MethodAccessFlag::STATIC);
            if (args && isStatic && hasFlag(method.accessFlags, MethodAccessFlag::PUBLIC))
                return true;
            if (target < LangLevel::TwentyFive || (!args && method.getDescriptor(file) != u"()V")
                || hasFlag(method.accessFlags, MethodAccessFlag::PRIVATE))
                continue;
            if (isStatic || (!hasFlag(file.getAccessFlags(), ClassAccessFlag::ABSTRACT)
                && std::ranges::any_of(methods, [&](const MethodInfo& ctor)
                {
                    return ctor.getName(file) == INIT_METHOD && ctor.getDescriptor(file) == u"()V"
                        && !hasFlag(ctor.accessFlags, MethodAccessFlag::PRIVATE);
                })))
                return true;
        }
        return false;
    }

    static void ensureDifferent(const Path& input, const Path& output)
    {
        if (fs::exists(output) && fs::exists(input) && fs::equivalent(output, input))
            throw std::runtime_error("JAR output would overwrite input: " + input.string());
    }

    static std::string makeManifest(const JarOptions& options, const std::vector<std::string>& mains,
                                    const JarLog& log)
    {
        JarManifest manifest;
        if (!options.manifest.empty())
        {
            log("Reading JAR manifest " + options.manifest.string());
            manifest.parse(FileIOTool::readUtf8(options.manifest));
        }
        if (!options.mainClass.empty())
        {
            manifest.attribute("Main-Class") = options.mainClass;
            log("Explicit Main-Class: " + options.mainClass);
        }
        else if (const auto name = manifest.value("Main-Class"); !name.empty())
            log("Manifest Main-Class: " + name);
        else if (mains.size() == 1)
        {
            manifest.attribute("Main-Class") = mains.front();
            log("Detected Main-Class: " + mains.front());
        }
        else
            log("Omitting Main-Class: " + std::to_string(mains.size()) + " compiled entry points");
        manifest.appendClassPath(options.manifestClassPath);
        if (!options.manifestClassPath.empty())
            log("Manifest Class-Path: " + manifest.value("Class-Path"));
        log("Generating META-INF/MANIFEST.MF");
        return manifest.serialize();
    }

    static void addResources(JarWriter& writer, const JarResource& resource, const Path& output, const JarLog& log)
    {
        std::string dest = resource.destination;
        std::ranges::replace(dest, '\\', '/');
        const bool prefix = dest.ends_with('/') || resource.paths.size() > 1;
        if (dest.ends_with('/'))
            dest.pop_back();
        if (!resource.destination.empty())
            dest = entryName(dest);
        const std::string root = dest.empty() ? "" : dest + "/";
        for (const auto& path : resource.paths)
        {
            ensureDifferent(path, output);
            if (fs::is_regular_file(path))
            {
                const auto name = entryName(dest.empty() || prefix ? root + path.filename().string() : dest);
                log("Adding resource " + path.string() + " as " + name);
                writer.add(name, FileIOTool::readBytes(path));
                continue;
            }
            if (!fs::is_directory(path))
                throw std::runtime_error("JAR resource not found: " + path.string());
            log("Adding resources from " + path.string() + " under /" + root);
            std::map<std::string, Path> files;
            const bool existingOutput = fs::exists(output);
            for (const auto& entry : fs::recursive_directory_iterator(path))
            {
                if (!entry.is_regular_file() || (existingOutput && fs::equivalent(entry.path(), output)))
                    continue;
                const Path relative = entry.path().lexically_relative(path);
                const auto name = entryName(root + relative.string());
                if (!files.emplace(name, entry.path()).second)
                    throw std::runtime_error("Duplicate JAR resource: " + name);
            }
            for (const auto& [name, file] : files)
                writer.add(name, FileIOTool::readBytes(file));
        }
    }

    static bool skipDependencyEntry(const std::string& name)
    {
        if (name == "module-info.class")
            return true;
        if (!name.starts_with("META-INF/"))
            return false;
        const auto key = upper(name);
        if (key == manifestName || key == "META-INF/INDEX.LIST")
            return true;
        if (key.find('/', 9) != std::string::npos)
            return false;
        return key.ends_with(".SF") || key.ends_with(".RSA") || key.ends_with(".DSA")
            || key.ends_with(".EC") || key.starts_with("META-INF/SIG-");
    }

    // Materialize the same multi-release view as the compiler, even for -Jno-manifest.
    static void addDependency(JarWriter& writer, const Path& path, unsigned release, const JarLog& log)
    {
        log("Merging JAR dependency " + path.string());
        ZipArchive archive(path, 0, ZipArchive::Access::Bulk);
        bool multiRelease = false;
        if (const auto bytes = archive.readEntry(std::string(manifestName)); bytes && !bytes->empty())
        {
            JarManifest manifest;
            const std::string_view text(reinterpret_cast<const char*>(bytes->data()), bytes->size());
            manifest.parse(text.substr(0, std::min(text.find("\n\n"), text.find("\r\n\r\n"))));
            multiRelease = upper(manifest.value("Multi-Release")) == "TRUE";
        }
        constexpr std::string_view versions = "META-INF/versions/";
        std::map<std::string, std::pair<unsigned, std::string>> selected;
        for (const auto& source : archive.entries())
        {
            if (source.ends_with('/'))
                continue;
            auto name = entryName(source);
            unsigned version = 0;
            if (name.starts_with(versions))
            {
                const auto slash = name.find('/', versions.size());
                if (!multiRelease || slash == std::string::npos)
                    continue;
                const auto end = name.data() + slash;
                const auto parsed = std::from_chars(name.data() + versions.size(), end, version);
                if (parsed.ec != std::errc{} || parsed.ptr != end || version < 9 || version > release)
                    continue;
                name.erase(0, slash + 1);
            }
            if (skipDependencyEntry(name))
                continue;
            auto& [best, original] = selected[name];
            if (!original.empty() && best == version)
                throw std::runtime_error("Duplicate entry in " + path.string() + ": " + source);
            if (original.empty() || best < version)
            {
                best = version;
                original = source;
            }
        }
        for (const auto& [name, selection] : selected)
        {
            const auto bytes = archive.readEntry(selection.second);
            if (!bytes)
                throw std::runtime_error("Missing entry " + selection.second + " in " + path.string());
            writer.add(name, *bytes);
        }
        log("Merged " + std::to_string(selected.size()) + " entries from " + path.string());
    }

    ByteArray buildJar(const JavacConfig& config, const Path& output,
                       std::map<Path, ClassFile>& classes, const JarLog& log)
    {
        const auto& options = config.jar;
        if (fs::is_directory(output))
            throw std::runtime_error("Expected a JAR file, got directory: " + output.string());
        if (!options.manifest.empty())
            ensureDifferent(options.manifest, output);
        for (const auto& path : config.classPaths)
            ensureDifferent(path, output);
        for (const auto& path : config.modulePaths)
            ensureDifferent(path, output);

        log("Building JAR " + output.string() + " with compression level " + std::to_string(options.compression));
        JarWriter writer(options.compression);
        std::vector<std::string> mains;
        for (const auto& [path, file] : classes)
        {
            if (path.filename() == "module-info.class" && path.has_parent_path())
                throw std::runtime_error("Cannot package multiple modules in one JAR");
            if (!options.noManifest && hasMain(file, config.targetLangLevel))
            {
                auto name = EncodingTool::utf16ToUtf8(file.getClassName().value());
                std::ranges::replace(name, '/', '.');
                mains.push_back(smove(name));
            }
        }
        if (options.noManifest)
            log("Omitting JAR manifest (-Jno-manifest)");
        else
            writer.manifest(makeManifest(options, mains, log));

        for (auto& [path, file] : classes)
            writer.add(entryName(path.string()), ClassFileGenerator(smove(file)).generate());
        for (const auto& resource : options.resources)
            addResources(writer, resource, output, log);
        for (const auto& path : options.dependencies)
            addDependency(writer, path, static_cast<unsigned>(config.sourceLangLevel), log);
        return writer.finish(log);
    }
}
