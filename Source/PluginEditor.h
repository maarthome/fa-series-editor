#pragma once

#include "Core/FantomToneCatalog.h"
#include "ParameterPage.h"
#include "PluginProcessor.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <array>
#include <memory>
#include <vector>

class Fantom0EditorAudioProcessorEditor final
    : public juce::AudioProcessorEditor,
      private Fantom0EditorAudioProcessor::Listener,
      private juce::Timer {
public:
    explicit Fantom0EditorAudioProcessorEditor(Fantom0EditorAudioProcessor&);
    ~Fantom0EditorAudioProcessorEditor() override;

    void paint(juce::Graphics&) override;
    void resized() override;

private:
    using SliderAttachment = juce::AudioProcessorValueTreeState::SliderAttachment;
    using ButtonAttachment = juce::AudioProcessorValueTreeState::ButtonAttachment;
    using ComboAttachment = juce::AudioProcessorValueTreeState::ComboBoxAttachment;

    void fantomStatusChanged() override;
    void fantomLogChanged() override;
    void timerCallback() override;
    void configureSlider(juce::Slider&, juce::Label&, const juce::String& labelText);
    void refreshPortLists();
    void refreshStatus();
    void rebuildZoneAttachments();
    void selectTrackPart(int zoneIndex);
    void refreshZoneButtons();
    void rebuildToneResults(bool selectCurrentTone);
    void refreshCurrentToneLabel();
    void refreshToneNavigation();
    void applyTone(const fantom0::tones::ToneEntry&);
    void stepTone(int direction);
    [[nodiscard]] const fantom0::tones::ToneEntry* selectedToneEntry() const;
    void showPushConfirmation();
    juce::String selectedInputIdentifier() const;
    juce::String selectedOutputIdentifier() const;

    Fantom0EditorAudioProcessor& processor;
    juce::LookAndFeel_V4 lookAndFeel;

    juce::Label titleLabel;
    juce::Label subtitleLabel;
    juce::Label statusLabel;
    juce::Label deviceLabel;
    juce::Label snapshotLabel;
    juce::Label errorLabel;
    juce::Label inputLabel;
    juce::Label outputLabel;
    juce::Label zoneLabel;

    juce::ComboBox inputCombo;
    juce::ComboBox outputCombo;
    std::array<juce::TextButton, 16> zoneButtons;
    juce::TextButton refreshButton { "Rescan" };
    juce::TextButton connectButton { "Connect" };
    juce::TextButton identifyButton { "Identify" };
    juce::TextButton pullButton { "Pull from FANTOM" };
    juce::TextButton pushButton { "Push to FANTOM" };
    juce::TextButton panicButton { "Panic" };
    juce::ToggleButton liveWriteButton { "Live Write" };

    juce::Label currentToneLabel;
    juce::ComboBox toneGroupCombo;
    juce::TextEditor toneSearchEditor;
    juce::ComboBox toneResultCombo;
    juce::TextButton tonePreviousButton { "<" };
    juce::TextButton toneNextButton { ">" };
    juce::Label tonePositionLabel;
    juce::TextButton toneLoadButton { "Load Tone" };

    // Tabs. Tab 0 keeps the original large-knob page exactly as it was; the
    // rest are generated from the address-map table.
    static constexpr int kTabCount = 6;
    std::array<juce::TextButton, kTabCount> tabButtons;
    std::array<std::unique_ptr<ParameterPage>, kTabCount> tabPages;
    int activeTab { 0 };
    juce::Rectangle<int> tabStrip;
    void setActiveTab(int index);
    void layOutTabContent();

    juce::Slider levelSlider;
    juce::Slider panSlider;
    juce::Slider cutoffSlider;
    juce::Slider resonanceSlider;
    juce::Slider attackSlider;
    juce::Slider decaySlider;
    juce::Slider releaseSlider;
    juce::Slider reverbSendSlider;
    juce::Slider chorusSendSlider;
    juce::ToggleButton muteButton { "Mute Zone" };
    juce::Label levelLabel;
    juce::Label panLabel;
    juce::Label cutoffLabel;
    juce::Label resonanceLabel;
    juce::Label attackLabel;
    juce::Label decayLabel;
    juce::Label releaseLabel;
    juce::Label reverbSendLabel;
    juce::Label chorusSendLabel;

    juce::ToggleButton reverbSwitch { "Scene Reverb" };
    juce::ComboBox reverbTypeCombo;
    juce::Label reverbTypeLabel;
    juce::TextEditor logEditor;

    std::unique_ptr<SliderAttachment> levelAttachment;
    std::unique_ptr<SliderAttachment> panAttachment;
    std::unique_ptr<SliderAttachment> cutoffAttachment;
    std::unique_ptr<SliderAttachment> resonanceAttachment;
    std::unique_ptr<SliderAttachment> attackAttachment;
    std::unique_ptr<SliderAttachment> decayAttachment;
    std::unique_ptr<SliderAttachment> releaseAttachment;
    std::unique_ptr<SliderAttachment> reverbSendAttachment;
    std::unique_ptr<SliderAttachment> chorusSendAttachment;
    std::unique_ptr<ButtonAttachment> muteAttachment;
    std::unique_ptr<ButtonAttachment> reverbSwitchAttachment;
    std::unique_ptr<ComboAttachment> reverbTypeAttachment;
    std::unique_ptr<ButtonAttachment> liveWriteAttachment;

    std::vector<juce::MidiDeviceInfo> inputDevices;
    std::vector<juce::MidiDeviceInfo> outputDevices;
    std::vector<const fantom0::tones::ToneEntry*> toneResultEntries;
    bool lastSelectedZoneValid {};
    int attachedPart { -1 };
    juce::Rectangle<int> connectionPanel;
    juce::Rectangle<int> zonePanel;
    juce::Rectangle<int> tonePanel;
    juce::Rectangle<int> editorPanel;
    juce::Rectangle<int> logPanel;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(Fantom0EditorAudioProcessorEditor)
};
