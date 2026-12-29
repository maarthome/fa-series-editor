#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace fantom0::tones {

enum class ToneGroup : std::uint8_t
{
    user,
    zenCore,
    snAcoustic,
    toneWheel,
    modelExpansion,
};

enum class ToneType : std::uint8_t
{
    acousticTone,
    synthTone,
    tone,
    drumKit,
};

// MIDI stores Program Change as 0..127 even though Roland's Sound List prints
// it as 1..128. All values in this type use the raw MIDI representation.
struct ToneTuple
{
    std::uint8_t bankMsb {};
    std::uint8_t bankLsb {};
    std::uint8_t program {};

    [[nodiscard]] friend constexpr bool operator==(ToneTuple, ToneTuple) = default;
};

struct ToneEntry
{
    ToneGroup group {};
    ToneType type {};
    std::string_view name;
    std::string_view category;
    ToneTuple midi;
};

[[nodiscard]] std::span<const ToneEntry> factoryToneCatalog() noexcept;

[[nodiscard]] const ToneEntry* findFactoryTone(ToneTuple midi) noexcept;

// ASCII case-insensitive substring search over tone names and categories.
// An empty query returns every factory entry.
[[nodiscard]] std::vector<const ToneEntry*> searchFactoryTones(std::string_view query);

// The public catalog intentionally contains generic numeric labels. Applications
// may provide a user-owned CSV overlay with these five columns:
//
//     msb,lsb,program,name,category
//
// The three MIDI values are decimal raw bytes in the range 0..127 (Program is
// zero-based). RFC-style quoted fields, embedded commas/newlines, and doubled
// quotes are supported. An overlay can replace only name/category for a tuple
// already present in the catalog; MIDI values, ordering, group, and type remain
// immutable.
//
// Applying an overlay is atomic, thread-safe, and intentionally one-time. Old
// spans and ToneEntry pointers remain valid for the lifetime of the process.
enum class ToneCsvOverlayStatus : std::uint8_t
{
    applied,
    alreadyApplied,
    invalidCsv,
    noMatchingTones,
};

struct ToneCsvOverlayResult
{
    ToneCsvOverlayStatus status { ToneCsvOverlayStatus::invalidCsv };
    std::size_t rowsRead {};
    std::size_t appliedRows {};
    std::size_t unmatchedRows {};
    std::size_t errorLine {};
    std::string message;

    [[nodiscard]] explicit operator bool() const noexcept
    {
        return status == ToneCsvOverlayStatus::applied;
    }
};

[[nodiscard]] ToneCsvOverlayResult applyFactoryToneCsvOverlay(std::string_view csvText);

[[nodiscard]] bool factoryToneCsvOverlayApplied() noexcept;

[[nodiscard]] constexpr std::string_view toString(ToneGroup group) noexcept
{
    switch (group)
    {
        case ToneGroup::user: return "User";
        case ToneGroup::zenCore: return "ZEN-Core";
        case ToneGroup::snAcoustic: return "SuperNATURAL Acoustic";
        case ToneGroup::toneWheel: return "Virtual ToneWheel";
        case ToneGroup::modelExpansion: return "Model Expansion";
    }

    return {};
}

[[nodiscard]] constexpr std::string_view toString(ToneType type) noexcept
{
    switch (type)
    {
        case ToneType::acousticTone: return "Acoustic Tone";
        case ToneType::synthTone: return "Synth Tone";
        case ToneType::tone: return "Tone";
        case ToneType::drumKit: return "Drum Kit";
    }

    return {};
}

} // namespace fantom0::tones
