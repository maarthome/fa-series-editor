#include "PluginProcessor.h"

#include "Core/FantomAddresses.h"
#include "Core/FantomEngines.h"
#include "Core/FantomSceneBlocks.h"
#include "Core/FantomMidiRouting.h"
#include "Core/RolandFantomProtocol.h"
#include "Midi/FantomMidiTransport.h"
#include "PluginEditor.h"

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_core/juce_core.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <iterator>
#include <mutex>
#include <optional>

namespace {

using fantom0::protocol::Address;
using fantom0::protocol::Byte;
using fantom0::protocol::Bytes;
using fantom0::protocol::Dt1Message;
using fantom0::protocol::IdentityReply;

constexpr auto kStateTreeType = "Fantom0EditorState";
constexpr auto kSelectedZoneProperty = "selectedPart";
constexpr auto kInputIdentifierProperty = "midiInputIdentifier";
constexpr auto kOutputIdentifierProperty = "midiOutputIdentifier";
constexpr auto kValidZonesProperty = "validZonesMask";
constexpr auto kReverbValidProperty = "reverbValid";
constexpr auto kSnapshotModelProperty = "snapshotModel";
constexpr auto kSnapshotDeviceIdProperty = "snapshotDeviceId";
constexpr auto kSnapshotFirmwareProperty = "snapshotFirmware";
constexpr auto kZoneReceiveChannelsProperty = "zoneReceiveChannels";
constexpr auto kReceiveChannelsValidProperty = "receiveChannelsValidMask";
constexpr auto kZoneSwitchMaskProperty = "zoneSwitchMask";
constexpr auto kStateSchemaProperty = "stateSchemaVersion";
constexpr int kCurrentStateSchema = 3;
constexpr double kIdentityTimeoutMs = 2500.0;
// A Pull now reads every zone of the Scene, so the window has to cover
// about fifty request/reply round trips rather than three.
constexpr double kPullTimeoutMs = 12000.0;
constexpr double kPushTimeoutMs = 6000.0;

thread_local bool suppressParameterWritesOnThisThread = false;
std::mutex sharedHardwareOperationLock;
void* sharedHardwareOperationOwner = nullptr;
std::array<std::atomic<int>, 16> sharedZoneReceiveChannels {
    0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15
};
std::atomic<std::uint16_t> sharedReceiveChannelsValidMask { 0 };
std::atomic<int> sharedRoutingIdentitySignature { -1 };

void resetSharedRoutingKnowledge() noexcept
{
    sharedReceiveChannelsValidMask.store(0, std::memory_order_release);
    for (int zone = 0; zone < 16; ++zone)
        sharedZoneReceiveChannels[static_cast<std::size_t>(zone)].store(
            zone, std::memory_order_release);
}

// Roland publishes no Identity Reply for the FANTOM-06/07/08, so the reply is
// reported as raw bytes rather than being decoded into a model name. What
// actually proves the instrument is a FANTOM-0 is a successful Temporary Scene
// read using model ID 00 00 00 5BH, which Pull performs.
juce::String describeIdentity(const IdentityReply& identity)
{
    const auto hex = [](Byte value) {
        return juce::String::toHexString(static_cast<int>(value)).paddedLeft('0', 2).toUpperCase();
    };

    return hex(identity.familyCode[0]) + hex(identity.familyCode[1])
        + hex(identity.familyNumber[0]) + hex(identity.familyNumber[1])
        + " v" + juce::String(static_cast<int>(identity.softwareRevision[0])) + "."
        + juce::String(static_cast<int>(identity.softwareRevision[1]));
}

// Snapshot provenance key. The FANTOM-0 Identity Reply is undocumented, so the
// family and member bytes stand in for the FA build's decoded model number: any
// change in them still means the snapshot came from a different instrument.
int identityFamilySignature(const IdentityReply& identity)
{
    return (static_cast<int>(identity.familyCode[0]) << 24)
        | (static_cast<int>(identity.familyCode[1]) << 16)
        | (static_cast<int>(identity.familyNumber[0]) << 8)
        | static_cast<int>(identity.familyNumber[1]);
}

juce::String zoneSuffix(Fantom0EditorAudioProcessor::ZoneParameter parameter)
{
    switch (parameter) {
    case Fantom0EditorAudioProcessor::ZoneParameter::toneBankMsb: return "toneBankMsb";
    case Fantom0EditorAudioProcessor::ZoneParameter::toneBankLsb: return "toneBankLsb";
    case Fantom0EditorAudioProcessor::ZoneParameter::toneProgram: return "toneProgram";
    case Fantom0EditorAudioProcessor::ZoneParameter::level: return "level";
    case Fantom0EditorAudioProcessor::ZoneParameter::pan: return "pan";
    case Fantom0EditorAudioProcessor::ZoneParameter::cutoff: return "cutoff";
    case Fantom0EditorAudioProcessor::ZoneParameter::resonance: return "resonance";
    case Fantom0EditorAudioProcessor::ZoneParameter::attack: return "attack";
    case Fantom0EditorAudioProcessor::ZoneParameter::decay: return "decay";
    case Fantom0EditorAudioProcessor::ZoneParameter::release: return "release";
    case Fantom0EditorAudioProcessor::ZoneParameter::mute: return "mute";
    case Fantom0EditorAudioProcessor::ZoneParameter::reverbSend: return "reverbSend";
    case Fantom0EditorAudioProcessor::ZoneParameter::chorusSend: return "chorusSend";
    }

    return "unknown";
}

Address offsetFor(Fantom0EditorAudioProcessor::ZoneParameter parameter)
{
    using namespace fantom0::addresses;
    switch (parameter) {
    case Fantom0EditorAudioProcessor::ZoneParameter::toneBankMsb: return kZoneToneBankMsbOffset;
    case Fantom0EditorAudioProcessor::ZoneParameter::toneBankLsb: return kZoneToneBankLsbOffset;
    case Fantom0EditorAudioProcessor::ZoneParameter::toneProgram: return kZoneToneProgramOffset;
    case Fantom0EditorAudioProcessor::ZoneParameter::level: return kZoneLevelOffset;
    case Fantom0EditorAudioProcessor::ZoneParameter::pan: return kZonePanOffset;
    case Fantom0EditorAudioProcessor::ZoneParameter::cutoff: return kZoneCutoffOffset;
    case Fantom0EditorAudioProcessor::ZoneParameter::resonance: return kZoneResonanceOffset;
    case Fantom0EditorAudioProcessor::ZoneParameter::attack: return kZoneAttackOffset;
    case Fantom0EditorAudioProcessor::ZoneParameter::decay: return kZoneDecayOffset;
    case Fantom0EditorAudioProcessor::ZoneParameter::release: return kZoneReleaseOffset;
    case Fantom0EditorAudioProcessor::ZoneParameter::mute: return kZoneMuteOffset;
    case Fantom0EditorAudioProcessor::ZoneParameter::reverbSend: return kZoneReverbSendOffset;
    case Fantom0EditorAudioProcessor::ZoneParameter::chorusSend: return kZoneChorusSendOffset;
    }

    return {};
}

std::array<Fantom0EditorAudioProcessor::ZoneParameter, 13> allZoneParameters()
{
    using P = Fantom0EditorAudioProcessor::ZoneParameter;
    return { P::toneBankMsb, P::toneBankLsb, P::toneProgram,
             P::level, P::pan, P::cutoff, P::resonance,
             P::attack, P::decay, P::release, P::mute,
             P::reverbSend, P::chorusSend };
}

juce::MidiMessage makeMidiMessage(const Bytes& bytes)
{
    return { bytes.data(), static_cast<int>(bytes.size()), 0.0 };
}

} // namespace

class Fantom0EditorAudioProcessor::Impl final : private fantom0::FantomMidiTransport::Listener {
public:
    enum class Encoding {
        direct,
        signedOffset64,
        boolean
    };

    struct Binding final {
        juce::String parameterId;
        Address address;
        Encoding encoding { Encoding::direct };
        int zoneIndex { -1 };
    };

    struct ExpectedValue final {
        Address address;
        Byte value {};
    };

    // Raw bytes of each Scene block, exactly as the instrument returned them.
    // The generated parameter table indexes into these, so a page can show any
    // of the 303 Scene parameters without the processor knowing what they are.
    struct BlockCache final {
        Bytes data;
        bool valid {};
    };

    Impl(Fantom0EditorAudioProcessor& ownerIn,
         juce::AudioProcessorValueTreeState& stateIn)
        : owner(ownerIn), state(stateIn)
    {
        bindings.reserve(16 * allZoneParameters().size() + 2);
        for (int zone = 0; zone < 16; ++zone) {
            for (const auto parameter : allZoneParameters()) {
                auto encoding = Encoding::direct;
                if (parameter == ZoneParameter::cutoff || parameter == ZoneParameter::resonance
                    || parameter == ZoneParameter::attack || parameter == ZoneParameter::decay
                    || parameter == ZoneParameter::release)
                    encoding = Encoding::signedOffset64;
                else if (parameter == ZoneParameter::mute)
                    encoding = Encoding::boolean;

                bindings.push_back({
                    zoneParameterId(zone, parameter),
                    fantom0::addresses::sceneZoneParameter(
                        static_cast<std::size_t>(zone), offsetFor(parameter)),
                    encoding,
                    zone
                });
            }
        }

        bindings.push_back({ reverbSwitchParameterId(),
                             fantom0::addresses::kReverbSwitch,
                             Encoding::boolean,
                             -1 });
        bindings.push_back({ reverbTypeParameterId(),
                             fantom0::addresses::kReverbType,
                             Encoding::direct,
                             -1 });

        transport.addListener(this);
        transport.refreshDevices();

        panicMessages.ensureSize(512);
        for (int channel = 1; channel <= 16; ++channel) {
            panicMessages.addEvent(juce::MidiMessage::controllerEvent(channel, 120, 0), 0);
            panicMessages.addEvent(juce::MidiMessage::controllerEvent(channel, 123, 0), 0);
            zoneReceiveChannels[static_cast<std::size_t>(channel - 1)] = channel - 1;
            auto& routePanic = routePanicMessages[static_cast<std::size_t>(channel - 1)];
            routePanic.ensureSize(64);
            routePanic.addEvent(juce::MidiMessage::controllerEvent(channel, 120, 0), 0);
            routePanic.addEvent(juce::MidiMessage::controllerEvent(channel, 123, 0), 0);
        }
    }

