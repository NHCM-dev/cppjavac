//
// Created by Lpixel on 2026/12/2.
//

#include "HexReader.h"

#include <stdexcept>
#include <string>

HexReader::HexReader(const std::span<const std::byte> bytes) noexcept
    : bytes_(bytes)
{
}

std::size_t HexReader::position() const noexcept
{
    return position_;
}

std::size_t HexReader::remaining() const noexcept
{
    return bytes_.size() - position_;
}

std::uint8_t HexReader::readU1()
{
    return std::to_integer<std::uint8_t>(readBytes(1).front());
}

std::uint16_t HexReader::readU2()
{
    return static_cast<std::uint16_t>(readUnsigned(2));
}

std::uint32_t HexReader::readU4()
{
    return static_cast<std::uint32_t>(readUnsigned(4));
}

std::uint64_t HexReader::readU8()
{
    return readUnsigned(8);
}

std::span<const std::byte> HexReader::readBytes(const std::size_t count)
{
    if (count > remaining())
    {
        throw std::out_of_range("HexReader at byte " + std::to_string(position_) +
                                ": requested " + std::to_string(count) +
                                " bytes, " + std::to_string(remaining()) + " remaining");
    }

    const auto result = bytes_.subspan(position_, count);
    position_ += count;
    return result;
}

void HexReader::skip(const std::size_t count)
{
    static_cast<void>(readBytes(count));
}

std::uint64_t HexReader::readUnsigned(const std::size_t count)
{
    std::uint64_t value = 0;
    for (const std::byte byte : readBytes(count))
    {
        value = (value << 8) | std::to_integer<std::uint64_t>(byte);
    }
    return value;
}
