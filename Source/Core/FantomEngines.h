#pragma once

#include "Core/RolandFantomProtocol.h"

#include <cstdint>
#include <string_view>

namespace fantom0::engines {

using protocol::Address;
using protocol::Byte;

// A zone does not hold its own sound: it points at a tone, and which engine
// that tone belongs to decides which temporary area holds it. The engine is
// read from the tone's Bank Select MSB, exactly as the MIDI implementation's
// bank table lists it.
enum class ToneEngine {
    zCore,
    drumKit,
    snAcoustic,
    toneWheel,
    exsn,
    model,
    unknown
};

[[nodiscard]] inline ToneEngine engineForBankMsb(Byte bankMsb) noexcept
{
    switch (bankMsb) {
    case 87:            // User Tone and Preset Tone A-E, CMN
        return ToneEngine::zCore;
    case 93:            // EXZ Tone: a ZEN-Core expansion, so the Z-Core area
    case 101:           // holds it. Inferred from "EXZ", not stated by Roland.
        return ToneEngine::zCore;
    case 86:            // User and Preset Drum Kit
        return ToneEngine::drumKit;
    case 92:            // EXZ Drum Kit, same inference as above
    case 100:
        return ToneEngine::drumKit;
    case 89:
        return ToneEngine::snAcoustic;
    case 91:
        return ToneEngine::toneWheel;
    case 97:
        return ToneEngine::model;
    case 105:
        return ToneEngine::exsn;
    default:
        return ToneEngine::unknown;
    }
}

[[nodiscard]] inline std::string_view engineName(ToneEngine engine) noexcept
{
    switch (engine) {
    case ToneEngine::zCore: return "Z-Core";
    case ToneEngine::drumKit: return "Drum Kit";
    case ToneEngine::snAcoustic: return "SN-A";
    case ToneEngine::toneWheel: return "VTW organ";
    case ToneEngine::exsn: return "EXSN";
    case ToneEngine::model: return "Model";
    case ToneEngine::unknown: return "unknown";
    }
    return "unknown";
}

// Only the Z-Core blocks are in the generated parameter table, so only that
// engine can be edited. The rest are named so the editor can say what a zone
// is actually playing rather than showing another engine's bytes.
[[nodiscard]] inline bool engineIsEditable(ToneEngine engine) noexcept
{
    return engine == ToneEngine::zCore;
}

// Start of a zone's temporary tone, from the Parameter Address Map:
//   Z-Core    02 10+z 00 00      Drum Kit  02 30+2z 00 00
//   SN-A      04 0z   00 00      VTW       04 40   00 00  (one, not per zone)
//   EXSN      05 0z   00 00      Model     05 20+z 00 00
[[nodiscard]] inline Address temporaryToneAddress(ToneEngine engine,
                                                  std::size_t zoneIndex0) noexcept
{
    const auto zone = static_cast<Byte>(zoneIndex0 & 0x0F);
    switch (engine) {
    case ToneEngine::zCore:
        return Address { 0x02, static_cast<Byte>(0x10 + zone), 0x00, 0x00 };
    case ToneEngine::drumKit:
        return Address { 0x02, static_cast<Byte>(0x30 + zone * 2), 0x00, 0x00 };
    case ToneEngine::snAcoustic:
        return Address { 0x04, zone, 0x00, 0x00 };
    case ToneEngine::toneWheel:
        return Address { 0x04, 0x40, 0x00, 0x00 };
    case ToneEngine::exsn:
        return Address { 0x05, zone, 0x00, 0x00 };
    case ToneEngine::model:
        return Address { 0x05, static_cast<Byte>(0x20 + zone), 0x00, 0x00 };
    case ToneEngine::unknown:
        break;
    }
    return Address { 0x02, static_cast<Byte>(0x10 + zone), 0x00, 0x00 };
}

} // namespace fantom0::engines
