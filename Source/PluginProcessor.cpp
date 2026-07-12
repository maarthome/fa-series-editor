#include "PluginProcessor.h"

#include "Core/FaAddresses.h"
#include "Core/FaMidiRouting.h"
#include "Core/RolandFaProtocol.h"
#include "Midi/FaMidiTransport.h"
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

using fa07::protocol::Address;
using fa07::protocol::Byte;
using fa07::protocol::Bytes;
using fa07::protocol::Dt1Message;
using fa07::protocol::FaModel;
using fa07::protocol::IdentityReply;

constexpr auto kStateTreeType = "FA07EditorState";
constexpr auto kSelectedPartProperty = "selectedPart";
constexpr auto kInputIdentifierProperty = "midiInputIdentifier";
constexpr auto kOutputIdentifierProperty = "midiOutputIdentifier";
constexpr auto kValidPartsProperty = "validPartsMask";
constexpr auto kReverbValidProperty = "reverbValid";
constexpr auto kSnapshotModelProperty = "snapshotModel";
constexpr auto kSnapshotDeviceIdProperty = "snapshotDeviceId";
constexpr auto kSnapshotFirmwareProperty = "snapshotFirmware";
constexpr auto kPartReceiveChannelsProperty = "partReceiveChannels";
constexpr auto kReceiveChannelsValidProperty = "receiveChannelsValidMask";
constexpr auto kPartSwitchMaskProperty = "partSwitchMask";
constexpr auto kStateSchemaProperty = "stateSchemaVersion";
constexpr int kCurrentStateSchema = 3;
constexpr double kIdentityTimeoutMs = 2500.0;
constexpr double kPullTimeoutMs = 4000.0;
constexpr double kPushTimeoutMs = 6000.0;

thread_local bool suppressParameterWritesOnThisThread = false;
std::mutex sharedHardwareOperationLock;
void* sharedHardwareOperationOwner = nullptr;
std::array<std::atomic<int>, 16> sharedPartReceiveChannels {
    0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15
};
std::atomic<std::uint16_t> sharedReceiveChannelsValidMask { 0 };
std::atomic<int> sharedRoutingIdentitySignature { -1 };

void resetSharedRoutingKnowledge() noexcept
{
    sharedReceiveChannelsValidMask.store(0, std::memory_order_release);
    for (int part = 0; part < 16; ++part)
        sharedPartReceiveChannels[static_cast<std::size_t>(part)].store(
            part, std::memory_order_release);
}

juce::String modelName(FaModel model)
{
    switch (model) {
    case FaModel::Fa06: return "FA-06";
    case FaModel::Fa07: return "FA-07";
    case FaModel::Fa08: return "FA-08";
    }

    return "Unknown FA";
}

juce::String partSuffix(FA07EditorAudioProcessor::PartParameter parameter)
{
    switch (parameter) {
    case FA07EditorAudioProcessor::PartParameter::toneBankMsb: return "toneBankMsb";
    case FA07EditorAudioProcessor::PartParameter::toneBankLsb: return "toneBankLsb";
    case FA07EditorAudioProcessor::PartParameter::toneProgram: return "toneProgram";
    case FA07EditorAudioProcessor::PartParameter::level: return "level";
    case FA07EditorAudioProcessor::PartParameter::pan: return "pan";
    case FA07EditorAudioProcessor::PartParameter::cutoff: return "cutoff";
    case FA07EditorAudioProcessor::PartParameter::resonance: return "resonance";
    case FA07EditorAudioProcessor::PartParameter::attack: return "attack";
    case FA07EditorAudioProcessor::PartParameter::release: return "release";
    case FA07EditorAudioProcessor::PartParameter::mute: return "mute";
    case FA07EditorAudioProcessor::PartParameter::reverbSend: return "reverbSend";
    }

    return "unknown";
}

Address offsetFor(FA07EditorAudioProcessor::PartParameter parameter)
{
    using namespace fa07::addresses;
    switch (parameter) {
    case FA07EditorAudioProcessor::PartParameter::toneBankMsb: return kPartToneBankMsbOffset;
    case FA07EditorAudioProcessor::PartParameter::toneBankLsb: return kPartToneBankLsbOffset;
    case FA07EditorAudioProcessor::PartParameter::toneProgram: return kPartToneProgramOffset;
    case FA07EditorAudioProcessor::PartParameter::level: return kPartLevelOffset;
    case FA07EditorAudioProcessor::PartParameter::pan: return kPartPanOffset;
    case FA07EditorAudioProcessor::PartParameter::cutoff: return kPartCutoffOffset;
    case FA07EditorAudioProcessor::PartParameter::resonance: return kPartResonanceOffset;
    case FA07EditorAudioProcessor::PartParameter::attack: return kPartAttackOffset;
    case FA07EditorAudioProcessor::PartParameter::release: return kPartReleaseOffset;
    case FA07EditorAudioProcessor::PartParameter::mute: return kPartMuteOffset;
    case FA07EditorAudioProcessor::PartParameter::reverbSend: return kPartReverbSendOffset;
    }

    return {};
}

std::array<FA07EditorAudioProcessor::PartParameter, 11> allPartParameters()
{
    using P = FA07EditorAudioProcessor::PartParameter;
    return { P::toneBankMsb, P::toneBankLsb, P::toneProgram,
             P::level, P::pan, P::cutoff, P::resonance,
             P::attack, P::release, P::mute, P::reverbSend };
}

