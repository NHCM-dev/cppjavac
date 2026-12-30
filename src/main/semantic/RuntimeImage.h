#ifndef CPPJAVAC_RUNTIMEIMAGE_H
#define CPPJAVAC_RUNTIMEIMAGE_H

#include <fstream>
#include <map>
#include <ranges>
#include <span>
#include <unordered_map>

#include "main/core/DataDef.h"
#include "main/core/def/UnicodeString.h"

namespace javac::semantic
{
    // The class resources and their owning modules in a JDK's lib/modules image.
    class RuntimeImage
    {
        struct Resource
        {
            uint64_t offset;
            uint64_t compressed;
            uint64_t size;
        };
        std::ifstream file;
        uint64_t fileSize = 0;
        uint64_t dataStart = 0;
        bool littleEndian = false;
        ByteArray strings;
        std::map<ustr, std::unordered_map<std::string, Resource>> modules;

        ByteArray read(uint64_t offset, uint64_t size);
        std::string_view stringAt(uint64_t offset) const;
        uint64_t imageInteger(std::span<const std::byte> bytes) const;
        ByteArray decompress(ByteArray bytes);

    public:
        explicit RuntimeImage(const Path& path);
        [[nodiscard]] std::vector<ustr> moduleNames() const;
        [[nodiscard]] auto classNames(const ustr& module) const
        {
            return std::views::keys(modules.at(module));
        }
        opt<ByteArray> readClass(const ustr& module, const std::string& entry);
    };
}

#endif //CPPJAVAC_RUNTIMEIMAGE_H
