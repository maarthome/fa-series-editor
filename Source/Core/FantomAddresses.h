#pragma once

#include "Core/RolandFantomProtocol.h"

#include <array>
#include <cstddef>
#include <stdexcept>
#include <string_view>

namespace fantom0::addresses {

using protocol::Address;

// Temporary Scene address map, Roland FANTOM-06/07/08 MIDI Implementation
// (Feb 1, 2022). Model ID 00 00 00 5BH.
//
// Roland prints the map as a start address plus three-byte offsets. Offsets are
// added right-aligned to the four-byte start address, so Temporary Scene
// 02 00 00 00H plus the Scene Zone offset 00 10 00H is 02 00 10 00H.
inline constexpr Address kTemporaryScene { 0x02, 0x00, 0x00, 0x00 };

// Scene Common. Scene Level is the documented checksum example in the manual:
// Temporary Scene 02 00 00 00H + Scene Common 00 00 00H + 00 10H.
inline constexpr Address kSceneCommon { 0x02, 0x00, 0x00, 0x00 };
inline constexpr Address kSceneLevelOffset { 0x00, 0x00, 0x00, 0x10 };

// Scene Name occupies the first 16 bytes of Scene Common as ASCII.
inline constexpr Address kSceneNameSize { 0x00, 0x00, 0x00, 0x10 };
inline constexpr std::size_t kSceneNameLength = 16;
inline constexpr Address kSceneLevel { 0x02, 0x00, 0x00, 0x10 };

// Scene Chorus (offset 00 02 00H) and Scene Reverb (offset 00 03 00H). Both
// blocks start with Switch, Type and Level; the remaining parameters are
// four-byte nibbled values this editor does not touch.
inline constexpr Address kSceneChorus { 0x02, 0x00, 0x02, 0x00 };
inline constexpr Address kSceneChorusSize { 0x00, 0x00, 0x00, 0x54 };
inline constexpr Address kSceneReverb { 0x02, 0x00, 0x03, 0x00 };
inline constexpr Address kSceneReverbSize { 0x00, 0x00, 0x00, 0x53 };

inline constexpr Address kEffectSwitchOffset { 0x00, 0x00, 0x00, 0x00 };
inline constexpr Address kEffectTypeOffset { 0x00, 0x00, 0x00, 0x01 };
inline constexpr Address kEffectLevelOffset { 0x00, 0x00, 0x00, 0x02 };

inline constexpr Address kReverbSwitch { 0x02, 0x00, 0x03, 0x00 };
inline constexpr Address kReverbType { 0x02, 0x00, 0x03, 0x01 };
inline constexpr Address kReverbLevel { 0x02, 0x00, 0x03, 0x02 };
inline constexpr Address kChorusSwitch { 0x02, 0x00, 0x02, 0x00 };
inline constexpr Address kChorusType { 0x02, 0x00, 0x02, 0x01 };
inline constexpr Address kChorusLevel { 0x02, 0x00, 0x02, 0x02 };

// The MIDI Implementation gives Reverb Type as 0-7 and Chorus Type as 0-9 but
// names none of the values. The Parameter Guide documents exactly seven reverb
// algorithms and nine chorus algorithms; with OFF at 0 each list fills its
// documented range exactly, so the names below follow the Guide's own order.
// That ordering is inferred rather than stated, and is easily checked against
// the instrument's own screen.
inline constexpr std::array<std::string_view, 8> kReverbTypeNames {
    "OFF", "INTEGRA-7", "Warm Hall", "Hall",
    "GS Reverb", "SRV-2000", "SRV-2000 NL", "GM2 Reverb"
};

inline constexpr std::array<std::string_view, 10> kChorusTypeNames {
    "OFF", "Chorus", "CE-1", "SDD-320", "Delay",
    "T-Ctrl Delay", "Delay>Tremolo", "2Tap Pan Delay", "3Tap Pan Delay",
    "JUNO-106 Chorus"
};

inline constexpr int kReverbTypeCount = static_cast<int>(kReverbTypeNames.size());
inline constexpr int kChorusTypeCount = static_cast<int>(kChorusTypeNames.size());

// Scene Zone 1-16 occupy offsets 00 10 00H to 00 1F 00H, one 0x49-byte block
// each. Scene Zone EQ (00 20 00H) and Scene Zone Control (00 30 00H) follow and
// are not edited here.
inline constexpr Address kSceneZoneSize { 0x00, 0x00, 0x00, 0x49 };

// Offsets within one Scene Zone block.
inline constexpr Address kZoneToneBankMsbOffset { 0x00, 0x00, 0x00, 0x00 };
inline constexpr Address kZoneToneBankLsbOffset { 0x00, 0x00, 0x00, 0x01 };
inline constexpr Address kZoneToneProgramOffset { 0x00, 0x00, 0x00, 0x02 };
inline constexpr Address kZoneReceiveChannelOffset { 0x00, 0x00, 0x00, 0x03 };
inline constexpr Address kZoneSwitchOffset { 0x00, 0x00, 0x00, 0x04 };
inline constexpr Address kZoneMuteOffset { 0x00, 0x00, 0x00, 0x05 };
inline constexpr Address kZoneLevelOffset { 0x00, 0x00, 0x00, 0x07 };
inline constexpr Address kZonePanOffset { 0x00, 0x00, 0x00, 0x08 };
inline constexpr Address kZoneCutoffOffset { 0x00, 0x00, 0x00, 0x11 };
inline constexpr Address kZoneResonanceOffset { 0x00, 0x00, 0x00, 0x12 };
inline constexpr Address kZoneAttackOffset { 0x00, 0x00, 0x00, 0x13 };
inline constexpr Address kZoneDecayOffset { 0x00, 0x00, 0x00, 0x14 };
inline constexpr Address kZoneReleaseOffset { 0x00, 0x00, 0x00, 0x15 };
inline constexpr Address kZoneChorusSendOffset { 0x00, 0x00, 0x00, 0x23 };
inline constexpr Address kZoneReverbSendOffset { 0x00, 0x00, 0x00, 0x24 };

// zoneIndex0 is deliberately zero-based: 0 = Zone 1, 15 = Zone 16.
[[nodiscard]] constexpr Address sceneZone(std::size_t zoneIndex0)
{
    if (zoneIndex0 >= 16)
        throw std::out_of_range("FANTOM Scene zone index must be in [0, 15]");

    return Address { 0x02, 0x00, static_cast<protocol::Byte>(0x10 + zoneIndex0), 0x00 };
}

[[nodiscard]] constexpr Address sceneZoneParameter(
    std::size_t zoneIndex0,
    Address parameterOffset)
{
    return sceneZone(zoneIndex0).advancedBy(parameterOffset.value());
}

} // namespace fantom0::addresses
