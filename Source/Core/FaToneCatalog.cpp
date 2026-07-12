#include "Core/FaToneCatalog.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

namespace fa07::tones {
namespace {

constexpr std::size_t kCatalogSize = 2438;

struct CatalogStorage
{
    std::array<ToneEntry, kCatalogSize> entries {};
    std::array<std::string, kCatalogSize> names {};
    std::array<std::string, kCatalogSize> categories {};
    std::size_t used {};
};

[[nodiscard]] std::string numberedLabel(
    std::string_view prefix, std::size_t ordinal, std::size_t width)
{
    auto digits = std::to_string(ordinal);
    std::string result;
    result.reserve(prefix.size() + 1 + std::max(width, digits.size()));
    result.append(prefix);
    result.push_back(' ');
    if (digits.size() < width)
        result.append(width - digits.size(), '0');
    result.append(digits);
    return result;
}

void appendTone(
    CatalogStorage& storage,
    ToneGroup group,
    ToneType type,
    std::string_view prefix,
    std::string_view category,
    std::size_t ordinal,
    std::size_t numberWidth,
    ToneTuple midi)
{
    if (storage.used >= storage.entries.size())
        return;

    const auto index = storage.used++;
    storage.names[index] = numberedLabel(prefix, ordinal, numberWidth);
    storage.categories[index] = category;
    storage.entries[index] = {
        group,
        type,
        std::string_view(storage.names[index]),
        std::string_view(storage.categories[index]),
        midi,
    };
}

struct ProgramMask
{
    std::uint64_t low {};
    std::uint64_t high {};

    [[nodiscard]] constexpr bool contains(std::uint8_t program) const noexcept
    {
        if (program < 64)
            return (low & (std::uint64_t { 1 } << program)) != 0;
        return (high & (std::uint64_t { 1 } << (program - 64))) != 0;
    }
};

// GM2 has one complete variation bank and a sparse set of additional bank
// variations. These masks contain only the factual Bank LSB/Program topology.
constexpr std::array<ProgramMask, 10> kGm2ProgramMasks {{
    { 0xFFFFFFFFFFFFFFFFULL, 0xFFFFFFFFFFFFFFFFULL },
    { 0xFBF541C2FF3B58FFULL, 0xFF7809440A930000ULL },
    { 0xC28100C05B0B4071ULL, 0xFD40004000030000ULL },
    { 0x408000C013010070ULL, 0xFC00000000020000ULL },
    { 0x0000004000000020ULL, 0x7400000000020000ULL },
    { 0x0000000000000000ULL, 0x7400000000000000ULL },
    { 0x0000000000000000ULL, 0x2000000000000000ULL },
    { 0x0000000000000000ULL, 0x2000000000000000ULL },
    { 0x0000000000000000ULL, 0x2000000000000000ULL },
    { 0x0000000000000000ULL, 0x2000000000000000ULL },
}};

constexpr std::array<std::uint8_t, 9> kGm2DrumPrograms {
    0, 8, 16, 24, 25, 32, 40, 48, 56,
};

[[nodiscard]] std::unique_ptr<CatalogStorage> buildGenericCatalog()
{
    auto storage = std::make_unique<CatalogStorage>();

    for (std::uint8_t program = 0; program < 100; ++program)
        appendTone(*storage, ToneGroup::superNatural, ToneType::acousticTone,
                   "SN-A", "SN-A", static_cast<std::size_t>(program) + 1, 3,
                   { 89, 64, program });

    std::size_t ordinal = 1;
    for (std::uint8_t lsb = 64; lsb <= 71; ++lsb) {
        for (unsigned program = 0; program < 128; ++program) {
            appendTone(*storage, ToneGroup::superNatural, ToneType::synthTone,
                       "SN-S", "SN-S", ordinal++, 4,
                       { 95, lsb, static_cast<std::uint8_t>(program) });
        }
    }
    for (std::uint8_t program = 0; program <= 90; ++program) {
        appendTone(*storage, ToneGroup::superNatural, ToneType::synthTone,
                   "SN-S", "SN-S", ordinal++, 4, { 95, 72, program });
    }

    for (std::uint8_t program = 0; program < 5; ++program)
        appendTone(*storage, ToneGroup::superNatural, ToneType::drumKit,
                   "SN-D", "SN-D", static_cast<std::size_t>(program) + 1, 3,
                   { 88, 64, program });

    ordinal = 1;
    for (std::uint8_t lsb = 64; lsb <= 70; ++lsb) {
        for (unsigned program = 0; program < 128; ++program) {
            appendTone(*storage, ToneGroup::pcm, ToneType::synthTone,
                       "PCM-S", "PCM-S", ordinal++, 4,
                       { 87, lsb, static_cast<std::uint8_t>(program) });
        }
    }
    appendTone(*storage, ToneGroup::pcm, ToneType::synthTone,
               "PCM-S", "PCM-S", ordinal, 4, { 87, 71, 0 });

    for (std::uint8_t program = 0; program < 56; ++program)
        appendTone(*storage, ToneGroup::pcm, ToneType::drumKit,
                   "PCM-D", "PCM-D", static_cast<std::size_t>(program) + 1, 3,
                   { 86, 64, program });

    ordinal = 1;
    for (unsigned program = 0; program < 128; ++program) {
        for (std::uint8_t lsb = 0; lsb < kGm2ProgramMasks.size(); ++lsb) {
            if (kGm2ProgramMasks[lsb].contains(static_cast<std::uint8_t>(program))) {
                appendTone(*storage, ToneGroup::gm2, ToneType::tone,
                           "GM2", "GM2", ordinal++, 3,
                           { 121, lsb, static_cast<std::uint8_t>(program) });
            }
        }
    }

    ordinal = 1;
    for (const auto program : kGm2DrumPrograms) {
        appendTone(*storage, ToneGroup::gm2, ToneType::drumKit,
                   "GM2-D", "GM2-D", ordinal++, 3, { 120, 0, program });
    }

    return storage;
}

[[nodiscard]] const CatalogStorage& genericStorage()
{
    // The pointee is never moved or destroyed while catalog APIs can be called,
    // so every string_view and ToneEntry pointer remains stable.
    static const auto storage = buildGenericCatalog();
    return *storage;
}

[[nodiscard]] std::atomic<const CatalogStorage*>& activeStorageSlot()
{
    static std::atomic<const CatalogStorage*> active { &genericStorage() };
    return active;
}

[[nodiscard]] std::unique_ptr<CatalogStorage>& overlayStorageSlot()
{
    static auto* storage = new std::unique_ptr<CatalogStorage>();
    return *storage;
}

[[nodiscard]] std::mutex& overlayMutex()
{
    static auto* mutex = new std::mutex();
    return *mutex;
}

[[nodiscard]] char asciiLower(char value) noexcept
{
    const auto byte = static_cast<unsigned char>(value);
    return static_cast<char>(std::tolower(byte));
}

[[nodiscard]] bool equalsCaseInsensitive(std::string_view left, std::string_view right)
{
    return left.size() == right.size()
        && std::equal(left.begin(), left.end(), right.begin(),
                      [](char a, char b) { return asciiLower(a) == asciiLower(b); });
}

[[nodiscard]] bool containsCaseInsensitive(std::string_view text, std::string_view query)
{
    return std::search(
        text.begin(), text.end(), query.begin(), query.end(),
        [](char left, char right) { return asciiLower(left) == asciiLower(right); })
        != text.end();
}

[[nodiscard]] std::string_view trimAscii(std::string_view text) noexcept
{
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front())) != 0)
        text.remove_prefix(1);
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back())) != 0)
        text.remove_suffix(1);
    return text;
}

