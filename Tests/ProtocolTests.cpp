#include "Core/FantomAddresses.h"
#include "Core/FantomMidiRouting.h"
#include "Core/FantomParameterTable.h"
#include "Core/FantomEngines.h"
#include "Core/FantomSceneBlocks.h"
#include "Core/FantomToneCatalog.h"
#include "Core/RolandFantomProtocol.h"

#include <algorithm>
#include <array>
#include <exception>
#include <iostream>
#include <set>
#include <thread>
#include <string_view>
#include <vector>

namespace {

using namespace fantom0;
using namespace fantom0::protocol;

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

void testOfficialSceneLevelFrame(TestRunner& tests)
{
    // Roland's own worked example in the FANTOM-06/07/08 MIDI Implementation:
    // Temporary Scene (02 00 00 00H) + Scene Common (00 00 00H) + Scene Level
    // (00 10H) set to 74 (4AH), device ID 17 (10H), model ID 00 00 00 5BH.
    const Bytes expected {
        0xF0, 0x41, 0x10, 0x00, 0x00, 0x00, 0x5B, 0x12,
        0x02, 0x00, 0x00, 0x10, 0x4A, 0x24, 0xF7
    };
    const std::array<Byte, 1> level74 { 0x4A };

    const auto encoded = buildDt1(kDefaultDeviceId, addresses::kSceneLevel, level74);
    tests.expect(encoded == expected, "DT1 encoder matches Roland's Scene Level example");

    const auto parsed = parse(expected);
    tests.expect(static_cast<bool>(parsed), "official Scene Level frame parses");
    const auto* message = parsed.message
        ? std::get_if<Dt1Message>(&*parsed.message)
        : nullptr;
    tests.expect(message != nullptr, "official frame is classified as DT1");
    if (message != nullptr) {
        tests.expect(message->deviceId == 0x10, "DT1 device ID is preserved");
        tests.expect(message->address == addresses::kSceneLevel, "DT1 address is decoded");
        tests.expect(message->data == Bytes { 0x4A }, "DT1 data is decoded");
    }

    const std::array<Byte, 5> checksumInput { 0x02, 0x00, 0x00, 0x10, 0x4A };
    tests.expect(rolandChecksum(checksumInput) == 0x24, "official checksum is 0x24");

    // The address map puts Scene Common at the Temporary Scene start address.
    tests.expect(addresses::kSceneCommon == addresses::kTemporaryScene,
                 "Scene Common starts at the Temporary Scene address");
    tests.expect(addresses::kTemporaryScene.advancedBy(addresses::kSceneLevelOffset.value())
                     == addresses::kSceneLevel,
                 "Scene Level is Temporary Scene + 00 10H");
}

void testZone1Rq1Frame(TestRunner& tests)
{
    const Bytes expected {
        0xF0, 0x41, 0x10, 0x00, 0x00, 0x00, 0x5B, 0x11,
        0x02, 0x00, 0x10, 0x00,
        0x00, 0x00, 0x00, 0x49,
        0x25, 0xF7
    };

    const auto encoded = buildRq1(
        kDefaultDeviceId,
        addresses::sceneZone(0),
        addresses::kSceneZoneSize);
    tests.expect(encoded == expected, "Zone 1 RQ1 frame has Roland checksum 0x25");

    const auto parsed = parse(expected);
    tests.expect(static_cast<bool>(parsed), "Zone 1 RQ1 frame parses");
    const auto* message = parsed.message
        ? std::get_if<Rq1Message>(&*parsed.message)
        : nullptr;
    tests.expect(message != nullptr, "Zone 1 request is classified as RQ1");
    if (message != nullptr) {
        tests.expect(message->address == Address { 0x02, 0x00, 0x10, 0x00 },
                     "RQ1 address is decoded");
        tests.expect(message->size == Address { 0x00, 0x00, 0x00, 0x49 },
                     "RQ1 size is decoded");
    }

    tests.expect(addresses::sceneZone(15) == Address { 0x02, 0x00, 0x1F, 0x00 },
                 "zero-based Zone 16 address is correct");
    tests.expect(
        addresses::sceneZoneParameter(0, addresses::kZoneLevelOffset)
            == Address { 0x02, 0x00, 0x10, 0x07 },
        "Zone 1 level address uses offset 0x07");
    tests.expect(
        addresses::sceneZoneParameter(0, addresses::kZoneReceiveChannelOffset)
            == Address { 0x02, 0x00, 0x10, 0x03 },
        "Zone 1 receive channel uses offset 0x03");
    tests.expect(
        buildRq1(kDefaultDeviceId, addresses::sceneZone(15), addresses::kSceneZoneSize)
            == Bytes { 0xF0, 0x41, 0x10, 0x00, 0x00, 0x00, 0x5B, 0x11,
                       0x02, 0x00, 0x1F, 0x00, 0x00, 0x00, 0x00, 0x49, 0x16, 0xF7 },
        "Zone 16 RQ1 frame has Roland checksum 0x16");
    tests.expectThrows([] { static_cast<void>(addresses::sceneZone(16)); },
                       "zone index 16 is rejected");
}

void testEnvelopeOffsetAddressesAndFrames(TestRunner& tests)
{
    const auto attack = addresses::sceneZoneParameter(0, addresses::kZoneAttackOffset);
    const auto decay = addresses::sceneZoneParameter(0, addresses::kZoneDecayOffset);
    const auto release = addresses::sceneZoneParameter(0, addresses::kZoneReleaseOffset);
    tests.expect(attack == Address { 0x02, 0x00, 0x10, 0x13 },
                 "Zone 1 Attack Offset address is correct");
    tests.expect(decay == Address { 0x02, 0x00, 0x10, 0x14 },
                 "Zone 1 Decay Offset address is correct");
    tests.expect(release == Address { 0x02, 0x00, 0x10, 0x15 },
                 "Zone 1 Release Offset address is correct");
    tests.expect(addresses::sceneZoneParameter(15, addresses::kZoneAttackOffset)
                     == Address { 0x02, 0x00, 0x1F, 0x13 },
                 "Zone 16 Attack Offset address is correct");
    tests.expect(addresses::sceneZoneParameter(15, addresses::kZoneReleaseOffset)
                     == Address { 0x02, 0x00, 0x1F, 0x15 },
                 "Zone 16 Release Offset address is correct");
    tests.expect(addresses::sceneZoneParameter(0, addresses::kZoneCutoffOffset)
                     == Address { 0x02, 0x00, 0x10, 0x11 },
                 "Zone 1 Cutoff Offset address is correct");
    tests.expect(addresses::sceneZoneParameter(0, addresses::kZoneChorusSendOffset)
                     == Address { 0x02, 0x00, 0x10, 0x23 },
                 "Zone 1 Chorus Send address is correct");
    tests.expect(addresses::sceneZoneParameter(0, addresses::kZoneReverbSendOffset)
                     == Address { 0x02, 0x00, 0x10, 0x24 },
                 "Zone 1 Reverb Send address is correct");

    const std::array<Byte, 1> centre { 0x40 };
    tests.expect(buildDt1(kDefaultDeviceId, attack, centre) == Bytes {
                     0xF0, 0x41, 0x10, 0x00, 0x00, 0x00, 0x5B, 0x12,
                     0x02, 0x00, 0x10, 0x13, 0x40, 0x1B, 0xF7 },
                 "Attack Offset zero encodes as raw 0x40 with Roland checksum");
    tests.expect(buildDt1(kDefaultDeviceId, decay, centre) == Bytes {
                     0xF0, 0x41, 0x10, 0x00, 0x00, 0x00, 0x5B, 0x12,
                     0x02, 0x00, 0x10, 0x14, 0x40, 0x1A, 0xF7 },
                 "Decay Offset zero encodes as raw 0x40 with Roland checksum");
    tests.expect(buildDt1(kDefaultDeviceId, release, centre) == Bytes {
                     0xF0, 0x41, 0x10, 0x00, 0x00, 0x00, 0x5B, 0x12,
                     0x02, 0x00, 0x10, 0x15, 0x40, 0x19, 0xF7 },
                 "Release Offset zero encodes as raw 0x40 with Roland checksum");

    // Scene Reverb and Scene Chorus both start with Switch, Type and Level.
    tests.expect(addresses::kReverbSwitch == Address { 0x02, 0x00, 0x03, 0x00 }
                     && addresses::kReverbType == Address { 0x02, 0x00, 0x03, 0x01 }
                     && addresses::kReverbLevel == Address { 0x02, 0x00, 0x03, 0x02 },
                 "Scene Reverb switch, type and level addresses are correct");
    tests.expect(addresses::kChorusSwitch == Address { 0x02, 0x00, 0x02, 0x00 }
                     && addresses::kChorusType == Address { 0x02, 0x00, 0x02, 0x01 }
                     && addresses::kChorusLevel == Address { 0x02, 0x00, 0x02, 0x02 },
                 "Scene Chorus switch, type and level addresses are correct");
}

void testToneSelectionAddressAndFrame(TestRunner& tests)
{
    const auto address = addresses::sceneZoneParameter(
        0, addresses::kZoneToneBankMsbOffset);
    tests.expect(address == Address { 0x02, 0x00, 0x10, 0x00 },
                 "Zone 1 tone tuple starts at offset 0x00");
    tests.expect(addresses::sceneZoneParameter(15, addresses::kZoneToneProgramOffset)
                     == Address { 0x02, 0x00, 0x1F, 0x02 },
                 "Zone 16 tone Program address is correct");

    // A displayed Program 1 is stored/transmitted as raw MIDI Program 0.
    const std::array<Byte, 3> firstTone { 87, 0, 0 };
    const auto frame = buildDt1(kDefaultDeviceId, address, firstTone);
    const auto parsed = parse(frame);
    const auto* message = parsed.message
        ? std::get_if<Dt1Message>(&*parsed.message)
        : nullptr;
    tests.expect(message != nullptr, "contiguous tone tuple DT1 parses");
    if (message != nullptr) {
        tests.expect(message->address == address, "tone tuple DT1 preserves address");
        tests.expect(message->data == Bytes { 87, 0, 0 },
                     "tone tuple stores PC as a zero-based byte");
    }
}

// The generated table and the hand-written addresses must never drift apart.
// Every offset below was confirmed on a FANTOM-08 before the table existed.
void testGeneratedParameterTable(TestRunner& tests)
{
    using namespace fantom0::params;

    const auto find = [](std::uint32_t offset) -> const Parameter* {
        for (const auto& entry : kSceneZone) {
            if (entry.offset == offset)
                return &entry;
        }
        return nullptr;
    };

    const std::array<std::pair<std::uint32_t, std::string_view>, 8> expected {{
        { 0x00, "Tone Bank Select MSB" }, { 0x02, "Tone Program Change" },
        { 0x03, "Receive Channel" },      { 0x04, "Zone Receive Switch" },
        { 0x07, "Zone Level" },           { 0x11, "Zone Cutoff Offset" },
        { 0x14, "Zone Decay Time Offset" }, { 0x24, "Zone Reverb Send Level" },
    }};
    for (const auto& [offset, name] : expected) {
        const auto* entry = find(offset);
        tests.expect(entry != nullptr && entry->name.starts_with(name),
                     "generated Scene Zone table matches the hand-written offset");
    }

    tests.expect(fantom0::addresses::kZoneLevelOffset.value() == find(0x07)->offset,
                 "hand-written Zone Level offset equals the generated one");
    tests.expect(fantom0::addresses::kZoneReverbSendOffset.value() == find(0x24)->offset,
                 "hand-written Reverb Send offset equals the generated one");

    // Zone Portamento Time is split across two nibbles at 0x0F; treating it as
    // a single byte would send a wrong value to the instrument.
    const auto* portamento = find(0x0F);
    tests.expect(portamento != nullptr && portamento->byteCount == 2
                     && portamento->maximum == 128,
                 "nibbled Zone Portamento Time spans two bytes");

    tests.expect(kSceneZone.size() == 57 && kSceneCommon.size() == 118
                     && kZoneControl.size() == 72 && kZoneEq.size() == 9
                     && kReverb.size() == 23 && kChorus.size() == 24,
                 "generated Scene block sizes are as parsed");

    const auto everyEntrySane = [](const auto& table) {
        for (const auto& entry : table) {
            if (entry.name.empty() || entry.maximum < entry.minimum || entry.byteCount == 0)
                return false;
        }
        return true;
    };
    tests.expect(everyEntrySane(kSceneZone) && everyEntrySane(kSceneCommon)
                     && everyEntrySane(kZoneControl) && everyEntrySane(kZoneEq)
                     && everyEntrySane(kReverb) && everyEntrySane(kChorus),
                 "every generated parameter has a name and a valid range");
}

void testSceneBlocks(TestRunner& tests)
{
    using namespace fantom0::blocks;

    tests.expect(blockAddress(BlockId::zone, 0) == fantom0::addresses::sceneZone(0)
                     && blockAddress(BlockId::zone, 15) == fantom0::addresses::sceneZone(15),
                 "zone block addresses match the hand-written ones");
    tests.expect(blockAddress(BlockId::sceneCommon) == fantom0::addresses::kSceneCommon,
                 "Scene Common block address is correct");
    tests.expect(blockAddress(BlockId::reverb) == fantom0::addresses::kSceneReverb
                     && blockAddress(BlockId::chorus) == fantom0::addresses::kSceneChorus,
                 "effect block addresses are correct");
    tests.expect(blockAddress(BlockId::zoneEq, 0) == Address { 0x02, 0x00, 0x20, 0x00 }
                     && blockAddress(BlockId::zoneControl, 15) == Address { 0x02, 0x00, 0x3F, 0x00 },
                 "Zone EQ and Zone Control blocks step one byte per zone");

    tests.expect(fantom0::addresses::kSceneZoneSize.value() == fantom0::params::kSceneZoneSize,
                 "hand-written and generated Scene Zone sizes agree");
    tests.expect(fantom0::addresses::kSceneReverbSize.value() == fantom0::params::kReverbSize
                     && fantom0::addresses::kSceneChorusSize.value() == fantom0::params::kChorusSize,
                 "hand-written and generated effect block sizes agree");

    // A plain byte round-trips unchanged.
    std::array<Byte, 4> buffer {};
    tests.expect(encodeValue(100, 1, buffer) == 1 && buffer[0] == 100,
                 "a single-byte value encodes as itself");
    tests.expect(decodeValue(buffer, 0, 1) == 100, "a single-byte value decodes as itself");

    // Roland splits larger values four bits to a byte, most significant first.
    // Zone Portamento Time reaches 128, which needs two nibbles.
    buffer = {};
    tests.expect(encodeValue(128, 2, buffer) == 2 && buffer[0] == 0x08 && buffer[1] == 0x00,
                 "128 encodes as nibbles 08 00");
    tests.expect(decodeValue(buffer, 0, 2) == 128, "nibbles 08 00 decode back to 128");

    buffer = {};
    static_cast<void>(encodeValue(0x7F, 2, buffer));
    tests.expect(decodeValue(buffer, 0, 2) == 0x7F, "127 survives a two-nibble round trip");
    tests.expect(buffer[0] == 0x07 && buffer[1] == 0x0F,
                 "two-nibble encoding never sets a high bit");

    for (const int value : { 0, 1, 15, 16, 255, 4096, 52768 }) {
        std::array<Byte, 4> wide {};
        const auto written = encodeValue(value, 4, wide);
        const auto ok = written == 4 && decodeValue(wide, 0, 4) == value
            && wide[0] < 0x10 && wide[1] < 0x10 && wide[2] < 0x10 && wide[3] < 0x10;
        tests.expect(ok, "four-nibble values round-trip within 7-bit bytes");
    }

    // Every generated parameter must fit inside the block it belongs to.
    const std::array<BlockId, 14> all {
        BlockId::zone, BlockId::zoneEq, BlockId::zoneControl,
        BlockId::sceneCommon, BlockId::reverb, BlockId::chorus,
        BlockId::toneCommon, BlockId::tonePmt, BlockId::tonePartial,
        BlockId::pitchEnv, BlockId::filterEnv, BlockId::ampEnv,
        BlockId::partialLfo, BlockId::partialEq
    };
    for (const auto id : all) {
        const auto info = blockInfo(id);
        bool fits = true;
        for (const auto& parameter : info.parameters) {
            if (parameter.offset + parameter.byteCount > info.blockSize)
                fits = false;
        }
        tests.expect(fits, "every parameter fits inside its block");
    }

    // Tone addresses, straight from the Z-Core Tone offset table in the MIDI
    // implementation. A wrong byte here writes into a neighbouring block of
    // the instrument, so each one is pinned rather than trusted.
    const auto addressIs = [&tests](BlockId id, int zone, int partial,
                                    Byte b0, Byte b1, Byte b2, Byte b3,
                                    const char* what) {
        const auto address = blockAddress(id, static_cast<std::size_t>(zone),
                                          static_cast<std::size_t>(partial));
        tests.expect(address == Address { b0, b1, b2, b3 }, what);
    };

    addressIs(BlockId::toneCommon, 0, 0, 0x02, 0x10, 0x00, 0x00,
              "zone 1 Tone Common is at 02 10 00 00");
    addressIs(BlockId::toneCommon, 15, 0, 0x02, 0x1F, 0x00, 0x00,
              "zone 16 Tone Common is at 02 1F 00 00");
    addressIs(BlockId::tonePmt, 0, 0, 0x02, 0x10, 0x10, 0x00,
              "Tone PMT is at offset 00 10 00");
    addressIs(BlockId::tonePartial, 0, 0, 0x02, 0x10, 0x20, 0x00,
              "partial 1 is at offset 00 20 00");
    addressIs(BlockId::tonePartial, 0, 3, 0x02, 0x10, 0x23, 0x00,
              "partial 4 is at offset 00 23 00");
    addressIs(BlockId::pitchEnv, 0, 0, 0x02, 0x10, 0x24, 0x00,
              "pitch env 1 is at offset 00 24 00");
    addressIs(BlockId::pitchEnv, 0, 3, 0x02, 0x10, 0x27, 0x00,
              "pitch env 4 is at offset 00 27 00");
    addressIs(BlockId::filterEnv, 0, 0, 0x02, 0x10, 0x28, 0x00,
              "filter env 1 is at offset 00 28 00");
    addressIs(BlockId::filterEnv, 0, 3, 0x02, 0x10, 0x2B, 0x00,
              "filter env 4 is at offset 00 2B 00");
    addressIs(BlockId::ampEnv, 0, 0, 0x02, 0x10, 0x2C, 0x00,
              "amp env 1 is at offset 00 2C 00");
    addressIs(BlockId::ampEnv, 0, 3, 0x02, 0x10, 0x2F, 0x00,
              "amp env 4 is at offset 00 2F 00");
    // The LFO takes two slots per partial, so partial 2 is 32 and not 31.
    addressIs(BlockId::partialLfo, 0, 0, 0x02, 0x10, 0x30, 0x00,
              "LFO 1 is at offset 00 30 00");
    addressIs(BlockId::partialLfo, 0, 1, 0x02, 0x10, 0x32, 0x00,
              "LFO 2 is at offset 00 32 00");
    addressIs(BlockId::partialLfo, 0, 3, 0x02, 0x10, 0x36, 0x00,
              "LFO 4 is at offset 00 36 00");
    addressIs(BlockId::partialEq, 0, 0, 0x02, 0x10, 0x38, 0x00,
              "partial EQ 1 is at offset 00 38 00");
    addressIs(BlockId::partialEq, 0, 3, 0x02, 0x10, 0x3B, 0x00,
              "partial EQ 4 is at offset 00 3B 00");
    addressIs(BlockId::partialEq, 15, 3, 0x02, 0x1F, 0x3B, 0x00,
              "zone 16 partial EQ 4 is at 02 1F 3B 00");

    // Scene blocks must not have moved while the tone blocks were added.
    addressIs(BlockId::zone, 0, 0, 0x02, 0x00, 0x10, 0x00,
              "zone 1 Scene Zone is still at 02 00 10 00");
    addressIs(BlockId::sceneCommon, 7, 2, 0x02, 0x00, 0x00, 0x00,
              "Scene Common ignores zone and partial");

    // No two blocks of one zone's tone may overlap.
    {
        const std::array<BlockId, 6> partialBlocks {
            BlockId::tonePartial, BlockId::pitchEnv, BlockId::filterEnv,
            BlockId::ampEnv, BlockId::partialLfo, BlockId::partialEq
        };
        bool distinct = true;
        std::set<std::uint32_t> seen;
        for (const auto id : partialBlocks) {
            for (int partial = 0; partial < fantom0::blocks::kPartialCount; ++partial) {
                const auto address = blockAddress(id, 0, static_cast<std::size_t>(partial));
                if (!seen.insert(address.value()).second)
                    distinct = false;
            }
        }
        if (!seen.insert(blockAddress(BlockId::toneCommon, 0).value()).second)
            distinct = false;
        if (!seen.insert(blockAddress(BlockId::tonePmt, 0).value()).second)
            distinct = false;
        tests.expect(distinct, "the 26 blocks of one tone all have different addresses");
    }

    // Which engine a zone plays, from the bank table in the MIDI
    // implementation. Reading the wrong area shows a tone that is not sounding.
    {
        using namespace fantom0::engines;
        const auto engineIs = [&tests](Byte msb, ToneEngine expected, const char* what) {
            tests.expect(engineForBankMsb(msb) == expected, what);
        };
        engineIs(87, ToneEngine::zCore, "bank MSB 87 is a Z-Core tone");
        engineIs(86, ToneEngine::drumKit, "bank MSB 86 is a drum kit");
        engineIs(89, ToneEngine::snAcoustic, "bank MSB 89 is an SN-A tone");
        engineIs(91, ToneEngine::toneWheel, "bank MSB 91 is a VTW tone");
        engineIs(97, ToneEngine::model, "bank MSB 97 is a model tone");
        engineIs(105, ToneEngine::exsn, "bank MSB 105 is an EXSN tone");
        engineIs(93, ToneEngine::zCore, "EXZ bank MSB 93 is held as Z-Core");
        engineIs(101, ToneEngine::zCore, "EXZ bank MSB 101 is held as Z-Core");
        engineIs(92, ToneEngine::drumKit, "EXZ drum bank MSB 92 is a drum kit");
        engineIs(0, ToneEngine::unknown, "an unlisted bank MSB is unknown");

        tests.expect(engineIsEditable(ToneEngine::zCore),
                     "Z-Core is the engine this editor can edit");
        tests.expect(!engineIsEditable(ToneEngine::snAcoustic)
                         && !engineIsEditable(ToneEngine::toneWheel)
                         && !engineIsEditable(ToneEngine::unknown),
                     "the other engines are not edited as if they were Z-Core");

        // Temporary areas, from the Parameter Address Map's index.
        tests.expect(temporaryToneAddress(ToneEngine::zCore, 0)
                         == Address { 0x02, 0x10, 0x00, 0x00 },
                     "zone 1 Z-Core tone is at 02 10 00 00");
        tests.expect(temporaryToneAddress(ToneEngine::zCore, 15)
                         == Address { 0x02, 0x1F, 0x00, 0x00 },
                     "zone 16 Z-Core tone is at 02 1F 00 00");
        tests.expect(temporaryToneAddress(ToneEngine::snAcoustic, 0)
                         == Address { 0x04, 0x00, 0x00, 0x00 },
                     "zone 1 SN-A tone is at 04 00 00 00");
        tests.expect(temporaryToneAddress(ToneEngine::snAcoustic, 15)
                         == Address { 0x04, 0x0F, 0x00, 0x00 },
                     "zone 16 SN-A tone is at 04 0F 00 00");
        // The drum kit stride is two, not one.
        tests.expect(temporaryToneAddress(ToneEngine::drumKit, 1)
                         == Address { 0x02, 0x32, 0x00, 0x00 },
                     "zone 2 drum kit is at 02 32 00 00");
        tests.expect(temporaryToneAddress(ToneEngine::drumKit, 15)
                         == Address { 0x02, 0x4E, 0x00, 0x00 },
                     "zone 16 drum kit is at 02 4E 00 00");
        // The organ is one instrument, not one per zone.
        tests.expect(temporaryToneAddress(ToneEngine::toneWheel, 0)
                         == temporaryToneAddress(ToneEngine::toneWheel, 9),
                     "the VTW organ is the same address for every zone");
        tests.expect(temporaryToneAddress(ToneEngine::exsn, 15)
                         == Address { 0x05, 0x0F, 0x00, 0x00 },
                     "zone 16 EXSN tone is at 05 0F 00 00");
        tests.expect(temporaryToneAddress(ToneEngine::model, 15)
                         == Address { 0x05, 0x2F, 0x00, 0x00 },
                     "zone 16 model tone is at 05 2F 00 00");
    }
}

void testFactoryToneCatalog(TestRunner& tests)
{
    using namespace fantom0::tones;
    const auto catalog = factoryToneCatalog();
    tests.expect(catalog.size() == 4992, "factory catalog contains all 4992 bank slots");

    std::size_t userTones = 0;
    std::size_t zenCoreTones = 0;
    std::size_t snAcoustic = 0;
    std::size_t toneWheel = 0;
    std::size_t modelExpansion = 0;
    std::set<std::uint32_t> tuples;
    for (const auto& entry : catalog) {
        tuples.insert((static_cast<std::uint32_t>(entry.midi.bankMsb) << 16U)
                      | (static_cast<std::uint32_t>(entry.midi.bankLsb) << 8U)
                      | entry.midi.program);
        if (entry.group == ToneGroup::user)
            ++userTones;
        else if (entry.group == ToneGroup::zenCore)
            ++zenCoreTones;
        else if (entry.group == ToneGroup::snAcoustic)
            ++snAcoustic;
        else if (entry.group == ToneGroup::toneWheel)
            ++toneWheel;
        else if (entry.group == ToneGroup::modelExpansion)
            ++modelExpansion;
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
    tests.expect(tupleOrderHash == 0x43692d6e6be572a5ULL,
                 "generated MIDI tuples and ordering match the bank-group topology");
    tests.expect(userTones == 128 && zenCoreTones == 4096,
                 "User and ZEN-Core bank slot counts are correct");
    tests.expect(snAcoustic == 128 && toneWheel == 128 && modelExpansion == 512,
                 "SN-A, ToneWheel and Model Expansion bank slot counts are correct");

    // Documented bank-select values: User Tone is MSB 87 / LSB 0, the ZEN-Core
    // preset span starts at LSB 64, SN-A preset is MSB 89 / LSB 65, the virtual
    // tone wheel organ is MSB 91 / LSB 65, and the first model expansion bank is
    // MSB 97 / LSB 64.
    tests.expect(catalog[0].midi == ToneTuple { 87, 0, 0 }
                     && catalog[127].midi == ToneTuple { 87, 0, 127 },
                 "User bank occupies MSB 87 / LSB 0");
    tests.expect(catalog[128].midi == ToneTuple { 87, 64, 0 }
                     && catalog[4223].midi == ToneTuple { 87, 95, 127 },
                 "ZEN-Core preset span runs from LSB 64 to LSB 95");
    tests.expect(catalog[4224].midi == ToneTuple { 89, 65, 0 },
                 "SN-A preset bank is MSB 89 / LSB 65");
    tests.expect(catalog[4352].midi == ToneTuple { 91, 65, 0 },
                 "virtual tone wheel bank is MSB 91 / LSB 65");
    tests.expect(catalog[4480].midi == ToneTuple { 97, 64, 0 }
                     && catalog[4991].midi == ToneTuple { 97, 70, 127 },
                 "model expansion banks step MSB 97 / LSB 64, 66, 68, 70");

    tests.expect(catalog[0].name == "USER 001 - PC 1"
                     && catalog[127].name == "USER 128 - PC 128",
                 "User slots carry the slot number and 1-based Program Change");
    tests.expect(catalog[128].name == "ZEN 0001 - PC 1"
                     && catalog[4223].name == "ZEN 4096 - PC 128",
                 "ZEN-Core slots carry the slot number and 1-based Program Change");
    tests.expect(catalog[4224].name == "SN-A 001 - PC 1", "SN-A slots are labelled");
    tests.expect(catalog[4352].name == "VTW 001 - PC 1", "ToneWheel slots are labelled");
    tests.expect(catalog[4480].name == "MDL 0001 - PC 1", "Model Expansion slots are labelled");
    tests.expect(catalog[128].category == "MSB 87 LSB 64"
                     && catalog[4223].category == "MSB 87 LSB 95",
                 "categories name the bank-select tuple");

    // The entry a FANTOM reported for Zone 1 during hardware testing.
    const auto* prA = findFactoryTone({ 87, 93, 60 });
    tests.expect(prA != nullptr && prA->name == "ZEN 3773 - PC 61"
                     && prA->category == "MSB 87 LSB 93",
                 "87/93/60 resolves to the ZEN slot labelled with PC 61");

    const std::array<std::string_view, 5> genericPrefixes {
        "USER ", "ZEN ", "SN-A ", "VTW ", "MDL ",
    };
    const auto allNamesAreGeneric = std::all_of(
        catalog.begin(), catalog.end(),
        [&genericPrefixes](const ToneEntry& entry) {
            return std::any_of(
                genericPrefixes.begin(), genericPrefixes.end(),
                [&entry](std::string_view prefix) { return entry.name.starts_with(prefix); });
        });
    tests.expect(allNamesAreGeneric, "public catalog exposes only generic numeric names");

    const auto* firstTone = findFactoryTone({ 87, 0, 0 });
    tests.expect(firstTone != nullptr && firstTone->name == "USER 001 - PC 1",
                 "factory tuple lookup uses raw zero-based Program values");
    tests.expect(findFactoryTone({ 1, 2, 3 }) == nullptr,
                 "factory tuple lookup rejects an unlisted bank");
    const auto search = searchFactoryTones("user 001");
    tests.expect(!search.empty() && search.front()->name == "USER 001 - PC 1",
                 "factory catalog search is ASCII case-insensitive");

    // Invalid overlays are atomic and do not consume the one successful load.
    const auto invalidRange = applyFactoryToneCsvOverlay(
        "msb,lsb,program,name,category\n128,0,0,User Patch,Local\n");
    tests.expect(invalidRange.status == ToneCsvOverlayStatus::invalidCsv
                     && invalidRange.errorLine == 2,
                 "CSV overlay rejects MIDI bytes above 127 with a line number");
    tests.expect(!factoryToneCsvOverlayApplied()
                     && findFactoryTone({ 87, 0, 0 })->name == "USER 001 - PC 1",
                 "invalid CSV leaves the generic catalog untouched");

    const auto malformedQuote = applyFactoryToneCsvOverlay(
        "87,0,0,\"Unclosed name,Local\n");
    tests.expect(malformedQuote.status == ToneCsvOverlayStatus::invalidCsv,
                 "CSV overlay rejects an unterminated quoted field");

    const auto duplicateTuple = applyFactoryToneCsvOverlay(
        "87,0,0,User Patch,Local\n87,0,0,Other Patch,Local\n");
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
        "87,0,0,\"User, Patch\",\"Local \"\"Keys\"\"\"\r\n"
        "87,64,0,\"Line one\nLine two\",Multiline\r\n"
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

    const auto* overlaidFirst = findFactoryTone({ 87, 0, 0 });
    tests.expect(overlaidFirst != nullptr
                     && overlaidFirst->name == "User, Patch"
                     && overlaidFirst->category == "Local \"Keys\"",
                 "CSV parser supports quoted commas and doubled quotes");
    const auto* multiline = findFactoryTone({ 87, 64, 0 });
    tests.expect(multiline != nullptr && multiline->name == "Line one\nLine two",
                 "CSV parser supports newlines inside quoted display names");
    tests.expect(overlaidFirst != nullptr
                     && overlaidFirst->midi == originalTuple
                     && overlaidFirst->group == originalGroup
                     && overlaidFirst->type == originalType,
                 "CSV overlay cannot mutate tuple, group, or type metadata");
    tests.expect(catalog.front().name == "USER 001 - PC 1",
                 "pre-overlay spans remain valid and immutable after publication");

    const auto alreadyApplied = applyFactoryToneCsvOverlay(
        "87,0,1,Replacement,Local\n");
    tests.expect(alreadyApplied.status == ToneCsvOverlayStatus::alreadyApplied
                     && findFactoryTone({ 87, 0, 1 })->name == "USER 002 - PC 2",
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
        [] { static_cast<void>(addresses::sceneZone(16)); },
        "Zone address rejects an out-of-range zero-based index");
}

void testMidiChannelStatusRouting(TestRunner& tests)
{
    using namespace fantom0::routing;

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

void testZoneReceiveChannelResolution(TestRunner& tests)
{
    using namespace fantom0::routing;

    for (int zone = 0; zone < 16; ++zone) {
        const auto fallback = resolveReceiveChannel(zone, 15 - zone, false);
        tests.expect(fallback.channelOneBased == zone + 1,
                     "each unverified FA Zone falls back to its matching MIDI channel");
        tests.expect(!fallback.verified,
                     "fallback FA Zone receive channel remains explicitly unverified");

        for (int reportedChannel = 0; reportedChannel < 16; ++reportedChannel) {
            const auto resolved = resolveReceiveChannel(zone, reportedChannel, true);
            tests.expect(resolved.channelOneBased == reportedChannel + 1,
                         "every verified FA receive channel resolves exactly");
            tests.expect(resolved.verified,
                         "valid hardware receive channel remains verified");
        }

        for (const auto invalidChannel : { -1, 16, 127 }) {
            const auto resolved = resolveReceiveChannel(zone, invalidChannel, true);
            tests.expect(resolved.channelOneBased == zone + 1,
                         "invalid hardware receive channel safely falls back by Zone");
            tests.expect(!resolved.verified,
                         "invalid hardware receive channel is not reported as verified");
        }
    }

    tests.expect(resolveReceiveChannel(-1, 0, false).channelOneBased == 1,
                 "negative Zone index has a Channel 1 fallback");
    tests.expect(resolveReceiveChannel(16, 0, false).channelOneBased == 16,
                 "Zone index above range has a Channel 16 fallback");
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

    // Roland does not publish the FANTOM-0 Identity Reply, so the parser keeps
    // the family, member and version bytes verbatim and asserts nothing about
    // them. Any Roland reply round-trips.
    const Bytes rolandIdentity {
        0xF0, 0x7E, 0x10, 0x06, 0x02, 0x41,
        0x5B, 0x02, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0xF7
    };
    tests.expect(
        buildIdentityReply(0x10, { 0x5B, 0x02 }, { 0x00, 0x00 }, { 0x01, 0x00, 0x00, 0x00 })
            == rolandIdentity,
        "Roland Identity Reply is encoded");

    const auto parsedReply = parse(rolandIdentity);
    tests.expect(static_cast<bool>(parsedReply), "Roland Identity Reply parses");
    const auto* reply = parsedReply.message
        ? std::get_if<IdentityReply>(&*parsedReply.message)
        : nullptr;
    tests.expect(reply != nullptr, "Identity Reply is classified correctly");
    if (reply != nullptr) {
        tests.expect(reply->deviceId == 0x10, "Identity Reply device ID is decoded");
        tests.expect(reply->familyCode == std::array<Byte, 2> { 0x5B, 0x02 },
                     "Identity Reply family code is decoded verbatim");
        tests.expect(reply->familyNumber == std::array<Byte, 2> { 0x00, 0x00 },
                     "Identity Reply family number is decoded verbatim");
        tests.expect(reply->softwareRevision == std::array<Byte, 4> { 0x01, 0x00, 0x00, 0x00 },
                     "Identity Reply software revision is decoded verbatim");
    }

    // An undocumented family must not be rejected: the editor confirms the
    // instrument with a Temporary Scene read instead.
    const Bytes unknownFamily {
        0xF0, 0x7E, 0x11, 0x06, 0x02, 0x41,
        0x7A, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0xF7
    };
    tests.expect(static_cast<bool>(parse(unknownFamily)),
                 "Identity Reply with an undocumented family still parses");

    const Bytes nonRoland {
        0xF0, 0x7E, 0x10, 0x06, 0x02, 0x43,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xF7
    };
    tests.expect(parse(nonRoland).error == ParseError::UnsupportedManufacturer,
                 "Identity Reply from another manufacturer is rejected");
}

void testStrictParserFailures(TestRunner& tests)
{
    const Bytes valid {
        0xF0, 0x41, 0x10, 0x00, 0x00, 0x00, 0x5B, 0x12,
        0x02, 0x00, 0x03, 0x01, 0x02, 0x78, 0xF7
    };

    auto badChecksum = valid;
    badChecksum[13] = 0x77;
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
    highBitData[12] = 0x82;
    tests.expect(parse(highBitData).error == ParseError::HighBitSet,
                 "parser rejects a high-bit SysEx data byte");

    auto truncated = valid;
    truncated.pop_back();
    tests.expect(parse(truncated).error == ParseError::Truncated,
                 "parser reports a truncated DT1 frame");

    const Bytes truncatedIdentity { 0xF0, 0x7E, 0x10, 0x06, 0x02, 0x41, 0x5B, 0xF7 };
    tests.expect(parse(truncatedIdentity).error == ParseError::Truncated,
                 "parser reports a truncated Identity Reply");

    auto wrongModel = valid;
    wrongModel[6] = 0x77;
    tests.expect(parse(wrongModel).error == ParseError::InvalidModelId,
                 "parser rejects a different Roland model ID");

    const Bytes zeroSizeRq1 {
        0xF0, 0x41, 0x10, 0x00, 0x00, 0x00, 0x5B, 0x11,
        0x02, 0x00, 0x10, 0x00, 0x00, 0x00, 0x00, 0x00, 0x6E, 0xF7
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
    testOfficialSceneLevelFrame(tests);
    testZone1Rq1Frame(tests);
    testEnvelopeOffsetAddressesAndFrames(tests);
    testToneSelectionAddressAndFrame(tests);
    testGeneratedParameterTable(tests);
    testSceneBlocks(tests);
    testFactoryToneCatalog(tests);
    testBase128AddressRollover(tests);
    testMidiChannelStatusRouting(tests);
    testZoneReceiveChannelResolution(tests);
    testIdentityMessages(tests);
    testStrictParserFailures(tests);
    return tests.finish();
}
