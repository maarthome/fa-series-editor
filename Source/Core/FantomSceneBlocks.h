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
    chorus,
    // Temporary Z-Core Tone of a zone, at 02 (10+zone) xx 00.
    toneCommon,
    tonePmt,
    tonePartial,
    pitchEnv,
    filterEnv,
    ampEnv,
    partialLfo,
    partialEq
};

// Where a block lives, which decides how its address is built.
//   scene    one per Scene            02 00 base    00
//   zone     one per zone in a Scene  02 00 base+z  00
//   tone     one per zone's tone      02 10+z base  00
//   partial  one per partial of that  02 10+z base+p*stride 00
enum class Scope { scene, zone, tone, partial };

inline constexpr int kPartialCount = 4;

struct BlockInfo final {
    BlockId id {};
    std::string_view name;
    Scope scope {};
    // Third address byte of zone 1, or of the block itself when it is scene
    // scoped. Zones step this byte by one, as Scene Zone 02 00 10 00 to
    // 02 00 1F 00 does.
    protocol::Byte baseByte {};
    std::uint32_t blockSize {};
    std::span<const params::Parameter> parameters;
    // Partial blocks repeat at this stride. Partial LFO takes two slots per
    // partial (02 10 30 00, 02 10 32 00, ...), the rest take one.
    protocol::Byte partialStride { 1 };

    [[nodiscard]] bool perZone() const noexcept
    {
        return scope != Scope::scene;
    }
};

[[nodiscard]] inline BlockInfo blockInfo(BlockId id) noexcept
{
    switch (id) {
    case BlockId::zone:
        return { id, "Zone", Scope::zone, 0x10, params::kSceneZoneSize, params::kSceneZone };
    case BlockId::zoneEq:
        return { id, "Zone EQ", Scope::zone, 0x20, params::kZoneEqSize, params::kZoneEq };
    case BlockId::zoneControl:
        return { id, "Zone Control", Scope::zone, 0x30,
                 params::kZoneControlSize, params::kZoneControl };
    case BlockId::sceneCommon:
        return { id, "Scene Common", Scope::scene, 0x00,
                 params::kSceneCommonSize, params::kSceneCommon };
    case BlockId::reverb:
        return { id, "Reverb", Scope::scene, 0x03, params::kReverbSize, params::kReverb };
    case BlockId::chorus:
        return { id, "Chorus", Scope::scene, 0x02, params::kChorusSize, params::kChorus };
    case BlockId::toneCommon:
        return { id, "Tone Common", Scope::tone, 0x00,
                 params::kToneCommonSize, params::kToneCommon };
    case BlockId::tonePmt:
        return { id, "Partial Mix Table", Scope::tone, 0x10,
                 params::kTonePmtSize, params::kTonePmt };
    case BlockId::tonePartial:
        return { id, "Partial", Scope::partial, 0x20,
                 params::kTonePartialSize, params::kTonePartial, 1 };
    case BlockId::pitchEnv:
        return { id, "Pitch Env", Scope::partial, 0x24,
                 params::kPitchEnvSize, params::kPitchEnv, 1 };
    case BlockId::filterEnv:
        return { id, "Filter Env", Scope::partial, 0x28,
                 params::kFilterEnvSize, params::kFilterEnv, 1 };
    case BlockId::ampEnv:
        return { id, "Amp Env", Scope::partial, 0x2C,
                 params::kAmpEnvSize, params::kAmpEnv, 1 };
    case BlockId::partialLfo:
        return { id, "LFO", Scope::partial, 0x30,
                 params::kPartialLfoSize, params::kPartialLfo, 2 };
    case BlockId::partialEq:
        return { id, "Partial EQ", Scope::partial, 0x38,
                 params::kPartialEqSize, params::kPartialEq, 1 };
    }

    return { BlockId::zone, "Zone", Scope::zone, 0x10,
             params::kSceneZoneSize, params::kSceneZone };
}

// Start address of a block. zoneIndex0 is ignored for scene-scoped blocks, and
// partialIndex0 for everything but partial-scoped ones.
[[nodiscard]] inline Address blockAddress(BlockId id,
                                          std::size_t zoneIndex0 = 0,
                                          std::size_t partialIndex0 = 0)
{
    const auto info = blockInfo(id);
    const auto zone = static_cast<protocol::Byte>(zoneIndex0 & 0x0F);
    const auto partial = static_cast<protocol::Byte>(
        partialIndex0 < kPartialCount ? partialIndex0 : 0);

    switch (info.scope) {
    case Scope::scene:
        return Address { 0x02, 0x00, info.baseByte, 0x00 };
    case Scope::zone:
        return Address { 0x02, 0x00, static_cast<protocol::Byte>(info.baseByte + zone), 0x00 };
    case Scope::tone:
        return Address { 0x02, static_cast<protocol::Byte>(0x10 + zone), info.baseByte, 0x00 };
    case Scope::partial:
        return Address {
            0x02,
            static_cast<protocol::Byte>(0x10 + zone),
            static_cast<protocol::Byte>(info.baseByte + partial * info.partialStride),
            0x00
        };
    }
    return Address { 0x02, 0x00, info.baseByte, 0x00 };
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
