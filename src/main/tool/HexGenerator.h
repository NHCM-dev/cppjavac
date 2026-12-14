#ifndef CPPJAVAC_HEXGENERATOR_H
#define CPPJAVAC_HEXGENERATOR_H

#include <cstddef>
#include <cstdint>
#include <span>

#include "main/core/DataDef.h"

class HexGenerator
{
public:
    [[nodiscard]] std::size_t position() const noexcept;
    [[nodiscard]] const ByteArray& bytes() const & noexcept;
    [[nodiscard]] const ByteArray& bytes() const && = delete;
    [[nodiscard]] ByteArray takeBytes() &&;

    // Multibyte values are written in big-endian order.
    void writeU1(std::uint8_t value);
    void writeU2(std::uint16_t value);
    void writeU4(std::uint32_t value);
    void writeU8(std::uint64_t value);
    void writeBytes(std::span<const std::byte> bytes);

    // Overwrites existing bytes at a zero-based byte offset. An invalid range throws std::out_of_range.
    void writeU1At(std::size_t index, std::uint8_t value);
    void writeU2At(std::size_t index, std::uint16_t value);
    void writeU4At(std::size_t index, std::uint32_t value);
    void writeU8At(std::size_t index, std::uint64_t value);
    void writeBytesAt(std::size_t index, std::span<const std::byte> bytes);

private:
    void writeUnsigned(std::uint64_t value, std::size_t count);
    [[nodiscard]] std::span<std::byte> writableRange(std::size_t index, std::size_t count);
    static void encodeUnsigned(std::span<std::byte> destination, std::uint64_t value);

    ByteArray bytes_;
};

#endif //CPPJAVAC_HEXGENERATOR_H
