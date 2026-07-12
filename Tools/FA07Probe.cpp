#include "Core/FaAddresses.h"
#include "Core/RolandFaProtocol.h"
#include "Midi/FaMidiTransport.h"

#include <juce_audio_devices/juce_audio_devices.h>
#include <juce_events/juce_events.h>

#include <array>
#include <atomic>
#include <iostream>
#include <optional>
#include <string_view>
#include <utility>

namespace {

using fa07::protocol::Dt1Message;
using fa07::protocol::FaModel;
using fa07::protocol::IdentityReply;

const char* modelName(FaModel model)
{
    switch (model) {
    case FaModel::Fa06: return "FA-06";
    case FaModel::Fa07: return "FA-07";
    case FaModel::Fa08: return "FA-08";
    }
    return "Unknown";
}

std::optional<juce::MidiDeviceInfo> chooseFaPort(const juce::Array<juce::MidiDeviceInfo>& devices)
{
    for (const auto& device : devices) {
        if (device.name.containsIgnoreCase("FA") && !device.name.containsIgnoreCase("CTRL"))
            return device;
    }
    return std::nullopt;
}

juce::MidiMessage midiMessage(const fa07::protocol::Bytes& bytes)
{
    return { bytes.data(), static_cast<int>(bytes.size()), 0.0 };
}

class Probe final : public juce::MidiInputCallback {
public:
    void handleIncomingMidiMessage(juce::MidiInput*, const juce::MidiMessage& message) override
    {
        if (!message.isSysEx())
            return;

        const auto parsed = fa07::protocol::parse({
            message.getRawData(), static_cast<std::size_t>(message.getRawDataSize()) });
        if (!parsed)
            return;

        if (const auto* reply = std::get_if<IdentityReply>(&*parsed.message)) {
            {
                const juce::ScopedLock lock(identityLock);
                identity = *reply;
            }
            changed.signal();
            return;
        }

        if (const auto* dt1 = std::get_if<Dt1Message>(&*parsed.message)) {
            if (dt1->address == fa07::addresses::studioSetPart(0)
                && dt1->data.size() >= fa07::addresses::kStudioSetPartSize.value()) {
                partLevel.store(dt1->data[fa07::addresses::kPartLevelOffset.value()],
                                std::memory_order_release);
                partReceived.store(true, std::memory_order_release);
            }
            if (dt1->address == fa07::addresses::kStudioSetReverb
                && dt1->data.size() >= fa07::addresses::kStudioSetReverbSize.value())
                reverbReceived.store(true, std::memory_order_release);
            changed.signal();
        }
    }

    std::optional<IdentityReply> identitySnapshot() const
    {
        const juce::ScopedLock lock(identityLock);
        return identity;
    }

    juce::WaitableEvent changed;
    std::atomic<bool> partReceived { false };
    std::atomic<bool> reverbReceived { false };
    std::atomic<int> partLevel { -1 };

private:
    mutable juce::CriticalSection identityLock;
    std::optional<IdentityReply> identity;
};

class SharedSessionProbe final : private juce::Timer {
public:
    SharedSessionProbe()
        : ownerListener(*this, 0), sharedListener(*this, 1)
    {
        ownerTransport.addListener(&ownerListener);
        sharedTransport.addListener(&sharedListener);
    }

    ~SharedSessionProbe() override
    {
        stopTimer();
        ownerTransport.removeListener(&ownerListener);
        sharedTransport.removeListener(&sharedListener);
        sharedTransport.disconnect();
        ownerTransport.disconnect();
    }

    int run(const juce::MidiDeviceInfo& inputInfo,
            const juce::MidiDeviceInfo& outputInfo)
    {
        ownerTransport.refreshDevices();
        sharedTransport.refreshDevices();

        if (!ownerTransport.connect(inputInfo.identifier, outputInfo.identifier)) {
            std::cerr << "Owner transport could not connect: "
                      << ownerTransport.getStatus().message << "\n";
            return 8;
        }

        const auto ownerStatus = ownerTransport.getStatus();
        if (ownerStatus.state != fa07::FaMidiTransport::ConnectionState::connected
            || !ownerTransport.isBidirectionalOwner()) {
            std::cerr << "First transport did not become the bidirectional owner (state: "
                      << ownerStatus.message << ").\n";
            return 8;
        }

        if (!sharedTransport.connect(inputInfo.identifier, outputInfo.identifier)) {
            std::cerr << "Second transport could not join the shared session: "
                      << sharedTransport.getStatus().message << "\n";
            return 9;
        }

        const auto sharedStatus = sharedTransport.getStatus();
        if (sharedStatus.state
                != fa07::FaMidiTransport::ConnectionState::sharedClientConnected
            || sharedTransport.isBidirectionalOwner()) {
            std::cerr << "Second transport did not become a shared client (state: "
                      << sharedStatus.message << ").\n";
            return 9;
        }

        std::cout << "Owner state:  " << ownerStatus.message << "\n"
                  << "Client state: " << sharedStatus.message << "\n"
                  << "Sending Identity Request through the shared client...\n";

        if (!sharedTransport.enqueueSysEx(
                midiMessage(fa07::protocol::buildIdentityRequest()))) {
            std::cerr << "Shared client could not enqueue the Identity Request.\n";
            return 10;
        }

        phase = Phase::waitingForIdentity;
        deadlineMs = juce::Time::getMillisecondCounterHiRes() + 4000.0;
        startTimer(25);
        juce::MessageManager::getInstance()->runDispatchLoop();
        stopTimer();

        if (result != 0)
            std::cerr << failureMessage << "\n";

        return result;
    }

private:
    class EndpointListener final : public fa07::FaMidiTransport::Listener {
    public:
        EndpointListener(SharedSessionProbe& probeIn, std::size_t endpointIn)
            : probe(probeIn), endpoint(endpointIn)
        {
        }

