#pragma once

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_audio_devices/juce_audio_devices.h>
#include <juce_core/juce_core.h>
#include <juce_events/juce_events.h>

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <span>
#include <vector>

namespace fantom0
{

/** Connects one plug-in instance to the process-wide Roland FANTOM session.

    The first connected transport owns MIDI input and the shared SysEx queue.
    Later instances open their own MIDI output for realtime track data, proxy
    SysEx through the owner, and receive the owner's replies on the message
    thread. This avoids duplicated hardware-input MIDI while allowing multiple
    Ableton tracks to address different FA Parts concurrently.

    enqueueHostMidi() and drainHardwareMidi() are the only audio-thread APIs.
    They use fixed-size SPSC queues and never lock or allocate. Before calling
    drainHardwareMidi(), the caller must reserve enough space in the destination
    juce::MidiBuffer outside the audio callback (recommendedMidiBufferBytes is a
    conservative bound); juce::MidiBuffer itself may allocate if it is not
    pre-sized. SysEx is deliberately excluded from the realtime queues.
*/
class FantomMidiTransport final : private juce::MidiInputCallback,
                              private juce::Thread,
                              private juce::AsyncUpdater
{
public:
    static_assert (std::atomic<std::size_t>::is_always_lock_free
                       && std::atomic<std::uint64_t>::is_always_lock_free,
                   "FantomMidiTransport realtime queues require lock-free native atomics");

    enum class ConnectionState
    {
        disconnected,
        connecting,
        connected,
        sharedClientConnected,
        ownedByAnotherInstance,
        error
    };

    struct DeviceList
    {
        juce::Array<juce::MidiDeviceInfo> inputs;
        juce::Array<juce::MidiDeviceInfo> outputs;
        std::uint64_t revision = 0;
    };

    struct Status
    {
        ConnectionState state = ConnectionState::disconnected;
        juce::String message;
        juce::String inputIdentifier;
        juce::String outputIdentifier;
        std::uint64_t droppedHostMessages = 0;
        std::uint64_t droppedHardwareMessages = 0;
        std::uint64_t droppedIncomingSysEx = 0;
        std::uint64_t droppedOutgoingSysEx = 0;
    };

    class Listener
    {
    public:
        virtual ~Listener() = default;

        /** All listener methods are invoked on the JUCE message thread. */
        virtual void faMidiTransportStatusChanged (const Status&) {}
        virtual void faMidiTransportDevicesChanged (const DeviceList&) {}
        virtual void faMidiTransportSysExReceived (const juce::MidiMessage&) {}
    };

    static constexpr std::size_t shortMidiQueueCapacity = 2048;
    static constexpr int recommendedMidiBufferBytes = 2048;
    static constexpr int defaultSysExMinimumIntervalMs = 20;

    FantomMidiTransport();
    ~FantomMidiTransport() override;

    void addListener (Listener*);
    void removeListener (Listener*);

    /** Re-enumerates OS MIDI endpoints. Never call from the audio thread. */
    DeviceList refreshDevices();
    DeviceList getDevices() const;

    /** Opens both endpoints atomically from the caller's perspective.

        Identifiers are juce::MidiDeviceInfo::identifier values. No fallback to
        similarly named or default ports is attempted. Never call from the audio
        thread.
    */
    bool connect (const juce::String& inputIdentifier,
                  const juce::String& outputIdentifier);
    void disconnect();

    [[nodiscard]] bool isConnected() const noexcept;
    [[nodiscard]] bool isBidirectionalOwner() const noexcept;
    [[nodiscard]] Status getStatus() const;

    /** Audio thread: queues complete 1--3 byte MIDI messages for the hardware.

        SysEx/long messages are rejected. Returns false if any event was rejected
        or the fixed queue was full. Accepted events are sent later by the worker
        thread, never by the audio thread.
    */
    bool enqueueHostMidi (const juce::MidiBuffer&, int targetChannel = 0) noexcept;

    /** Audio thread: appends hardware short MIDI at sample offset zero.

        Returns the number of appended messages. The destination must have been
        pre-sized outside the audio thread; see recommendedMidiBufferBytes.
    */
    int drainHardwareMidi (juce::MidiBuffer&, int maximumMessages = 128) noexcept;

    /** Non-realtime API: copies and queues one complete SysEx message.

        Sending always occurs on the worker thread and is rate-limited. This
        method may lock and allocate and must never be called by the audio thread.
    */
    bool enqueueSysEx (const juce::MidiMessage&);
    /** Atomically appends a group of SysEx messages or appends none of them. */
    bool enqueueSysExBatch (std::span<const juce::MidiMessage> messages);
    void setSysExMinimumIntervalMs (int milliseconds) noexcept;
    [[nodiscard]] int getSysExMinimumIntervalMs() const noexcept;

private:
    struct ShortMidiPacket
    {
        std::array<std::uint8_t, 3> bytes {};
        std::uint8_t size = 0;
        std::uint64_t connectionGeneration = 0;
    };

    struct QueuedSysEx
    {
        juce::MidiMessage message;
        std::uint64_t connectionGeneration = 0;
    };

    template <typename Item, std::size_t Capacity>
    class SpscFifo
    {
        static_assert (Capacity > 0 && (Capacity & (Capacity - 1)) == 0,
                       "SPSC capacity must be a power of two");

    public:
        bool push (const Item& item) noexcept
        {
            const auto write = writePosition.load (std::memory_order_relaxed);
            const auto read = readPosition.load (std::memory_order_acquire);

            if (write - read >= Capacity)
                return false;

            storage[write & (Capacity - 1)] = item;
            writePosition.store (write + 1, std::memory_order_release);
            return true;
        }

        bool pop (Item& item) noexcept
        {
            const auto read = readPosition.load (std::memory_order_relaxed);
            const auto write = writePosition.load (std::memory_order_acquire);

            if (read == write)
                return false;

            item = storage[read & (Capacity - 1)];
            readPosition.store (read + 1, std::memory_order_release);
            return true;
        }

    private:
        std::array<Item, Capacity> storage {};
        alignas (64) std::atomic<std::size_t> writePosition { 0 };
        alignas (64) std::atomic<std::size_t> readPosition { 0 };
    };

    void handleIncomingMidiMessage (juce::MidiInput*,
                                    const juce::MidiMessage&) override;
    void run() override;
    void handleAsyncUpdate() override;

    bool tryClaimPhysicalPorts();
    void releasePhysicalPorts() noexcept;
    bool promoteSharedClientToOwner (const juce::String& inputIdentifier,
                                     const juce::String& outputIdentifier);
    bool connectAsSharedClient (const juce::String& inputIdentifier,
                                const juce::String& outputIdentifier);
    bool enqueueSysExLocal (const juce::MidiMessage&);
    bool enqueueSysExBatchLocal (std::span<const juce::MidiMessage> messages);
    void registerConnectedClient();
    void unregisterConnectedClient() noexcept;
    void broadcastIncomingSysEx (const juce::MidiMessage&);
    void setStatus (ConnectionState,
                    juce::String message,
                    juce::String inputIdentifier = {},
                    juce::String outputIdentifier = {});
    [[nodiscard]] Status makeStatusSnapshot() const;
    bool sendShortPacket (const ShortMidiPacket&);
    bool sendSysExMessage (const QueuedSysEx&);
    void queueNotification (std::uint32_t flags) noexcept;

    static constexpr std::size_t maxIncomingSysExMessages = 256;
    static constexpr std::size_t maxOutgoingSysExMessages = 256;
    static constexpr std::uint32_t statusNotification = 1u << 0u;
    static constexpr std::uint32_t devicesNotification = 1u << 1u;
    static constexpr std::uint32_t sysExNotification = 1u << 2u;

    mutable juce::CriticalSection stateLock;
    DeviceList devices;
    Status status;
    juce::ThreadSafeListenerList<Listener> listeners;

    juce::CriticalSection ioLock;
    std::unique_ptr<juce::MidiInput> midiInput;
    std::unique_ptr<juce::MidiOutput> midiOutput;

    SpscFifo<ShortMidiPacket, shortMidiQueueCapacity> hostToHardware;
    SpscFifo<ShortMidiPacket, shortMidiQueueCapacity> hardwareToHost;

    std::mutex incomingSysExLock;
    std::deque<QueuedSysEx> incomingSysEx;
    std::mutex outgoingSysExLock;
    std::deque<QueuedSysEx> outgoingSysEx;

    std::atomic<bool> connected { false };
    std::atomic<bool> bidirectionalOwner { false };
    std::atomic<std::uint64_t> connectionGeneration { 0 };
    std::atomic<int> sysExMinimumIntervalMs { defaultSysExMinimumIntervalMs };
    std::atomic<std::uint32_t> pendingNotifications { 0 };
    std::atomic<std::uint64_t> droppedHostMessages { 0 };
    std::atomic<std::uint64_t> droppedHardwareMessages { 0 };
    std::atomic<std::uint64_t> droppedIncomingSysEx { 0 };
    std::atomic<std::uint64_t> droppedOutgoingSysEx { 0 };

    static std::mutex physicalOwnerLock;
    static FantomMidiTransport* physicalOwner;
    static std::mutex connectedClientsLock;
    static std::vector<FantomMidiTransport*> connectedClients;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (FantomMidiTransport)
};

} // namespace fantom0