    ~Impl() override
    {
        releaseSharedHardwareOperation();
        transport.removeListener(this);
        transport.disconnect();
    }

    std::vector<juce::String> parameterIds() const
    {
        std::vector<juce::String> result;
        result.reserve(bindings.size());
        for (const auto& binding : bindings)
            result.push_back(binding.parameterId);
        return result;
    }

    void markParameterDirty(const juce::String& parameterId, float newValue)
    {
        if (suppressParameterWritesOnThisThread)
            return;

        for (std::size_t index = 0; index < bindings.size(); ++index) {
            if (bindings[index].parameterId != parameterId)
                continue;

            const auto word = index / 64;
            const auto bit = std::uint64_t { 1 } << (index % 64);
            jassert(word < dirtyWords.size());
            if (word >= dirtyWords.size())
                return;
            dirtyDesiredValues[index].store(newValue, std::memory_order_relaxed);
            dirtyWords[word].fetch_or(bit, std::memory_order_release);
            return;
        }
    }

    void flushDirtyParameters()
    {
        const juce::ScopedLock metadataGuard(metadataLock);
        // A Push/Pull/tone transaction owns the SysEx ordering. Preserve any
        // pending automation so it can be sent after that transaction ends.
        if (operationInProgress() || sharedHardwareOperationOwnedByAnother())
            return;

        std::array<std::uint64_t, kDirtyWordCount> pending {};
        for (std::size_t word = 0; word < dirtyWords.size(); ++word)
            pending[word] = dirtyWords[word].exchange(0, std::memory_order_acq_rel);

        std::array<float, kDirtySlotCount> pendingValues {};
        for (std::size_t index = 0; index < bindings.size(); ++index) {
            const auto word = index / 64;
            const auto bit = std::uint64_t { 1 } << (index % 64);
            if ((pending[word] & bit) == 0)
                continue;
            pendingValues[index] = dirtyDesiredValues[index].load(std::memory_order_acquire);
            restorePendingValue(bindings[index], pendingValues[index]);
        }

        const auto* liveWrite = state.getRawParameterValue(liveWriteParameterId());
        if (liveWrite == nullptr || liveWrite->load(std::memory_order_relaxed) < 0.5f
            || !transport.isConnected() || !currentIdentity.has_value())
            return;

        const auto hasPendingWrites = std::any_of(
            pending.begin(), pending.end(), [](auto word) { return word != 0; });
        if (!hasPendingWrites)
            return;

        // Acquire the same process-wide ordering lease used by Pull/Push/tone
        // changes. The earlier observation alone is not sufficient: another
        // instance could start a transaction between that check and this send.
        if (!acquireSharedHardwareOperation("Live Write")) {
            for (std::size_t word = 0; word < dirtyWords.size(); ++word)
                dirtyWords[word].fetch_or(pending[word], std::memory_order_release);
            return;
        }

        int sent = 0;
        for (std::size_t index = 0; index < bindings.size(); ++index) {
            const auto word = index / 64;
            const auto bit = std::uint64_t { 1 } << (index % 64);
            if ((pending[word] & bit) == 0)
                continue;

            if (!canLiveWrite(bindings[index]))
                continue;

            if (sent >= 1 || !sendBinding(bindings[index], pendingValues[index])) {
                dirtyWords[word].fetch_or(bit, std::memory_order_release);
                continue;
            }
            ++sent;
        }
        releaseSharedHardwareOperation();
    }

    void tick()
    {
        flushDirtyParameters();
        const juce::ScopedLock metadataGuard(metadataLock);
        const auto now = juce::Time::getMillisecondCounterHiRes();

        if (identityInProgress && now >= identityDeadlineMs) {
            identityInProgress = false;
            releaseSharedHardwareOperation();
            setError("Identity timed out. The FANTOM-0 may not answer an Identity "
                     "Request at all - check SYSTEM:MIDI Receive Exclusive is ON and "
                     "that this is not the DAW CTRL port, then just press Pull");
        }
        if (pullInProgress && now >= pullDeadlineMs) {
            pullInProgress = false;
            pullPart = -1;
            releaseSharedHardwareOperation();
            setError("Pull timed out. Check Receive Exclusive = ON and the non-CTRL MIDI ports");
        }
        if (pushInProgress && now >= pushDeadlineMs) {
            cancelPush("Push read-back timed out; hardware may have been changed partially");
        }
    }

    void processMidi(juce::MidiBuffer& midi)
    {
        const auto targetPart = midiTargetPart.load(std::memory_order_acquire);
        const auto targetChannel = receiveChannelForPart(targetPart);
        auto hasChannelVoice = false;
        for (const auto metadata : midi) {
            if (metadata.numBytes > 0
                && fantom0::routing::isChannelVoiceStatus(metadata.data[0])) {
                hasChannelVoice = true;
                break;
            }
        }

        if (transport.isConnected()) {
            const auto previousChannel = lastRoutedChannel.load(std::memory_order_acquire);
            if (previousChannel != 0 && previousChannel != targetChannel) {
                transport.enqueueHostMidi(
                    routePanicMessages[static_cast<std::size_t>(previousChannel - 1)],
                    previousChannel);
                lastRoutedChannel.store(targetChannel, std::memory_order_release);
            } else if (previousChannel == 0 && hasChannelVoice) {
                // Do not arm route panic merely because an idle plug-in was
                // instantiated on Zone 1. It may share Channel 1 with another
                // track until this instance actually sends Channel Voice MIDI.
                lastRoutedChannel.store(targetChannel, std::memory_order_release);
            }
        }
        transport.enqueueHostMidi(midi, targetChannel);
        if (panicRequested.exchange(false, std::memory_order_acq_rel))
            transport.enqueueHostMidi(panicMessages);
        midi.clear();
        // JUCE's VST3 wrapper reserves 2048 bytes for this buffer before
        // processing. 128 short events need at most 1152 bytes including
        // MidiBuffer metadata, so this append does not grow that storage.
        transport.drainHardwareMidi(midi, 128);
    }

    static fantom0::routing::ReceiveChannelResolution receiveChannelResolutionForPart(
        int zoneIndex) noexcept
    {
        const auto zone = juce::jlimit(0, 15, zoneIndex);
        const auto validMask = sharedReceiveChannelsValidMask.load(std::memory_order_acquire);
        const auto verified = (validMask & (std::uint16_t { 1 } << zone)) != 0;
        const auto reportedChannel = sharedZoneReceiveChannels[static_cast<std::size_t>(zone)].load(
            std::memory_order_acquire);
        return fantom0::routing::resolveReceiveChannel(zone, reportedChannel, verified);
    }

    static int receiveChannelForPart(int zoneIndex) noexcept
    {
        return receiveChannelResolutionForPart(zoneIndex).channelOneBased;
    }

    void refreshDevices() { transport.refreshDevices(); }

    std::vector<juce::MidiDeviceInfo> inputs() const
    {
        const auto devices = transport.getDevices();
        return { devices.inputs.begin(), devices.inputs.end() };
    }

    std::vector<juce::MidiDeviceInfo> outputs() const
    {
        const auto devices = transport.getDevices();
        return { devices.outputs.begin(), devices.outputs.end() };
    }

    bool connect(const juce::String& inputIdentifier, const juce::String& outputIdentifier)
    {
        const juce::ScopedLock metadataGuard(metadataLock);
        desiredInput = inputIdentifier;
        desiredOutput = outputIdentifier;
        currentIdentity.reset();
        identityInProgress = false;
        pullInProgress = false;
        cancelPush({});
        const auto previousTransportStatus = transport.getStatus();
        const auto wasPhysicalOwner = transport.isBidirectionalOwner();
        const auto ok = transport.connect(inputIdentifier, outputIdentifier);
        const auto endpointsChanged = previousTransportStatus.inputIdentifier != inputIdentifier
            || previousTransportStatus.outputIdentifier != outputIdentifier;
        if (ok && transport.isBidirectionalOwner()
            && (!wasPhysicalOwner || endpointsChanged)) {
            resetSharedRoutingKnowledge();
            sharedRoutingIdentitySignature.store(-1, std::memory_order_release);
        }
        if (ok)
            lastRoutedChannel.store(0, std::memory_order_release);
        addLog(ok ? "MIDI ports opened; no data sent" : "MIDI connection failed: " + transport.getStatus().message);
        notifyStatus();
        return ok;
    }

    void disconnect()
    {
        const juce::ScopedLock metadataGuard(metadataLock);
        transport.disconnect();
        lastRoutedChannel.store(0, std::memory_order_release);
        currentIdentity.reset();
        identityInProgress = false;
        pullInProgress = false;
        cancelPush({});
        addLog("MIDI disconnected");
        notifyStatus();
    }

    void identify()
    {
        const juce::ScopedLock metadataGuard(metadataLock);
        if (!transport.isConnected()) {
            setError("Connect MIDI In and Out first");
            return;
        }

        if (operationInProgress())
            return;

        if (!acquireSharedHardwareOperation("Identify"))
            return;

        if (!sendFrame(fantom0::protocol::buildIdentityRequest())) {
            releaseSharedHardwareOperation();
            return;
        }
        identityInProgress = true;
        identityDeadlineMs = juce::Time::getMillisecondCounterHiRes() + kIdentityTimeoutMs;
        lastError.clear();
        addLog("Identity Request sent");
        notifyStatus();
    }

