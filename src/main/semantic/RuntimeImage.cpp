#include "RuntimeImage.h"

#include <algorithm>
#include <array>
#include <limits>
#include <stdexcept>

#include <miniz.h>

#include "main/tool/EncodingTool.h"
#include "main/tool/HexReader.h"

namespace javac::semantic
{
    namespace
    {
        [[noreturn]] void invalidImage()
        {
            throw std::runtime_error("Invalid Java runtime image");
        }

        unsigned readCompactIndex(HexReader& input)
        {
            const unsigned first = input.readU1();
            const bool compact = (first & 0x80) != 0;
            const unsigned size = compact ? (first >> 5) & 3 : 4;
            if (size == 0)
                invalidImage();
            unsigned value = compact ? first & 0x1f : first;
            for (unsigned i = 1; i < size; ++i)
                value = (value << 8) | input.readU1();
            return value;
        }

        void appendUtf8(ByteArray& output, std::string_view value)
        {
            if (value.size() > UINT16_MAX)
                invalidImage();
            output.push_back(std::byte{1}); // CONSTANT_Utf8
            output.push_back(static_cast<std::byte>(value.size() >> 8));
            output.push_back(static_cast<std::byte>(value.size() & 0xff));
            const auto bytes = std::as_bytes(std::span(value));
            output.insert(output.end(), bytes.begin(), bytes.end());
        }

        ByteArray expandConstantPool(std::span<const std::byte> bytes, std::size_t size, const auto& stringAt)
        {
            HexReader input(bytes);
            ByteArray output;
            output.reserve(size);
            const auto copy = [&](std::size_t count)
            {
                const auto chunk = input.readBytes(count);
                output.insert(output.end(), chunk.begin(), chunk.end());
            };
            copy(8);
            const auto count = input.readU2();
            output.push_back(static_cast<std::byte>(count >> 8));
            output.push_back(static_cast<std::byte>(count & 0xff));
            for (unsigned i = 1; i < count; ++i)
            {
                const auto tag = input.readU1();
                if (tag == 23)
                {
                    appendUtf8(output, stringAt(readCompactIndex(input)));
                    continue;
                }
                if (tag == 25)
                {
                    const auto pattern = stringAt(readCompactIndex(input));
                    HexReader names(input.readBytes(readCompactIndex(input)));
                    std::string descriptor;
                    for (char ch : pattern)
                    {
                        descriptor += ch;
                        if (ch == 'L')
                        {
                            const auto package = stringAt(readCompactIndex(names));
                            if (!package.empty())
                            {
                                descriptor += package;
                                descriptor += '/';
                            }
                            descriptor += stringAt(readCompactIndex(names));
                        }
                    }
                    if (names.remaining() != 0)
                        invalidImage();
                    appendUtf8(output, descriptor);
                    continue;
                }
                output.push_back(static_cast<std::byte>(tag));
                switch (tag)
                {
                    case 1: // UTF-8, including its length field.
                    {
                        const auto length = input.readU2();
                        output.push_back(static_cast<std::byte>(length >> 8));
                        output.push_back(static_cast<std::byte>(length & 0xff));
                        copy(length);
                        break;
                    }
                    case 5: case 6: copy(8); ++i; break;
                    case 3: case 4: case 9: case 10: case 11: case 12: case 17: case 18: copy(4); break;
                    case 7: case 8: case 16: case 19: case 20: copy(2); break;
                    case 15: copy(3); break;
                    default: invalidImage();
                }
            }
            copy(input.remaining());
            return output;
        }
    }

    RuntimeImage::RuntimeImage(const Path& path) : file(path.fsPath(), std::ios::binary | std::ios::ate)
    {
        const auto end = file.tellg();
        if (end < 0)
            throw std::runtime_error("Cannot read Java runtime image: " + path.string());
        fileSize = static_cast<uint64_t>(end);
        const auto header = read(0, 28);
        const auto word = [&](std::size_t offset) { return imageInteger(std::span(header).subspan(offset, 4)); };
        littleEndian = word(0) == 0xdadafeca;
        if (word(0) != 0xcafedada || (word(4) >> 16) != 1)
            invalidImage();
        // The redirect and location-offset tables have the same number of 32-bit entries.
        const uint64_t tableSize = word(16) * 4;
        const uint64_t locationStart = header.size() + tableSize * 2;
        const uint64_t stringsStart = locationStart + word(20);
        dataStart = stringsStart + word(24);
        const ByteArray offsets = read(header.size() + tableSize, tableSize);
        const ByteArray locations = read(locationStart, word(20));
        strings = read(stringsStart, word(24));
        std::unordered_map<uint64_t, decltype(modules)::mapped_type*> moduleEntries;
        for (std::size_t i = 0; i < offsets.size(); i += 4)
        {
            auto offset = imageInteger(std::span(offsets).subspan(i, 4));
            if (offset == 0)
                continue;
            if (offset >= locations.size())
                invalidImage();
            HexReader input(std::span<const std::byte>(locations).subspan(offset));
            std::array<uint64_t, 9> attributes{};
            for (unsigned tag = input.readU1(); tag > 7; tag = input.readU1())
            {
                const unsigned kind = tag >> 3;
                if (kind >= attributes.size())
                    invalidImage();
                uint64_t value = 0;
                for (unsigned length = (tag & 7) + 1; length > 0; --length)
                    value = (value << 8) | input.readU1();
                attributes[kind] = value;
            }
            const auto [unused, module, parent, base, extension, resourceOffset, compressed, size, flags] = attributes;
            if (module == 0 || stringAt(extension) != "class" || (flags & 2) != 0)
                continue;
            std::string name(stringAt(parent));
            if (!name.empty())
                name += '/';
            name += stringAt(base);
            name += ".class";
            if (std::ranges::any_of(name, [](unsigned char ch) { return ch >= 0x80; }))
                name = EncodingTool::utf16ToUtf8(EncodingTool::decodeModifiedUtf8(std::as_bytes(std::span(name))));
            auto [entries, added] = moduleEntries.try_emplace(module, nullptr);
            if (added)
            {
                const auto moduleName = stringAt(module);
                entries->second = &modules[EncodingTool::decodeModifiedUtf8(std::as_bytes(std::span(moduleName)))];
            }
            entries->second->try_emplace(smove(name), Resource{resourceOffset, compressed, size});
        }
    }

