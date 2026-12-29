#pragma once

#include <cstdint>

namespace fantom0::routing {

inline constexpr int kZoneCount = 16;
inline constexpr int kFirstMidiChannel = 1;
inline constexpr int kLastMidiChannel = 16;

/** True only for MIDI 1.0 Channel Voice status bytes (0x80--0xEF). */
[[nodiscard]] constexpr bool isChannelVoiceStatus(std::uint8_t status) noexcept
{
    return status >= 0x80u && status <= 0xEFu;
}

/** Rewrites the channel nibble of a Channel Voice status byte.

    targetChannelOneBased uses the user-facing MIDI range 1--16. An invalid
    target, a data byte, or a System status byte is returned unchanged.
*/
[[nodiscard]] constexpr std::uint8_t remapChannelStatus(
    std::uint8_t status,
    int targetChannelOneBased) noexcept
{
    if (!isChannelVoiceStatus(status)
        || targetChannelOneBased < kFirstMidiChannel
        || targetChannelOneBased > kLastMidiChannel) {
        return status;
    }

    return static_cast<std::uint8_t>(
        (status & 0xF0u) | static_cast<std::uint8_t>(targetChannelOneBased - 1));
}

struct ReceiveChannelResolution final {
    int channelOneBased { kFirstMidiChannel };
    bool verified {};
};

/** Resolves the MIDI channel used to address one FANTOM Zone.

    FA Studio Set Zone indexes and receive-channel values are zero-based.
    Until a valid receive-channel byte has been verified from hardware, Zone N
    falls back to MIDI Channel N. Invalid input never escapes the MIDI 1--16
    range and an invalid reported channel is deliberately treated as unverified.
*/
[[nodiscard]] constexpr ReceiveChannelResolution resolveReceiveChannel(
    int zoneIndexZeroBased,
    int reportedReceiveChannelZeroBased,
    bool receiveChannelVerified) noexcept
{
    const auto boundedPart = zoneIndexZeroBased < 0
        ? 0
        : (zoneIndexZeroBased >= kZoneCount ? kZoneCount - 1 : zoneIndexZeroBased);

    if (receiveChannelVerified
        && reportedReceiveChannelZeroBased >= 0
        && reportedReceiveChannelZeroBased < kZoneCount) {
        return { reportedReceiveChannelZeroBased + 1, true };
    }

    return { boundedPart + 1, false };
}

} // namespace fantom0::routing