    // Pull can run before any Identity Reply has arrived, so requests must not
    // dereference currentIdentity. Roland's factory default device ID is 17
    // (0x10), which is what the editor addresses until hardware tells it more.
    [[nodiscard]] Byte requestDeviceId() const noexcept
    {
        return currentIdentity ? currentIdentity->deviceId
                               : fantom0::protocol::kDefaultDeviceId;
    }

    void pullSelectedPart()
    {
        const juce::ScopedLock metadataGuard(metadataLock);
        if (!requireConnected("Pull from FANTOM"))
            return;
        if (operationInProgress())
            return;

        if (!acquireSharedHardwareOperation("Pull from FANTOM"))
            return;

        const auto zone = selectedPart;
        // Pull means "hardware wins" for edits that were still pending before
        // the button was pressed. Automation arriving after this point is
        // latched separately and restored after the transaction.
        clearDirty();
        validZonesMask &= static_cast<std::uint16_t>(~(std::uint16_t { 1 } << zone));
        reverbValid = false;
        std::vector<juce::MidiMessage> requests;
        requests.push_back(makeMidiMessage(fantom0::protocol::buildRq1(
            requestDeviceId(),
            fantom0::addresses::kSceneCommon,
            fantom0::addresses::kSceneNameSize)));
        requests.push_back(makeMidiMessage(fantom0::protocol::buildRq1(
            requestDeviceId(),
            fantom0::addresses::sceneZone(static_cast<std::size_t>(zone)),
            fantom0::addresses::kSceneZoneSize)));
        requests.push_back(makeMidiMessage(fantom0::protocol::buildRq1(
            requestDeviceId(),
            fantom0::addresses::kSceneReverb,
            fantom0::addresses::kSceneReverbSize)));

        // The deeper pages read from these. They do not gate Pull completion,
        // which still keys off the Zone block exactly as before.
        //
        // The zone grid shows all sixteen zones at once, so a Pull that read
        // only the selected zone would leave fifteen rows blank. Every
        // zone-scoped block is read for every zone; it costs about 3 KB of
        // SysEx and makes the grid show the whole Scene.
        {
            using namespace fantom0::blocks;
            const std::array<BlockId, 3> perZone {
                BlockId::zone, BlockId::zoneEq, BlockId::zoneControl
            };
            for (const auto id : perZone) {
                const auto info = blockInfo(id);
                const auto size = fantom0::protocol::Address::fromValue(info.blockSize);
                for (int index = 0; index < 16; ++index) {
                    // The selected zone's Zone block is already requested above.
                    if (id == BlockId::zone && index == zone)
                        continue;
                    requests.push_back(makeMidiMessage(fantom0::protocol::buildRq1(
                        requestDeviceId(),
                        blockAddress(id, static_cast<std::size_t>(index)),
                        size)));
                }
            }

            const std::array<BlockId, 2> sceneWide { BlockId::sceneCommon, BlockId::chorus };
            for (const auto id : sceneWide) {
                const auto info = blockInfo(id);
                requests.push_back(makeMidiMessage(fantom0::protocol::buildRq1(
                    requestDeviceId(),
                    blockAddress(id),
                    fantom0::protocol::Address::fromValue(info.blockSize))));
            }
        }
        if (!transport.enqueueSysExBatch(requests)) {
            releaseSharedHardwareOperation();
            setError("Could not queue Pull requests atomically");
            return;
        }

        pullInProgress = true;
        pullPart = zone;
        awaitingPullPart = true;
        awaitingPullReverb = true;
        pullDeadlineMs = juce::Time::getMillisecondCounterHiRes() + kPullTimeoutMs;
        lastError.clear();
        addLog("Pull requested for Zone " + juce::String(zone + 1) + " and Scene Reverb");
        notifyStatus();
    }

    void pushSelectedPart()
    {
        const juce::ScopedLock metadataGuard(metadataLock);
        if (!requireIdentified("Push to FANTOM"))
            return;
        if (!isSelectedZoneValid()) {
            setError("Selected Zone has no valid snapshot; use Pull from FANTOM first");
            return;
        }
        if (!snapshotMatchesCurrentDevice()) {
            setError("Snapshot belongs to another or unknown device");
            return;
        }

        if (operationInProgress())
            return;

        if (!acquireSharedHardwareOperation("Push to FANTOM"))
            return;

        const auto transactionPart = selectedPart;
        std::vector<juce::MidiMessage> batch;
        std::vector<ExpectedValue> expected;
        for (const auto& binding : bindings) {
            if (binding.zoneIndex != transactionPart
                && !(binding.zoneIndex < 0 && reverbValid))
                continue;

            const auto value = encodedValue(binding);
            expected.push_back({ binding.address, value });
            const std::array<Byte, 1> data { value };
            batch.push_back(makeMidiMessage(fantom0::protocol::buildDt1(
                currentIdentity->deviceId, binding.address, data)));
        }

        batch.push_back(makeMidiMessage(fantom0::protocol::buildRq1(
            currentIdentity->deviceId,
            fantom0::addresses::sceneZone(static_cast<std::size_t>(transactionPart)),
            fantom0::addresses::kSceneZoneSize)));
        if (reverbValid) {
            batch.push_back(makeMidiMessage(fantom0::protocol::buildRq1(
                currentIdentity->deviceId,
                fantom0::addresses::kSceneReverb,
                fantom0::addresses::kSceneReverbSize)));
        }

        if (!transport.enqueueSysExBatch(batch)) {
            releaseSharedHardwareOperation();
            setError("Push was not queued; no partial batch was appended");
            return;
        }

        pushInProgress = true;
        pushPart = transactionPart;
        expectedPushValues = std::move(expected);
        awaitingPushZoneReadback = true;
        awaitingPushReverbReadback = reverbValid;
        pushDeadlineMs = juce::Time::getMillisecondCounterHiRes() + kPushTimeoutMs;
        pushSuccessLog = "Push verified by read-back";
        lastError.clear();

        addLog("Push queued atomically for Zone " + juce::String(transactionPart + 1)
               + "; read-back verification requested");
        notifyStatus();
    }

    bool selectTone(int msb, int lsb, int rawProgram)
    {
        const juce::ScopedLock metadataGuard(metadataLock);
        if (!requireIdentified("Select Tone"))
            return false;
        if (!juce::isPositiveAndBelow(msb, 128)
            || !juce::isPositiveAndBelow(lsb, 128)
            || !juce::isPositiveAndBelow(rawProgram, 128)) {
            setError("Select Tone: MSB, LSB and Program must be in 0..127");
            return false;
        }
        if (!isSelectedZoneValid()) {
            setError("Select Tone: Pull the selected Zone from FANTOM first");
            return false;
        }
        if (!snapshotMatchesCurrentDevice()) {
            setError("Select Tone: snapshot belongs to another or unknown device");
            return false;
        }
        if (operationInProgress())
            return false;

        if (!acquireSharedHardwareOperation("Select Tone"))
            return false;

        const auto zone = selectedPart;
        const auto address = fantom0::addresses::sceneZoneParameter(
            static_cast<std::size_t>(zone), fantom0::addresses::kZoneToneBankMsbOffset);
        const std::array<Byte, 3> toneData {
            static_cast<Byte>(msb), static_cast<Byte>(lsb), static_cast<Byte>(rawProgram)
        };
        std::vector<juce::MidiMessage> batch;
        batch.push_back(makeMidiMessage(fantom0::protocol::buildDt1(
            currentIdentity->deviceId, address, toneData)));
        batch.push_back(makeMidiMessage(fantom0::protocol::buildRq1(
            currentIdentity->deviceId,
            fantom0::addresses::sceneZone(static_cast<std::size_t>(zone)),
            fantom0::addresses::kSceneZoneSize)));
        if (!transport.enqueueSysExBatch(batch)) {
            releaseSharedHardwareOperation();
            setError("Tone change was not queued; hardware was not modified");
            return false;
        }

        suppressParameterWritesOnThisThread = true;
        const std::array<std::pair<ZoneParameter, int>, 3> values {{
            { ZoneParameter::toneBankMsb, msb },
            { ZoneParameter::toneBankLsb, lsb },
            { ZoneParameter::toneProgram, rawProgram }
        }};
        for (const auto& [parameter, value] : values) {
            if (auto* ranged = state.getParameter(zoneParameterId(zone, parameter)))
                ranged->setValueNotifyingHost(ranged->convertTo0to1(static_cast<float>(value)));
        }
        suppressParameterWritesOnThisThread = false;

        pushInProgress = true;
        pushPart = zone;
        expectedPushValues = {
            { address, static_cast<Byte>(msb) },
            { address.advancedBy(1), static_cast<Byte>(lsb) },
            { address.advancedBy(2), static_cast<Byte>(rawProgram) }
        };
        awaitingPushZoneReadback = true;
        awaitingPushReverbReadback = false;
        pushDeadlineMs = juce::Time::getMillisecondCounterHiRes() + kPushTimeoutMs;
        pushSuccessLog = "Tone change verified by read-back for Zone " + juce::String(zone + 1);
        lastError.clear();
        addLog("Tone change queued atomically for Zone " + juce::String(zone + 1)
               + " (MSB " + juce::String(msb) + ", LSB " + juce::String(lsb)
               + ", PC " + juce::String(rawProgram + 1) + ")");
        notifyStatus();
        return true;
    }

    Fantom0EditorAudioProcessor::ToneSelection selectedTone() const
    {
        const juce::ScopedLock metadataGuard(metadataLock);
        Fantom0EditorAudioProcessor::ToneSelection result;
        const auto read = [this](int zone, ZoneParameter parameter) {
            const auto* value = state.getRawParameterValue(zoneParameterId(zone, parameter));
            return value == nullptr ? 0
                : juce::jlimit(0, 127, static_cast<int>(std::lround(
                    value->load(std::memory_order_relaxed))));
        };
        result.msb = read(selectedPart, ZoneParameter::toneBankMsb);
        result.lsb = read(selectedPart, ZoneParameter::toneBankLsb);
        result.program = read(selectedPart, ZoneParameter::toneProgram);
        return result;
    }

