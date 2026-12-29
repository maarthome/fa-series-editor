#pragma once

#include "Core/FantomAddresses.h"
#include "Core/FantomParameterTable.h"

#include <cstddef>
#include <span>
#include <string_view>

namespace fantom0::blocks {

using protocol::Address;

// The editable blocks of the Temporary Scene. Sizes come from each block's
// documented Total Size, not from the highest parameter offset: an RQ1 must
// ask for the size Roland states.
//
// The editable blocks of the Temporary Scene. Zone-scoped blocks repeat once
// per zone at a fixed stride; scene-scoped blocks exist once.
enum class BlockId {
    zone,
    zoneEq,
    zoneControl,
    sceneCommon,
    reverb,
    chorus
};

struct BlockInfo final {
    BlockId id {};
    std::string_view name;
    bool perZone {};
    // Third address byte of zone 1, or of the block itself when it is scene
    // scoped. Zones step this byte by one, as Scene Zone 02 00 10 00 to
    // 02 00 1F 00 does.
    protocol::Byte baseByte {};
    std::uint32_t blockSize {};
    std::span<const params::Parameter> parameters;
};

[[nodiscard]] inline BlockInfo blockInfo(BlockId id) noexcept
{
    switch (id) {
    case BlockId::zone:
        return { id, "Zone", true, 0x10, params::kSceneZoneSize, params::kSceneZone };
    case BlockId::zoneEq:
        return { id, "Zone EQ", true, 0x20, params::kZoneEqSize, params::kZoneEq };
    case BlockId::zoneControl:
        return { id, "Zone Control", true, 0x30, params::kZoneControlSize, params::kZoneControl };
    case BlockId::sceneCommon:
        return { id, "Scene Common", false, 0x00, params::kSceneCommonSize, params::kSceneCommon };
    case BlockId::reverb:
        return { id, "Reverb", false, 0x03, params::kReverbSize, params::kReverb };
    case BlockId::chorus:
        return { id, "Chorus", false, 0x02, params::kChorusSize, params::kChorus };
    }

    return { BlockId::zone, "Zone", true, 0x10, params::kSceneZoneSize, params::kSceneZone };
}

// Start address of a block. zoneIndex0 is ignored for scene-scoped blocks.
[[nodiscard]] inline Address blockAddress(BlockId id, std::size_t zoneIndex0 = 0)
{
    const auto info = blockInfo(id);
    const auto third = info.perZone
        ? static_cast<protocol::Byte>(info.baseByte + (zoneIndex0 & 0x0F))
        : info.baseByte;
    return Address { 0x02, 0x00, third, 0x00 };
}

[[nodiscard]] inline Address blockSizeAddress(BlockId id)
{
    return Address::fromValue(blockInfo(id).blockSize);
}

// Roland splits some values across several bytes, four bits per byte, most
// significant first. One byte carries the whole value.
[[nodiscard]] inline int decodeValue(std::span<const protocol::Byte> data,
                                     std::uint32_t offset,
                                     std::uint8_t byteCount) noexcept
{
    if (byteCount <= 1) {
        return offset < data.size() ? static_cast<int>(data[offset]) : 0;
    }

    int value = 0;
    for (std::uint8_t index = 0; index < byteCount; ++index) {
        const auto position = offset + index;
        const auto nibble = position < data.size()
            ? static_cast<int>(data[position] & 0x0F)
            : 0;
        value = (value << 4) | nibble;
    }
    return value;
}

// Writes value back in the same layout. Returns how many bytes were produced.
[[nodiscard]] inline std::size_t encodeValue(int value,
                                             std::uint8_t byteCount,
                                             std::span<protocol::Byte> out) noexcept
{
    if (byteCount <= 1) {
        if (out.empty())
            return 0;
        out[0] = static_cast<protocol::Byte>(value & 0x7F);
        return 1;
    }

    const auto count = static_cast<std::size_t>(byteCount);
    if (out.size() < count)
        return 0;

    for (std::size_t index = 0; index < count; ++index) {
        const auto shift = 4 * (count - 1 - index);
        out[index] = static_cast<protocol::Byte>((value >> shift) & 0x0F);
    }
    return count;
}

} // namespace fantom0::blocks