struct RawCsvRecord
{
    std::vector<std::string> fields;
    std::size_t line {};
};

struct CsvRecordsResult
{
    std::vector<RawCsvRecord> records;
    std::size_t errorLine {};
    std::string error;
};

[[nodiscard]] CsvRecordsResult parseCsvRecords(std::string_view csv)
{
    CsvRecordsResult result;
    std::vector<std::string> fields;
    std::string field;
    std::size_t line = 1;
    std::size_t recordLine = 1;
    bool inQuotes = false;
    bool afterQuote = false;
    bool sawAnyCharacter = false;

    const auto finishField = [&] {
        fields.push_back(std::move(field));
        field.clear();
        afterQuote = false;
    };
    const auto finishRecord = [&] {
        finishField();
        result.records.push_back({ std::move(fields), recordLine });
        fields.clear();
        recordLine = line + 1;
    };
    const auto fail = [&](std::string message) {
        result.errorLine = line;
        result.error = std::move(message);
    };

    for (std::size_t index = 0; index < csv.size(); ++index) {
        const auto character = csv[index];
        sawAnyCharacter = true;

        if (inQuotes) {
            if (character == '"') {
                if (index + 1 < csv.size() && csv[index + 1] == '"') {
                    field.push_back('"');
                    ++index;
                } else {
                    inQuotes = false;
                    afterQuote = true;
                }
            } else if (character == '\r' || character == '\n') {
                if (character == '\r' && index + 1 < csv.size() && csv[index + 1] == '\n')
                    ++index;
                field.push_back('\n');
                ++line;
            } else {
                field.push_back(character);
            }
            continue;
        }

        if (afterQuote) {
            if (character == ',') {
                finishField();
            } else if (character == '\r' || character == '\n') {
                if (character == '\r' && index + 1 < csv.size() && csv[index + 1] == '\n')
                    ++index;
                finishRecord();
                ++line;
                recordLine = line;
            } else if (character != ' ' && character != '\t') {
                fail("unexpected character after a quoted CSV field");
                return result;
            }
            continue;
        }

        if (character == '"') {
            if (!field.empty()) {
                fail("quote must begin at the start of a CSV field");
                return result;
            }
            inQuotes = true;
        } else if (character == ',') {
            finishField();
        } else if (character == '\r' || character == '\n') {
            if (character == '\r' && index + 1 < csv.size() && csv[index + 1] == '\n')
                ++index;
            finishRecord();
            ++line;
            recordLine = line;
        } else {
            field.push_back(character);
        }
    }

    if (inQuotes) {
        result.errorLine = recordLine;
        result.error = "unterminated quoted CSV field";
        return result;
    }

    if (sawAnyCharacter && (!field.empty() || !fields.empty() || afterQuote)) {
        finishField();
        result.records.push_back({ std::move(fields), recordLine });
    }

    return result;
}

