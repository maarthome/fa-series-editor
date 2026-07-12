#include "Core/FaAddresses.h"
#include "Core/FaMidiRouting.h"
#include "Core/FaToneCatalog.h"
#include "Core/RolandFaProtocol.h"

#include <algorithm>
#include <array>
#include <exception>
#include <iostream>
#include <set>
#include <thread>
#include <string_view>
#include <vector>

namespace {

using namespace fa07;
using namespace fa07::protocol;

class TestRunner final {
public:
    void expect(bool condition, std::string_view description)
    {
        ++checks_;
        if (!condition) {
            ++failures_;
            std::cerr << "FAIL: " << description << '\n';
        }
    }

    template <typename Function>
    void expectThrows(Function&& function, std::string_view description)
    {
        try {
            function();
            expect(false, description);
        } catch (const std::exception&) {
            expect(true, description);
        }
    }

    [[nodiscard]] int finish() const
    {
        if (failures_ == 0) {
            std::cout << "All " << checks_ << " protocol checks passed.\n";
            return 0;
        }

        std::cerr << failures_ << " of " << checks_ << " protocol checks failed.\n";
        return 1;
    }

private:
    int checks_ {};
    int failures_ {};
};

void testOfficialReverbRoom2Frame(TestRunner& tests)
{
    // Official Roland example: set Temporary Studio Set Reverb Type to Room 2.
    const Bytes expected {
        0xF0, 0x41, 0x10, 0x00, 0x00, 0x77, 0x12,
        0x18, 0x00, 0x02, 0x01, 0x02, 0x63, 0xF7
    };
    const std::array<Byte, 1> room2 { 0x02 };

    const auto encoded = buildDt1(kDefaultDeviceId, addresses::kReverbType, room2);
    tests.expect(encoded == expected, "DT1 encoder matches Roland's Reverb Room 2 frame");

    const auto parsed = parse(expected);
    tests.expect(static_cast<bool>(parsed), "official Reverb Room 2 frame parses");
    const auto* message = parsed.message
        ? std::get_if<Dt1Message>(&*parsed.message)
        : nullptr;
    tests.expect(message != nullptr, "official frame is classified as DT1");
    if (message != nullptr) {
        tests.expect(message->deviceId == 0x10, "DT1 device ID is preserved");
        tests.expect(message->address == addresses::kReverbType, "DT1 address is decoded");
        tests.expect(message->data == Bytes { 0x02 }, "DT1 data is decoded");
    }

    const std::array<Byte, 5> checksumInput { 0x18, 0x00, 0x02, 0x01, 0x02 };
    tests.expect(rolandChecksum(checksumInput) == 0x63, "official checksum is 0x63");
}

void testPart1Rq1Frame(TestRunner& tests)
{
    const Bytes expected {
        0xF0, 0x41, 0x10, 0x00, 0x00, 0x77, 0x11,
        0x18, 0x00, 0x20, 0x00,
        0x00, 0x00, 0x00, 0x4C,
        0x7C, 0xF7
    };

    const auto encoded = buildRq1(
        kDefaultDeviceId,
        addresses::studioSetPart(0),
        addresses::kStudioSetPartSize);
    tests.expect(encoded == expected, "Part 1 RQ1 frame has Roland checksum 0x7C");

    const auto parsed = parse(expected);
    tests.expect(static_cast<bool>(parsed), "Part 1 RQ1 frame parses");
    const auto* message = parsed.message
        ? std::get_if<Rq1Message>(&*parsed.message)
        : nullptr;
    tests.expect(message != nullptr, "Part 1 request is classified as RQ1");
    if (message != nullptr) {
        tests.expect(message->address == Address { 0x18, 0x00, 0x20, 0x00 },
                     "RQ1 address is decoded");
        tests.expect(message->size == Address { 0x00, 0x00, 0x00, 0x4C },
                     "RQ1 size is decoded");
    }

    tests.expect(addresses::studioSetPart(15) == Address { 0x18, 0x00, 0x2F, 0x00 },
                 "zero-based Part 16 address is correct");
    tests.expect(
        addresses::studioSetPartParameter(0, addresses::kPartLevelOffset)
            == Address { 0x18, 0x00, 0x20, 0x09 },
        "Part 1 level address uses offset 0x09");
}

void testAttackReleaseAddressesAndFrames(TestRunner& tests)
{
    const auto attack = addresses::studioSetPartParameter(0, addresses::kPartAttackOffset);
    const auto release = addresses::studioSetPartParameter(0, addresses::kPartReleaseOffset);
    tests.expect(attack == Address { 0x18, 0x00, 0x20, 0x15 },
                 "Part 1 Attack Offset address is correct");
    tests.expect(release == Address { 0x18, 0x00, 0x20, 0x17 },
                 "Part 1 Release Offset address is correct");
    tests.expect(addresses::studioSetPartParameter(15, addresses::kPartAttackOffset)
                     == Address { 0x18, 0x00, 0x2F, 0x15 },
                 "Part 16 Attack Offset address is correct");
    tests.expect(addresses::studioSetPartParameter(15, addresses::kPartReleaseOffset)
                     == Address { 0x18, 0x00, 0x2F, 0x17 },
                 "Part 16 Release Offset address is correct");

    const std::array<Byte, 1> centre { 0x40 };
    tests.expect(buildDt1(kDefaultDeviceId, attack, centre) == Bytes {
                     0xF0, 0x41, 0x10, 0x00, 0x00, 0x77, 0x12,
                     0x18, 0x00, 0x20, 0x15, 0x40, 0x73, 0xF7 },
                 "Attack Offset zero encodes as raw 0x40 with Roland checksum");
    tests.expect(buildDt1(kDefaultDeviceId, release, centre) == Bytes {
                     0xF0, 0x41, 0x10, 0x00, 0x00, 0x77, 0x12,
                     0x18, 0x00, 0x20, 0x17, 0x40, 0x71, 0xF7 },
                 "Release Offset zero encodes as raw 0x40 with Roland checksum");
}

void testToneSelectionAddressAndFrame(TestRunner& tests)
{
    const auto address = addresses::studioSetPartParameter(
        0, addresses::kPartToneBankMsbOffset);
    tests.expect(address == Address { 0x18, 0x00, 0x20, 0x06 },
                 "Part 1 tone tuple starts at offset 0x06");
    tests.expect(addresses::studioSetPartParameter(15, addresses::kPartToneProgramOffset)
                     == Address { 0x18, 0x00, 0x2F, 0x08 },
                 "Part 16 tone Program address is correct");

    // A displayed Program 1 is stored/transmitted as raw MIDI Program 0.
    const std::array<Byte, 3> firstTone { 89, 64, 0 };
    const auto frame = buildDt1(kDefaultDeviceId, address, firstTone);
    const auto parsed = parse(frame);
    const auto* message = parsed.message
        ? std::get_if<Dt1Message>(&*parsed.message)
        : nullptr;
    tests.expect(message != nullptr, "contiguous tone tuple DT1 parses");
    if (message != nullptr) {
        tests.expect(message->address == address, "tone tuple DT1 preserves address");
        tests.expect(message->data == Bytes { 89, 64, 0 },
                     "tone tuple stores PC as a zero-based byte");
    }
}

void testFactoryToneCatalog(TestRunner& tests)
{
    using namespace fa07::tones;
    const auto catalog = factoryToneCatalog();
    tests.expect(catalog.size() == 2438, "factory catalog contains all 2438 supported tuples");

    std::size_t snAcoustic = 0;
    std::size_t snSynth = 0;
    std::size_t snDrum = 0;
    std::size_t pcmSynth = 0;
    std::size_t pcmDrum = 0;
    std::size_t gm2Tone = 0;
    std::size_t gm2Drum = 0;
    std::set<std::uint32_t> tuples;
    for (const auto& entry : catalog) {
        tuples.insert((static_cast<std::uint32_t>(entry.midi.bankMsb) << 16U)
                      | (static_cast<std::uint32_t>(entry.midi.bankLsb) << 8U)
                      | entry.midi.program);
        if (entry.group == ToneGroup::superNatural && entry.type == ToneType::acousticTone)
            ++snAcoustic;
        else if (entry.group == ToneGroup::superNatural && entry.type == ToneType::synthTone)
            ++snSynth;
        else if (entry.group == ToneGroup::superNatural && entry.type == ToneType::drumKit)
            ++snDrum;
        else if (entry.group == ToneGroup::pcm && entry.type == ToneType::synthTone)
            ++pcmSynth;
        else if (entry.group == ToneGroup::pcm && entry.type == ToneType::drumKit)
            ++pcmDrum;
        else if (entry.group == ToneGroup::gm2 && entry.type == ToneType::tone)
            ++gm2Tone;
        else if (entry.group == ToneGroup::gm2 && entry.type == ToneType::drumKit)
            ++gm2Drum;
    }
    tests.expect(tuples.size() == catalog.size(), "factory tone MIDI tuples are unique");
    std::uint64_t tupleOrderHash = 0xcbf29ce484222325ULL;
    for (const auto& entry : catalog) {
        for (const auto byte : {
                 entry.midi.bankMsb, entry.midi.bankLsb, entry.midi.program })
        {
            tupleOrderHash ^= byte;
            tupleOrderHash *= 0x100000001b3ULL;
        }
    }
    tests.expect(tupleOrderHash == 0xcd938aed6d76f9e2ULL,
                 "generated MIDI tuples and ordering match the interoperability table");
    tests.expect(snAcoustic == 100 && snSynth == 1115 && snDrum == 5,
                 "SN catalog type counts are correct");
    tests.expect(pcmSynth == 897 && pcmDrum == 56,
                 "PCM catalog type counts are correct");
    tests.expect(gm2Tone == 256 && gm2Drum == 9,
                 "GM2 catalog type counts are correct");

    tests.expect(catalog[0].name == "SN-A 001" && catalog[99].name == "SN-A 100",
                 "SN-A defaults use generic three-digit labels");
    tests.expect(catalog[100].name == "SN-S 0001"
                     && catalog[1214].name == "SN-S 1115",
                 "SN-S defaults use generic four-digit labels");
    tests.expect(catalog[1215].name == "SN-D 001"
                     && catalog[1219].name == "SN-D 005",
                 "SN drum defaults use generic labels");
    tests.expect(catalog[1220].name == "PCM-S 0001"
                     && catalog[2116].name == "PCM-S 0897",
                 "PCM synth defaults use generic four-digit labels");
    tests.expect(catalog[2117].name == "PCM-D 001"
                     && catalog[2172].name == "PCM-D 056",
                 "PCM drum defaults use generic labels");
    tests.expect(catalog[2173].name == "GM2 001"
                     && catalog[2428].name == "GM2 256",
                 "GM2 tone defaults use generic labels");
    tests.expect(catalog[2429].name == "GM2-D 001"
                     && catalog[2437].name == "GM2-D 009",
                 "GM2 drum defaults use generic labels");

    const std::array<std::string_view, 7> genericPrefixes {
        "SN-A ", "SN-S ", "SN-D ", "PCM-S ", "PCM-D ", "GM2 ", "GM2-D ",
    };
    const auto allNamesAreGeneric = std::all_of(
        catalog.begin(), catalog.end(),
        [&genericPrefixes](const ToneEntry& entry) {
            return std::any_of(
                genericPrefixes.begin(), genericPrefixes.end(),
                [&entry](std::string_view prefix) { return entry.name.starts_with(prefix); });
        });
    tests.expect(allNamesAreGeneric, "public catalog exposes only generic numeric names");

    const auto* firstTone = findFactoryTone({ 89, 64, 0 });
    tests.expect(firstTone != nullptr && firstTone->name == "SN-A 001",
                 "factory tuple lookup uses raw zero-based Program values");
    tests.expect(findFactoryTone({ 1, 2, 3 }) == nullptr,
                 "factory tuple lookup rejects an unlisted bank");
    const auto search = searchFactoryTones("sn-a 001");
    tests.expect(!search.empty() && search.front()->name == "SN-A 001",
                 "factory catalog search is ASCII case-insensitive");

    // Invalid overlays are atomic and do not consume the one successful load.
    const auto invalidRange = applyFactoryToneCsvOverlay(
        "msb,lsb,program,name,category\n128,64,0,User Patch,Local\n");
    tests.expect(invalidRange.status == ToneCsvOverlayStatus::invalidCsv
                     && invalidRange.errorLine == 2,
                 "CSV overlay rejects MIDI bytes above 127 with a line number");
    tests.expect(!factoryToneCsvOverlayApplied()
                     && findFactoryTone({ 89, 64, 0 })->name == "SN-A 001",
                 "invalid CSV leaves the generic catalog untouched");

    const auto malformedQuote = applyFactoryToneCsvOverlay(
        "89,64,0,\"Unclosed name,Local\n");
    tests.expect(malformedQuote.status == ToneCsvOverlayStatus::invalidCsv,
                 "CSV overlay rejects an unterminated quoted field");

    const auto duplicateTuple = applyFactoryToneCsvOverlay(
        "89,64,0,User Patch,Local\n89,64,0,Other Patch,Local\n");
    tests.expect(duplicateTuple.status == ToneCsvOverlayStatus::invalidCsv
                     && duplicateTuple.errorLine == 2,
                 "CSV overlay rejects duplicate MIDI tuples atomically");

    const auto noMatch = applyFactoryToneCsvOverlay(
        "1,2,3,Unmatched Patch,Local\n");
    tests.expect(noMatch.status == ToneCsvOverlayStatus::noMatchingTones
                     && noMatch.unmatchedRows == 1
                     && !factoryToneCsvOverlayApplied(),
                 "CSV overlay with no supported tuples can be corrected and retried");

    const auto originalTuple = catalog.front().midi;
    const auto originalGroup = catalog.front().group;
    const auto originalType = catalog.front().type;
    constexpr std::string_view validOverlayCsv =
        "msb,lsb,program,name,category\r\n"
        "89,64,0,\"User, Patch\",\"Local \"\"Keys\"\"\"\r\n"
        "95,64,0,\"Line one\nLine two\",Multiline\r\n"
        "1,2,3,Unmatched Patch,Local\r\n";
    std::array<ToneCsvOverlayResult, 8> concurrentResults;
    std::array<std::thread, 8> overlayThreads;
    for (std::size_t index = 0; index < overlayThreads.size(); ++index) {
        overlayThreads[index] = std::thread([&, index] {
            concurrentResults[index] = applyFactoryToneCsvOverlay(validOverlayCsv);
        });
    }
    for (auto& thread : overlayThreads)
        thread.join();

    const auto appliedCount = std::count_if(
        concurrentResults.begin(), concurrentResults.end(),
        [](const ToneCsvOverlayResult& result) {
            return result.status == ToneCsvOverlayStatus::applied;
        });
    const auto alreadyAppliedCount = std::count_if(
        concurrentResults.begin(), concurrentResults.end(),
        [](const ToneCsvOverlayResult& result) {
            return result.status == ToneCsvOverlayStatus::alreadyApplied;
        });
    const auto appliedResult = std::find_if(
        concurrentResults.begin(), concurrentResults.end(),
        [](const ToneCsvOverlayResult& result) {
            return result.status == ToneCsvOverlayStatus::applied;
        });
    tests.expect(appliedCount == 1 && alreadyAppliedCount == 7,
                 "concurrent CSV loads publish exactly one immutable overlay");
    tests.expect(appliedResult != concurrentResults.end()
                     && appliedResult->rowsRead == 3
                     && appliedResult->appliedRows == 2
                     && appliedResult->unmatchedRows == 1,
                 "valid quoted CSV applies only matching rows and reports counts");
    tests.expect(factoryToneCsvOverlayApplied(), "successful CSV overlay is observable");

    const auto* overlaidFirst = findFactoryTone({ 89, 64, 0 });
    tests.expect(overlaidFirst != nullptr
                     && overlaidFirst->name == "User, Patch"
                     && overlaidFirst->category == "Local \"Keys\"",
                 "CSV parser supports quoted commas and doubled quotes");
    const auto* multiline = findFactoryTone({ 95, 64, 0 });
    tests.expect(multiline != nullptr && multiline->name == "Line one\nLine two",
                 "CSV parser supports newlines inside quoted display names");
    tests.expect(overlaidFirst != nullptr
                     && overlaidFirst->midi == originalTuple
                     && overlaidFirst->group == originalGroup
                     && overlaidFirst->type == originalType,
                 "CSV overlay cannot mutate tuple, group, or type metadata");
    tests.expect(catalog.front().name == "SN-A 001",
                 "pre-overlay spans remain valid and immutable after publication");

    const auto alreadyApplied = applyFactoryToneCsvOverlay(
        "89,64,1,Replacement,Local\n");
    tests.expect(alreadyApplied.status == ToneCsvOverlayStatus::alreadyApplied
                     && findFactoryTone({ 89, 64, 1 })->name == "SN-A 002",
                 "only one successful CSV overlay can be applied");
    const auto overlaySearch = searchFactoryTones("user, patch");
    tests.expect(overlaySearch.size() == 1 && overlaySearch.front() == overlaidFirst,
                 "search uses overlaid names after atomic publication");
}

void testBase128AddressRollover(TestRunner& tests)
{
    tests.expect(Address { 0x00, 0x00, 0x00, 0x7F }.advancedBy(1)
                     == Address { 0x00, 0x00, 0x01, 0x00 },
                 "base-128 addition rolls over the low digit");
    tests.expect(Address { 0x00, 0x00, 0x7F, 0x7F }.advancedBy(1)
                     == Address { 0x00, 0x01, 0x00, 0x00 },
                 "base-128 addition carries across two digits");
    tests.expect(Address::fromValue(Address { 0x12, 0x34, 0x56, 0x78 }.value())
                     == Address { 0x12, 0x34, 0x56, 0x78 },
                 "base-128 integer conversion round-trips");

    tests.expectThrows(
        [] { static_cast<void>(Address { 0x80, 0x00, 0x00, 0x00 }); },
        "Address rejects a high-bit digit");
    tests.expectThrows(
        [] { static_cast<void>(Address { 0x7F, 0x7F, 0x7F, 0x7F }.advancedBy(1)); },
        "Address detects arithmetic overflow");
    tests.expectThrows(
        [] { static_cast<void>(addresses::studioSetPart(16)); },
        "Part address rejects an out-of-range zero-based index");
}

void testMidiChannelStatusRouting(TestRunner& tests)
{
    using namespace fa07::routing;

    // Exercise every source channel, Channel Voice message family, and target
    // channel. Only the low nibble may change.
    for (int messageFamily = 0x8; messageFamily <= 0xE; ++messageFamily) {
        for (int sourceChannel = 0; sourceChannel < 16; ++sourceChannel) {
            const auto source = static_cast<std::uint8_t>(
                (messageFamily << 4) | sourceChannel);
            tests.expect(isChannelVoiceStatus(source),
                         "all 0x80..0xEF statuses are Channel Voice statuses");

            for (int targetChannel = 1; targetChannel <= 16; ++targetChannel) {
                const auto expected = static_cast<std::uint8_t>(
                    (messageFamily << 4) | (targetChannel - 1));
                tests.expect(remapChannelStatus(source, targetChannel) == expected,
                             "Channel Voice status is remapped to every MIDI channel");
            }

            tests.expect(remapChannelStatus(source, 0) == source,
                         "target channel zero disables remapping");
            tests.expect(remapChannelStatus(source, 17) == source,
                         "target channel above 16 disables remapping");
        }
    }

    // Exhaust the complete System status range for every otherwise-valid
    // target. Realtime, Common, and SysEx framing bytes must stay untouched.
    for (int status = 0xF0; status <= 0xFF; ++status) {
        const auto systemStatus = static_cast<std::uint8_t>(status);
        tests.expect(!isChannelVoiceStatus(systemStatus),
                     "0xF0..0xFF are not Channel Voice statuses");
        for (int targetChannel = 1; targetChannel <= 16; ++targetChannel) {
            tests.expect(remapChannelStatus(systemStatus, targetChannel) == systemStatus,
                         "System status is never channel-remapped");
        }
    }

    // Raw data bytes are not statuses and must also remain byte-exact.
    for (int data = 0; data < 0x80; ++data) {
        const auto dataByte = static_cast<std::uint8_t>(data);
        tests.expect(!isChannelVoiceStatus(dataByte),
                     "data bytes are not Channel Voice statuses");
        for (int targetChannel = 1; targetChannel <= 16; ++targetChannel) {
            tests.expect(remapChannelStatus(dataByte, targetChannel) == dataByte,
                         "data byte is never channel-remapped");
        }
    }
}

void testPartReceiveChannelResolution(TestRunner& tests)
{
    using namespace fa07::routing;

    for (int part = 0; part < 16; ++part) {
        const auto fallback = resolveReceiveChannel(part, 15 - part, false);
        tests.expect(fallback.channelOneBased == part + 1,
                     "each unverified FA Part falls back to its matching MIDI channel");
        tests.expect(!fallback.verified,
                     "fallback FA Part receive channel remains explicitly unverified");

        for (int reportedChannel = 0; reportedChannel < 16; ++reportedChannel) {
            const auto resolved = resolveReceiveChannel(part, reportedChannel, true);
            tests.expect(resolved.channelOneBased == reportedChannel + 1,
                         "every verified FA receive channel resolves exactly");
            tests.expect(resolved.verified,
                         "valid hardware receive channel remains verified");
        }

        for (const auto invalidChannel : { -1, 16, 127 }) {
            const auto resolved = resolveReceiveChannel(part, invalidChannel, true);
            tests.expect(resolved.channelOneBased == part + 1,
                         "invalid hardware receive channel safely falls back by Part");
            tests.expect(!resolved.verified,
                         "invalid hardware receive channel is not reported as verified");
        }
    }

    tests.expect(resolveReceiveChannel(-1, 0, false).channelOneBased == 1,
                 "negative Part index has a Channel 1 fallback");
    tests.expect(resolveReceiveChannel(16, 0, false).channelOneBased == 16,
                 "Part index above range has a Channel 16 fallback");
}

void testIdentityMessages(TestRunner& tests)
{
    const Bytes request { 0xF0, 0x7E, 0x7F, 0x06, 0x01, 0xF7 };
    tests.expect(buildIdentityRequest() == request, "broadcast Identity Request is encoded");
    const auto parsedRequest = parse(request);
    tests.expect(static_cast<bool>(parsedRequest), "Identity Request parses");
    const auto* requestMessage = parsedRequest.message
        ? std::get_if<IdentityRequest>(&*parsedRequest.message)
        : nullptr;
    tests.expect(requestMessage != nullptr && requestMessage->deviceId == 0x7F,
                 "Identity Request device ID is decoded");

    // FA-07, device ID 17 (0x10), firmware generation Ver.2.00 or later.
    const Bytes fa07Identity {
        0xF0, 0x7E, 0x10, 0x06, 0x02, 0x41,
        0x77, 0x02, 0x00, 0x00, 0x02, 0x00, 0x01, 0x00, 0xF7
    };
    tests.expect(buildIdentityReply(0x10, FaModel::Fa07, 0x01) == fa07Identity,
                 "FA-07 Identity Reply is encoded");

    const auto parsedReply = parse(fa07Identity);
    tests.expect(static_cast<bool>(parsedReply), "FA-07 Identity Reply parses");
    const auto* reply = parsedReply.message
        ? std::get_if<IdentityReply>(&*parsedReply.message)
        : nullptr;
    tests.expect(reply != nullptr, "Identity Reply is classified correctly");
    if (reply != nullptr) {
        tests.expect(reply->deviceId == 0x10, "Identity Reply device ID is decoded");
        tests.expect(reply->isFa07(), "Identity Reply identifies FA-07");
        tests.expect(reply->firmwareRevisionCode == 0x01,
                     "Identity Reply firmware revision code is decoded");
    }
}

void testStrictParserFailures(TestRunner& tests)
{
    const Bytes valid {
        0xF0, 0x41, 0x10, 0x00, 0x00, 0x77, 0x12,
        0x18, 0x00, 0x02, 0x01, 0x02, 0x63, 0xF7
    };

    auto badChecksum = valid;
    badChecksum[12] = 0x62;
    tests.expect(parse(badChecksum).error == ParseError::InvalidChecksum,
                 "parser rejects a bad checksum");

    auto badStart = valid;
    badStart[0] = 0xF1;
    tests.expect(parse(badStart).error == ParseError::InvalidStart,
                 "parser rejects bad start framing");

    auto badEnd = valid;
    badEnd.back() = 0x00;
    tests.expect(parse(badEnd).error == ParseError::InvalidEnd,
                 "parser rejects bad end framing");

    auto highBitData = valid;
    highBitData[11] = 0x82;
    tests.expect(parse(highBitData).error == ParseError::HighBitSet,
                 "parser rejects a high-bit SysEx data byte");

    auto truncated = valid;
    truncated.pop_back();
    tests.expect(parse(truncated).error == ParseError::Truncated,
                 "parser reports a truncated DT1 frame");

    const Bytes truncatedIdentity { 0xF0, 0x7E, 0x10, 0x06, 0x02, 0x41, 0x77, 0xF7 };
    tests.expect(parse(truncatedIdentity).error == ParseError::Truncated,
                 "parser reports a truncated Identity Reply");

    auto wrongModel = valid;
    wrongModel[5] = 0x76;
    tests.expect(parse(wrongModel).error == ParseError::InvalidModelId,
                 "parser rejects a different Roland model ID");

    const Bytes zeroSizeRq1 {
        0xF0, 0x41, 0x10, 0x00, 0x00, 0x77, 0x11,
        0x18, 0x00, 0x20, 0x00, 0x00, 0x00, 0x00, 0x00, 0x48, 0xF7
    };
    tests.expect(parse(zeroSizeRq1).error == ParseError::ZeroSize,
                 "parser rejects a zero-sized RQ1 request");

    tests.expectThrows(
        [&] {
            const std::array<Byte, 1> invalidData { 0x80 };
            static_cast<void>(buildDt1(0x10, addresses::kReverbType, invalidData));
        },
        "DT1 builder rejects high-bit data");
}

} // namespace

int main()
{
    TestRunner tests;
    testOfficialReverbRoom2Frame(tests);
    testPart1Rq1Frame(tests);
    testAttackReleaseAddressesAndFrames(tests);
    testToneSelectionAddressAndFrame(tests);
    testFactoryToneCatalog(tests);
    testBase128AddressRollover(tests);
    testMidiChannelStatusRouting(tests);
    testPartReceiveChannelResolution(tests);
    testIdentityMessages(tests);
    testStrictParserFailures(tests);
    return tests.finish();
}