    void sendPanic()
    {
        const juce::ScopedLock metadataGuard(metadataLock);
        panicRequested.store(true, std::memory_order_release);
        addLog("Panic armed: All Sound Off / All Notes Off will be sent by the audio thread");
    }

    UiStatus makeUiStatus() const
    {
        const juce::ScopedLock metadataGuard(metadataLock);
        const auto transportStatus = transport.getStatus();
        UiStatus result;
        result.connected = transport.isConnected();
        result.identified = currentIdentity.has_value();
        result.selectedZoneValid = isSelectedZoneValid();
        result.reverbValid = reverbValid;
        result.snapshotMatchesDevice = snapshotMatchesCurrentDevice();
        result.pushInProgress = pushInProgress;
        result.identifying = identityInProgress;
        result.pulling = pullInProgress;
        if (const auto* liveWrite = state.getRawParameterValue(liveWriteParameterId()))
            result.liveWriteEnabled = liveWrite->load(std::memory_order_relaxed) >= 0.5f;
        result.selectedZoneIndex = selectedPart;
        const auto receiveChannel = receiveChannelResolutionForPart(selectedPart);
        result.selectedZoneReceiveChannel = receiveChannel.channelOneBased;
        result.receiveChannelVerified = receiveChannel.verified;
        result.selectedZoneSwitchOn = (zoneSwitchMask
            & (std::uint16_t { 1 } << selectedPart)) != 0;
        result.validZonesMask = validZonesMask;
        result.connectionText = transportStatus.message.isNotEmpty()
            ? transportStatus.message
            : (result.connected ? "Connected" : "Disconnected");
        result.sceneName = sceneName;
        if (!currentIdentity)
            result.deviceText = "No FANTOM detected";
        else if (identityFromSceneRead)
            result.deviceText = "Scene read / Dev "
                + juce::String(static_cast<int>(currentIdentity->deviceId) + 1);
        else
            result.deviceText = describeIdentity(*currentIdentity)
                + " / Dev " + juce::String(static_cast<int>(currentIdentity->deviceId) + 1);

        if (identityInProgress)
            result.snapshotText = "Waiting for Identity Reply...";
        else if (pullInProgress)
            result.snapshotText = "Pulling Zone " + juce::String(pullPart + 1) + "...";
        else if (!result.selectedZoneValid)
            result.snapshotText = "Zone " + juce::String(selectedPart + 1) + ": not pulled";
        else if (!result.snapshotMatchesDevice)
            result.snapshotText = "Snapshot/device mismatch";
        else if (pushInProgress)
            result.snapshotText = "Push queued; waiting for read-back";
        else
            result.snapshotText = "Zone " + juce::String(selectedPart + 1)
                + (reverbValid ? " + Reverb: snapshot valid" : ": snapshot valid");

        result.lastError = lastError;
        return result;
    }

    void setSelectedPart(int zone)
    {
        const juce::ScopedLock metadataGuard(metadataLock);
        if (operationInProgress())
            return;
        const auto nextPart = juce::jlimit(0, 15, zone);
        midiTargetPart.store(nextPart, std::memory_order_release);
        selectedPart = nextPart;
        retargetToneCache(nextPart);
        notifyStatus();
    }

    int getSelectedPart() const noexcept
    {
        const juce::ScopedLock metadataGuard(metadataLock);
        return selectedPart;
    }

    juce::String logText() const
    {
        const juce::ScopedLock metadataGuard(metadataLock);
        return logLines.joinIntoString("\n");
    }

    juce::String getDesiredInput() const
    {
        const juce::ScopedLock metadataGuard(metadataLock);
        return desiredInput;
    }

    juce::String getDesiredOutput() const
    {
        const juce::ScopedLock metadataGuard(metadataLock);
        return desiredOutput;
    }

    void addListener(Fantom0EditorAudioProcessor::Listener* listener) { listeners.add(listener); }
    void removeListener(Fantom0EditorAudioProcessor::Listener* listener) { listeners.remove(listener); }

    void saveMetadataTo(juce::ValueTree& tree) const
    {
        const juce::ScopedLock metadataGuard(metadataLock);
        juce::String receiveChannels;
        for (std::size_t index = 0; index < zoneReceiveChannels.size(); ++index) {
            if (index != 0)
                receiveChannels << ',';
            receiveChannels << zoneReceiveChannels[index];
        }
        tree.setProperty(kSelectedZoneProperty, selectedPart, nullptr);
        tree.setProperty(kInputIdentifierProperty, desiredInput, nullptr);
        tree.setProperty(kOutputIdentifierProperty, desiredOutput, nullptr);
        tree.setProperty(kValidZonesProperty, static_cast<int>(validZonesMask), nullptr);
        tree.setProperty(kReverbValidProperty, reverbValid, nullptr);
        tree.setProperty(kSnapshotModelProperty, snapshotModel, nullptr);
        tree.setProperty(kSnapshotDeviceIdProperty, snapshotDeviceId, nullptr);
        tree.setProperty(kSnapshotFirmwareProperty, snapshotFirmware, nullptr);
        tree.setProperty(kZoneReceiveChannelsProperty, receiveChannels, nullptr);
        tree.setProperty(kReceiveChannelsValidProperty,
                         static_cast<int>(receiveChannelsValidMask), nullptr);
        tree.setProperty(kZoneSwitchMaskProperty, static_cast<int>(zoneSwitchMask), nullptr);
        tree.setProperty(kStateSchemaProperty, kCurrentStateSchema, nullptr);
    }

    void loadMetadataFrom(const juce::ValueTree& tree)
    {
        const juce::ScopedLock metadataGuard(metadataLock);
        selectedPart = juce::jlimit(0, 15, static_cast<int>(tree.getProperty(kSelectedZoneProperty, 0)));
        midiTargetPart.store(selectedPart, std::memory_order_release);
        desiredInput = tree.getProperty(kInputIdentifierProperty).toString();
        desiredOutput = tree.getProperty(kOutputIdentifierProperty).toString();
        const auto schema = static_cast<int>(tree.getProperty(kStateSchemaProperty, 0));
        const auto schemaMatches = schema == kCurrentStateSchema;
        if (schemaMatches) {
            validZonesMask = static_cast<std::uint16_t>(
                static_cast<int>(tree.getProperty(kValidZonesProperty, 0)));
            reverbValid = static_cast<bool>(tree.getProperty(kReverbValidProperty, false));
            snapshotModel = static_cast<int>(tree.getProperty(kSnapshotModelProperty, -1));
            snapshotDeviceId = static_cast<int>(tree.getProperty(kSnapshotDeviceIdProperty, -1));
            snapshotFirmware = static_cast<int>(tree.getProperty(kSnapshotFirmwareProperty, -1));
            receiveChannelsValidMask = static_cast<std::uint16_t>(
                static_cast<int>(tree.getProperty(kReceiveChannelsValidProperty, 0)));
            zoneSwitchMask = static_cast<std::uint16_t>(
                static_cast<int>(tree.getProperty(kZoneSwitchMaskProperty, 0xFFFF)));
            const auto tokens = juce::StringArray::fromTokens(
                tree.getProperty(kZoneReceiveChannelsProperty).toString(), ",", "");
            for (int index = 0; index < 16; ++index) {
                const auto channel = index < tokens.size()
                    ? juce::jlimit(0, 15, tokens[index].getIntValue()) : index;
                zoneReceiveChannels[static_cast<std::size_t>(index)] = channel;
            }
        } else {
            // v0.1 snapshots do not contain Tone, Attack or Release. Keeping
            // their old validity bit would allow a later Push to write defaults
            // for those newly-added fields. Preserve UI/port choices, but force
            // a fresh hardware Pull before any write is permitted.
            validZonesMask = 0;
            reverbValid = false;
            snapshotModel = -1;
            snapshotDeviceId = -1;
            snapshotFirmware = -1;
            receiveChannelsValidMask = 0;
            zoneSwitchMask = 0xFFFF;
            for (int index = 0; index < 16; ++index)
                zoneReceiveChannels[static_cast<std::size_t>(index)] = index;
        }
        currentIdentity.reset();
        identityInProgress = false;
        pullInProgress = false;
        pullPart = -1;
        cancelPush({});
        clearDirty();
        if (juce::MessageManager::getInstance()->isThisTheMessageThread()) {
            addLog(schemaMatches
                ? "Project state loaded; hardware was not modified"
                : "Older project state loaded; snapshots invalidated, Pull from FANTOM is required");
            notifyStatus();
        }
    }

    juce::String desiredInput;
    juce::String desiredOutput;

private:
    void faMidiTransportStatusChanged(const fantom0::FantomMidiTransport::Status& status) override
    {
        const juce::ScopedLock metadataGuard(metadataLock);
        const auto sessionConnected = status.state == fantom0::FantomMidiTransport::ConnectionState::connected
            || status.state == fantom0::FantomMidiTransport::ConnectionState::sharedClientConnected;
        if (!sessionConnected) {
            lastRoutedChannel.store(0, std::memory_order_release);
            currentIdentity.reset();
            identityInProgress = false;
            pullInProgress = false;
            pullPart = -1;
            cancelPush({});
        }
        if (status.state == fantom0::FantomMidiTransport::ConnectionState::error
            || status.state == fantom0::FantomMidiTransport::ConnectionState::ownedByAnotherInstance)
            lastError = status.message;
        notifyStatus();
    }

    void faMidiTransportDevicesChanged(const fantom0::FantomMidiTransport::DeviceList&) override
    {
        notifyStatus();
    }

