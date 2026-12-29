#include "FantomMidiTransport.h"

#include "Core/FantomMidiRouting.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <utility>

namespace fantom0
{

std::mutex FantomMidiTransport::physicalOwnerLock;
FantomMidiTransport* FantomMidiTransport::physicalOwner = nullptr;
std::mutex FantomMidiTransport::connectedClientsLock;
std::vector<FantomMidiTransport*> FantomMidiTransport::connectedClients;

namespace
{
bool containsIdentifier (const juce::Array<juce::MidiDeviceInfo>& devices,
                         const juce::String& identifier)
{
    return std::any_of (devices.begin(), devices.end(), [&identifier] (const auto& device)
    {
        return device.identifier == identifier;
    });
}
} // namespace

FantomMidiTransport::FantomMidiTransport()
    : juce::Thread ("FANTOM-0 MIDI sender")
{
    const juce::ScopedLock lock (stateLock);
    status.message = "Disconnected";
}

FantomMidiTransport::~FantomMidiTransport()
{
    disconnect();
    signalThreadShouldExit();
    notify();
    stopThread (2000);
    cancelPendingUpdate();
}

void FantomMidiTransport::addListener (Listener* listener)
{
    jassert (listener != nullptr);
    listeners.add (listener);
    queueNotification (statusNotification | devicesNotification);
}

void FantomMidiTransport::removeListener (Listener* listener)
{
    listeners.remove (listener);
}

FantomMidiTransport::DeviceList FantomMidiTransport::refreshDevices()
{
    DeviceList refreshed;
    refreshed.inputs = juce::MidiInput::getAvailableDevices();
    refreshed.outputs = juce::MidiOutput::getAvailableDevices();

    {
        const juce::ScopedLock lock (stateLock);
        refreshed.revision = devices.revision + 1;
        devices = refreshed;
    }

    queueNotification (devicesNotification);

    const auto currentStatus = makeStatusSnapshot();
    const auto connectionWasLost = (currentStatus.state == ConnectionState::connected
                                    || currentStatus.state == ConnectionState::sharedClientConnected)
                                && (! containsIdentifier (refreshed.inputs, currentStatus.inputIdentifier)
                                    || ! containsIdentifier (refreshed.outputs, currentStatus.outputIdentifier));

    if (connectionWasLost)
    {
        const auto oldInput = currentStatus.inputIdentifier;
        const auto oldOutput = currentStatus.outputIdentifier;
        disconnect();
        setStatus (ConnectionState::error,
                   "A connected MIDI device is no longer available",
                   oldInput,
                   oldOutput);
    }

    return refreshed;
}

FantomMidiTransport::DeviceList FantomMidiTransport::getDevices() const
{
    const juce::ScopedLock lock (stateLock);
    return devices;
}

bool FantomMidiTransport::connect (const juce::String& inputIdentifier,
                               const juce::String& outputIdentifier)
{
    if (inputIdentifier.isEmpty() || outputIdentifier.isEmpty())
    {
        setStatus (ConnectionState::error,
                   "Both MIDI input and output must be selected",
                   inputIdentifier,
                   outputIdentifier);
        return false;
    }

    const auto previousStatus = makeStatusSnapshot();

    if (connected.load (std::memory_order_acquire)
        && previousStatus.inputIdentifier == inputIdentifier
        && previousStatus.outputIdentifier == outputIdentifier)
    {
        if (bidirectionalOwner.load (std::memory_order_acquire))
            return true;

        bool sharedSessionStillValid = false;
        {
            const std::lock_guard<std::mutex> ownerGuard (physicalOwnerLock);
            if (physicalOwner != nullptr && physicalOwner != this
                && physicalOwner->connected.load (std::memory_order_acquire)
                && physicalOwner->bidirectionalOwner.load (std::memory_order_acquire))
            {
                const auto ownerStatus = physicalOwner->makeStatusSnapshot();
                sharedSessionStillValid = ownerStatus.inputIdentifier == inputIdentifier
                    && ownerStatus.outputIdentifier == outputIdentifier;
            }
        }

        if (sharedSessionStillValid)
            return true;

        // The former session owner disappeared and could not hand the input
        // endpoint over. Tear down the stale client so this call can claim it.
        disconnect();
    }

    if (connected.load (std::memory_order_acquire)
        || previousStatus.state == ConnectionState::connecting)
    {
        disconnect();
    }

    if (! tryClaimPhysicalPorts())
        return connectAsSharedClient (inputIdentifier, outputIdentifier);

    setStatus (ConnectionState::connecting,
               "Opening MIDI ports...",
               inputIdentifier,
               outputIdentifier);

    if (! isThreadRunning())
        startThread();

    if (! isThreadRunning())
    {
        releasePhysicalPorts();
        setStatus (ConnectionState::error,
                   "Could not start MIDI sender thread",
                   inputIdentifier,
                   outputIdentifier);
        return false;
    }

    auto newOutput = juce::MidiOutput::openDevice (outputIdentifier);

    if (newOutput == nullptr)
    {
        releasePhysicalPorts();
        setStatus (ConnectionState::error,
                   "Could not open MIDI output (it may be in use by another application)",
                   inputIdentifier,
                   outputIdentifier);
        return false;
    }

    auto newInput = juce::MidiInput::openDevice (inputIdentifier, this);

    if (newInput == nullptr)
    {
        newOutput.reset();
        releasePhysicalPorts();
        setStatus (ConnectionState::error,
                   "Could not open MIDI input (it may be in use by another application)",
                   inputIdentifier,
                   outputIdentifier);
        return false;
    }

    connectionGeneration.fetch_add (1, std::memory_order_acq_rel);

    {
        const juce::ScopedLock lock (ioLock);
        midiOutput = std::move (newOutput);
        midiInput = std::move (newInput);
        bidirectionalOwner.store (true, std::memory_order_release);
        connected.store (true, std::memory_order_release);
        midiInput->start();
    }

    registerConnectedClient();
    setStatus (ConnectionState::connected,
               "Connected",
               inputIdentifier,
               outputIdentifier);
    notify();
    return true;
}

bool FantomMidiTransport::connectAsSharedClient (const juce::String& inputIdentifier,
                                             const juce::String& outputIdentifier)
{
    {
        const std::lock_guard<std::mutex> ownerGuard (physicalOwnerLock);
        if (physicalOwner == nullptr || physicalOwner == this)
        {
            setStatus (ConnectionState::error,
                       "The shared FANTOM session changed; press Connect again",
                       inputIdentifier,
                       outputIdentifier);
            return false;
        }

        const auto ownerStatus = physicalOwner->makeStatusSnapshot();
        if (! physicalOwner->connected.load (std::memory_order_acquire)
            || ! physicalOwner->bidirectionalOwner.load (std::memory_order_acquire)
            || ownerStatus.state != ConnectionState::connected
            || ownerStatus.inputIdentifier != inputIdentifier
            || ownerStatus.outputIdentifier != outputIdentifier)
        {
            setStatus (ConnectionState::ownedByAnotherInstance,
                       "Another FANTOM-0 Editor instance uses different MIDI ports",
                       inputIdentifier,
                       outputIdentifier);
            return false;
        }
    }

    setStatus (ConnectionState::connecting,
               "Joining shared FANTOM session...",
               inputIdentifier,
               outputIdentifier);

    if (! isThreadRunning())
        startThread();

    if (! isThreadRunning())
    {
        setStatus (ConnectionState::error,
                   "Could not start MIDI sender thread",
                   inputIdentifier,
                   outputIdentifier);
        return false;
    }

    auto newOutput = juce::MidiOutput::openDevice (outputIdentifier);
    if (newOutput == nullptr)
    {
        setStatus (ConnectionState::error,
                   "Could not open shared MIDI output",
                   inputIdentifier,
                   outputIdentifier);
        return false;
    }

    {
        // Revalidate and register while the owner token is held. Otherwise the
        // owner could close after the first check but before this client joins,
        // leaving a transport that reports success with no SysEx/read-back path.
        const std::lock_guard<std::mutex> ownerGuard (physicalOwnerLock);
        if (physicalOwner == nullptr || physicalOwner == this
            || ! physicalOwner->connected.load (std::memory_order_acquire)
            || ! physicalOwner->bidirectionalOwner.load (std::memory_order_acquire))
        {
            setStatus (ConnectionState::error,
                       "The shared FANTOM session changed while joining; press Connect again",
                       inputIdentifier,
                       outputIdentifier);
            return false;
        }

        const auto ownerStatus = physicalOwner->makeStatusSnapshot();
        if (ownerStatus.state != ConnectionState::connected
            || ownerStatus.inputIdentifier != inputIdentifier
            || ownerStatus.outputIdentifier != outputIdentifier)
        {
            setStatus (ConnectionState::ownedByAnotherInstance,
                       "Another FANTOM-0 Editor instance uses different MIDI ports",
                       inputIdentifier,
                       outputIdentifier);
            return false;
        }

        connectionGeneration.fetch_add (1, std::memory_order_acq_rel);
        {
            const juce::ScopedLock lock (ioLock);
            midiInput.reset();
            midiOutput = std::move (newOutput);
            bidirectionalOwner.store (false, std::memory_order_release);
            connected.store (true, std::memory_order_release);
        }

        // releasePhysicalPorts() takes the same lock order (owner, clients), so
        // a departing owner either sees this client and promotes it or this
        // validation observes the departure and fails cleanly.
        registerConnectedClient();
    }

    setStatus (ConnectionState::sharedClientConnected,
               "Connected via shared FANTOM session",
               inputIdentifier,
               outputIdentifier);
    notify();
    return true;
}

void FantomMidiTransport::disconnect()
{
    connected.store (false, std::memory_order_release);
    bidirectionalOwner.store (false, std::memory_order_release);
    connectionGeneration.fetch_add (1, std::memory_order_acq_rel);
    unregisterConnectedClient();

    {
        const juce::ScopedLock lock (ioLock);

        if (midiInput != nullptr)
            midiInput->stop();

        midiInput.reset();
        midiOutput.reset();
    }

    {
        const std::lock_guard<std::mutex> lock (incomingSysExLock);
        incomingSysEx.clear();
    }

    {
        const std::lock_guard<std::mutex> lock (outgoingSysExLock);
        outgoingSysEx.clear();
    }

    releasePhysicalPorts();
    setStatus (ConnectionState::disconnected, "Disconnected");
    notify();
}

bool FantomMidiTransport::isConnected() const noexcept
{
    return connected.load (std::memory_order_acquire);
}

bool FantomMidiTransport::isBidirectionalOwner() const noexcept
{
    return bidirectionalOwner.load (std::memory_order_acquire);
}

FantomMidiTransport::Status FantomMidiTransport::getStatus() const
{
    return makeStatusSnapshot();
}

bool FantomMidiTransport::enqueueHostMidi (const juce::MidiBuffer& buffer,
                                       int targetChannel) noexcept
{
    bool acceptedAll = true;
    const auto generation = connectionGeneration.load (std::memory_order_acquire);

    for (const auto metadata : buffer)
    {
        if (! connected.load (std::memory_order_acquire)
            || metadata.numBytes < 1
            || metadata.numBytes > 3
            || metadata.data[0] == 0xf0)
        {
            droppedHostMessages.fetch_add (1, std::memory_order_relaxed);
            acceptedAll = false;
            continue;
        }

        ShortMidiPacket packet;
        packet.size = static_cast<std::uint8_t> (metadata.numBytes);
        packet.connectionGeneration = generation;

        for (int index = 0; index < metadata.numBytes; ++index)
            packet.bytes[static_cast<std::size_t> (index)] = metadata.data[index];

        packet.bytes[0] = routing::remapChannelStatus (packet.bytes[0], targetChannel);

        if (! hostToHardware.push (packet))
        {
            droppedHostMessages.fetch_add (1, std::memory_order_relaxed);
            acceptedAll = false;
        }
    }

    return acceptedAll;
}

int FantomMidiTransport::drainHardwareMidi (juce::MidiBuffer& destination,
                                        int maximumMessages) noexcept
{
    int appended = 0;
    int drained = 0;
    ShortMidiPacket packet;

    while (drained < juce::jmax (0, maximumMessages) && hardwareToHost.pop (packet))
    {
        ++drained;
        if (! connected.load (std::memory_order_acquire)
            || packet.connectionGeneration
                   != connectionGeneration.load (std::memory_order_acquire))
        {
            continue;
        }

        if (destination.addEvent (packet.bytes.data(), static_cast<int> (packet.size), 0))
        {
            ++appended;
        }
        else
        {
            droppedHardwareMessages.fetch_add (1, std::memory_order_relaxed);
        }
    }

    return appended;
}

bool FantomMidiTransport::enqueueSysEx (const juce::MidiMessage& message)
{
    if (bidirectionalOwner.load (std::memory_order_acquire))
        return enqueueSysExLocal (message);

    const std::lock_guard<std::mutex> ownerGuard (physicalOwnerLock);
    const auto clientStatus = makeStatusSnapshot();
    if (! connected.load (std::memory_order_acquire)
        || physicalOwner == nullptr || physicalOwner == this
        || ! physicalOwner->connected.load (std::memory_order_acquire)
        || ! physicalOwner->bidirectionalOwner.load (std::memory_order_acquire))
    {
        droppedOutgoingSysEx.fetch_add (1, std::memory_order_relaxed);
        queueNotification (statusNotification);
        return false;
    }
    const auto ownerStatus = physicalOwner->makeStatusSnapshot();
    if (ownerStatus.inputIdentifier != clientStatus.inputIdentifier
        || ownerStatus.outputIdentifier != clientStatus.outputIdentifier)
    {
        droppedOutgoingSysEx.fetch_add (1, std::memory_order_relaxed);
        setStatus (ConnectionState::error,
                   "Shared FANTOM session endpoints changed; reconnect this instance",
                   clientStatus.inputIdentifier,
                   clientStatus.outputIdentifier);
        return false;
    }
    return physicalOwner->enqueueSysExLocal (message);
}

bool FantomMidiTransport::enqueueSysExLocal (const juce::MidiMessage& message)
{
    if (! message.isSysEx() || ! connected.load (std::memory_order_acquire))
    {
        droppedOutgoingSysEx.fetch_add (1, std::memory_order_relaxed);
        queueNotification (statusNotification);
        return false;
    }

    const auto generation = connectionGeneration.load (std::memory_order_acquire);

    {
        const std::lock_guard<std::mutex> lock (outgoingSysExLock);

        if (! connected.load (std::memory_order_acquire)
            || generation != connectionGeneration.load (std::memory_order_acquire)
            || outgoingSysEx.size() >= maxOutgoingSysExMessages)
        {
            droppedOutgoingSysEx.fetch_add (1, std::memory_order_relaxed);
            queueNotification (statusNotification);
            return false;
        }

        outgoingSysEx.push_back ({ message, generation });
    }

    notify();
    return true;
}

bool FantomMidiTransport::enqueueSysExBatch (std::span<const juce::MidiMessage> messages)
{
    if (bidirectionalOwner.load (std::memory_order_acquire))
        return enqueueSysExBatchLocal (messages);

    const std::lock_guard<std::mutex> ownerGuard (physicalOwnerLock);
    const auto clientStatus = makeStatusSnapshot();
    if (! connected.load (std::memory_order_acquire)
        || physicalOwner == nullptr || physicalOwner == this
        || ! physicalOwner->connected.load (std::memory_order_acquire)
        || ! physicalOwner->bidirectionalOwner.load (std::memory_order_acquire))
    {
        droppedOutgoingSysEx.fetch_add (messages.size(), std::memory_order_relaxed);
        queueNotification (statusNotification);
        return false;
    }
    const auto ownerStatus = physicalOwner->makeStatusSnapshot();
    if (ownerStatus.inputIdentifier != clientStatus.inputIdentifier
        || ownerStatus.outputIdentifier != clientStatus.outputIdentifier)
    {
        droppedOutgoingSysEx.fetch_add (messages.size(), std::memory_order_relaxed);
        setStatus (ConnectionState::error,
                   "Shared FANTOM session endpoints changed; reconnect this instance",
                   clientStatus.inputIdentifier,
                   clientStatus.outputIdentifier);
        return false;
    }
    return physicalOwner->enqueueSysExBatchLocal (messages);
}

bool FantomMidiTransport::enqueueSysExBatchLocal (std::span<const juce::MidiMessage> messages)
{
    if (messages.empty())
        return true;

    if (! connected.load (std::memory_order_acquire)
        || std::any_of (messages.begin(), messages.end(), [] (const auto& message)
        {
            return ! message.isSysEx();
        }))
    {
        droppedOutgoingSysEx.fetch_add (messages.size(), std::memory_order_relaxed);
        queueNotification (statusNotification);
        return false;
    }

    const auto generation = connectionGeneration.load (std::memory_order_acquire);

    {
        const std::lock_guard<std::mutex> lock (outgoingSysExLock);
        if (! connected.load (std::memory_order_acquire)
            || generation != connectionGeneration.load (std::memory_order_acquire)
            || messages.size() > maxOutgoingSysExMessages - outgoingSysEx.size())
        {
            droppedOutgoingSysEx.fetch_add (messages.size(), std::memory_order_relaxed);
            queueNotification (statusNotification);
            return false;
        }

        for (const auto& message : messages)
            outgoingSysEx.push_back ({ message, generation });
    }

    notify();
    return true;
}

void FantomMidiTransport::setSysExMinimumIntervalMs (int milliseconds) noexcept
{
    sysExMinimumIntervalMs.store (juce::jlimit (1, 5000, milliseconds),
                                  std::memory_order_release);
    notify();
}

int FantomMidiTransport::getSysExMinimumIntervalMs() const noexcept
{
    return sysExMinimumIntervalMs.load (std::memory_order_acquire);
}

void FantomMidiTransport::handleIncomingMidiMessage (juce::MidiInput*,
                                                 const juce::MidiMessage& message)
{
    if (! connected.load (std::memory_order_acquire))
        return;

    const auto generation = connectionGeneration.load (std::memory_order_acquire);

    if (message.isSysEx())
    {
        broadcastIncomingSysEx (message);
        return;
    }

    const auto messageSize = message.getRawDataSize();

    if (messageSize < 1 || messageSize > 3)
    {
        droppedHardwareMessages.fetch_add (1, std::memory_order_relaxed);
        queueNotification (statusNotification);
        return;
    }

    ShortMidiPacket packet;
    packet.size = static_cast<std::uint8_t> (messageSize);
    packet.connectionGeneration = generation;

    for (int index = 0; index < messageSize; ++index)
        packet.bytes[static_cast<std::size_t> (index)] = message.getRawData()[index];

    if (! hardwareToHost.push (packet))
    {
        droppedHardwareMessages.fetch_add (1, std::memory_order_relaxed);
        queueNotification (statusNotification);
    }
}

void FantomMidiTransport::run()
{
    using Clock = std::chrono::steady_clock;
    auto nextSysExSend = Clock::now();

    while (! threadShouldExit())
    {
        bool didWork = false;
        ShortMidiPacket packet;

        // Bound each pass so a continuous note/CC stream cannot starve SysEx.
        for (int sent = 0; sent < 256 && hostToHardware.pop (packet); ++sent)
        {
            sendShortPacket (packet);
            didWork = true;
        }

        const auto now = Clock::now();

        if (now >= nextSysExSend)
        {
            QueuedSysEx queued;
            bool hasMessage = false;

            {
                const std::lock_guard<std::mutex> lock (outgoingSysExLock);

                if (! outgoingSysEx.empty())
                {
                    queued = std::move (outgoingSysEx.front());
                    outgoingSysEx.pop_front();
                    hasMessage = true;
                }
            }

            if (hasMessage)
            {
                if (sendSysExMessage (queued))
                {
                    nextSysExSend = Clock::now()
                                    + std::chrono::milliseconds (
                                          sysExMinimumIntervalMs.load (std::memory_order_acquire));
                }

                didWork = true;
            }
        }

        if (! didWork)
        {
            auto waitMilliseconds = 2;

            {
                const std::lock_guard<std::mutex> lock (outgoingSysExLock);

                if (! outgoingSysEx.empty() && Clock::now() < nextSysExSend)
                {
                    const auto remaining = std::chrono::duration<double, std::milli> (
                        nextSysExSend - Clock::now()).count();
                    waitMilliseconds = juce::jlimit (1, 5,
                                                     static_cast<int> (std::ceil (remaining)));
                }
            }

            wait (waitMilliseconds);
        }
    }
}

void FantomMidiTransport::handleAsyncUpdate()
{
    const auto notifications = pendingNotifications.exchange (0, std::memory_order_acq_rel);

    if ((notifications & statusNotification) != 0)
    {
        const auto snapshot = makeStatusSnapshot();
        listeners.call ([&snapshot] (Listener& listener)
        {
            listener.faMidiTransportStatusChanged (snapshot);
        });
    }

    if ((notifications & devicesNotification) != 0)
    {
        const auto snapshot = getDevices();
        listeners.call ([&snapshot] (Listener& listener)
        {
            listener.faMidiTransportDevicesChanged (snapshot);
        });
    }

    if ((notifications & sysExNotification) != 0)
    {
        std::deque<QueuedSysEx> pending;

        {
            const std::lock_guard<std::mutex> lock (incomingSysExLock);
            pending.swap (incomingSysEx);
        }

        for (const auto& queued : pending)
        {
            if (! connected.load (std::memory_order_acquire)
                || queued.connectionGeneration
                       != connectionGeneration.load (std::memory_order_acquire))
            {
                continue;
            }

            listeners.call ([&queued] (Listener& listener)
            {
                listener.faMidiTransportSysExReceived (queued.message);
            });
        }
    }

    if (pendingNotifications.load (std::memory_order_acquire) != 0)
        triggerAsyncUpdate();
}

void FantomMidiTransport::registerConnectedClient()
{
    const std::lock_guard<std::mutex> lock (connectedClientsLock);
    if (std::find (connectedClients.begin(), connectedClients.end(), this)
        == connectedClients.end())
    {
        connectedClients.push_back (this);
    }
}

void FantomMidiTransport::unregisterConnectedClient() noexcept
{
    const std::lock_guard<std::mutex> lock (connectedClientsLock);
    connectedClients.erase (
        std::remove (connectedClients.begin(), connectedClients.end(), this),
        connectedClients.end());
}

void FantomMidiTransport::broadcastIncomingSysEx (const juce::MidiMessage& message)
{
    const auto origin = makeStatusSnapshot();
    const std::lock_guard<std::mutex> lock (connectedClientsLock);
    for (auto* client : connectedClients)
    {
        if (client == nullptr || ! client->connected.load (std::memory_order_acquire))
            continue;
        const auto target = client->makeStatusSnapshot();
        if (target.inputIdentifier != origin.inputIdentifier
            || target.outputIdentifier != origin.outputIdentifier)
        {
            continue;
        }

        const auto generation = client->connectionGeneration.load (std::memory_order_acquire);
        bool queued = false;
        {
            const std::lock_guard<std::mutex> incomingGuard (client->incomingSysExLock);
            if (client->connected.load (std::memory_order_acquire)
                && generation == client->connectionGeneration.load (std::memory_order_acquire)
                && client->incomingSysEx.size() < maxIncomingSysExMessages)
            {
                client->incomingSysEx.push_back ({ message, generation });
                queued = true;
            }
        }

        if (queued)
            client->queueNotification (sysExNotification);
        else
        {
            client->droppedIncomingSysEx.fetch_add (1, std::memory_order_relaxed);
            client->queueNotification (statusNotification);
        }
    }
}

bool FantomMidiTransport::tryClaimPhysicalPorts()
{
    const std::lock_guard<std::mutex> lock (physicalOwnerLock);

    if (physicalOwner != nullptr && physicalOwner != this)
        return false;

    physicalOwner = this;
    return true;
}

void FantomMidiTransport::releasePhysicalPorts() noexcept
{
    const auto releasedStatus = makeStatusSnapshot();
    const std::lock_guard<std::mutex> ownerGuard (physicalOwnerLock);

    if (physicalOwner != this)
        return;

    physicalOwner = nullptr;

    // The old owner has already closed its input. Promote a still-connected
    // client with identical endpoints, so deleting Ableton's first plug-in
    // instance does not break SysEx for all remaining tracks.
    const std::lock_guard<std::mutex> clientsGuard (connectedClientsLock);
    for (auto* client : connectedClients)
    {
        if (client == nullptr || client == this
            || ! client->connected.load (std::memory_order_acquire))
            continue;

        const auto candidateStatus = client->makeStatusSnapshot();
        if (candidateStatus.inputIdentifier != releasedStatus.inputIdentifier
            || candidateStatus.outputIdentifier != releasedStatus.outputIdentifier)
            continue;

        if (client->promoteSharedClientToOwner (
                candidateStatus.inputIdentifier, candidateStatus.outputIdentifier))
        {
            physicalOwner = client;
            break;
        }
    }
}

bool FantomMidiTransport::promoteSharedClientToOwner (const juce::String& inputIdentifier,
                                                   const juce::String& outputIdentifier)
{
    if (! connected.load (std::memory_order_acquire)
        || bidirectionalOwner.load (std::memory_order_acquire))
        return false;

    auto newInput = juce::MidiInput::openDevice (inputIdentifier, this);
    if (newInput == nullptr)
    {
        setStatus (ConnectionState::sharedClientConnected,
                   "Shared FANTOM owner closed; reconnect to restore read-back",
                   inputIdentifier,
                   outputIdentifier);
        return false;
    }

    if (! isThreadRunning())
        startThread();
    if (! isThreadRunning())
        return false;

    {
        const juce::ScopedLock lock (ioLock);
        if (! connected.load (std::memory_order_acquire) || midiOutput == nullptr)
            return false;
        midiInput = std::move (newInput);
        bidirectionalOwner.store (true, std::memory_order_release);
        midiInput->start();
    }

    setStatus (ConnectionState::connected,
               "Connected (shared FANTOM owner transferred)",
               inputIdentifier,
               outputIdentifier);
    notify();
    return true;
}

void FantomMidiTransport::setStatus (ConnectionState state,
                                 juce::String message,
                                 juce::String inputIdentifier,
                                 juce::String outputIdentifier)
{
    {
        const juce::ScopedLock lock (stateLock);
        status.state = state;
        status.message = std::move (message);
        status.inputIdentifier = std::move (inputIdentifier);
        status.outputIdentifier = std::move (outputIdentifier);
    }

    queueNotification (statusNotification);
}

FantomMidiTransport::Status FantomMidiTransport::makeStatusSnapshot() const
{
    Status snapshot;

    {
        const juce::ScopedLock lock (stateLock);
        snapshot = status;
    }

    snapshot.droppedHostMessages = droppedHostMessages.load (std::memory_order_relaxed);
    snapshot.droppedHardwareMessages = droppedHardwareMessages.load (std::memory_order_relaxed);
    snapshot.droppedIncomingSysEx = droppedIncomingSysEx.load (std::memory_order_relaxed);
    snapshot.droppedOutgoingSysEx = droppedOutgoingSysEx.load (std::memory_order_relaxed);
    return snapshot;
}

bool FantomMidiTransport::sendShortPacket (const ShortMidiPacket& packet)
{
    if (! connected.load (std::memory_order_acquire)
        || packet.connectionGeneration
               != connectionGeneration.load (std::memory_order_acquire))
    {
        return false;
    }

    const juce::MidiMessage message (packet.bytes.data(), static_cast<int> (packet.size), 0.0);
    const juce::ScopedLock lock (ioLock);

    if (midiOutput == nullptr
        || ! connected.load (std::memory_order_acquire)
        || packet.connectionGeneration
               != connectionGeneration.load (std::memory_order_acquire))
    {
        return false;
    }

    midiOutput->sendMessageNow (message);
    return true;
}

bool FantomMidiTransport::sendSysExMessage (const QueuedSysEx& queued)
{
    if (! connected.load (std::memory_order_acquire)
        || queued.connectionGeneration
               != connectionGeneration.load (std::memory_order_acquire))
    {
        return false;
    }

    const juce::ScopedLock lock (ioLock);

    if (midiOutput == nullptr
        || ! connected.load (std::memory_order_acquire)
        || queued.connectionGeneration
               != connectionGeneration.load (std::memory_order_acquire))
    {
        return false;
    }

    midiOutput->sendMessageNow (queued.message);
    return true;
}

void FantomMidiTransport::queueNotification (std::uint32_t flags) noexcept
{
    pendingNotifications.fetch_or (flags, std::memory_order_release);
    triggerAsyncUpdate();
}

} // namespace fantom0
