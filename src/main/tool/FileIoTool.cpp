//
// Created by NHCM on 2026/11/22.
//

#include "FileIoTool.h"

#include <fstream>
#include <span>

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
