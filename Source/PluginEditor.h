#pragma once

#include "Core/FaToneCatalog.h"
#include "PluginProcessor.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <array>
#include <memory>
#include <vector>

class FA07EditorAudioProcessorEditor final
    : public juce::AudioProcessorEditor,
      private FA07EditorAudioProcessor::Listener,
      private juce::Timer {
public:
    explicit FA07EditorAudioProcessorEditor(FA07EditorAudioProcessor&);
    ~FA07EditorAudioProcessorEditor() override;

    void paint(juce::Graphics&) override;
    void resized() override;

private:
    using SliderAttachment = juce::AudioProcessorValueTreeState::SliderAttachment;
    using ButtonAttachment = juce::AudioProcessorValueTreeState::ButtonAttachment;
    using ComboAttachment = juce::AudioProcessorValueTreeState::ComboBoxAttachment;

    void fa07StatusChanged() override;
    void fa07LogChanged() override;
    void timerCallback() override;
    void configureSlider(juce::Slider&, juce::Label&, const juce::String& labelText);
    void refreshPortLists();
    void refreshStatus();
    void rebuildPartAttachments();
    void selectTrackPart(int partIndex);
    void refreshPartButtons();
    void rebuildToneResults(bool selectCurrentTone);
    void refreshCurrentToneLabel();
    void refreshToneNavigation();
    void applyTone(const fa07::tones::ToneEntry&);
    void stepTone(int direction);
    [[nodiscard]] const fa07::tones::ToneEntry* selectedToneEntry() const;
    void showPushConfirmation();
    juce::String selectedInputIdentifier() const;
    juce::String selectedOutputIdentifier() const;

    FA07EditorAudioProcessor& processor;
    juce::LookAndFeel_V4 lookAndFeel;

    juce::Label titleLabel;
    juce::Label subtitleLabel;
    juce::Label statusLabel;
    juce::Label deviceLabel;
    juce::Label snapshotLabel;
    juce::Label errorLabel;
    juce::Label inputLabel;
    juce::Label outputLabel;
    juce::Label partLabel;

    juce::ComboBox inputCombo;
    juce::ComboBox outputCombo;
    std::array<juce::TextButton, 16> partButtons;
    juce::TextButton refreshButton { "Rescan" };
    juce::TextButton connectButton { "Connect" };
    juce::TextButton identifyButton { "Identify" };
    juce::TextButton pullButton { "Pull from FA" };
    juce::TextButton pushButton { "Push to FA" };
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

    juce::Slider levelSlider;
    juce::Slider panSlider;
    juce::Slider cutoffSlider;
    juce::Slider resonanceSlider;
    juce::Slider attackSlider;
    juce::Slider releaseSlider;
    juce::Slider reverbSendSlider;
    juce::ToggleButton muteButton { "Mute Part" };
    juce::Label levelLabel;
    juce::Label panLabel;
    juce::Label cutoffLabel;
    juce::Label resonanceLabel;
    juce::Label attackLabel;
    juce::Label releaseLabel;
    juce::Label reverbSendLabel;

    juce::ToggleButton reverbSwitch { "Studio Reverb" };
    juce::ComboBox reverbTypeCombo;
    juce::Label reverbTypeLabel;
    juce::TextEditor logEditor;

    std::unique_ptr<SliderAttachment> levelAttachment;
    std::unique_ptr<SliderAttachment> panAttachment;
    std::unique_ptr<SliderAttachment> cutoffAttachment;
    std::unique_ptr<SliderAttachment> resonanceAttachment;
    std::unique_ptr<SliderAttachment> attackAttachment;
    std::unique_ptr<SliderAttachment> releaseAttachment;
    std::unique_ptr<SliderAttachment> reverbSendAttachment;
    std::unique_ptr<ButtonAttachment> muteAttachment;
    std::unique_ptr<ButtonAttachment> reverbSwitchAttachment;
    std::unique_ptr<ComboAttachment> reverbTypeAttachment;
    std::unique_ptr<ButtonAttachment> liveWriteAttachment;

    std::vector<juce::MidiDeviceInfo> inputDevices;
    std::vector<juce::MidiDeviceInfo> outputDevices;
    std::vector<const fa07::tones::ToneEntry*> toneResultEntries;
    bool lastSelectedPartValid {};
    int attachedPart { -1 };
    juce::Rectangle<int> connectionPanel;
    juce::Rectangle<int> partPanel;
    juce::Rectangle<int> tonePanel;
    juce::Rectangle<int> editorPanel;
    juce::Rectangle<int> logPanel;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(FA07EditorAudioProcessorEditor)
};
