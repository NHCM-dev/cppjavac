//
// Created by NHCM on 2026/11/22.
//

#include "FileIoTool.h"

#include <fstream>
#include <cstdint>
#include <limits>
#include <memory>
#include <span>
#include <stdexcept>
#include <miniz.h>

namespace
{
    struct ArchiveInput
    {
        std::ifstream stream;
        std::streamoff start;
    };

    std::size_t readArchive(void* opaque, mz_uint64 offset, void* buffer, std::size_t count)
    {
        ArchiveInput& input = *static_cast<ArchiveInput*>(opaque);
        if (offset > static_cast<mz_uint64>(std::numeric_limits<std::streamoff>::max() - input.start)
            || count > static_cast<std::size_t>(std::numeric_limits<std::streamsize>::max()))
        {
            return 0;
        }
        input.stream.clear();
        input.stream.seekg(input.start + static_cast<std::streamoff>(offset));
        input.stream.read(static_cast<char*>(buffer), static_cast<std::streamsize>(count));
        return static_cast<std::size_t>(input.stream.gcount());
    }

    void openArchive(const Path& path, std::size_t offset, ArchiveInput& input, mz_zip_archive& zip)
    {
        input.stream.open(path.fsPath(), std::ios::binary | std::ios::ate);
        const std::streamoff size = input.stream.tellg();
        if (size < 0 || offset >= static_cast<std::uintmax_t>(size))
        {
            throw std::runtime_error("Cannot read ZIP: " + path.string());
        }
        input.start = static_cast<std::streamoff>(offset);
        zip.m_pRead = readArchive;
        zip.m_pIO_opaque = &input;
        if (!mz_zip_reader_init(&zip, static_cast<mz_uint64>(size - input.start), 0))
        {
            throw std::runtime_error("Cannot read ZIP: " + path.string());
        }
    }

    template<typename Append>
    void readFile(const Path& path, Append append)
    {
        const std::string displayPath = path.string();
        std::ifstream input(path.fsPath(), std::ios::binary);
        if (!input)
        {
            throw std::ios_base::failure("Cannot open file: " + displayPath);
        }

        char buffer[8192];
        while (input.read(buffer, sizeof(buffer)))
        {
            append(buffer, sizeof(buffer));
        }
        if (input.bad() || !input.eof())
        {
            throw std::ios_base::failure("Cannot read file: " + displayPath);
        }
        append(buffer, static_cast<std::size_t>(input.gcount()));
    }
}

std::string FileIOTool::readUtf8(const Path& path)
{
    std::string result;
    readFile(path, [&](const char* data, std::size_t size)
    {
        result.append(data, size);
    });
    return result;
}

std::vector<std::byte> FileIOTool::readBytes(const Path& path)
{
    std::vector<std::byte> result;
    readFile(path, [&](const char* data, std::size_t size)
    {
        const auto bytes = std::as_bytes(std::span(data, size));
        result.insert(result.end(), bytes.begin(), bytes.end());
    });
    return result;
}

opt<ByteArray> FileIOTool::readZipEntry(const Path& path, const std::string& entryName, std::size_t offset)
{
    ArchiveInput input{};
    mz_zip_archive zip{};
    openArchive(path, offset, input, zip);
    const std::unique_ptr<mz_zip_archive, decltype(&mz_zip_reader_end)> reader(
        &zip, mz_zip_reader_end);

    const int index = mz_zip_reader_locate_file(&zip, entryName.c_str(), nullptr, MZ_ZIP_FLAG_CASE_SENSITIVE);
    if (index < 0)
    {
        return std::nullopt;
    }

    mz_zip_archive_file_stat entry{};
    if (!mz_zip_reader_file_stat(&zip, index, &entry)
        || entry.m_uncomp_size > std::numeric_limits<std::size_t>::max())
    {
        throw std::runtime_error("Cannot read ZIP entry " + entryName + " in " + path.string());
    }

    ByteArray bytes(entry.m_uncomp_size);
    if (!mz_zip_reader_extract_to_mem(&zip, index, bytes.data(), bytes.size(), 0))
    {
        throw std::runtime_error("Cannot extract ZIP entry " + entryName + " in " + path.string());
    }
    return bytes;
}

std::vector<std::string> FileIOTool::listZipEntries(const Path& path, std::size_t offset)
{
    ArchiveInput input{};
    mz_zip_archive zip{};
    openArchive(path, offset, input, zip);
    const std::unique_ptr<mz_zip_archive, decltype(&mz_zip_reader_end)> reader(&zip, mz_zip_reader_end);
    std::vector<std::string> entries;
    for (mz_uint i = 0; i < mz_zip_reader_get_num_files(&zip); ++i)
    {
        const mz_uint size = mz_zip_reader_get_filename(&zip, i, nullptr, 0);
        if (size > 1)
        {
            std::string name(size, '\0');
            if (mz_zip_reader_get_filename(&zip, i, name.data(), size) == size)
            {
                name.pop_back();
                entries.push_back(smove(name));
            }
        }
    }
    return entries;
}

int FileIOTool::writeFile(const Path& path, const std::vector<std::byte>& bytes)
{
    const Path parent = path.parent_path();
    if (path.has_filename() && !parent.empty())
    {
        std::error_code error;
        fs::create_directories(parent, error);
        if (error)
        {
            return -1;
        }
    }

    std::ofstream file(path.fsPath(), std::ios::binary);

    if (!file)
    {
        return -1;
    }

    file.write(
        reinterpret_cast<const char*>(bytes.data()),
        static_cast<std::streamsize>(bytes.size())
    );
    file.close();

    if (!file)
    {
        return -2;
    }

    return 0;
}