        void faMidiTransportSysExReceived(const juce::MidiMessage& message) override
        {
            probe.handleSysEx(endpoint, message);
        }

    private:
        SharedSessionProbe& probe;
        std::size_t endpoint;
    };

    enum class Phase {
        idle,
        waitingForIdentity,
        waitingForPart,
        waitingToHandoff,
        finished
    };

    void handleSysEx(std::size_t endpoint, const juce::MidiMessage& message)
    {
        if (endpoint >= identitySeen.size() || !message.isSysEx())
            return;

        const auto parsed = fa07::protocol::parse({
            message.getRawData(), static_cast<std::size_t>(message.getRawDataSize()) });
        if (!parsed)
            return;

        if (phase == Phase::waitingForIdentity) {
            if (const auto* reply = std::get_if<IdentityReply>(&*parsed.message)) {
                if (handoffInProgress && endpoint != 1) {
                    finish(16, "The disconnected owner listener received the handoff Identity Reply.");
                    return;
                }

                if (identity
                    && (identity->model != reply->model
                        || identity->deviceId != reply->deviceId
                        || identity->firmwareRevisionCode != reply->firmwareRevisionCode)) {
                    finish(11, "The two transports received different Identity Replies.");
                    return;
                }

                if (handoffInProgress && originalIdentity
                    && (originalIdentity->model != reply->model
                        || originalIdentity->deviceId != reply->deviceId
                        || originalIdentity->firmwareRevisionCode
                            != reply->firmwareRevisionCode)) {
                    finish(16, "The promoted client received a different Identity Reply.");
                    return;
                }

                identity = *reply;
                identitySeen[endpoint] = true;
                if ((handoffInProgress && identitySeen[1])
                    || (!handoffInProgress && identitySeen[0] && identitySeen[1])) {
                    requestPartOne();
                }
            }
            return;
        }

        if (phase != Phase::waitingForPart)
            return;

        if (const auto* dt1 = std::get_if<Dt1Message>(&*parsed.message)) {
            if (dt1->address != fa07::addresses::studioSetPart(0)
                || dt1->data.size() < fa07::addresses::kStudioSetPartSize.value()) {
                return;
            }

            if (handoffInProgress && endpoint != 1) {
                finish(18, "The disconnected owner listener received the handoff Part 1 reply.");
                return;
            }

            partSeen[endpoint] = true;
            if (!handoffInProgress && partSeen[0] && partSeen[1]) {
                std::cout << "Identity Reply broadcast: owner OK, shared client OK\n"
                          << "Part 1 DT1 broadcast:      owner OK, shared client OK\n";
                originalIdentity = identity;
                phase = Phase::waitingToHandoff;
                deadlineMs = juce::Time::getMillisecondCounterHiRes();
                return;
            }

            if (handoffInProgress && partSeen[1]) {
                std::cout << "Handoff Identity Reply:    promoted client OK\n"
                          << "Handoff Part 1 DT1:        promoted client OK\n"
                          << "Read-only shared-session and owner-handoff probe passed. "
                             "No DT1 writes were sent.\n";
                finish(0, {});
            }
        }
    }