struct ParsedOverlayRow
{
    ToneTuple midi;
    std::string name;
    std::string category;
    std::size_t line {};
};

struct ParsedOverlay
{
    std::vector<ParsedOverlayRow> rows;
    std::size_t errorLine {};
    std::string error;
};

[[nodiscard]] bool isBlankRecord(const RawCsvRecord& record)
{
    return std::all_of(record.fields.begin(), record.fields.end(),
                       [](const std::string& field) { return trimAscii(field).empty(); });
}

[[nodiscard]] bool isHeader(const RawCsvRecord& record)
{
    constexpr std::array<std::string_view, 5> expected {
        "msb", "lsb", "program", "name", "category",
    };
    if (record.fields.size() != expected.size())
        return false;

    for (std::size_t index = 0; index < expected.size(); ++index) {
        auto field = trimAscii(record.fields[index]);
        if (index == 0 && field.size() >= 3
            && static_cast<unsigned char>(field[0]) == 0xEF
            && static_cast<unsigned char>(field[1]) == 0xBB
            && static_cast<unsigned char>(field[2]) == 0xBF)
        {
            field.remove_prefix(3);
        }
        if (!equalsCaseInsensitive(field, expected[index]))
            return false;
    }
    return true;
}

[[nodiscard]] bool parseMidiByte(std::string_view text, std::uint8_t& result) noexcept
{
    text = trimAscii(text);
    if (text.empty())
        return false;

    unsigned value = 0;
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value, 10);
    if (parsed.ec != std::errc {} || parsed.ptr != text.data() + text.size() || value > 127)
        return false;

    result = static_cast<std::uint8_t>(value);
    return true;
}

[[nodiscard]] std::uint32_t tupleKey(ToneTuple midi) noexcept
{
    return (static_cast<std::uint32_t>(midi.bankMsb) << 16U)
        | (static_cast<std::uint32_t>(midi.bankLsb) << 8U)
        | static_cast<std::uint32_t>(midi.program);
}

[[nodiscard]] ParsedOverlay parseOverlay(std::string_view csv)
{
    ParsedOverlay result;
    auto raw = parseCsvRecords(csv);
    if (!raw.error.empty()) {
        result.errorLine = raw.errorLine;
        result.error = std::move(raw.error);
        return result;
    }

    bool firstRecord = true;
    std::unordered_set<std::uint32_t> seenTuples;
    for (const auto& record : raw.records) {
        if (isBlankRecord(record))
            continue;

        if (firstRecord && isHeader(record)) {
            firstRecord = false;
            continue;
        }
        firstRecord = false;

        if (record.fields.size() != 5) {
            result.errorLine = record.line;
            result.error = "CSV row must contain exactly five fields";
            return result;
        }

        ToneTuple midi;
        auto msbText = std::string_view(record.fields[0]);
        if (result.rows.empty() && msbText.size() >= 3
            && static_cast<unsigned char>(msbText[0]) == 0xEF
            && static_cast<unsigned char>(msbText[1]) == 0xBB
            && static_cast<unsigned char>(msbText[2]) == 0xBF)
        {
            msbText.remove_prefix(3);
        }
        if (!parseMidiByte(msbText, midi.bankMsb)
            || !parseMidiByte(record.fields[1], midi.bankLsb)
            || !parseMidiByte(record.fields[2], midi.program))
        {
            result.errorLine = record.line;
            result.error = "MSB, LSB, and Program must be decimal bytes from 0 to 127";
            return result;
        }

        if (trimAscii(record.fields[3]).empty()) {
            result.errorLine = record.line;
            result.error = "tone name must not be empty";
            return result;
        }

        if (!seenTuples.insert(tupleKey(midi)).second) {
            result.errorLine = record.line;
            result.error = "duplicate MIDI tuple in CSV overlay";
            return result;
        }

        result.rows.push_back({ midi, record.fields[3], record.fields[4], record.line });
    }

    if (result.rows.empty()) {
        result.errorLine = raw.records.empty() ? 1 : raw.records.back().line;
        result.error = "CSV overlay contains no data rows";
    }
    return result;
}

