//
// Created by NHCM on 2026/12/4.
//

#include "AttributeDef.h"

#include "main/tool/HexReader.h"

namespace javac::bc
{
    AttrBase::AttrBase(ByteArray byteArray)
        : AttributeInfo(0, std::move(byteArray))
    {
    }

    AttrBase::AttrBase(const AttributeInfo& attribute, AttrType type)
        : AttributeInfo(attribute), type(type)
    {
    }

    uint8_t AttrBase::readAsU1(std::size_t offset) const
    {
        HexReader reader(data);
        reader.skip(offset);
        return reader.readU1();
    }

    uint16_t AttrBase::readAsU2(std::size_t offset) const
    {
        HexReader reader(data);
        reader.skip(offset);
        return reader.readU2();
    }

    uint32_t AttrBase::readAsU4(std::size_t offset) const
    {
        HexReader reader(data);
        reader.skip(offset);
        return reader.readU4();
    }

    ByteArray& AttrBase::bytes() noexcept
    {
        return data;
    }
}
