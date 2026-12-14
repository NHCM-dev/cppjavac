#include "HexGenerator.h"

#include <cstring>
#include <functional>
#include <stdexcept>
#include <utility>

std::size_t HexGenerator::position() const noexcept
{
    return bytes_.size();
}

const ByteArray& HexGenerator::bytes() const & noexcept
{
    return bytes_;
}

ByteArray HexGenerator::takeBytes() &&
{
    return std::exchange(bytes_, {});
}

void HexGenerator::writeU1(std::uint8_t value)
{
    bytes_.push_back(std::byte{value});
}

void HexGenerator::writeU2(std::uint16_t value)
{
    writeUnsigned(value, 2);
}

void HexGenerator::writeU4(std::uint32_t value)
{
    writeUnsigned(value, 4);
}

void HexGenerator::writeU8(std::uint64_t value)
{
    writeUnsigned(value, 8);
}

void HexGenerator::writeBytes(std::span<const std::byte> bytes)
{
    if (bytes.empty())
    {
        return;
    }
    const std::less<const std::byte*> less;
    if (!bytes_.empty() && !less(bytes.data(), bytes_.data())
        && less(bytes.data(), bytes_.data() + bytes_.size()))
    {
        const ByteArray copy(bytes.begin(), bytes.end());
        bytes_.insert(bytes_.end(), copy.begin(), copy.end());
        return;
    }
    bytes_.insert(bytes_.end(), bytes.begin(), bytes.end());
}

void HexGenerator::writeUnsigned(std::uint64_t value, std::size_t count)
{
    std::byte encoded[sizeof(value)];
    const std::span destination{encoded, count};
    encodeUnsigned(destination, value);
    writeBytes(destination);
}

void HexGenerator::writeU1At(std::size_t index, std::uint8_t value)
{
    encodeUnsigned(writableRange(index, 1), value);
}

void HexGenerator::writeU2At(std::size_t index, std::uint16_t value)
{
    encodeUnsigned(writableRange(index, 2), value);
}

void HexGenerator::writeU4At(std::size_t index, std::uint32_t value)
{
    encodeUnsigned(writableRange(index, 4), value);
}

void HexGenerator::writeU8At(std::size_t index, std::uint64_t value)
{
    encodeUnsigned(writableRange(index, 8), value);
}

void HexGenerator::writeBytesAt(std::size_t index, std::span<const std::byte> bytes)
{
    const std::span<std::byte> destination = writableRange(index, bytes.size());
    if (!bytes.empty())
    {
        std::memmove(destination.data(), bytes.data(), bytes.size());
    }
}

std::span<std::byte> HexGenerator::writableRange(std::size_t index, std::size_t count)
{
    if (index > bytes_.size() || count > bytes_.size() - index)
    {
        throw std::out_of_range("HexGenerator write exceeds the buffer");
    }
    return std::span{bytes_}.subspan(index, count);
}

void HexGenerator::encodeUnsigned(std::span<std::byte> destination, std::uint64_t value)
{
    for (std::size_t i = destination.size(); i > 0; --i)
    {
        destination[i - 1] = std::byte{static_cast<std::uint8_t>(value)};
        value >>= 8;
    }
}
