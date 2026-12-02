//
// Created by Lpixel on 2026/12/2.
//

#ifndef CPPJAVAC_HEXREADER_H
#define CPPJAVAC_HEXREADER_H

#include <cstddef>
#include <cstdint>
#include <span>

class HexReader
{
public:
    // The backing storage must outlive the reader and any returned spans.
    explicit HexReader(std::span<const std::byte> bytes) noexcept;

    [[nodiscard]] std::size_t position() const noexcept;
    [[nodiscard]] std::size_t remaining() const noexcept;

    // Reads and skips past the end throw std::out_of_range without advancing.
    // Multibyte values are read in big-endian order.
    [[nodiscard]] std::uint8_t readU1();
    [[nodiscard]] std::uint16_t readU2();
    [[nodiscard]] std::uint32_t readU4();
    [[nodiscard]] std::uint64_t readU8();
    [[nodiscard]] std::span<const std::byte> readBytes(std::size_t count);
    void skip(std::size_t count);

private:
    [[nodiscard]] std::uint64_t readUnsigned(std::size_t count);

    std::span<const std::byte> bytes_;
    std::size_t position_ = 0;
};


#endif //CPPJAVAC_HEXREADER_H
