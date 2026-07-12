#pragma once

#include "Core/RolandFaProtocol.h"

#include <cstddef>
#include <stdexcept>

namespace fa07::addresses {

using protocol::Address;

// Temporary Studio Set address map (Roland FA-06/07/08 MIDI Implementation 1.01).
inline constexpr Address kTemporaryStudioSet { 0x18, 0x00, 0x00, 0x00 };

inline constexpr Address kStudioSetReverb { 0x18, 0x00, 0x02, 0x00 };
inline constexpr Address kStudioSetReverbSize { 0x00, 0x00, 0x00, 0x64 };
inline constexpr Address kReverbSwitchOffset { 0x00, 0x00, 0x00, 0x00 };
inline constexpr Address kReverbTypeOffset { 0x00, 0x00, 0x00, 0x01 };
inline constexpr Address kReverbSwitch { 0x18, 0x00, 0x02, 0x00 };
inline constexpr Address kReverbType { 0x18, 0x00, 0x02, 0x01 };

inline constexpr Address kStudioSetPartSize { 0x00, 0x00, 0x00, 0x4C };

// Offsets within each Studio Set Part block.
inline constexpr Address kPartReceiveChannelOffset { 0x00, 0x00, 0x00, 0x00 };
inline constexpr Address kPartSwitchOffset { 0x00, 0x00, 0x00, 0x01 };
inline constexpr Address kPartToneBankMsbOffset { 0x00, 0x00, 0x00, 0x06 };
inline constexpr Address kPartToneBankLsbOffset { 0x00, 0x00, 0x00, 0x07 };
inline constexpr Address kPartToneProgramOffset { 0x00, 0x00, 0x00, 0x08 };
inline constexpr Address kPartLevelOffset { 0x00, 0x00, 0x00, 0x09 };
inline constexpr Address kPartPanOffset { 0x00, 0x00, 0x00, 0x0A };
inline constexpr Address kPartCutoffOffset { 0x00, 0x00, 0x00, 0x13 };
inline constexpr Address kPartResonanceOffset { 0x00, 0x00, 0x00, 0x14 };
inline constexpr Address kPartAttackOffset { 0x00, 0x00, 0x00, 0x15 };
inline constexpr Address kPartReleaseOffset { 0x00, 0x00, 0x00, 0x17 };
inline constexpr Address kPartMuteOffset { 0x00, 0x00, 0x00, 0x25 };
inline constexpr Address kPartReverbSendOffset { 0x00, 0x00, 0x00, 0x2C };

// partIndex0 is deliberately zero-based: 0 = Part 1, 15 = Part 16.
[[nodiscard]] constexpr Address studioSetPart(std::size_t partIndex0)
{
    if (partIndex0 >= 16)
        throw std::out_of_range("FA Studio Set part index must be in [0, 15]");

    return Address { 0x18, 0x00, static_cast<protocol::Byte>(0x20 + partIndex0), 0x00 };
}

[[nodiscard]] constexpr Address studioSetPartParameter(
    std::size_t partIndex0,
    Address parameterOffset)
{
    return studioSetPart(partIndex0).advancedBy(parameterOffset.value());
}

} // namespace fa07::addresses