    void requestPartOne()
    {
        if (!identity) {
            finish(11, "Identity state was lost before the Part 1 request.");
            return;
        }

        if (handoffInProgress) {
            std::cout << "Identity through promoted client: " << modelName(identity->model)
                      << ", Device ID " << (static_cast<int>(identity->deviceId) + 1)
                      << ". Requesting Part 1 again...\n";
        } else {
            std::cout << "Detected through both transports: " << modelName(identity->model)
                      << ", Device ID " << (static_cast<int>(identity->deviceId) + 1)
                      << ". Requesting Part 1 through the shared client...\n";
        }

        phase = Phase::waitingForPart;
        deadlineMs = juce::Time::getMillisecondCounterHiRes() + 5000.0;
        if (!sharedTransport.enqueueSysEx(midiMessage(fa07::protocol::buildRq1(
                identity->deviceId,
                fa07::addresses::studioSetPart(0),
                fa07::addresses::kStudioSetPartSize)))) {
            finish(12, "Shared client could not enqueue the Part 1 RQ1 request.");
        }
    }

    void timerCallback() override
    {
        if (phase == Phase::waitingToHandoff) {
            beginOwnerHandoff();
            return;
        }

        if (phase == Phase::finished
            || juce::Time::getMillisecondCounterHiRes() < deadlineMs) {
            return;
        }

        if (phase == Phase::waitingForIdentity) {
            finish(13,
                   handoffInProgress
                       ? "Handoff Identity timeout (promoted client listener: "
                           + yesNo(identitySeen[1]) + ")."
                       : "Identity timeout (owner listener: " + yesNo(identitySeen[0])
                           + ", shared listener: " + yesNo(identitySeen[1])
                           + "). Verify the FA ports and Roland USB driver.");
            return;
        }

        finish(14,
               handoffInProgress
                   ? "Handoff Part 1 RQ1 timeout (promoted client listener: "
                       + yesNo(partSeen[1]) + ")."
                   : "Part 1 RQ1 timeout (owner listener: " + yesNo(partSeen[0])
                       + ", shared listener: " + yesNo(partSeen[1])
                       + "). Set Receive Exclusive = ON on the FA.");
    }

    void beginOwnerHandoff()
    {
        // This runs on a later message-loop tick, after both listeners have
        // returned from the initial broadcast callbacks.
        handoffInProgress = true;
        ownerTransport.disconnect();

        const auto promotedStatus = sharedTransport.getStatus();
        if (!sharedTransport.isConnected()
            || !sharedTransport.isBidirectionalOwner()
            || promotedStatus.state != fa07::FaMidiTransport::ConnectionState::connected) {
            finish(15,
                   "Shared client was not synchronously promoted after owner disconnect (state: "
                       + promotedStatus.message + ").");
            return;
        }

        std::cout << "Owner disconnected; client state: " << promotedStatus.message << "\n"
                  << "Sending Identity Request through the promoted client...\n";

        identitySeen = {};
        partSeen = {};
        identity.reset();
        phase = Phase::waitingForIdentity;
        deadlineMs = juce::Time::getMillisecondCounterHiRes() + 4000.0;
        if (!sharedTransport.enqueueSysEx(
                midiMessage(fa07::protocol::buildIdentityRequest()))) {
            finish(17, "Promoted client could not enqueue the Identity Request.");
        }
    }

    static juce::String yesNo(bool value)
    {
        return value ? "OK" : "TIMEOUT";
    }

    void finish(int exitCode, juce::String message)
    {
        if (phase == Phase::finished)
            return;

        result = exitCode;
        failureMessage = std::move(message);
        phase = Phase::finished;
        juce::MessageManager::getInstance()->stopDispatchLoop();
    }

    fa07::FaMidiTransport ownerTransport;
    fa07::FaMidiTransport sharedTransport;
    EndpointListener ownerListener;
    EndpointListener sharedListener;
    std::array<bool, 2> identitySeen {};
    std::array<bool, 2> partSeen {};
    std::optional<IdentityReply> identity;
    std::optional<IdentityReply> originalIdentity;
    Phase phase { Phase::idle };
    bool handoffInProgress {};
    double deadlineMs {};
    int result { 15 };
    juce::String failureMessage { "Shared-session probe ended unexpectedly." };
};

bool hasArgument(int argc, char** argv, std::string_view argument)
{
    for (int index = 1; index < argc; ++index) {
        if (std::string_view(argv[index]) == argument)
            return true;
    }
    return false;
}

} // namespace