    ByteArray RuntimeImage::read(uint64_t offset, uint64_t size)
    {
        if (offset > fileSize || size > fileSize - offset || size > std::numeric_limits<std::streamsize>::max()
            || size > std::numeric_limits<std::size_t>::max())
            invalidImage();
        ByteArray bytes(static_cast<std::size_t>(size));
        file.seekg(static_cast<std::streamoff>(offset));
        if (!file.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(size)))
            invalidImage();
        return bytes;
    }

    std::string_view RuntimeImage::stringAt(uint64_t offset) const
    {
        if (offset >= strings.size())
            invalidImage();
        const std::string_view tail(reinterpret_cast<const char*>(strings.data() + offset), strings.size() - offset);
        const auto end = tail.find('\0');
        if (end == std::string_view::npos)
            invalidImage();
        return tail.substr(0, end);
    }

    uint64_t RuntimeImage::imageInteger(std::span<const std::byte> bytes) const
    {
        uint64_t value = 0;
        for (std::size_t i = 0; i < bytes.size(); ++i)
        {
            const auto index = littleEndian ? bytes.size() - i - 1 : i;
            value = (value << 8) | std::to_integer<unsigned>(bytes[index]);
        }
        return value;
    }

    ByteArray RuntimeImage::decompress(ByteArray bytes)
    {
        bool terminal = false;
        while (!terminal)
        {
            constexpr unsigned headerSize = 29;
            const std::span<const std::byte> data(bytes);
            if (data.size() < headerSize || imageInteger(data.first(4)) != 0xcafefafa)
                invalidImage();
            const auto size = imageInteger(data.subspan(12, 8));
            const auto algorithm = stringAt(imageInteger(data.subspan(20, 4)));
            const auto payload = data.subspan(headerSize);
            terminal = data[28] == std::byte{1};
            if (imageInteger(data.subspan(4, 8)) != payload.size() || size > std::numeric_limits<mz_ulong>::max())
                invalidImage();
            if (algorithm == "zip")
            {
                ByteArray output(static_cast<std::size_t>(size));
                mz_ulong length = static_cast<mz_ulong>(size);
                if (payload.size() > std::numeric_limits<mz_ulong>::max()
                    || mz_uncompress(reinterpret_cast<unsigned char*>(output.data()), &length,
                                     reinterpret_cast<const unsigned char*>(payload.data()),
                                     static_cast<mz_ulong>(payload.size())) != MZ_OK || length != size)
                    invalidImage();
                bytes = smove(output);
            }
            else if (algorithm == "compact-cp")
            {
                bytes = expandConstantPool(payload, static_cast<std::size_t>(size),
                                          [&](uint64_t offset) { return stringAt(offset); });
                if (bytes.size() != size)
                    invalidImage();
            }
            else
            {
                throw std::runtime_error("Unsupported Java runtime image compression: " + std::string(algorithm));
            }
        }
        return bytes;
    }

    std::vector<ustr> RuntimeImage::moduleNames() const
    {
        std::vector<ustr> names;
        for (const auto& [name, entries] : modules)
            names.push_back(name);
        return names;
    }

    opt<ByteArray> RuntimeImage::readClass(const ustr& module, const std::string& entry)
    {
        const auto moduleEntries = modules.find(module);
        if (moduleEntries == modules.end())
            return std::nullopt;
        auto it = moduleEntries->second.find(entry);
        if (it == moduleEntries->second.end())
            return std::nullopt;
        const Resource& resource = it->second;
        if (resource.offset > fileSize - dataStart)
            invalidImage();
        ByteArray bytes = read(dataStart + resource.offset, resource.compressed ? resource.compressed : resource.size);
        if (resource.compressed)
            bytes = decompress(smove(bytes));
        if (bytes.size() != resource.size)
            invalidImage();
        return bytes;
    }
}