    void faMidiTransportSysExReceived(const juce::MidiMessage& message) override
    {
        const juce::ScopedLock metadataGuard(metadataLock);
        const auto* raw = message.getRawData();
        const auto size = static_cast<std::size_t>(message.getRawDataSize());
        const auto parsed = fantom0::protocol::parse({ raw, size });
        if (!parsed) {
            const auto error = fantom0::protocol::parseErrorMessage(parsed.error);
            setError("Invalid SysEx: " + juce::String::fromUTF8(error.data(), static_cast<int>(error.size())));
            return;
        }

        if (const auto* identity = std::get_if<IdentityReply>(&*parsed.message)) {
            const auto completedIdentityRequest = identityInProgress;
            const auto routingSignature = (static_cast<int>(identity->familyCode[0]) << 16)
                | (static_cast<int>(identity->deviceId) << 8)
                | static_cast<int>(identity->softwareRevision[0]);
            const auto previousSignature = sharedRoutingIdentitySignature.exchange(
                routingSignature, std::memory_order_acq_rel);
            if (previousSignature >= 0 && previousSignature != routingSignature) {
                resetSharedRoutingKnowledge();
            }
            currentIdentity = *identity;
            identityInProgress = false;
            if (completedIdentityRequest)
                releaseSharedHardwareOperation();
            lastError.clear();
            addLog(describeIdentity(*identity) + " answered (Device ID "
                   + juce::String(static_cast<int>(identity->deviceId) + 1)
                   + "). Pull to confirm it is a FANTOM-0.");
            notifyStatus();
            return;
        }

        if (const auto* dt1 = std::get_if<Dt1Message>(&*parsed.message)) {
            applyDt1(*dt1);
            return;
        }
    }

    void applyDt1(const Dt1Message& message)
    {
        if (currentIdentity && message.deviceId != currentIdentity->deviceId
            && message.deviceId != fantom0::protocol::kBroadcastDeviceId) {
            setError("Ignored DT1 from another Device ID");
            return;
        }

        if (!message.data.empty()
            && message.data.size() - 1 > Address::maxValue - message.address.value()) {
            setError("Ignored DT1 whose data range exceeds the FANTOM address space");
            return;
        }

        suppressParameterWritesOnThisThread = true;
        for (std::size_t dataIndex = 0; dataIndex < message.data.size(); ++dataIndex) {
            const auto address = message.address.advancedBy(static_cast<std::uint32_t>(dataIndex));
            const auto binding = std::find_if(bindings.begin(), bindings.end(),
                [address](const Binding& candidate) { return candidate.address == address; });
            if (binding != bindings.end()
                && !isBindingDirty(static_cast<std::size_t>(
                    std::distance(bindings.begin(), binding))))
                applyHardwareValue(*binding, message.data[dataIndex]);
        }
        suppressParameterWritesOnThisThread = false;

        static_cast<void>(cacheBlockFromDt1(message));

        bool handledFullBlock = false;
        for (int zone = 0; zone < 16; ++zone) {
            if (message.address == fantom0::addresses::sceneZone(static_cast<std::size_t>(zone))
                && message.data.size() >= fantom0::addresses::kSceneZoneSize.value()) {
                // Provenance invalidation must happen before this just-read
                // Zone is marked valid, otherwise a device change erases the
                // receive-channel verification we are about to use.
                confirmDeviceFromSceneRead(message.deviceId);
                captureSnapshotIdentity();
                const auto receiveChannel = juce::jlimit(0, 15,
                    static_cast<int>(message.data[fantom0::addresses::kZoneReceiveChannelOffset.value()]));
                zoneReceiveChannels[static_cast<std::size_t>(zone)] = receiveChannel;
                receiveChannelsValidMask |= static_cast<std::uint16_t>(std::uint16_t { 1 } << zone);
                sharedZoneReceiveChannels[static_cast<std::size_t>(zone)].store(
                    receiveChannel, std::memory_order_release);
                sharedReceiveChannelsValidMask.fetch_or(
                    static_cast<std::uint16_t>(std::uint16_t { 1 } << zone),
                    std::memory_order_release);
                const auto zoneIsOn = message.data[fantom0::addresses::kZoneSwitchOffset.value()] != 0;
                if (zoneIsOn)
                    zoneSwitchMask |= static_cast<std::uint16_t>(std::uint16_t { 1 } << zone);
                else
                    zoneSwitchMask &= static_cast<std::uint16_t>(~(std::uint16_t { 1 } << zone));
                validZonesMask |= static_cast<std::uint16_t>(std::uint16_t { 1 } << zone);
                handledFullBlock = true;

                if (pullInProgress && zone == pullPart)
                    awaitingPullPart = false;

                if (pushInProgress && zone == pushPart) {
                    if (!verifyReadback(message)) {
                        cancelPush("Push verification failed for Zone " + juce::String(zone + 1),
                                   true, false);
                    } else {
                        awaitingPushZoneReadback = false;
                    }
                }
            }
        }

        if (message.address == fantom0::addresses::kSceneCommon
            && message.data.size() >= fantom0::addresses::kSceneNameLength) {
            confirmDeviceFromSceneRead(message.deviceId);
            juce::String name;
            for (std::size_t index = 0; index < fantom0::addresses::kSceneNameLength; ++index) {
                const auto character = message.data[index];
                if (character >= 0x20 && character < 0x7F)
                    name += static_cast<juce::juce_wchar>(character);
            }
            sceneName = name.trim();
            addLog("Scene name read from Temporary Scene: \"" + sceneName + "\"");
        }

        if (message.address == fantom0::addresses::kSceneReverb
            && message.data.size() >= fantom0::addresses::kSceneReverbSize.value()) {
            confirmDeviceFromSceneRead(message.deviceId);
            captureSnapshotIdentity();
            reverbValid = true;
            handledFullBlock = true;
            if (pullInProgress)
                awaitingPullReverb = false;
            if (pushInProgress) {
                if (!verifyReadback(message))
                    cancelPush("Push verification failed for Scene Reverb",
                               !awaitingPushZoneReadback, true);
                else
                    awaitingPushReverbReadback = false;
            }
        }

        if (pullInProgress && !awaitingPullPart && !awaitingPullReverb) {
            pullInProgress = false;
            const auto completedPart = pullPart;
            pullPart = -1;
            releaseSharedHardwareOperation();
            lastError.clear();
            addLog("Pull completed for Zone " + juce::String(completedPart + 1));
        }

        if (pushInProgress && !awaitingPushZoneReadback && !awaitingPushReverbReadback) {
            pushInProgress = false;
            pushPart = -1;
            expectedPushValues.clear();
            releaseSharedHardwareOperation();
            lastError.clear();
            addLog(pushSuccessLog.isNotEmpty() ? pushSuccessLog : "Write verified by read-back");
            pushSuccessLog.clear();
        } else if (!handledFullBlock) {
            addLog("DT1 received at " + addressText(message.address)
                   + " (" + juce::String(message.data.size()) + " bytes)");
        }
        notifyStatus();
    }

    void applyHardwareValue(const Binding& binding, Byte value)
    {
        auto* ranged = state.getParameter(binding.parameterId);
        if (ranged == nullptr)
            return;

        float actual = static_cast<float>(value);
        if (binding.encoding == Encoding::signedOffset64)
            actual -= 64.0f;
        else if (binding.encoding == Encoding::boolean)
            actual = value == 0 ? 0.0f : 1.0f;

        ranged->setValueNotifyingHost(ranged->convertTo0to1(actual));
    }

    Byte encodeActualValue(const Binding& binding, float value) const
    {
        auto actual = static_cast<int>(std::lround(value));
        if (binding.encoding == Encoding::signedOffset64)
            actual += 64;
        else if (binding.encoding == Encoding::boolean)
            actual = actual == 0 ? 0 : 1;

        return static_cast<Byte>(juce::jlimit(0, 127, actual));
    }

    Byte encodedValue(const Binding& binding) const
    {
        const auto* value = state.getRawParameterValue(binding.parameterId);
        if (value == nullptr)
            return 0;
        return encodeActualValue(binding, value->load(std::memory_order_relaxed));
    }

    bool sendBinding(const Binding& binding)
    {
        const std::array<Byte, 1> data { encodedValue(binding) };
        return sendFrame(fantom0::protocol::buildDt1(currentIdentity->deviceId, binding.address, data));
    }

    bool sendBinding(const Binding& binding, float actualValue)
    {
        const std::array<Byte, 1> data { encodeActualValue(binding, actualValue) };
        return sendFrame(fantom0::protocol::buildDt1(currentIdentity->deviceId, binding.address, data));
    }

    void restorePendingValue(const Binding& binding, float actualValue)
    {
        const auto* current = state.getRawParameterValue(binding.parameterId);
        auto* ranged = state.getParameter(binding.parameterId);
        if (current == nullptr || ranged == nullptr
            || std::abs(current->load(std::memory_order_relaxed) - actualValue) < 0.0001f)
            return;

        const auto wasSuppressed = suppressParameterWritesOnThisThread;
        suppressParameterWritesOnThisThread = true;
        ranged->setValueNotifyingHost(ranged->convertTo0to1(actualValue));
        suppressParameterWritesOnThisThread = wasSuppressed;
    }

    bool sendFrame(const Bytes& frame)
    {
        const auto ok = transport.enqueueSysEx(makeMidiMessage(frame));
        if (!ok)
            setError("MIDI SysEx queue is full or disconnected");
        return ok;
    }

public:
    // Reads the whole Temporary Z-Core Tone of the selected zone: Tone Common,
    // the Partial Mix Table, and six blocks for each of the four partials.
    // Kept apart from Pull so the common path stays short.
    void pullSelectedTone()
    {
        const juce::ScopedLock metadataGuard(metadataLock);
        if (!transport.isConnected())
            return;

        // A zone playing an SN-A, VTW, EXSN, Model or drum tone keeps it in a
        // different temporary area with a different layout. Reading Z-Core for
        // it would return a tone the player cannot hear, so don't.
        const auto engine = engineOfSelectedZoneLocked();
        if (!fantom0::engines::engineIsEditable(engine))
            return;

        using namespace fantom0::blocks;
        const auto zone = selectedPart;
        retargetToneCache(zone);

        std::vector<juce::MidiMessage> requests;
        const auto request = [&](BlockId id, int partial) {
            const auto info = blockInfo(id);
            requests.push_back(makeMidiMessage(fantom0::protocol::buildRq1(
                requestDeviceId(),
                blockAddress(id, static_cast<std::size_t>(zone),
                             static_cast<std::size_t>(partial)),
                fantom0::protocol::Address::fromValue(info.blockSize))));
        };

        request(BlockId::toneCommon, 0);
        request(BlockId::tonePmt, 0);
        for (int partial = 0; partial < kPartialCount; ++partial) {
            for (const auto id : { BlockId::tonePartial, BlockId::pitchEnv,
                                   BlockId::filterEnv, BlockId::ampEnv,
                                   BlockId::partialLfo, BlockId::partialEq })
                request(id, partial);
        }

        if (!transport.enqueueSysExBatch(requests))
            setError("Could not queue the tone read");
    }

