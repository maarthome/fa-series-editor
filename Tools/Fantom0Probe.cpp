#include "Core/FantomAddresses.h"
#include "Core/RolandFantomProtocol.h"
#include "Midi/FantomMidiTransport.h"

#include <juce_audio_devices/juce_audio_devices.h>
#include <juce_events/juce_events.h>

#include <array>
#include <atomic>
#include <iostream>
#include <fstream>
#include <iomanip>
#include <optional>
#include <string_view>
#include <utility>

namespace {

using fantom0::protocol::Dt1Message;
using fantom0::protocol::IdentityReply;

// Roland publishes no FANTOM-0 Identity Reply, so the probe prints the reply's
// raw family bytes and relies on the Temporary Scene read below to prove the
// instrument really is a FANTOM-06/07/08.
juce::String describeIdentity(const IdentityReply& reply)
{
    const auto hex = [](fantom0::protocol::Byte value) {
        return juce::String::toHexString(static_cast<int>(value)).paddedLeft('0', 2).toUpperCase();
    };
    return "Roland " + hex(reply.familyCode[0]) + " " + hex(reply.familyCode[1])
        + " " + hex(reply.familyNumber[0]) + " " + hex(reply.familyNumber[1])
        + " (v" + juce::String(static_cast<int>(reply.softwareRevision[0])) + "."
        + juce::String(static_cast<int>(reply.softwareRevision[1])) + ")";
}

std::optional<juce::MidiDeviceInfo> chooseFantomPort(const juce::Array<juce::MidiDeviceInfo>& devices)
{
    for (const auto& device : devices) {
        if (device.name.containsIgnoreCase("FANTOM") && !device.name.containsIgnoreCase("CTRL"))
            return device;
    }
    return std::nullopt;
}

juce::MidiMessage midiMessage(const fantom0::protocol::Bytes& bytes)
{
    return { bytes.data(), static_cast<int>(bytes.size()), 0.0 };
}

class Probe final : public juce::MidiInputCallback {
public:
    void handleIncomingMidiMessage(juce::MidiInput*, const juce::MidiMessage& message) override
    {
        if (!message.isSysEx())
            return;

        const auto parsed = fantom0::protocol::parse({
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
            if (dt1->address == fantom0::addresses::sceneZone(0)
                && dt1->data.size() >= fantom0::addresses::kSceneZoneSize.value()) {
                zoneLevel.store(dt1->data[fantom0::addresses::kZoneLevelOffset.value()],
                                std::memory_order_release);
                zoneReceived.store(true, std::memory_order_release);
            }
            if (dt1->address == fantom0::addresses::kSceneReverb
                && dt1->data.size() >= fantom0::addresses::kSceneReverbSize.value())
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
    std::atomic<bool> zoneReceived { false };
    std::atomic<bool> reverbReceived { false };
    std::atomic<int> zoneLevel { -1 };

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
        if (ownerStatus.state != fantom0::FantomMidiTransport::ConnectionState::connected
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
                != fantom0::FantomMidiTransport::ConnectionState::sharedClientConnected
            || sharedTransport.isBidirectionalOwner()) {
            std::cerr << "Second transport did not become a shared client (state: "
                      << sharedStatus.message << ").\n";
            return 9;
        }

        std::cout << "Owner state:  " << ownerStatus.message << "\n"
                  << "Client state: " << sharedStatus.message << "\n"
                  << "Sending Identity Request through the shared client...\n";

        if (!sharedTransport.enqueueSysEx(
                midiMessage(fantom0::protocol::buildIdentityRequest()))) {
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
    class EndpointListener final : public fantom0::FantomMidiTransport::Listener {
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

        const auto parsed = fantom0::protocol::parse({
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
                    && (identity->familyCode != reply->familyCode
                        || identity->familyNumber != reply->familyNumber
                        || identity->deviceId != reply->deviceId
                        || identity->softwareRevision != reply->softwareRevision)) {
                    finish(11, "The two transports received different Identity Replies.");
                    return;
                }

                if (handoffInProgress && originalIdentity
                    && (originalIdentity->familyCode != reply->familyCode
                        || originalIdentity->familyNumber != reply->familyNumber
                        || originalIdentity->deviceId != reply->deviceId
                        || originalIdentity->softwareRevision != reply->softwareRevision)) {
                    finish(16, "The promoted client received a different Identity Reply.");
                    return;
                }

                identity = *reply;
                identitySeen[endpoint] = true;
                if ((handoffInProgress && identitySeen[1])
                    || (!handoffInProgress && identitySeen[0] && identitySeen[1])) {
                    requestZoneOne();
                }
            }
            return;
        }

        if (phase != Phase::waitingForPart)
            return;

        if (const auto* dt1 = std::get_if<Dt1Message>(&*parsed.message)) {
            if (dt1->address != fantom0::addresses::sceneZone(0)
                || dt1->data.size() < fantom0::addresses::kSceneZoneSize.value()) {
                return;
            }

            if (handoffInProgress && endpoint != 1) {
                finish(18, "The disconnected owner listener received the handoff Zone 1 reply.");
                return;
            }

            zoneSeen[endpoint] = true;
            if (!handoffInProgress && zoneSeen[0] && zoneSeen[1]) {
                std::cout << "Identity Reply broadcast: owner OK, shared client OK\n"
                          << "Zone 1 DT1 broadcast:      owner OK, shared client OK\n";
                originalIdentity = identity;
                phase = Phase::waitingToHandoff;
                deadlineMs = juce::Time::getMillisecondCounterHiRes();
                return;
            }

            if (handoffInProgress && zoneSeen[1]) {
                std::cout << "Handoff Identity Reply:    promoted client OK\n"
                          << "Handoff Zone 1 DT1:        promoted client OK\n"
                          << "Read-only shared-session and owner-handoff probe passed. "
                             "No DT1 writes were sent.\n";
                finish(0, {});
            }
        }
    }

    void requestZoneOne()
    {
        if (!identity) {
            finish(11, "Identity state was lost before the Zone 1 request.");
            return;
        }

        if (handoffInProgress) {
            std::cout << "Identity through promoted client: " << describeIdentity(*identity)
                      << ", Device ID " << (static_cast<int>(identity->deviceId) + 1)
                      << ". Requesting Zone 1 again...\n";
        } else {
            std::cout << "Detected through both transports: " << describeIdentity(*identity)
                      << ", Device ID " << (static_cast<int>(identity->deviceId) + 1)
                      << ". Requesting Zone 1 through the shared client...\n";
        }

        phase = Phase::waitingForPart;
        deadlineMs = juce::Time::getMillisecondCounterHiRes() + 5000.0;
        if (!sharedTransport.enqueueSysEx(midiMessage(fantom0::protocol::buildRq1(
                identity->deviceId,
                fantom0::addresses::sceneZone(0),
                fantom0::addresses::kSceneZoneSize)))) {
            finish(12, "Shared client could not enqueue the Zone 1 RQ1 request.");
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
                   ? "Handoff Zone 1 RQ1 timeout (promoted client listener: "
                       + yesNo(zoneSeen[1]) + ")."
                   : "Zone 1 RQ1 timeout (owner listener: " + yesNo(zoneSeen[0])
                       + ", shared listener: " + yesNo(zoneSeen[1])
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
            || promotedStatus.state != fantom0::FantomMidiTransport::ConnectionState::connected) {
            finish(15,
                   "Shared client was not synchronously promoted after owner disconnect (state: "
                       + promotedStatus.message + ").");
            return;
        }

        std::cout << "Owner disconnected; client state: " << promotedStatus.message << "\n"
                  << "Sending Identity Request through the promoted client...\n";

        identitySeen = {};
        zoneSeen = {};
        identity.reset();
        phase = Phase::waitingForIdentity;
        deadlineMs = juce::Time::getMillisecondCounterHiRes() + 4000.0;
        if (!sharedTransport.enqueueSysEx(
                midiMessage(fantom0::protocol::buildIdentityRequest()))) {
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

    fantom0::FantomMidiTransport ownerTransport;
    fantom0::FantomMidiTransport sharedTransport;
    EndpointListener ownerListener;
    EndpointListener sharedListener;
    std::array<bool, 2> identitySeen {};
    std::array<bool, 2> zoneSeen {};
    std::optional<IdentityReply> identity;
    std::optional<IdentityReply> originalIdentity;
    Phase phase { Phase::idle };
    bool handoffInProgress {};
    double deadlineMs {};
    int result { 15 };
    juce::String failureMessage { "Shared-session probe ended unexpectedly." };
};

// ---------------------------------------------------------------------------
// --dump-scene: read-only walk of the Temporary Scene address space.
//
// Every request is an RQ1; nothing is ever written. Blocks whose size Roland
// does not document are requested with a best guess - the instrument simply
// stays silent when a size is wrong, and the report says which blocks answered,
// so silence is itself information.
// ---------------------------------------------------------------------------
struct DumpRequest final {
    std::string label;
    fantom0::protocol::Address address;
    fantom0::protocol::Address size;
    bool documentedSize {};
};

std::vector<DumpRequest> sceneDumpRequests()
{
    using fantom0::protocol::Address;
    std::vector<DumpRequest> requests;

    requests.push_back({ "Scene Common", fantom0::addresses::kSceneCommon,
                         Address { 0x00, 0x00, 0x00, 0x78 }, false });
    requests.push_back({ "Scene Chorus", fantom0::addresses::kSceneChorus,
                         fantom0::addresses::kSceneChorusSize, true });
    requests.push_back({ "Scene Reverb", fantom0::addresses::kSceneReverb,
                         fantom0::addresses::kSceneReverbSize, true });

    for (std::size_t zone = 0; zone < 16; ++zone) {
        requests.push_back({ "Scene Zone " + std::to_string(zone + 1),
                             fantom0::addresses::sceneZone(zone),
                             fantom0::addresses::kSceneZoneSize, true });
    }
    for (std::size_t zone = 0; zone < 16; ++zone) {
        requests.push_back({ "Scene Zone EQ " + std::to_string(zone + 1),
                             Address { 0x02, 0x00, static_cast<fantom0::protocol::Byte>(0x20 + zone), 0x00 },
                             Address { 0x00, 0x00, 0x00, 0x0C }, false });
    }
    for (std::size_t zone = 0; zone < 16; ++zone) {
        requests.push_back({ "Scene Zone Control " + std::to_string(zone + 1),
                             Address { 0x02, 0x00, static_cast<fantom0::protocol::Byte>(0x30 + zone), 0x00 },
                             Address { 0x00, 0x00, 0x00, 0x20 }, false });
    }
    return requests;
}

class SceneDumpProbe final : public juce::MidiInputCallback {
public:
    void handleIncomingMidiMessage(juce::MidiInput*, const juce::MidiMessage& message) override
    {
        if (!message.isSysEx())
            return;

        const std::vector<fantom0::protocol::Byte> frame(
            message.getRawData(), message.getRawData() + message.getRawDataSize());
        const auto parsed = fantom0::protocol::parse(frame);
        if (!parsed)
            return;
        if (const auto* dt1 = std::get_if<Dt1Message>(&*parsed.message)) {
            const juce::ScopedLock guard(lock);
            received.push_back(*dt1);
        }
    }

    [[nodiscard]] std::optional<Dt1Message> take(fantom0::protocol::Address address)
    {
        const juce::ScopedLock guard(lock);
        for (auto iterator = received.begin(); iterator != received.end(); ++iterator) {
            if (iterator->address == address) {
                auto found = *iterator;
                received.erase(iterator);
                return found;
            }
        }
        return std::nullopt;
    }

private:
    juce::CriticalSection lock;
    std::vector<Dt1Message> received;
};

int runSceneDump(const juce::MidiDeviceInfo& inputInfo,
                 const juce::MidiDeviceInfo& outputInfo,
                 const std::string& path,
                 fantom0::protocol::Byte deviceId)
{
    SceneDumpProbe collector;
    auto output = juce::MidiOutput::openDevice(outputInfo.identifier);
    auto input = juce::MidiInput::openDevice(inputInfo.identifier, &collector);
    if (input == nullptr || output == nullptr) {
        std::cerr << "Could not open both ports. Close the editor and other MIDI apps, then retry.\n";
        return 3;
    }
    input->start();

    const auto requests = sceneDumpRequests();
    std::ofstream file(path);
    if (!file) {
        std::cerr << "Could not open " << path << " for writing.\n";
        return 4;
    }

    file << "FANTOM-0 Temporary Scene dump (read-only, model ID 00 00 00 5B)\n";
    file << "Device ID byte: " << static_cast<int>(deviceId) << "\n\n";

    std::size_t answered = 0;
    std::cout << "Dumping " << requests.size() << " blocks. Nothing is written to the FANTOM.\n";
    for (std::size_t index = 0; index < requests.size(); ++index) {
        const auto& request = requests[index];
        output->sendMessageNow(midiMessage(
            fantom0::protocol::buildRq1(deviceId, request.address, request.size)));

        std::optional<Dt1Message> reply;
        const auto deadline = juce::Time::getMillisecondCounterHiRes() + 500.0;
        while (juce::Time::getMillisecondCounterHiRes() < deadline) {
            reply = collector.take(request.address);
            if (reply)
                break;
            juce::Thread::sleep(5);
        }

        const auto& bytes = request.address.bytes();
        file << "== " << request.label << "  @ "
             << juce::String::toHexString(bytes.data(), 4, 1).toUpperCase().toStdString()
             << (request.documentedSize ? "  (documented size)" : "  (size guessed)") << "\n";

        if (!reply) {
            file << "   no reply\n\n";
            std::cout << "  " << request.label << ": no reply\n";
            continue;
        }

        ++answered;
        file << "   " << reply->data.size() << " bytes\n";
        for (std::size_t offset = 0; offset < reply->data.size(); offset += 16) {
            file << "   " << std::setw(4) << std::setfill('0') << std::hex << offset << std::dec << " :";
            std::string ascii;
            for (std::size_t column = 0; column < 16 && offset + column < reply->data.size(); ++column) {
                const auto value = reply->data[offset + column];
                file << " " << std::setw(2) << std::setfill('0') << std::hex
                     << static_cast<int>(value) << std::dec;
                ascii += (value >= 0x20 && value < 0x7F) ? static_cast<char>(value) : '.';
            }
            file << "   " << ascii << "\n";
        }
        file << "\n";
        std::cout << "  " << request.label << ": " << reply->data.size() << " bytes\n";
    }

    file << "Blocks answered: " << answered << " of " << requests.size() << "\n";
    file.close();
    input->stop();

    std::cout << "\nWrote " << path << " (" << answered << " of " << requests.size()
              << " blocks answered).\n";
    return 0;
}

std::string argumentValue(int argc, char** argv, std::string_view argument)
{
    for (int index = 1; index + 1 < argc; ++index) {
        if (std::string_view(argv[index]) == argument)
            return argv[index + 1];
    }
    return {};
}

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

    const auto inputInfo = chooseFantomPort(juce::MidiInput::getAvailableDevices());
    const auto outputInfo = chooseFantomPort(juce::MidiOutput::getAvailableDevices());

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

    if (hasArgument(argc, argv, "--dump-scene")) {
        auto path = argumentValue(argc, argv, "--dump-scene");
        if (path.empty())
            path = "fantom0-scene-dump.txt";
        return runSceneDump(*inputInfo, *outputInfo, path,
                            fantom0::protocol::kDefaultDeviceId);
    }

    Probe probe;
    auto output = juce::MidiOutput::openDevice(outputInfo->identifier);
    auto input = juce::MidiInput::openDevice(inputInfo->identifier, &probe);
    if (input == nullptr || output == nullptr) {
        std::cerr << "Could not open both ports. Close Ableton/other MIDI applications and retry.\n";
        return 3;
    }

    input->start();
    output->sendMessageNow(midiMessage(fantom0::protocol::buildIdentityRequest()));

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
    std::cout << "Detected: " << describeIdentity(reply)
              << ", Device ID " << (static_cast<int>(reply.deviceId) + 1)
              << "\n";

    output->sendMessageNow(midiMessage(fantom0::protocol::buildRq1(
        reply.deviceId, fantom0::addresses::sceneZone(0), fantom0::addresses::kSceneZoneSize)));
    juce::Thread::sleep(30);
    output->sendMessageNow(midiMessage(fantom0::protocol::buildRq1(
        reply.deviceId, fantom0::addresses::kSceneReverb, fantom0::addresses::kSceneReverbSize)));

    const auto readDeadline = juce::Time::getMillisecondCounterHiRes() + 4000.0;
    while ((!probe.zoneReceived.load(std::memory_order_acquire)
            || !probe.reverbReceived.load(std::memory_order_acquire))
           && juce::Time::getMillisecondCounterHiRes() < readDeadline)
        probe.changed.wait(100);

    const auto zoneOk = probe.zoneReceived.load(std::memory_order_acquire);
    const auto reverbOk = probe.reverbReceived.load(std::memory_order_acquire);
    std::cout << "Zone 1 RQ1: " << (zoneOk ? "OK" : "TIMEOUT") << "\n"
              << "Reverb RQ1: " << (reverbOk ? "OK" : "TIMEOUT") << "\n";

    if (!zoneOk || !reverbOk) {
        std::cerr << "Read timeout. On the FA set Receive Exclusive = ON.\n";
        return 5;
    }

    if (!verifySameValueWrite) {
        std::cout << "Read-only hardware probe passed. No DT1 writes were sent.\n";
        return 0;
    }

    const auto level = probe.zoneLevel.load(std::memory_order_acquire);
    if (level < 0 || level > 127) {
        std::cerr << "Could not capture the current Zone 1 Level.\n";
        return 6;
    }

    std::cout << "Verifying DT1 with the unchanged Zone 1 Level value " << level << "...\n";
    const std::array<fantom0::protocol::Byte, 1> sameLevel {
        static_cast<fantom0::protocol::Byte>(level)
    };
    output->sendMessageNow(midiMessage(fantom0::protocol::buildDt1(
        reply.deviceId,
        fantom0::addresses::sceneZoneParameter(0, fantom0::addresses::kZoneLevelOffset),
        sameLevel)));
    juce::Thread::sleep(40);
    probe.zoneReceived.store(false, std::memory_order_release);
    probe.zoneLevel.store(-1, std::memory_order_release);
    output->sendMessageNow(midiMessage(fantom0::protocol::buildRq1(
        reply.deviceId, fantom0::addresses::sceneZone(0), fantom0::addresses::kSceneZoneSize)));

    const auto verifyDeadline = juce::Time::getMillisecondCounterHiRes() + 3000.0;
    while (!probe.zoneReceived.load(std::memory_order_acquire)
           && juce::Time::getMillisecondCounterHiRes() < verifyDeadline)
        probe.changed.wait(100);

    const auto verifiedLevel = probe.zoneLevel.load(std::memory_order_acquire);
    if (verifiedLevel != level) {
        std::cerr << "DT1 read-back mismatch: expected " << level
                  << ", received " << verifiedLevel << ".\n";
        return 7;
    }

    std::cout << "Same-value DT1 write verified by RQ1 read-back; the sound state was unchanged.\n";
    return 0;
}
