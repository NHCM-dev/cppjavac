#ifndef CPPJAVAC_FILEIOTOOLDETAIL_H
#define CPPJAVAC_FILEIOTOOLDETAIL_H

#include <fstream>
#include <memory>
#include <string_view>
#include <unordered_map>
#include <miniz.h>

#include "FileIoTool.h"

namespace file_io_detail
{
    struct ArchiveInput
    {
        std::ifstream stream;
        std::streamoff start;
    };
}

struct ZipArchive::State
{
    Path path;
    std::size_t offset;
    opt<file_io_detail::ArchiveInput> bulkInput;
    mz_zip_archive zip{};
    std::unique_ptr<mz_zip_archive, decltype(&mz_zip_reader_end)> reader{nullptr, mz_zip_reader_end};
    std::vector<std::string> names;
    std::unordered_map<std::string_view, mz_uint> indices;

    State(const Path& path, std::size_t offset, Access access);
};

#endif // CPPJAVAC_FILEIOTOOLDETAIL_H