    // Caller already holds metadataLock.
    [[nodiscard]] fantom0::engines::ToneEngine engineOfSelectedZoneLocked() const
    {
        const auto* cache = cacheFor(fantom0::blocks::BlockId::zone, selectedPart);
        if (cache == nullptr || !cache->valid)
            return fantom0::engines::ToneEngine::unknown;
        const auto offset = static_cast<std::size_t>(
            fantom0::addresses::kZoneToneBankMsbOffset.value());
        if (offset >= cache->data.size())
            return fantom0::engines::ToneEngine::unknown;
        return fantom0::engines::engineForBankMsb(cache->data[offset]);
    }

    [[nodiscard]] fantom0::engines::ToneEngine selectedEngine() const
    {
        const juce::ScopedLock metadataGuard(metadataLock);
        return engineOfSelectedZoneLocked();
    }

    [[nodiscard]] bool selectedToneLoaded() const
    {
        const juce::ScopedLock metadataGuard(metadataLock);
        return toneCacheZone == selectedPart && toneCommonCache.valid;
    }

    [[nodiscard]] BlockCache* cacheFor(fantom0::blocks::BlockId id, int zone,
                                       int partial = 0) noexcept
    {
        using fantom0::blocks::BlockId;
        const auto index = static_cast<std::size_t>(juce::jlimit(0, 15, zone));
        const auto part = static_cast<std::size_t>(
            juce::jlimit(0, fantom0::blocks::kPartialCount - 1, partial));
        switch (id) {
        case BlockId::zone: return &zoneCache[index];
        case BlockId::zoneEq: return &zoneEqCache[index];
        case BlockId::zoneControl: return &zoneControlCache[index];
        case BlockId::sceneCommon: return &sceneCommonCache;
        case BlockId::reverb: return &reverbCache;
        case BlockId::chorus: return &chorusCache;
        // Tone blocks exist for one zone at a time; asking for another zone's
        // tone must miss rather than return the wrong zone's bytes.
        case BlockId::toneCommon:
            return static_cast<int>(index) == toneCacheZone ? &toneCommonCache : nullptr;
        case BlockId::tonePmt:
            return static_cast<int>(index) == toneCacheZone ? &tonePmtCache : nullptr;
        case BlockId::tonePartial:
            return static_cast<int>(index) == toneCacheZone ? &tonePartialCache[part] : nullptr;
        case BlockId::pitchEnv:
            return static_cast<int>(index) == toneCacheZone ? &pitchEnvCache[part] : nullptr;
        case BlockId::filterEnv:
            return static_cast<int>(index) == toneCacheZone ? &filterEnvCache[part] : nullptr;
        case BlockId::ampEnv:
            return static_cast<int>(index) == toneCacheZone ? &ampEnvCache[part] : nullptr;
        case BlockId::partialLfo:
            return static_cast<int>(index) == toneCacheZone ? &partialLfoCache[part] : nullptr;
        case BlockId::partialEq:
            return static_cast<int>(index) == toneCacheZone ? &partialEqCache[part] : nullptr;
        }
        return nullptr;
    }

    [[nodiscard]] const BlockCache* cacheFor(fantom0::blocks::BlockId id, int zone,
                                             int partial = 0) const noexcept
    {
        return const_cast<Impl*>(this)->cacheFor(id, zone, partial);
    }

    // Every block of the Temporary Scene and of one zone's Temporary Tone.
    [[nodiscard]] static std::span<const fantom0::blocks::BlockId> allBlockIds() noexcept
    {
        using fantom0::blocks::BlockId;
        static constexpr std::array<BlockId, 14> ids {
            BlockId::zone, BlockId::zoneEq, BlockId::zoneControl,
            BlockId::sceneCommon, BlockId::reverb, BlockId::chorus,
            BlockId::toneCommon, BlockId::tonePmt, BlockId::tonePartial,
            BlockId::pitchEnv, BlockId::filterEnv, BlockId::ampEnv,
            BlockId::partialLfo, BlockId::partialEq
        };
        return ids;
    }

    // Points the tone caches at a zone, discarding another zone's tone.
    void retargetToneCache(int zone)
    {
        if (toneCacheZone == zone)
            return;
        toneCacheZone = zone;
        const auto clear = [](BlockCache& cache) { cache.data.clear(); cache.valid = false; };
        clear(toneCommonCache);
        clear(tonePmtCache);
        for (int partial = 0; partial < fantom0::blocks::kPartialCount; ++partial) {
            const auto index = static_cast<std::size_t>(partial);
            clear(tonePartialCache[index]);
            clear(pitchEnvCache[index]);
            clear(filterEnvCache[index]);
            clear(ampEnvCache[index]);
            clear(partialLfoCache[index]);
            clear(partialEqCache[index]);
        }
    }

    // Stores a DT1 that covers a whole block. Returns true when it matched one.
    bool cacheBlockFromDt1(const Dt1Message& message)
    {
        using namespace fantom0::blocks;

        for (const auto id : allBlockIds()) {
            const auto info = blockInfo(id);
            const auto zoneCount = info.perZone() ? 16 : 1;
            const auto partialCount = info.scope == Scope::partial ? kPartialCount : 1;
            for (int zone = 0; zone < zoneCount; ++zone) {
                for (int partial = 0; partial < partialCount; ++partial) {
                    if (message.address != blockAddress(id,
                                                        static_cast<std::size_t>(zone),
                                                        static_cast<std::size_t>(partial)))
                        continue;
                    // A short reply is a different block that happens to share
                    // an address, or a truncated read: cache neither.
                    if (message.data.size() < info.blockSize)
                        return false;
                    auto* cache = cacheFor(id, zone, partial);
                    if (cache == nullptr)
                        return false;
                    cache->data = message.data;
                    cache->valid = true;
                    return true;
                }
            }
        }
        return false;
    }

    [[nodiscard]] bool sceneBlockValid(fantom0::blocks::BlockId id, int zone,
                                       int partial = 0) const noexcept
    {
        const auto* cache = cacheFor(id, zone, partial);
        return cache != nullptr && cache->valid;
    }

    [[nodiscard]] int sceneParameterValue(fantom0::blocks::BlockId id, int zone,
                                          std::uint32_t offset, std::uint8_t byteCount,
                                          int partial = 0) const
    {
        const auto* cache = cacheFor(id, zone, partial);
        if (cache == nullptr || !cache->valid)
            return 0;
        return fantom0::blocks::decodeValue(cache->data, offset, byteCount);
    }

    // Writes one parameter straight into the Temporary Scene. There is no
    // read-back here: this is the live-edit path, the same contract as Live
    // Write on the automatable parameters.
    bool writeSceneParameter(fantom0::blocks::BlockId id, int zone,
                             std::uint32_t offset, std::uint8_t byteCount, int value,
                             int partial = 0)
    {
        const juce::ScopedLock metadataGuard(metadataLock);
        if (!transport.isConnected() || !currentIdentity)
            return false;

        auto* cache = cacheFor(id, zone, partial);
        if (cache == nullptr || !cache->valid)
            return false;

        std::array<Byte, 8> encoded {};
        const auto written = fantom0::blocks::encodeValue(
            value, byteCount, std::span<Byte>(encoded.data(), encoded.size()));
        if (written == 0)
            return false;

        const auto address = fantom0::blocks::blockAddress(
            id,
            static_cast<std::size_t>(juce::jlimit(0, 15, zone)),
            static_cast<std::size_t>(
                juce::jlimit(0, fantom0::blocks::kPartialCount - 1, partial)))
            .advancedBy(offset);
        if (!sendFrame(fantom0::protocol::buildDt1(
                currentIdentity->deviceId, address,
                std::span<const Byte>(encoded.data(), written))))
            return false;

        // Keep the cache in step so the page does not snap back before the
        // next Pull.
        for (std::size_t index = 0; index < written; ++index) {
            const auto position = offset + index;
            if (position < cache->data.size())
                cache->data[position] = encoded[index];
        }
        return true;
    }

private:
    bool requireConnected(const juce::String& operation)
    {
        if (!transport.isConnected()) {
            setError(operation + ": MIDI is disconnected");
            return false;
        }
        return true;
    }

    bool requireIdentified(const juce::String& operation)
    {
        if (!requireConnected(operation))
            return false;
        if (!currentIdentity) {
            setError(operation + ": identify the FANTOM, or Pull to confirm it");
            return false;
        }
        return true;
    }

    // Roland documents no Identity Reply for the FANTOM-06/07/08 and some units
    // never send one, so Pull must not be gated behind it. A DT1 returned from
    // a Temporary Scene read addressed with model ID 00 00 00 5BH is itself
    // proof that a FANTOM-0 is answering: synthesise an identity from it so the
    // snapshot-provenance, live-write and UI-enabling logic all keep working.
    void confirmDeviceFromSceneRead(Byte deviceId)
    {
        if (currentIdentity)
            return;

        currentIdentity = IdentityReply {
            deviceId, { 0x00, 0x00 }, { 0x00, 0x00 }, { 0x00, 0x00, 0x00, 0x00 } };
        identityFromSceneRead = true;
        if (identityInProgress) {
            identityInProgress = false;
            releaseSharedHardwareOperation();
        }
        lastError.clear();
        addLog("FANTOM confirmed by Temporary Scene read (Device ID "
               + juce::String(static_cast<int>(deviceId) + 1)
               + "); no Identity Reply was needed");
    }