int main(int argc, char** argv)
{
    juce::ScopedJuceInitialiser_GUI juceInitialiser;
    const auto verifySharedSession = hasArgument(argc, argv, "--verify-shared-session");
    const auto verifySameValueWrite = hasArgument(argc, argv, "--verify-same-value-write");

    if (verifySharedSession && verifySameValueWrite) {
        std::cerr << "--verify-shared-session is read-only and cannot be combined with "
                     "--verify-same-value-write.\n";
        return 1;
    }

    const auto inputInfo = chooseFaPort(juce::MidiInput::getAvailableDevices());
    const auto outputInfo = chooseFaPort(juce::MidiOutput::getAvailableDevices());

    if (!inputInfo || !outputInfo) {
        std::cerr << "No non-CTRL Roland FA MIDI In/Out pair found.\n";
        return 2;
    }

    std::cout << "Input:  " << inputInfo->name << "\n"
              << "Output: " << outputInfo->name << "\n";

    if (verifySharedSession) {
        SharedSessionProbe sharedProbe;
        return sharedProbe.run(*inputInfo, *outputInfo);
    }

    Probe probe;
    auto output = juce::MidiOutput::openDevice(outputInfo->identifier);
    auto input = juce::MidiInput::openDevice(inputInfo->identifier, &probe);
    if (input == nullptr || output == nullptr) {
        std::cerr << "Could not open both ports. Close Ableton/other MIDI applications and retry.\n";
        return 3;
    }

    input->start();
    output->sendMessageNow(midiMessage(fa07::protocol::buildIdentityRequest()));

    const auto identityDeadline = juce::Time::getMillisecondCounterHiRes() + 3000.0;
    auto identity = probe.identitySnapshot();
    while (!identity && juce::Time::getMillisecondCounterHiRes() < identityDeadline) {
        probe.changed.wait(100);
        identity = probe.identitySnapshot();
    }

    if (!identity) {
        input->stop();
        std::cerr << "Identity timeout. Verify the selected MIDI ports and Roland USB driver.\n";
        return 4;
    }

    const auto reply = *identity;
    std::cout << "Detected: " << modelName(reply.model)
              << ", Device ID " << (static_cast<int>(reply.deviceId) + 1)
              << ", firmware generation " << (reply.firmwareRevisionCode == 0 ? "<=1.03" : ">=2.00")
              << "\n";

    output->sendMessageNow(midiMessage(fa07::protocol::buildRq1(
        reply.deviceId, fa07::addresses::studioSetPart(0), fa07::addresses::kStudioSetPartSize)));
    juce::Thread::sleep(30);
    output->sendMessageNow(midiMessage(fa07::protocol::buildRq1(
        reply.deviceId, fa07::addresses::kStudioSetReverb, fa07::addresses::kStudioSetReverbSize)));

    const auto readDeadline = juce::Time::getMillisecondCounterHiRes() + 4000.0;
    while ((!probe.partReceived.load(std::memory_order_acquire)
            || !probe.reverbReceived.load(std::memory_order_acquire))
           && juce::Time::getMillisecondCounterHiRes() < readDeadline)
        probe.changed.wait(100);

    const auto partOk = probe.partReceived.load(std::memory_order_acquire);
    const auto reverbOk = probe.reverbReceived.load(std::memory_order_acquire);
    std::cout << "Part 1 RQ1: " << (partOk ? "OK" : "TIMEOUT") << "\n"
              << "Reverb RQ1: " << (reverbOk ? "OK" : "TIMEOUT") << "\n";

    if (!partOk || !reverbOk) {
        std::cerr << "Read timeout. On the FA set Receive Exclusive = ON.\n";
        return 5;
    }

    if (!verifySameValueWrite) {
        std::cout << "Read-only hardware probe passed. No DT1 writes were sent.\n";
        return 0;
    }

    const auto level = probe.partLevel.load(std::memory_order_acquire);
    if (level < 0 || level > 127) {
        std::cerr << "Could not capture the current Part 1 Level.\n";
        return 6;
    }

    std::cout << "Verifying DT1 with the unchanged Part 1 Level value " << level << "...\n";
    const std::array<fa07::protocol::Byte, 1> sameLevel {
        static_cast<fa07::protocol::Byte>(level)
    };
    output->sendMessageNow(midiMessage(fa07::protocol::buildDt1(
        reply.deviceId,
        fa07::addresses::studioSetPartParameter(0, fa07::addresses::kPartLevelOffset),
        sameLevel)));
    juce::Thread::sleep(40);
    probe.partReceived.store(false, std::memory_order_release);
    probe.partLevel.store(-1, std::memory_order_release);
    output->sendMessageNow(midiMessage(fa07::protocol::buildRq1(
        reply.deviceId, fa07::addresses::studioSetPart(0), fa07::addresses::kStudioSetPartSize)));

    const auto verifyDeadline = juce::Time::getMillisecondCounterHiRes() + 3000.0;
    while (!probe.partReceived.load(std::memory_order_acquire)
           && juce::Time::getMillisecondCounterHiRes() < verifyDeadline)
        probe.changed.wait(100);

    const auto verifiedLevel = probe.partLevel.load(std::memory_order_acquire);
    if (verifiedLevel != level) {
        std::cerr << "DT1 read-back mismatch: expected " << level
                  << ", received " << verifiedLevel << ".\n";
        return 7;
    }

    std::cout << "Same-value DT1 write verified by RQ1 read-back; the sound state was unchanged.\n";
    return 0;
}