[[nodiscard]] std::size_t findIndex(const CatalogStorage& storage, ToneTuple midi) noexcept
{
    const auto found = std::find_if(
        storage.entries.begin(), storage.entries.end(),
        [midi](const ToneEntry& entry) { return entry.midi == midi; });
    return found == storage.entries.end()
        ? storage.entries.size()
        : static_cast<std::size_t>(std::distance(storage.entries.begin(), found));
}

[[nodiscard]] std::unique_ptr<CatalogStorage> cloneGenericStorage()
{
    const auto& source = genericStorage();
    auto result = std::make_unique<CatalogStorage>();
    result->used = source.used;

    for (std::size_t index = 0; index < source.entries.size(); ++index) {
        result->names[index] = source.entries[index].name;
        result->categories[index] = source.entries[index].category;
    }
    for (std::size_t index = 0; index < source.entries.size(); ++index) {
        result->entries[index] = {
            source.entries[index].group,
            source.entries[index].type,
            std::string_view(result->names[index]),
            std::string_view(result->categories[index]),
            source.entries[index].midi,
        };
    }
    return result;
}

} // namespace

std::span<const ToneEntry> factoryToneCatalog() noexcept
{
    const auto* storage = activeStorageSlot().load(std::memory_order_acquire);
    return storage->entries;
}

const ToneEntry* findFactoryTone(ToneTuple midi) noexcept
{
    const auto* storage = activeStorageSlot().load(std::memory_order_acquire);
    const auto index = findIndex(*storage, midi);
    return index == storage->entries.size() ? nullptr : &storage->entries[index];
}

std::vector<const ToneEntry*> searchFactoryTones(std::string_view query)
{
    const auto* storage = activeStorageSlot().load(std::memory_order_acquire);
    std::vector<const ToneEntry*> result;
    result.reserve(query.empty() ? storage->entries.size() : 64);

    for (const auto& entry : storage->entries) {
        if (query.empty()
            || containsCaseInsensitive(entry.name, query)
            || containsCaseInsensitive(entry.category, query))
        {
            result.push_back(&entry);
        }
    }
    return result;
}

ToneCsvOverlayResult applyFactoryToneCsvOverlay(std::string_view csvText)
{
    if (factoryToneCsvOverlayApplied()) {
        return {
            ToneCsvOverlayStatus::alreadyApplied,
            0, 0, 0, 0,
            "a tone CSV overlay has already been applied",
        };
    }

    auto parsed = parseOverlay(csvText);
    if (!parsed.error.empty()) {
        return {
            ToneCsvOverlayStatus::invalidCsv,
            parsed.rows.size(), 0, 0, parsed.errorLine,
            std::move(parsed.error),
        };
    }

    std::scoped_lock lock(overlayMutex());
    if (overlayStorageSlot()) {
        return {
            ToneCsvOverlayStatus::alreadyApplied,
            parsed.rows.size(), 0, 0, 0,
            "a tone CSV overlay has already been applied",
        };
    }

    auto candidate = cloneGenericStorage();
    std::size_t appliedRows = 0;
    std::size_t unmatchedRows = 0;
    for (const auto& row : parsed.rows) {
        const auto index = findIndex(genericStorage(), row.midi);
        if (index == genericStorage().entries.size()) {
            ++unmatchedRows;
            continue;
        }

        candidate->names[index] = row.name;
        candidate->categories[index] = row.category;
        candidate->entries[index].name = std::string_view(candidate->names[index]);
        candidate->entries[index].category = std::string_view(candidate->categories[index]);
        ++appliedRows;
    }

    if (appliedRows == 0) {
        return {
            ToneCsvOverlayStatus::noMatchingTones,
            parsed.rows.size(), 0, unmatchedRows, 0,
            "CSV overlay contains no tuples supported by this catalog",
        };
    }

    auto* published = candidate.get();
    overlayStorageSlot() = std::move(candidate);
    activeStorageSlot().store(published, std::memory_order_release);
    return {
        ToneCsvOverlayStatus::applied,
        parsed.rows.size(), appliedRows, unmatchedRows, 0,
        "tone CSV overlay applied",
    };
}

bool factoryToneCsvOverlayApplied() noexcept
{
    return activeStorageSlot().load(std::memory_order_acquire) != &genericStorage();
}

} // namespace fa07::tones
