//
// Created by NHCM on 2026/12/4.
//

#include "CodesAttrReader.h"

#include <bit>
#include <stdexcept>
#include <utility>

#include "main/tool/HexReader.h"

namespace javac::bc
{
    void CodesAttrReader::readWideOperands(HexReader& reader)
    {
        const auto opcode = static_cast<Opcode>(reader.readU1());
        switch (opcode)
        {
            case Opcode::ILOAD:
            case Opcode::LLOAD:
            case Opcode::FLOAD:
            case Opcode::DLOAD:
            case Opcode::ALOAD:
            case Opcode::ISTORE:
            case Opcode::LSTORE:
            case Opcode::FSTORE:
            case Opcode::DSTORE:
            case Opcode::ASTORE:
            case Opcode::RET:
                reader.skip(2);
                break;
            case Opcode::IINC:
                reader.skip(4);
                break;
            default:
                throw std::invalid_argument("Invalid opcode after wide");
        }
    }

    void CodesAttrReader::readSwitchOperands(HexReader& reader, Opcode opcode)
    {
        reader.skip((4 - reader.position() % 4) % 4);
        reader.skip(4); // default branch offset

        std::int64_t entries;
        std::size_t entrySize;
        if (opcode == Opcode::TABLESWITCH)
        {
            const auto low = std::bit_cast<int32_t>(reader.readU4());
            const auto high = std::bit_cast<int32_t>(reader.readU4());
            if (high < low)
            {
                throw std::invalid_argument("Invalid tableswitch range");
            }
            entries = static_cast<std::int64_t>(high) - low + 1;
            entrySize = 4;
        }
        else
        {
            entries = std::bit_cast<int32_t>(reader.readU4());
            if (entries < 0)
            {
                throw std::invalid_argument("Negative lookupswitch pair count");
            }
            entrySize = 8;
        }

        if (static_cast<std::uint64_t>(entries) > reader.remaining() / entrySize)
        {
            throw std::out_of_range("Truncated switch operands");
        }
        reader.skip(static_cast<std::size_t>(entries) * entrySize);
    }

    CodeStream CodesAttrReader::read()
    {
        HexReader attributeReader(codeAttr.bytes());
        attributeReader.skip(4); // max_stack and max_locals
        const auto codeLength = attributeReader.readU4();
        if (codeLength == 0 || codeLength > 65535)
        {
            throw std::invalid_argument("Invalid Code attribute code_length");
        }
        const std::span<const std::byte> code = attributeReader.readBytes(codeLength);
        HexReader codeReader(code);

        CodeStream stream;
        while (codeReader.remaining() != 0)
        {
            BCInstruction inst{};
            inst.offset = static_cast<uint32_t>(codeReader.position());
            inst.opcode = static_cast<Opcode>(codeReader.readU1());
            const auto operandStart = codeReader.position();
            const auto count = operandCounts(inst.opcode);
            if (count != 0xFF)
            {
                codeReader.skip(count);
            }
            else if (inst.opcode == Opcode::WIDE)
            {
                readWideOperands(codeReader);
            }
            else
            {
                readSwitchOperands(codeReader, inst.opcode);
            }

            const auto operands = code.subspan(operandStart, codeReader.position() - operandStart);
            inst.operands.reserve(operands.size());
            for (const auto byte : operands)
            {
                inst.operands.push_back(std::to_integer<uint8_t>(byte));
            }
            stream.instructions.push_back(std::move(inst));
        }

        stream.exceptionTableLength = attributeReader.readU2();
        stream.exceptionTable.reserve(stream.exceptionTableLength);
        for (uint16_t i = 0; i < stream.exceptionTableLength; ++i)
        {
            stream.exceptionTable.push_back({
                .startPc = attributeReader.readU2(),
                .endPc = attributeReader.readU2(),
                .handlerPc = attributeReader.readU2(),
                .catchTypeIndex = attributeReader.readU2()
            });
        }

        stream.attributeCount = attributeReader.readU2();
        stream.attributes.reserve(stream.attributeCount);
        for (uint16_t i = 0; i < stream.attributeCount; ++i)
        {
            const auto nameIndex = attributeReader.readU2();
            const auto length = attributeReader.readU4();
            const auto bytes = attributeReader.readBytes(length);
            stream.attributes.emplace_back(nameIndex, ByteArray(bytes.begin(), bytes.end()));
        }

        return stream;
    }
} // javac
