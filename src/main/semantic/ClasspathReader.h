//
// Created by NHCM on 2026/12/8.
//

#ifndef CPPJAVAC_CLASSPATHREADER_H
#define CPPJAVAC_CLASSPATHREADER_H
#include <functional>
#include <map>
#include <unordered_map>

#include "main/bytecode/defs/ClassFileDef.h"
#include "main/core/DataDef.h"
#include "main/core/def/UnicodeString.h"
#include "RuntimeImage.h"
#include "main/tool/FileIoTool.h"

namespace javac::semantic
{
    struct LocatedClassFile
    {
        Path path;
        bc::ClassFile file;
        Path container;
        opt<std::string> archiveEntry;
    };

    struct LocatedModule
    {
        Path path;
        opt<bc::ClassFile> descriptor;
    };

    class ClasspathReader
    {
        std::function<void(std::string_view)> logVerbose;
        std::vector<Path> classpaths;
        std::map<ustr, Path> moduleArchives;
        std::map<Path, std::string> manifests;
        std::map<ustr, Path> automaticModules;
        std::map<Path, ZipArchive> archives;
        std::map<Path, bool> multiReleaseArchives;
        unsigned release;
        opt<Path> runtime;
        opt<RuntimeImage> runtimeImage;
        std::map<Path, ustr> imageModules;
        opt<Path> signatureArchive;
        std::map<Path, std::map<std::string, std::string, std::less<>>> platformSignatures;
        // Package views borrow the immutable entry names in runtimeImage or platformSignatures.
        std::unordered_map<std::string_view, std::vector<std::size_t>> platformPackages;
        std::vector<std::size_t> otherRoots;

        struct ClassNameHash
        {
            using is_transparent = void;
            std::size_t operator()(ustr_view name) const noexcept { return std::hash<ustr_view>{}(name); }
        };
        // A null entry is a cached miss. An empty path denotes an unrestricted search.
        using ClassCache = std::unordered_map<ustr, uptr<LocatedClassFile>, ClassNameHash, std::equal_to<>>;
        std::map<Path, ClassCache> classFiles;

        static opt<Path> runtimeArchive(const Path& home);
        static opt<Path> findRuntimeArchive();
        bool loadPlatformSignatures(const Path& archive);
        opt<ByteArray> readPlatformSignature(const Path& container, const std::string& name);
        void indexClasspath(std::size_t index);
        void appendClasspath(const Path& path);
        opt<Path> addRuntimeModule(ustr_view name);
        opt<bc::ClassFile> readModule(const Path& archive);
        ZipArchive& archiveReader(const Path& archive);
        bool isMultiRelease(const Path& archive);
    public:

        ClasspathReader(const std::vector<Path>& classpaths, const std::vector<Path>& modulePaths = {},
                        unsigned release = 8, bool useReleasePlatform = false,
                        std::function<void(std::string_view)> logVerbose = {});
        [[nodiscard]] const std::map<ustr, Path>& automaticModulePaths() const { return automaticModules; }
        std::vector<ustr> runtimeModuleNames() const;
        opt<LocatedModule> loadModule(ustr_view name);
        std::vector<ustr> readModulePackages(const Path& archive);
        opt<ByteArray> readJarEntry(const Path& archive, const std::string& entry);
        std::string manifestAttribute(const Path& archive, std::string_view name);

        // Returns nullptr if the class is not found. Will use internal cached table for cached class files
        const LocatedClassFile* readClass(ustr_view internalName, const Path& preferred = {});
    };
} // javac

#endif //CPPJAVAC_CLASSPATHREADER_H
