#pragma once

#include <juce_audio_devices/juce_audio_devices.h>
#include <juce_audio_processors/juce_audio_processors.h>

#include <cstdint>
#include <memory>
#include <vector>

class FA07EditorAudioProcessor final
    : public juce::AudioProcessor,
      private juce::AudioProcessorValueTreeState::Listener,
      private juce::Timer {
public:
    enum class PartParameter {
        toneBankMsb,
        toneBankLsb,
        toneProgram,
        level,
        pan,
        cutoff,
        resonance,
        attack,
        release,
        mute,
        reverbSend
    };

    struct ToneSelection final {
        int msb {};
        int lsb {};
        int program {}; // Raw MIDI/SysEx value: 0..127 (displayed PC is 1..128).
    };

    struct UiStatus final {
        bool connected {};
        bool identified {};
        bool selectedPartValid {};
        bool reverbValid {};
        bool snapshotMatchesDevice {};
        bool pushInProgress {};
        bool identifying {};
        bool pulling {};
        bool liveWriteEnabled {};
        int selectedPartIndex {};
        int selectedPartReceiveChannel { 1 };
        bool receiveChannelVerified {};
        bool selectedPartSwitchOn { true };
        std::uint16_t validPartsMask {};
        juce::String connectionText { "Disconnected" };
        juce::String deviceText { "No FA detected" };
        juce::String snapshotText { "No hardware snapshot" };
        juce::String lastError {};
    };

    class Listener {
    public:
        virtual ~Listener() = default;
        virtual void fa07StatusChanged() = 0;
        virtual void fa07LogChanged() = 0;
    };

    FA07EditorAudioProcessor();
    ~FA07EditorAudioProcessor() override;

    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;
    bool isBusesLayoutSupported(const BusesLayout& layouts) const override;
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    [[nodiscard]] juce::AudioProcessorEditor* createEditor() override;
    [[nodiscard]] bool hasEditor() const override { return true; }

    [[nodiscard]] const juce::String getName() const override;
    [[nodiscard]] bool acceptsMidi() const override { return true; }
    [[nodiscard]] bool producesMidi() const override { return true; }
    [[nodiscard]] bool isMidiEffect() const override { return false; }
    [[nodiscard]] double getTailLengthSeconds() const override { return 0.0; }

    [[nodiscard]] int getNumPrograms() override { return 1; }
    [[nodiscard]] int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    [[nodiscard]] const juce::String getProgramName(int) override { return {}; }
    void changeProgramName(int, const juce::String&) override {}

    void getStateInformation(juce::MemoryBlock& destinationData) override;
    void setStateInformation(const void* data, int sizeInBytes) override;

    [[nodiscard]] juce::AudioProcessorValueTreeState& parameters() noexcept { return state_; }
    [[nodiscard]] const juce::AudioProcessorValueTreeState& parameters() const noexcept { return state_; }

    [[nodiscard]] static juce::String partParameterId(int partIndex, PartParameter parameter);
    [[nodiscard]] static juce::String reverbSwitchParameterId();
    [[nodiscard]] static juce::String reverbTypeParameterId();
    [[nodiscard]] static juce::String liveWriteParameterId();

    [[nodiscard]] std::vector<juce::MidiDeviceInfo> availableMidiInputs() const;
    [[nodiscard]] std::vector<juce::MidiDeviceInfo> availableMidiOutputs() const;
    void refreshMidiDevices();
    bool connectMidi(const juce::String& inputIdentifier, const juce::String& outputIdentifier);
    void disconnectMidi();
    void requestIdentity();
    void pullSelectedPartFromFA();
    void pushSelectedSnapshotToFA();
    bool selectToneForSelectedPart(int msb, int lsb, int rawProgram);
    void panic();

    void setSelectedPartIndex(int zeroBasedPart);
    [[nodiscard]] int selectedPartIndex() const noexcept;
    [[nodiscard]] ToneSelection selectedPartTone() const;
    [[nodiscard]] UiStatus uiStatus() const;
    [[nodiscard]] juce::String diagnosticLog() const;
    [[nodiscard]] juce::String desiredInputIdentifier() const;
    [[nodiscard]] juce::String desiredOutputIdentifier() const;

    void addListener(Listener* listener);
    void removeListener(Listener* listener);

    static juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();

private:
    class Impl;
    juce::AudioProcessorValueTreeState state_;
    std::unique_ptr<Impl> impl_;

    void parameterChanged(const juce::String& parameterID, float newValue) override;
    void timerCallback() override;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(FA07EditorAudioProcessor)
};