    bool acquireSharedHardwareOperation(const juce::String& operation)
    {
        bool acquired = false;
        {
            const std::lock_guard<std::mutex> lock(sharedHardwareOperationLock);
            if (sharedHardwareOperationOwner == nullptr || sharedHardwareOperationOwner == this) {
                sharedHardwareOperationOwner = this;
                acquired = true;
            }
        }
        if (!acquired)
            setError(operation + ": another FANTOM-0 Editor instance is reading or writing the hardware");
        return acquired;
    }

    void releaseSharedHardwareOperation() noexcept
    {
        const std::lock_guard<std::mutex> lock(sharedHardwareOperationLock);
        if (sharedHardwareOperationOwner == this)
            sharedHardwareOperationOwner = nullptr;
    }

    bool sharedHardwareOperationOwnedByAnother() const noexcept
    {
        const std::lock_guard<std::mutex> lock(sharedHardwareOperationLock);
        return sharedHardwareOperationOwner != nullptr && sharedHardwareOperationOwner != this;
    }

    bool isSelectedZoneValid() const noexcept
    {
        return (validZonesMask & (std::uint16_t { 1 } << selectedPart)) != 0;
    }

    bool snapshotMatchesCurrentDevice() const noexcept
    {
        return currentIdentity.has_value()
            && snapshotModel == identityFamilySignature(*currentIdentity)
            && snapshotDeviceId == static_cast<int>(currentIdentity->deviceId)
            && snapshotFirmware == static_cast<int>(currentIdentity->softwareRevision[0]);
    }

    void captureSnapshotIdentity()
    {
        if (!currentIdentity)
            return;

        const auto identityChanged = snapshotModel >= 0
            && (snapshotModel != identityFamilySignature(*currentIdentity)
                || snapshotDeviceId != static_cast<int>(currentIdentity->deviceId)
                || snapshotFirmware != static_cast<int>(currentIdentity->softwareRevision[0]));
        if (identityChanged) {
            validZonesMask = 0;
            receiveChannelsValidMask = 0;
            reverbValid = false;
            addLog("Snapshot provenance changed; older Zone snapshots were invalidated");
        }

        snapshotModel = identityFamilySignature(*currentIdentity);
        snapshotDeviceId = static_cast<int>(currentIdentity->deviceId);
        snapshotFirmware = static_cast<int>(currentIdentity->softwareRevision[0]);
    }

    bool canLiveWrite(const Binding& binding) const noexcept
    {
        if (!snapshotMatchesCurrentDevice())
            return false;
        if (binding.zoneIndex >= 0)
            return (validZonesMask & (std::uint16_t { 1 } << binding.zoneIndex)) != 0;
        return reverbValid;
    }

    bool operationInProgress() const noexcept
    {
        return identityInProgress || pullInProgress || pushInProgress;
    }

    bool verifyReadback(const Dt1Message& message) const
    {
        const auto start = message.address.value();
        const auto end = start + static_cast<std::uint32_t>(message.data.size());
        bool comparedAny = false;
        for (const auto& expected : expectedPushValues) {
            const auto address = expected.address.value();
            if (address < start || address >= end)
                continue;
            comparedAny = true;
            if (message.data[static_cast<std::size_t>(address - start)] != expected.value)
                return false;
        }
        return comparedAny;
    }

    void cancelPush(juce::String reason,
                    bool hardwareZoneKnown = false,
                    bool hardwareReverbKnown = false)
    {
        const auto writeWasInProgress = pushInProgress;
        const auto affectedPart = pushPart;
        const auto reverbWasPending = awaitingPushReverbReadback;
        if (writeWasInProgress && affectedPart >= 0 && !hardwareZoneKnown)
            validZonesMask &= static_cast<std::uint16_t>(
                ~(std::uint16_t { 1 } << affectedPart));
        if (writeWasInProgress && reverbWasPending && !hardwareReverbKnown)
            reverbValid = false;
        pushInProgress = false;
        pushPart = -1;
        awaitingPushZoneReadback = false;
        awaitingPushReverbReadback = false;
        expectedPushValues.clear();
        pushSuccessLog.clear();
        releaseSharedHardwareOperation();
        if (reason.isNotEmpty())
            setError(std::move(reason));
    }

    void setError(juce::String error)
    {
        lastError = std::move(error);
        addLog("ERROR: " + lastError);
        notifyStatus();
    }

    void addLog(juce::String line)
    {
        const auto timestamp = juce::Time::getCurrentTime().formatted("%H:%M:%S");
        logLines.add(timestamp + "  " + std::move(line));
        while (logLines.size() > 100)
            logLines.remove(0);
        listeners.call([](Fantom0EditorAudioProcessor::Listener& listener) { listener.fantomLogChanged(); });
    }

    void notifyStatus()
    {
        listeners.call([](Fantom0EditorAudioProcessor::Listener& listener) { listener.fantomStatusChanged(); });
    }

    void clearDirty()
    {
        for (auto& word : dirtyWords)
            word.store(0, std::memory_order_release);
    }

    bool isBindingDirty(std::size_t index) const noexcept
    {
        const auto word = index / 64;
        if (word >= dirtyWords.size())
            return false;
        const auto bit = std::uint64_t { 1 } << (index % 64);
        return (dirtyWords[word].load(std::memory_order_acquire) & bit) != 0;
    }

    static juce::String addressText(Address address)
    {
        juce::String result;
        for (const auto byte : address.bytes()) {
            if (result.isNotEmpty())
                result << ' ';
            result << juce::String::toHexString(static_cast<int>(byte)).paddedLeft('0', 2).toUpperCase();
        }
        return result;
    }

    Fantom0EditorAudioProcessor& owner;
    juce::AudioProcessorValueTreeState& state;
    mutable juce::CriticalSection metadataLock;
    fantom0::FantomMidiTransport transport;
    std::vector<Binding> bindings;
    // Keep headroom for the complete per-Zone editor. A checked index guards
    // against silently overflowing this lock-free live-write queue.
    static constexpr std::size_t kDirtyWordCount = 4;
    static constexpr std::size_t kDirtySlotCount = kDirtyWordCount * 64;
    std::array<std::atomic<std::uint64_t>, kDirtyWordCount> dirtyWords {};
    std::array<std::atomic<float>, kDirtySlotCount> dirtyDesiredValues {};
    juce::ListenerList<Fantom0EditorAudioProcessor::Listener> listeners;
    juce::StringArray logLines;
    std::array<BlockCache, 16> zoneCache;
    std::array<BlockCache, 16> zoneEqCache;
    std::array<BlockCache, 16> zoneControlCache;
    BlockCache sceneCommonCache;
    BlockCache reverbCache;
    BlockCache chorusCache;
    // Tone blocks are held for the selected zone only. A Scene holds sixteen
    // whole tones; caching them all would be megabytes of SysEx for pages that
    // only ever show one zone's tone at a time.
    int toneCacheZone { -1 };
    BlockCache toneCommonCache;
    BlockCache tonePmtCache;
    std::array<BlockCache, fantom0::blocks::kPartialCount> tonePartialCache;
    std::array<BlockCache, fantom0::blocks::kPartialCount> pitchEnvCache;
    std::array<BlockCache, fantom0::blocks::kPartialCount> filterEnvCache;
    std::array<BlockCache, fantom0::blocks::kPartialCount> ampEnvCache;
    std::array<BlockCache, fantom0::blocks::kPartialCount> partialLfoCache;
    std::array<BlockCache, fantom0::blocks::kPartialCount> partialEqCache;

    std::optional<IdentityReply> currentIdentity;
    bool identityFromSceneRead {};
    juce::String sceneName;
    int selectedPart {};
    std::atomic<int> midiTargetPart { 0 };
    // Zero means this instance has not actually sent Channel Voice MIDI in
    // the current connection, so it must not silence another track on Ch 1.
    std::atomic<int> lastRoutedChannel { 0 };
    std::array<int, 16> zoneReceiveChannels {};
    std::uint16_t receiveChannelsValidMask {};
    std::uint16_t zoneSwitchMask { 0xFFFF };
    std::uint16_t validZonesMask {};
    bool reverbValid {};
    int snapshotModel { -1 };
    int snapshotDeviceId { -1 };
    int snapshotFirmware { -1 };
    bool identityInProgress {};
    double identityDeadlineMs {};
    bool pullInProgress {};
    int pullPart { -1 };
    bool awaitingPullPart {};
    bool awaitingPullReverb {};
    double pullDeadlineMs {};
    bool pushInProgress {};
    int pushPart { -1 };
    bool awaitingPushZoneReadback {};
    bool awaitingPushReverbReadback {};
    double pushDeadlineMs {};
    std::vector<ExpectedValue> expectedPushValues;
    juce::String pushSuccessLog;
    juce::String lastError;
    juce::MidiBuffer panicMessages;
    std::array<juce::MidiBuffer, 16> routePanicMessages;
    std::atomic<bool> panicRequested { false };
};

Fantom0EditorAudioProcessor::Fantom0EditorAudioProcessor()
    : AudioProcessor(BusesProperties().withOutput("Output", juce::AudioChannelSet::stereo(), true)),
      state_(*this, nullptr, kStateTreeType, createParameterLayout()),
      impl_(std::make_unique<Impl>(*this, state_))
{
    for (const auto& parameterId : impl_->parameterIds())
        state_.addParameterListener(parameterId, this);
    startTimerHz(30);
}

Fantom0EditorAudioProcessor::~Fantom0EditorAudioProcessor()
{
    stopTimer();
    for (const auto& parameterId : impl_->parameterIds())
        state_.removeParameterListener(parameterId, this);
}

const juce::String Fantom0EditorAudioProcessor::getName() const
{
    return JucePlugin_Name;
}