juce::MidiMessage makeMidiMessage(const Bytes& bytes)
{
    return { bytes.data(), static_cast<int>(bytes.size()), 0.0 };
}

} // namespace

class FA07EditorAudioProcessor::Impl final : private fa07::FaMidiTransport::Listener {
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
        int partIndex { -1 };
    };

    struct ExpectedValue final {
        Address address;
        Byte value {};
    };

    Impl(FA07EditorAudioProcessor& ownerIn,
         juce::AudioProcessorValueTreeState& stateIn)
        : owner(ownerIn), state(stateIn)
    {
        bindings.reserve(16 * allPartParameters().size() + 2);
        for (int part = 0; part < 16; ++part) {
            for (const auto parameter : allPartParameters()) {
                auto encoding = Encoding::direct;
                if (parameter == PartParameter::cutoff || parameter == PartParameter::resonance
                    || parameter == PartParameter::attack || parameter == PartParameter::release)
                    encoding = Encoding::signedOffset64;
                else if (parameter == PartParameter::mute)
                    encoding = Encoding::boolean;

                bindings.push_back({
                    partParameterId(part, parameter),
                    fa07::addresses::studioSetPartParameter(
                        static_cast<std::size_t>(part), offsetFor(parameter)),
                    encoding,
                    part
                });
            }
        }

        bindings.push_back({ reverbSwitchParameterId(),
                             fa07::addresses::kReverbSwitch,
                             Encoding::boolean,
                             -1 });
        bindings.push_back({ reverbTypeParameterId(),
                             fa07::addresses::kReverbType,
                             Encoding::direct,
                             -1 });

        transport.addListener(this);
        transport.refreshDevices();

        panicMessages.ensureSize(512);
        for (int channel = 1; channel <= 16; ++channel) {
            panicMessages.addEvent(juce::MidiMessage::controllerEvent(channel, 120, 0), 0);
            panicMessages.addEvent(juce::MidiMessage::controllerEvent(channel, 123, 0), 0);
            partReceiveChannels[static_cast<std::size_t>(channel - 1)] = channel - 1;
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
            setError("Identity timed out. Check FA MIDI ports and USB driver, then retry");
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
                && fa07::routing::isChannelVoiceStatus(metadata.data[0])) {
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
                // instantiated on Part 1. It may share Channel 1 with another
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

    static fa07::routing::ReceiveChannelResolution receiveChannelResolutionForPart(
        int partIndex) noexcept
    {
        const auto part = juce::jlimit(0, 15, partIndex);
        const auto validMask = sharedReceiveChannelsValidMask.load(std::memory_order_acquire);
        const auto verified = (validMask & (std::uint16_t { 1 } << part)) != 0;
        const auto reportedChannel = sharedPartReceiveChannels[static_cast<std::size_t>(part)].load(
            std::memory_order_acquire);
        return fa07::routing::resolveReceiveChannel(part, reportedChannel, verified);
    }

    static int receiveChannelForPart(int partIndex) noexcept
    {
        return receiveChannelResolutionForPart(partIndex).channelOneBased;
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

        if (!sendFrame(fa07::protocol::buildIdentityRequest())) {
            releaseSharedHardwareOperation();
            return;
        }
        identityInProgress = true;
        identityDeadlineMs = juce::Time::getMillisecondCounterHiRes() + kIdentityTimeoutMs;
        lastError.clear();
        addLog("Identity Request sent");
        notifyStatus();
    }

    void pullSelectedPart()
    {
        const juce::ScopedLock metadataGuard(metadataLock);
        if (!requireIdentified("Pull from FA"))
            return;
        if (operationInProgress())
            return;

        if (!acquireSharedHardwareOperation("Pull from FA"))
            return;

        const auto part = selectedPart;
        // Pull means "hardware wins" for edits that were still pending before
        // the button was pressed. Automation arriving after this point is
        // latched separately and restored after the transaction.
        clearDirty();
        validPartsMask &= static_cast<std::uint16_t>(~(std::uint16_t { 1 } << part));
        reverbValid = false;
        std::vector<juce::MidiMessage> requests;
        requests.push_back(makeMidiMessage(fa07::protocol::buildRq1(
            currentIdentity->deviceId,
            fa07::addresses::studioSetPart(static_cast<std::size_t>(part)),
            fa07::addresses::kStudioSetPartSize)));
        requests.push_back(makeMidiMessage(fa07::protocol::buildRq1(
            currentIdentity->deviceId,
            fa07::addresses::kStudioSetReverb,
            fa07::addresses::kStudioSetReverbSize)));
        if (!transport.enqueueSysExBatch(requests)) {
            releaseSharedHardwareOperation();
            setError("Could not queue Pull requests atomically");
            return;
        }

        pullInProgress = true;
        pullPart = part;
        awaitingPullPart = true;
        awaitingPullReverb = true;
        pullDeadlineMs = juce::Time::getMillisecondCounterHiRes() + kPullTimeoutMs;
        lastError.clear();
        addLog("Pull requested for Part " + juce::String(part + 1) + " and Studio Reverb");
        notifyStatus();
    }

    void pushSelectedPart()
    {
        const juce::ScopedLock metadataGuard(metadataLock);
        if (!requireIdentified("Push to FA"))
            return;
        if (!isSelectedPartValid()) {
            setError("Selected Part has no valid snapshot; use Pull from FA first");
            return;
        }
        if (!snapshotMatchesCurrentDevice()) {
            setError("Snapshot belongs to another or unknown FA model");
            return;
        }

        if (operationInProgress())
            return;

        if (!acquireSharedHardwareOperation("Push to FA"))
            return;

        const auto transactionPart = selectedPart;
        std::vector<juce::MidiMessage> batch;
        std::vector<ExpectedValue> expected;
        for (const auto& binding : bindings) {
            if (binding.partIndex != transactionPart
                && !(binding.partIndex < 0 && reverbValid))
                continue;

            const auto value = encodedValue(binding);
            expected.push_back({ binding.address, value });
            const std::array<Byte, 1> data { value };
            batch.push_back(makeMidiMessage(fa07::protocol::buildDt1(
                currentIdentity->deviceId, binding.address, data)));
        }

        batch.push_back(makeMidiMessage(fa07::protocol::buildRq1(
            currentIdentity->deviceId,
            fa07::addresses::studioSetPart(static_cast<std::size_t>(transactionPart)),
            fa07::addresses::kStudioSetPartSize)));
        if (reverbValid) {
            batch.push_back(makeMidiMessage(fa07::protocol::buildRq1(
                currentIdentity->deviceId,
                fa07::addresses::kStudioSetReverb,
                fa07::addresses::kStudioSetReverbSize)));
        }

        if (!transport.enqueueSysExBatch(batch)) {
            releaseSharedHardwareOperation();
            setError("Push was not queued; no partial batch was appended");
            return;
        }

        pushInProgress = true;
        pushPart = transactionPart;
        expectedPushValues = std::move(expected);
        awaitingPushPartReadback = true;
        awaitingPushReverbReadback = reverbValid;
        pushDeadlineMs = juce::Time::getMillisecondCounterHiRes() + kPushTimeoutMs;
        pushSuccessLog = "Push verified by read-back";
        lastError.clear();

        addLog("Push queued atomically for Part " + juce::String(transactionPart + 1)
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
        if (!isSelectedPartValid()) {
            setError("Select Tone: Pull the selected Part from FA first");
            return false;
        }
        if (!snapshotMatchesCurrentDevice()) {
            setError("Select Tone: snapshot belongs to another or unknown FA model");
            return false;
        }
        if (operationInProgress())
            return false;

        if (!acquireSharedHardwareOperation("Select Tone"))
            return false;

        const auto part = selectedPart;
        const auto address = fa07::addresses::studioSetPartParameter(
            static_cast<std::size_t>(part), fa07::addresses::kPartToneBankMsbOffset);
        const std::array<Byte, 3> toneData {
            static_cast<Byte>(msb), static_cast<Byte>(lsb), static_cast<Byte>(rawProgram)
        };
        std::vector<juce::MidiMessage> batch;
        batch.push_back(makeMidiMessage(fa07::protocol::buildDt1(
            currentIdentity->deviceId, address, toneData)));
        batch.push_back(makeMidiMessage(fa07::protocol::buildRq1(
            currentIdentity->deviceId,
            fa07::addresses::studioSetPart(static_cast<std::size_t>(part)),
            fa07::addresses::kStudioSetPartSize)));
        if (!transport.enqueueSysExBatch(batch)) {
            releaseSharedHardwareOperation();
            setError("Tone change was not queued; hardware was not modified");
            return false;
        }

        suppressParameterWritesOnThisThread = true;
        const std::array<std::pair<PartParameter, int>, 3> values {{
            { PartParameter::toneBankMsb, msb },
            { PartParameter::toneBankLsb, lsb },
            { PartParameter::toneProgram, rawProgram }
        }};
        for (const auto& [parameter, value] : values) {
            if (auto* ranged = state.getParameter(partParameterId(part, parameter)))
                ranged->setValueNotifyingHost(ranged->convertTo0to1(static_cast<float>(value)));
        }
        suppressParameterWritesOnThisThread = false;

        pushInProgress = true;
        pushPart = part;
        expectedPushValues = {
            { address, static_cast<Byte>(msb) },
            { address.advancedBy(1), static_cast<Byte>(lsb) },
            { address.advancedBy(2), static_cast<Byte>(rawProgram) }
        };
        awaitingPushPartReadback = true;
        awaitingPushReverbReadback = false;
        pushDeadlineMs = juce::Time::getMillisecondCounterHiRes() + kPushTimeoutMs;
        pushSuccessLog = "Tone change verified by read-back for Part " + juce::String(part + 1);
        lastError.clear();
        addLog("Tone change queued atomically for Part " + juce::String(part + 1)
               + " (MSB " + juce::String(msb) + ", LSB " + juce::String(lsb)
               + ", PC " + juce::String(rawProgram + 1) + ")");
        notifyStatus();
        return true;
    }

    FA07EditorAudioProcessor::ToneSelection selectedTone() const
    {
        const juce::ScopedLock metadataGuard(metadataLock);
        FA07EditorAudioProcessor::ToneSelection result;
        const auto read = [this](int part, PartParameter parameter) {
            const auto* value = state.getRawParameterValue(partParameterId(part, parameter));
            return value == nullptr ? 0
                : juce::jlimit(0, 127, static_cast<int>(std::lround(
                    value->load(std::memory_order_relaxed))));
        };
        result.msb = read(selectedPart, PartParameter::toneBankMsb);
        result.lsb = read(selectedPart, PartParameter::toneBankLsb);
        result.program = read(selectedPart, PartParameter::toneProgram);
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
        result.selectedPartValid = isSelectedPartValid();
        result.reverbValid = reverbValid;
        result.snapshotMatchesDevice = snapshotMatchesCurrentDevice();
        result.pushInProgress = pushInProgress;
        result.identifying = identityInProgress;
        result.pulling = pullInProgress;
        if (const auto* liveWrite = state.getRawParameterValue(liveWriteParameterId()))
            result.liveWriteEnabled = liveWrite->load(std::memory_order_relaxed) >= 0.5f;
        result.selectedPartIndex = selectedPart;
        const auto receiveChannel = receiveChannelResolutionForPart(selectedPart);
        result.selectedPartReceiveChannel = receiveChannel.channelOneBased;
        result.receiveChannelVerified = receiveChannel.verified;
        result.selectedPartSwitchOn = (partSwitchMask
            & (std::uint16_t { 1 } << selectedPart)) != 0;
        result.validPartsMask = validPartsMask;
        result.connectionText = transportStatus.message.isNotEmpty()
            ? transportStatus.message
            : (result.connected ? "Connected" : "Disconnected");
        result.deviceText = currentIdentity
            ? modelName(currentIdentity->model)
                + " / Device " + juce::String(static_cast<int>(currentIdentity->deviceId) + 1)
                + (currentIdentity->firmwareRevisionCode == 0 ? " / firmware <= 1.03" : " / firmware >= 2.00")
            : "No FA detected";

        if (identityInProgress)
            result.snapshotText = "Waiting for Identity Reply...";
        else if (pullInProgress)
            result.snapshotText = "Pulling Part " + juce::String(pullPart + 1) + "...";
        else if (!result.selectedPartValid)
            result.snapshotText = "Part " + juce::String(selectedPart + 1) + ": not pulled";
        else if (!result.snapshotMatchesDevice)
            result.snapshotText = "Snapshot/device mismatch";
        else if (pushInProgress)
            result.snapshotText = "Push queued; waiting for read-back";
        else
            result.snapshotText = "Part " + juce::String(selectedPart + 1)
                + (reverbValid ? " + Reverb: snapshot valid" : ": snapshot valid");

        result.lastError = lastError;
        return result;
    }

    void setSelectedPart(int part)
    {
        const juce::ScopedLock metadataGuard(metadataLock);
        if (operationInProgress())
            return;
        const auto nextPart = juce::jlimit(0, 15, part);
        midiTargetPart.store(nextPart, std::memory_order_release);
        selectedPart = nextPart;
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

    void addListener(FA07EditorAudioProcessor::Listener* listener) { listeners.add(listener); }
    void removeListener(FA07EditorAudioProcessor::Listener* listener) { listeners.remove(listener); }

    void saveMetadataTo(juce::ValueTree& tree) const
    {
        const juce::ScopedLock metadataGuard(metadataLock);
        juce::String receiveChannels;
        for (std::size_t index = 0; index < partReceiveChannels.size(); ++index) {
            if (index != 0)
                receiveChannels << ',';
            receiveChannels << partReceiveChannels[index];
        }
        tree.setProperty(kSelectedPartProperty, selectedPart, nullptr);
        tree.setProperty(kInputIdentifierProperty, desiredInput, nullptr);
        tree.setProperty(kOutputIdentifierProperty, desiredOutput, nullptr);
        tree.setProperty(kValidPartsProperty, static_cast<int>(validPartsMask), nullptr);
        tree.setProperty(kReverbValidProperty, reverbValid, nullptr);
        tree.setProperty(kSnapshotModelProperty, snapshotModel, nullptr);
        tree.setProperty(kSnapshotDeviceIdProperty, snapshotDeviceId, nullptr);
        tree.setProperty(kSnapshotFirmwareProperty, snapshotFirmware, nullptr);
        tree.setProperty(kPartReceiveChannelsProperty, receiveChannels, nullptr);
        tree.setProperty(kReceiveChannelsValidProperty,
                         static_cast<int>(receiveChannelsValidMask), nullptr);
        tree.setProperty(kPartSwitchMaskProperty, static_cast<int>(partSwitchMask), nullptr);
        tree.setProperty(kStateSchemaProperty, kCurrentStateSchema, nullptr);
    }

    void loadMetadataFrom(const juce::ValueTree& tree)
    {
        const juce::ScopedLock metadataGuard(metadataLock);
        selectedPart = juce::jlimit(0, 15, static_cast<int>(tree.getProperty(kSelectedPartProperty, 0)));
        midiTargetPart.store(selectedPart, std::memory_order_release);
        desiredInput = tree.getProperty(kInputIdentifierProperty).toString();
        desiredOutput = tree.getProperty(kOutputIdentifierProperty).toString();
        const auto schema = static_cast<int>(tree.getProperty(kStateSchemaProperty, 0));
        const auto schemaMatches = schema == kCurrentStateSchema;
        if (schemaMatches) {
            validPartsMask = static_cast<std::uint16_t>(
                static_cast<int>(tree.getProperty(kValidPartsProperty, 0)));
            reverbValid = static_cast<bool>(tree.getProperty(kReverbValidProperty, false));
            snapshotModel = static_cast<int>(tree.getProperty(kSnapshotModelProperty, -1));
            snapshotDeviceId = static_cast<int>(tree.getProperty(kSnapshotDeviceIdProperty, -1));
            snapshotFirmware = static_cast<int>(tree.getProperty(kSnapshotFirmwareProperty, -1));
            receiveChannelsValidMask = static_cast<std::uint16_t>(
                static_cast<int>(tree.getProperty(kReceiveChannelsValidProperty, 0)));
            partSwitchMask = static_cast<std::uint16_t>(
                static_cast<int>(tree.getProperty(kPartSwitchMaskProperty, 0xFFFF)));
            const auto tokens = juce::StringArray::fromTokens(
                tree.getProperty(kPartReceiveChannelsProperty).toString(), ",", "");
            for (int index = 0; index < 16; ++index) {
                const auto channel = index < tokens.size()
                    ? juce::jlimit(0, 15, tokens[index].getIntValue()) : index;
                partReceiveChannels[static_cast<std::size_t>(index)] = channel;
            }
        } else {
            // v0.1 snapshots do not contain Tone, Attack or Release. Keeping
            // their old validity bit would allow a later Push to write defaults
            // for those newly-added fields. Preserve UI/port choices, but force
            // a fresh hardware Pull before any write is permitted.
            validPartsMask = 0;
            reverbValid = false;
            snapshotModel = -1;
            snapshotDeviceId = -1;
            snapshotFirmware = -1;
            receiveChannelsValidMask = 0;
            partSwitchMask = 0xFFFF;
            for (int index = 0; index < 16; ++index)
                partReceiveChannels[static_cast<std::size_t>(index)] = index;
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
                : "Older project state loaded; snapshots invalidated, Pull from FA is required");
            notifyStatus();
        }
    }

    juce::String desiredInput;
    juce::String desiredOutput;

private:
    void faMidiTransportStatusChanged(const fa07::FaMidiTransport::Status& status) override
    {
        const juce::ScopedLock metadataGuard(metadataLock);
        const auto sessionConnected = status.state == fa07::FaMidiTransport::ConnectionState::connected
            || status.state == fa07::FaMidiTransport::ConnectionState::sharedClientConnected;
        if (!sessionConnected) {
            lastRoutedChannel.store(0, std::memory_order_release);
            currentIdentity.reset();
            identityInProgress = false;
            pullInProgress = false;
            pullPart = -1;
            cancelPush({});
        }
        if (status.state == fa07::FaMidiTransport::ConnectionState::error
            || status.state == fa07::FaMidiTransport::ConnectionState::ownedByAnotherInstance)
            lastError = status.message;
        notifyStatus();
    }

    void faMidiTransportDevicesChanged(const fa07::FaMidiTransport::DeviceList&) override
    {
        notifyStatus();
    }

    void faMidiTransportSysExReceived(const juce::MidiMessage& message) override
    {
        const juce::ScopedLock metadataGuard(metadataLock);
        const auto* raw = message.getRawData();
        const auto size = static_cast<std::size_t>(message.getRawDataSize());
        const auto parsed = fa07::protocol::parse({ raw, size });
        if (!parsed) {
            const auto error = fa07::protocol::parseErrorMessage(parsed.error);
            setError("Invalid SysEx: " + juce::String::fromUTF8(error.data(), static_cast<int>(error.size())));
            return;
        }

        if (const auto* identity = std::get_if<IdentityReply>(&*parsed.message)) {
            const auto completedIdentityRequest = identityInProgress;
            const auto routingSignature = (static_cast<int>(identity->model) << 16)
                | (static_cast<int>(identity->deviceId) << 8)
                | static_cast<int>(identity->firmwareRevisionCode);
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
            addLog(modelName(identity->model) + " detected (Device ID "
                   + juce::String(static_cast<int>(identity->deviceId) + 1) + ")");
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
            && message.deviceId != fa07::protocol::kBroadcastDeviceId) {
            setError("Ignored DT1 from another Device ID");
            return;
        }

        if (!message.data.empty()
            && message.data.size() - 1 > Address::maxValue - message.address.value()) {
            setError("Ignored DT1 whose data range exceeds the FA address space");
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

        bool handledFullBlock = false;
        for (int part = 0; part < 16; ++part) {
            if (message.address == fa07::addresses::studioSetPart(static_cast<std::size_t>(part))
                && message.data.size() >= fa07::addresses::kStudioSetPartSize.value()) {
                // Provenance invalidation must happen before this just-read
                // Part is marked valid, otherwise a device change erases the
                // receive-channel verification we are about to use.
                captureSnapshotIdentity();
                const auto receiveChannel = juce::jlimit(0, 15,
                    static_cast<int>(message.data[fa07::addresses::kPartReceiveChannelOffset.value()]));
                partReceiveChannels[static_cast<std::size_t>(part)] = receiveChannel;
                receiveChannelsValidMask |= static_cast<std::uint16_t>(std::uint16_t { 1 } << part);
                sharedPartReceiveChannels[static_cast<std::size_t>(part)].store(
                    receiveChannel, std::memory_order_release);
                sharedReceiveChannelsValidMask.fetch_or(
                    static_cast<std::uint16_t>(std::uint16_t { 1 } << part),
                    std::memory_order_release);
                const auto partIsOn = message.data[fa07::addresses::kPartSwitchOffset.value()] != 0;
                if (partIsOn)
                    partSwitchMask |= static_cast<std::uint16_t>(std::uint16_t { 1 } << part);
                else
                    partSwitchMask &= static_cast<std::uint16_t>(~(std::uint16_t { 1 } << part));
                validPartsMask |= static_cast<std::uint16_t>(std::uint16_t { 1 } << part);
                handledFullBlock = true;

                if (pullInProgress && part == pullPart)
                    awaitingPullPart = false;

                if (pushInProgress && part == pushPart) {
                    if (!verifyReadback(message)) {
                        cancelPush("Push verification failed for Part " + juce::String(part + 1),
                                   true, false);
                    } else {
                        awaitingPushPartReadback = false;
                    }
                }
            }
        }

        if (message.address == fa07::addresses::kStudioSetReverb
            && message.data.size() >= fa07::addresses::kStudioSetReverbSize.value()) {
            captureSnapshotIdentity();
            reverbValid = true;
            handledFullBlock = true;
            if (pullInProgress)
                awaitingPullReverb = false;
            if (pushInProgress) {
                if (!verifyReadback(message))
                    cancelPush("Push verification failed for Studio Reverb",
                               !awaitingPushPartReadback, true);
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
            addLog("Pull completed for Part " + juce::String(completedPart + 1));
        }

        if (pushInProgress && !awaitingPushPartReadback && !awaitingPushReverbReadback) {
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
        return sendFrame(fa07::protocol::buildDt1(currentIdentity->deviceId, binding.address, data));
    }

    bool sendBinding(const Binding& binding, float actualValue)
    {
        const std::array<Byte, 1> data { encodeActualValue(binding, actualValue) };
        return sendFrame(fa07::protocol::buildDt1(currentIdentity->deviceId, binding.address, data));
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

    bool requireIdentified(const juce::String& operation)
    {
        if (!transport.isConnected()) {
            setError(operation + ": MIDI is disconnected");
            return false;
        }
        if (!currentIdentity) {
            setError(operation + ": identify the FA first");
            return false;
        }
        return true;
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
            setError(operation + ": another FA Editor instance is reading or writing the hardware");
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

    bool isSelectedPartValid() const noexcept
    {
        return (validPartsMask & (std::uint16_t { 1 } << selectedPart)) != 0;
    }

    bool snapshotMatchesCurrentDevice() const noexcept
    {
        return currentIdentity.has_value()
            && snapshotModel == static_cast<int>(currentIdentity->model)
            && snapshotDeviceId == static_cast<int>(currentIdentity->deviceId)
            && snapshotFirmware == static_cast<int>(currentIdentity->firmwareRevisionCode);
    }

    void captureSnapshotIdentity()
    {
        if (!currentIdentity)
            return;

        const auto identityChanged = snapshotModel >= 0
            && (snapshotModel != static_cast<int>(currentIdentity->model)
                || snapshotDeviceId != static_cast<int>(currentIdentity->deviceId)
                || snapshotFirmware != static_cast<int>(currentIdentity->firmwareRevisionCode));
        if (identityChanged) {
            validPartsMask = 0;
            receiveChannelsValidMask = 0;
            reverbValid = false;
            addLog("Snapshot provenance changed; older Part snapshots were invalidated");
        }

        snapshotModel = static_cast<int>(currentIdentity->model);
        snapshotDeviceId = static_cast<int>(currentIdentity->deviceId);
        snapshotFirmware = static_cast<int>(currentIdentity->firmwareRevisionCode);
    }

    bool canLiveWrite(const Binding& binding) const noexcept
    {
        if (!snapshotMatchesCurrentDevice())
            return false;
        if (binding.partIndex >= 0)
            return (validPartsMask & (std::uint16_t { 1 } << binding.partIndex)) != 0;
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
                    bool hardwarePartKnown = false,
                    bool hardwareReverbKnown = false)
    {
        const auto writeWasInProgress = pushInProgress;
        const auto affectedPart = pushPart;
        const auto reverbWasPending = awaitingPushReverbReadback;
        if (writeWasInProgress && affectedPart >= 0 && !hardwarePartKnown)
            validPartsMask &= static_cast<std::uint16_t>(
                ~(std::uint16_t { 1 } << affectedPart));
        if (writeWasInProgress && reverbWasPending && !hardwareReverbKnown)
            reverbValid = false;
        pushInProgress = false;
        pushPart = -1;
        awaitingPushPartReadback = false;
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
        listeners.call([](FA07EditorAudioProcessor::Listener& listener) { listener.fa07LogChanged(); });
    }

    void notifyStatus()
    {
        listeners.call([](FA07EditorAudioProcessor::Listener& listener) { listener.fa07StatusChanged(); });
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

    FA07EditorAudioProcessor& owner;
    juce::AudioProcessorValueTreeState& state;
    mutable juce::CriticalSection metadataLock;
    fa07::FaMidiTransport transport;
    std::vector<Binding> bindings;
    // Keep headroom for the complete per-Part editor. A checked index guards
    // against silently overflowing this lock-free live-write queue.
    static constexpr std::size_t kDirtyWordCount = 4;
    static constexpr std::size_t kDirtySlotCount = kDirtyWordCount * 64;
    std::array<std::atomic<std::uint64_t>, kDirtyWordCount> dirtyWords {};
    std::array<std::atomic<float>, kDirtySlotCount> dirtyDesiredValues {};
    juce::ListenerList<FA07EditorAudioProcessor::Listener> listeners;
    juce::StringArray logLines;
    std::optional<IdentityReply> currentIdentity;
    int selectedPart {};
    std::atomic<int> midiTargetPart { 0 };
    // Zero means this instance has not actually sent Channel Voice MIDI in
    // the current connection, so it must not silence another track on Ch 1.
    std::atomic<int> lastRoutedChannel { 0 };
    std::array<int, 16> partReceiveChannels {};
    std::uint16_t receiveChannelsValidMask {};
    std::uint16_t partSwitchMask { 0xFFFF };
    std::uint16_t validPartsMask {};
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
    bool awaitingPushPartReadback {};
    bool awaitingPushReverbReadback {};
    double pushDeadlineMs {};
    std::vector<ExpectedValue> expectedPushValues;
    juce::String pushSuccessLog;
    juce::String lastError;
    juce::MidiBuffer panicMessages;
    std::array<juce::MidiBuffer, 16> routePanicMessages;
    std::atomic<bool> panicRequested { false };
};

FA07EditorAudioProcessor::FA07EditorAudioProcessor()
    : AudioProcessor(BusesProperties().withOutput("Output", juce::AudioChannelSet::stereo(), true)),
      state_(*this, nullptr, kStateTreeType, createParameterLayout()),
      impl_(std::make_unique<Impl>(*this, state_))
{
    for (const auto& parameterId : impl_->parameterIds())
        state_.addParameterListener(parameterId, this);
    startTimerHz(30);
}

FA07EditorAudioProcessor::~FA07EditorAudioProcessor()
{
    stopTimer();
    for (const auto& parameterId : impl_->parameterIds())
        state_.removeParameterListener(parameterId, this);
}

const juce::String FA07EditorAudioProcessor::getName() const
{
    return JucePlugin_Name;
}

void FA07EditorAudioProcessor::prepareToPlay(double, int)
{
}

void FA07EditorAudioProcessor::releaseResources()
{
}

bool FA07EditorAudioProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const
{
    return layouts.getMainOutputChannelSet() == juce::AudioChannelSet::stereo();
}

void FA07EditorAudioProcessor::processBlock(juce::AudioBuffer<float>& audio,
                                             juce::MidiBuffer& midi)
{
    juce::ScopedNoDenormals noDenormals;
    audio.clear();
    impl_->processMidi(midi);
}

juce::AudioProcessorEditor* FA07EditorAudioProcessor::createEditor()
{
    return new FA07EditorAudioProcessorEditor(*this);
}

void FA07EditorAudioProcessor::getStateInformation(juce::MemoryBlock& destinationData)
{
    auto snapshot = state_.copyState();
    impl_->saveMetadataTo(snapshot);
    if (const auto xml = snapshot.createXml())
        copyXmlToBinary(*xml, destinationData);
}

void FA07EditorAudioProcessor::setStateInformation(const void* data, int sizeInBytes)
{
    const auto xml = getXmlFromBinary(data, sizeInBytes);
    if (xml == nullptr || !xml->hasTagName(state_.state.getType()))
        return;

    const auto tree = juce::ValueTree::fromXml(*xml);
    suppressParameterWritesOnThisThread = true;
    state_.replaceState(tree);
    if (auto* liveWrite = state_.getParameter(liveWriteParameterId()))
        liveWrite->setValueNotifyingHost(0.0f);
    suppressParameterWritesOnThisThread = false;
    impl_->loadMetadataFrom(tree);
}

juce::String FA07EditorAudioProcessor::partParameterId(int partIndex, PartParameter parameter)
{
    return "part" + juce::String(juce::jlimit(0, 15, partIndex) + 1) + "." + partSuffix(parameter);
}

juce::String FA07EditorAudioProcessor::reverbSwitchParameterId() { return "reverb.switch"; }
juce::String FA07EditorAudioProcessor::reverbTypeParameterId() { return "reverb.type"; }
juce::String FA07EditorAudioProcessor::liveWriteParameterId() { return "safety.liveWrite"; }

std::vector<juce::MidiDeviceInfo> FA07EditorAudioProcessor::availableMidiInputs() const
{
    return impl_->inputs();
}

std::vector<juce::MidiDeviceInfo> FA07EditorAudioProcessor::availableMidiOutputs() const
{
    return impl_->outputs();
}

void FA07EditorAudioProcessor::refreshMidiDevices() { impl_->refreshDevices(); }

bool FA07EditorAudioProcessor::connectMidi(const juce::String& inputIdentifier,
                                            const juce::String& outputIdentifier)
{
    return impl_->connect(inputIdentifier, outputIdentifier);
}

void FA07EditorAudioProcessor::disconnectMidi() { impl_->disconnect(); }
void FA07EditorAudioProcessor::requestIdentity() { impl_->identify(); }
void FA07EditorAudioProcessor::pullSelectedPartFromFA() { impl_->pullSelectedPart(); }
void FA07EditorAudioProcessor::pushSelectedSnapshotToFA() { impl_->pushSelectedPart(); }
bool FA07EditorAudioProcessor::selectToneForSelectedPart(int msb, int lsb, int rawProgram)
{
    return impl_->selectTone(msb, lsb, rawProgram);
}
void FA07EditorAudioProcessor::panic() { impl_->sendPanic(); }

void FA07EditorAudioProcessor::setSelectedPartIndex(int part) { impl_->setSelectedPart(part); }
int FA07EditorAudioProcessor::selectedPartIndex() const noexcept { return impl_->getSelectedPart(); }
FA07EditorAudioProcessor::ToneSelection FA07EditorAudioProcessor::selectedPartTone() const
{
    return impl_->selectedTone();
}
FA07EditorAudioProcessor::UiStatus FA07EditorAudioProcessor::uiStatus() const { return impl_->makeUiStatus(); }
juce::String FA07EditorAudioProcessor::diagnosticLog() const { return impl_->logText(); }
juce::String FA07EditorAudioProcessor::desiredInputIdentifier() const { return impl_->getDesiredInput(); }
juce::String FA07EditorAudioProcessor::desiredOutputIdentifier() const { return impl_->getDesiredOutput(); }
void FA07EditorAudioProcessor::addListener(Listener* listener) { impl_->addListener(listener); }
void FA07EditorAudioProcessor::removeListener(Listener* listener) { impl_->removeListener(listener); }

void FA07EditorAudioProcessor::parameterChanged(const juce::String& parameterID, float newValue)
{
    impl_->markParameterDirty(parameterID, newValue);
}

void FA07EditorAudioProcessor::timerCallback()
{
    impl_->tick();
}

juce::AudioProcessorValueTreeState::ParameterLayout FA07EditorAudioProcessor::createParameterLayout()
{
    juce::AudioProcessorValueTreeState::ParameterLayout layout;

    for (int part = 0; part < 16; ++part) {
        const auto prefix = "Part " + juce::String(part + 1) + " ";
        layout.add(std::make_unique<juce::AudioParameterInt>(
            juce::ParameterID { partParameterId(part, PartParameter::toneBankMsb), 1 },
            prefix + "Tone Bank MSB", 0, 127, 0));
        layout.add(std::make_unique<juce::AudioParameterInt>(
            juce::ParameterID { partParameterId(part, PartParameter::toneBankLsb), 1 },
            prefix + "Tone Bank LSB", 0, 127, 0));
        layout.add(std::make_unique<juce::AudioParameterInt>(
            juce::ParameterID { partParameterId(part, PartParameter::toneProgram), 1 },
            prefix + "Tone Program (zero based)", 0, 127, 0));
        layout.add(std::make_unique<juce::AudioParameterInt>(
            juce::ParameterID { partParameterId(part, PartParameter::level), 1 },
            prefix + "Level", 0, 127, 100));
        layout.add(std::make_unique<juce::AudioParameterInt>(
            juce::ParameterID { partParameterId(part, PartParameter::pan), 1 },
            prefix + "Pan", 0, 127, 64));
        layout.add(std::make_unique<juce::AudioParameterInt>(
            juce::ParameterID { partParameterId(part, PartParameter::cutoff), 1 },
            prefix + "Cutoff Offset", -64, 63, 0));
        layout.add(std::make_unique<juce::AudioParameterInt>(
            juce::ParameterID { partParameterId(part, PartParameter::resonance), 1 },
            prefix + "Resonance Offset", -64, 63, 0));
        layout.add(std::make_unique<juce::AudioParameterInt>(
            juce::ParameterID { partParameterId(part, PartParameter::attack), 1 },
            prefix + "Attack Offset", -64, 63, 0));
        layout.add(std::make_unique<juce::AudioParameterInt>(
            juce::ParameterID { partParameterId(part, PartParameter::release), 1 },
            prefix + "Release Offset", -64, 63, 0));
        layout.add(std::make_unique<juce::AudioParameterBool>(
            juce::ParameterID { partParameterId(part, PartParameter::mute), 1 },
            prefix + "Mute", false));
        layout.add(std::make_unique<juce::AudioParameterInt>(
            juce::ParameterID { partParameterId(part, PartParameter::reverbSend), 1 },
            prefix + "Reverb Send", 0, 127, 0));
    }

    layout.add(std::make_unique<juce::AudioParameterBool>(
        juce::ParameterID { reverbSwitchParameterId(), 1 }, "Studio Reverb Switch", true));
    layout.add(std::make_unique<juce::AudioParameterChoice>(
        juce::ParameterID { reverbTypeParameterId(), 1 }, "Studio Reverb Type",
        juce::StringArray { "Type 0", "Type 1", "Type 2", "Type 3", "Type 4", "Type 5", "Type 6" }, 0));
    layout.add(std::make_unique<juce::AudioParameterBool>(
        juce::ParameterID { liveWriteParameterId(), 1 }, "Live Write to Hardware", false));

    return layout;
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new FA07EditorAudioProcessor();
}
