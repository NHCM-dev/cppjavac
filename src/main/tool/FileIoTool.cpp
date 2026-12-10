//
// Created by NHCM on 2026/11/22.
//

#include "FileIoTool.h"

#include <fstream>
#include <limits>
#include <memory>
#include <span>
#include <stdexcept>
#include <miniz.h>

namespace
{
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

opt<ByteArray> FileIOTool::readZipEntry(const Path& path, const std::string& entryName)
{
    const ByteArray archive = readBytes(path);
    mz_zip_archive zip{};
    if (!mz_zip_reader_init_mem(&zip, archive.data(), archive.size(), 0))
    {
        throw std::runtime_error("Cannot read ZIP: " + path.string());
    }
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