void Fantom0EditorAudioProcessor::prepareToPlay(double, int)
{
}

void Fantom0EditorAudioProcessor::releaseResources()
{
}

bool Fantom0EditorAudioProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    return layouts.getMainOutputChannelSet() == juce::AudioChannelSet::stereo();
}

void Fantom0EditorAudioProcessor::processBlock(juce::AudioBuffer<float>& audio,
                                             juce::MidiBuffer& midi)
{
    juce::ScopedNoDenormals noDenormals;
    audio.clear();
    impl_->processMidi(midi);
}

juce::AudioProcessorEditor* Fantom0EditorAudioProcessor::createEditor()
{
    return new Fantom0EditorAudioProcessorEditor(*this);
}

void Fantom0EditorAudioProcessor::getStateInformation(juce::MemoryBlock& destinationData)
{
    auto snapshot = state_.copyState();
    impl_->saveMetadataTo(snapshot);
    if (const auto xml = snapshot.createXml())
        copyXmlToBinary(*xml, destinationData);
}

void Fantom0EditorAudioProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    const auto xml = getXmlFromBinary(data, sizeInBytes);
    if (xml == nullptr || !xml->hasTagName(state_.state.getType()))
        return;

    const auto tree = juce::ValueTree::fromXml(*xml);
    suppressParameterWritesOnThisThread = true;
    state_.replaceState(tree);
    // Live Write stays as the project saved it. It still writes nothing until
    // the selected Zone has a valid Pull snapshot from the connected device.
    suppressParameterWritesOnThisThread = false;
    impl_->loadMetadataFrom(tree);
}

juce::String Fantom0EditorAudioProcessor::zoneParameterId(int zoneIndex, ZoneParameter parameter)
{
    return "zone" + juce::String(juce::jlimit(0, 15, zoneIndex) + 1) + "." + zoneSuffix(parameter);
}

juce::String Fantom0EditorAudioProcessor::reverbSwitchParameterId() { return "reverb.switch"; }
juce::String Fantom0EditorAudioProcessor::reverbTypeParameterId() { return "reverb.type"; }
juce::String Fantom0EditorAudioProcessor::liveWriteParameterId() { return "safety.liveWrite"; }

std::vector<juce::MidiDeviceInfo> Fantom0EditorAudioProcessor::availableMidiInputs() const
{
    return impl_->inputs();
}

std::vector<juce::MidiDeviceInfo> Fantom0EditorAudioProcessor::availableMidiOutputs() const
{
    return impl_->outputs();
}

void Fantom0EditorAudioProcessor::refreshMidiDevices() { impl_->refreshDevices(); }

bool Fantom0EditorAudioProcessor::connectMidi(const juce::String& inputIdentifier,
                                            const juce::String& outputIdentifier)
{
    return impl_->connect(inputIdentifier, outputIdentifier);
}

void Fantom0EditorAudioProcessor::disconnectMidi() { impl_->disconnect(); }
void Fantom0EditorAudioProcessor::requestIdentity() { impl_->identify(); }
void Fantom0EditorAudioProcessor::pullSelectedZoneFromDevice() { impl_->pullSelectedPart(); }
void Fantom0EditorAudioProcessor::pushSelectedSnapshotToDevice() { impl_->pushSelectedPart(); }
bool Fantom0EditorAudioProcessor::selectToneForSelectedPart(int msb, int lsb, int rawProgram)
{
    return impl_->selectTone(msb, lsb, rawProgram);
}
void Fantom0EditorAudioProcessor::panic() { impl_->sendPanic(); }

void Fantom0EditorAudioProcessor::pullSelectedZoneTone() { impl_->pullSelectedTone(); }

bool Fantom0EditorAudioProcessor::selectedZoneToneLoaded() const
{
    return impl_->selectedToneLoaded();
}

fantom0::engines::ToneEngine Fantom0EditorAudioProcessor::selectedZoneEngine() const
{
    return impl_->selectedEngine();
}

bool Fantom0EditorAudioProcessor::sceneBlockValid(
    fantom0::blocks::BlockId block, int zone, int partial) const
{
    return impl_->sceneBlockValid(block, zone, partial);
}

int Fantom0EditorAudioProcessor::sceneParameterValue(
    fantom0::blocks::BlockId block, int zone,
    std::uint32_t offset, std::uint8_t byteCount, int partial) const
{
    return impl_->sceneParameterValue(block, zone, offset, byteCount, partial);
}

bool Fantom0EditorAudioProcessor::writeSceneParameter(
    fantom0::blocks::BlockId block, int zone,
    std::uint32_t offset, std::uint8_t byteCount, int value, int partial)
{
    return impl_->writeSceneParameter(block, zone, offset, byteCount, value, partial);
}

void Fantom0EditorAudioProcessor::setSelectedZoneIndex(int zone) { impl_->setSelectedPart(zone); }
int Fantom0EditorAudioProcessor::selectedZoneIndex() const noexcept { return impl_->getSelectedPart(); }
Fantom0EditorAudioProcessor::ToneSelection Fantom0EditorAudioProcessor::selectedZoneTone() const
{
    return impl_->selectedTone();
}
Fantom0EditorAudioProcessor::UiStatus Fantom0EditorAudioProcessor::uiStatus() const { return impl_->makeUiStatus(); }
juce::String Fantom0EditorAudioProcessor::diagnosticLog() const { return impl_->logText(); }
juce::String Fantom0EditorAudioProcessor::desiredInputIdentifier() const { return impl_->getDesiredInput(); }
juce::String Fantom0EditorAudioProcessor::desiredOutputIdentifier() const { return impl_->getDesiredOutput(); }
void Fantom0EditorAudioProcessor::addListener(Listener* listener) { impl_->addListener(listener); }
void Fantom0EditorAudioProcessor::removeListener(Listener* listener) { impl_->removeListener(listener); }

void Fantom0EditorAudioProcessor::parameterChanged(const juce::String& parameterID, float newValue)
{
    impl_->markParameterDirty(parameterID, newValue);
}

void Fantom0EditorAudioProcessor::timerCallback()
{
    impl_->tick();
}

juce::AudioProcessorValueTreeState::ParameterLayout Fantom0EditorAudioProcessor::createParameterLayout()
{
    juce::AudioProcessorValueTreeState::ParameterLayout layout;

    for (int zone = 0; zone < 16; ++zone) {
        const auto prefix = "Zone " + juce::String(zone + 1) + " ";
        layout.add(std::make_unique<juce::AudioParameterInt>(
            juce::ParameterID { zoneParameterId(zone, ZoneParameter::toneBankMsb), 1 },
            prefix + "Tone Bank MSB", 0, 127, 0));
        layout.add(std::make_unique<juce::AudioParameterInt>(
            juce::ParameterID { zoneParameterId(zone, ZoneParameter::toneBankLsb), 1 },
            prefix + "Tone Bank LSB", 0, 127, 0));
        layout.add(std::make_unique<juce::AudioParameterInt>(
            juce::ParameterID { zoneParameterId(zone, ZoneParameter::toneProgram), 1 },
            prefix + "Tone Program (zero based)", 0, 127, 0));
        layout.add(std::make_unique<juce::AudioParameterInt>(
            juce::ParameterID { zoneParameterId(zone, ZoneParameter::level), 1 },
            prefix + "Level", 0, 127, 100));
        layout.add(std::make_unique<juce::AudioParameterInt>(
            juce::ParameterID { zoneParameterId(zone, ZoneParameter::pan), 1 },
            prefix + "Pan", 0, 127, 64));
        layout.add(std::make_unique<juce::AudioParameterInt>(
            juce::ParameterID { zoneParameterId(zone, ZoneParameter::cutoff), 1 },
            prefix + "Cutoff Offset", -64, 63, 0));
        layout.add(std::make_unique<juce::AudioParameterInt>(
            juce::ParameterID { zoneParameterId(zone, ZoneParameter::resonance), 1 },
            prefix + "Resonance Offset", -64, 63, 0));
        layout.add(std::make_unique<juce::AudioParameterInt>(
            juce::ParameterID { zoneParameterId(zone, ZoneParameter::attack), 1 },
            prefix + "Attack Offset", -64, 63, 0));
        layout.add(std::make_unique<juce::AudioParameterInt>(
            juce::ParameterID { zoneParameterId(zone, ZoneParameter::decay), 1 },
            prefix + "Decay Offset", -64, 63, 0));
        layout.add(std::make_unique<juce::AudioParameterInt>(
            juce::ParameterID { zoneParameterId(zone, ZoneParameter::release), 1 },
            prefix + "Release Offset", -64, 63, 0));
        layout.add(std::make_unique<juce::AudioParameterBool>(
            juce::ParameterID { zoneParameterId(zone, ZoneParameter::mute), 1 },
            prefix + "Mute", false));
        layout.add(std::make_unique<juce::AudioParameterInt>(
            juce::ParameterID { zoneParameterId(zone, ZoneParameter::reverbSend), 1 },
            prefix + "Reverb Send", 0, 127, 0));
        layout.add(std::make_unique<juce::AudioParameterInt>(
            juce::ParameterID { zoneParameterId(zone, ZoneParameter::chorusSend), 1 },
            prefix + "Chorus Send", 0, 127, 0));
    }

    layout.add(std::make_unique<juce::AudioParameterBool>(
        juce::ParameterID { reverbSwitchParameterId(), 1 }, "Scene Reverb Switch", true));
    layout.add(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID { reverbTypeParameterId(), 1 }, "Scene Reverb Type",
        [] {
            juce::StringArray choices;
            for (const auto name : fantom0::addresses::kReverbTypeNames)
                choices.add(juce::String(std::string(name)));
            return choices;
        }(), 0));
    layout.add(std::make_unique<juce::AudioParameterBool>(
        juce::ParameterID { liveWriteParameterId(), 1 }, "Live Write to Hardware", true));

    return layout;
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new Fantom0EditorAudioProcessor();
}
