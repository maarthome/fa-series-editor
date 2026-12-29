#pragma once

#include "Core/FantomEngines.h"
#include "Core/FantomSceneBlocks.h"

#include <juce_audio_devices/juce_audio_devices.h>
#include <juce_audio_processors/juce_audio_processors.h>

#include <cstdint>
#include <memory>
#include <vector>

class Fantom0EditorAudioProcessor final
    : public juce::AudioProcessor,
      private juce::AudioProcessorValueTreeState::Listener,
      private juce::Timer {
public:
    enum class ZoneParameter {
        toneBankMsb,
        toneBankLsb,
        toneProgram,
        level,
        pan,
        cutoff,
        resonance,
        attack,
        decay,
        release,
        mute,
        reverbSend,
        chorusSend
    };

    struct ToneSelection final {
        int msb {};
        int lsb {};
        int program {}; // Raw MIDI/SysEx value: 0..127 (displayed PC is 1..128).
    };

    struct UiStatus final {
        bool connected {};
        bool identified {};
        bool selectedZoneValid {};
        bool reverbValid {};
        bool snapshotMatchesDevice {};
        bool pushInProgress {};
        bool identifying {};
        bool pulling {};
        bool liveWriteEnabled {};
        int selectedZoneIndex {};
        int selectedZoneReceiveChannel { 1 };
        bool receiveChannelVerified {};
        bool selectedZoneSwitchOn { true };
        std::uint16_t validZonesMask {};
        juce::String connectionText { "Disconnected" };
        juce::String deviceText { "No FANTOM detected" };
        juce::String snapshotText { "No hardware snapshot" };
        juce::String lastError {};
        juce::String sceneName {};
    };

    class Listener {
    public:
        virtual ~Listener() = default;
        virtual void fantomStatusChanged() = 0;
        virtual void fantomLogChanged() = 0;
    };

    Fantom0EditorAudioProcessor();
    ~Fantom0EditorAudioProcessor() override;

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

    [[nodiscard]] static juce::String zoneParameterId(int zoneIndex, ZoneParameter parameter);
    [[nodiscard]] static juce::String reverbSwitchParameterId();
    [[nodiscard]] static juce::String reverbTypeParameterId();
    [[nodiscard]] static juce::String liveWriteParameterId();

    [[nodiscard]] std::vector<juce::MidiDeviceInfo> availableMidiInputs() const;
    [[nodiscard]] std::vector<juce::MidiDeviceInfo> availableMidiOutputs() const;
    void refreshMidiDevices();
    bool connectMidi(const juce::String& inputIdentifier, const juce::String& outputIdentifier);
    void disconnectMidi();
    void requestIdentity();
    void pullSelectedZoneFromDevice();
    void pushSelectedSnapshotToDevice();
    bool selectToneForSelectedPart(int msb, int lsb, int rawProgram);
    void panic();

    // Deep Scene parameters: everything in the generated table that is not an
    // automatable plug-in parameter. Values are read from the raw block bytes
    // the instrument returned, and written straight to the Temporary Scene.
    // partial selects one of a tone's four partials and is ignored by blocks
    // that are not partial-scoped.
    [[nodiscard]] bool sceneBlockValid(fantom0::blocks::BlockId block, int zone,
                                       int partial = 0) const;
    [[nodiscard]] int sceneParameterValue(fantom0::blocks::BlockId block, int zone,
                                          std::uint32_t offset, std::uint8_t byteCount,
                                          int partial = 0) const;
    bool writeSceneParameter(fantom0::blocks::BlockId block, int zone,
                             std::uint32_t offset, std::uint8_t byteCount, int value,
                             int partial = 0);

    // Reads the selected zone's whole Temporary Tone. Separate from Pull
    // because it is about 2 KB that only the tone pages need.
    void pullSelectedZoneTone();
    [[nodiscard]] bool selectedZoneToneLoaded() const;

    // Which engine the selected zone's tone belongs to. Only Z-Core can be
    // edited; the rest live in other temporary areas with their own layouts.
    [[nodiscard]] fantom0::engines::ToneEngine selectedZoneEngine() const;

    void setSelectedZoneIndex(int zeroBasedPart);
    [[nodiscard]] int selectedZoneIndex() const noexcept;
    [[nodiscard]] ToneSelection selectedZoneTone() const;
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

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(Fantom0EditorAudioProcessor)
};
