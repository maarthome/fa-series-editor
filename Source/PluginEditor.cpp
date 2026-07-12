#include "PluginEditor.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <array>
#include <cstdint>
#include <optional>
#include <string_view>

namespace {

constexpr auto background = 0xff101318;
constexpr auto panel = 0xff191e26;
constexpr auto panelBorder = 0xff303846;
constexpr auto primary = 0xff57d3a4;
constexpr auto warning = 0xffffb454;
constexpr auto danger = 0xffff6b6b;
constexpr auto text = 0xffeef3f7;
constexpr auto mutedText = 0xff93a1b1;
constexpr std::int64_t maxUserToneCsvBytes = 4 * 1024 * 1024;

juce::String utf8(std::string_view textValue)
{
    return juce::String::fromUTF8(textValue.data(), static_cast<int>(textValue.size()));
}

void applyLocalToneNameOverlay()
{
    if (fa07::tones::factoryToneCsvOverlayApplied())
        return;

    const auto csvFile = juce::File::getSpecialLocation(juce::File::windowsLocalAppData)
        .getChildFile("FA Series Editor")
        .getChildFile("tones.csv");
    if (!csvFile.existsAsFile())
        return;

    const auto size = csvFile.getSize();
    if (size <= 0 || size > maxUserToneCsvBytes)
        return;

    const auto csv = csvFile.loadFileAsString().toStdString();
    static_cast<void>(fa07::tones::applyFactoryToneCsvOverlay(csv));
}

bool toneMatchesFilter(const fa07::tones::ToneEntry& entry, int filterId)
{
    using fa07::tones::ToneGroup;
    using fa07::tones::ToneType;
    switch (filterId) {
    case 2: return entry.group == ToneGroup::superNatural && entry.type == ToneType::acousticTone;
    case 3: return entry.group == ToneGroup::superNatural && entry.type == ToneType::synthTone;
    case 4: return entry.group == ToneGroup::superNatural && entry.type == ToneType::drumKit;
    case 5: return entry.group == ToneGroup::pcm && entry.type == ToneType::synthTone;
    case 6: return entry.group == ToneGroup::pcm && entry.type == ToneType::drumKit;
    case 7: return entry.group == ToneGroup::gm2 && entry.type == ToneType::tone;
    case 8: return entry.group == ToneGroup::gm2 && entry.type == ToneType::drumKit;
    default: return true;
    }
}

juce::String toneKind(const fa07::tones::ToneEntry& entry)
{
    using fa07::tones::ToneGroup;
    using fa07::tones::ToneType;
    if (entry.group == ToneGroup::superNatural)
        return entry.type == ToneType::acousticTone ? "SN-A"
            : (entry.type == ToneType::drumKit ? "SN-D" : "SN-S");
    if (entry.group == ToneGroup::pcm)
        return entry.type == ToneType::drumKit ? "PCM-D" : "PCM-S";
    return entry.type == ToneType::drumKit ? "GM2-D" : "GM2";
}

void drawPanel(juce::Graphics& graphics, juce::Rectangle<int> bounds, const juce::String& title)
{
    graphics.setColour(juce::Colour(panel));
    graphics.fillRoundedRectangle(bounds.toFloat(), 9.0f);
    graphics.setColour(juce::Colour(panelBorder));
    graphics.drawRoundedRectangle(bounds.toFloat().reduced(0.5f), 9.0f, 1.0f);
    graphics.setColour(juce::Colour(mutedText));
    graphics.setFont(juce::FontOptions(13.0f, juce::Font::bold));
    graphics.drawText(title.toUpperCase(), bounds.removeFromTop(26).reduced(12, 0),
                      juce::Justification::centredLeft);
}

} // namespace

FA07EditorAudioProcessorEditor::FA07EditorAudioProcessorEditor(FA07EditorAudioProcessor& processorIn)
    : AudioProcessorEditor(&processorIn), processor(processorIn)
{
    applyLocalToneNameOverlay();
    setOpaque(true);
    setResizable(true, true);
    setResizeLimits(1040, 760, 1500, 1050);
    setSize(1080, 800);

    lookAndFeel.setColour(juce::Slider::rotarySliderFillColourId, juce::Colour(primary));
    lookAndFeel.setColour(juce::Slider::rotarySliderOutlineColourId, juce::Colour(panelBorder));
    lookAndFeel.setColour(juce::Slider::textBoxTextColourId, juce::Colour(text));
    lookAndFeel.setColour(juce::Slider::textBoxBackgroundColourId, juce::Colour(background));
    lookAndFeel.setColour(juce::ComboBox::backgroundColourId, juce::Colour(background));
    lookAndFeel.setColour(juce::ComboBox::textColourId, juce::Colour(text));
    lookAndFeel.setColour(juce::TextButton::buttonColourId, juce::Colour(panelBorder));
    lookAndFeel.setColour(juce::TextButton::textColourOffId, juce::Colour(text));
    lookAndFeel.setColour(juce::ToggleButton::textColourId, juce::Colour(text));
    setLookAndFeel(&lookAndFeel);

    titleLabel.setText("FA SERIES EDITOR", juce::dontSendNotification);
    titleLabel.setColour(juce::Label::textColourId, juce::Colour(text));
    titleLabel.setFont(juce::FontOptions(25.0f, juce::Font::bold));
    addAndMakeVisible(titleLabel);

    subtitleLabel.setText("Unofficial Roland FA-06 / FA-07 / FA-08  |  16-Part editor",
                          juce::dontSendNotification);
    subtitleLabel.setColour(juce::Label::textColourId, juce::Colour(mutedText));
    subtitleLabel.setFont(juce::FontOptions(13.0f));
    addAndMakeVisible(subtitleLabel);

    for (auto* label : { &statusLabel, &deviceLabel, &snapshotLabel, &errorLabel,
                         &inputLabel, &outputLabel, &partLabel, &reverbTypeLabel,
                         &currentToneLabel }) {
        label->setColour(juce::Label::textColourId, juce::Colour(text));
        addAndMakeVisible(*label);
    }
    inputLabel.setText("MIDI Input", juce::dontSendNotification);
    outputLabel.setText("MIDI Output", juce::dontSendNotification);
    partLabel.setText("THIS TRACK -> FA PART 1  |  MIDI CH 1 (fallback)",
                      juce::dontSendNotification);
    partLabel.setColour(juce::Label::textColourId, juce::Colour(primary));
    partLabel.setFont(juce::FontOptions(14.0f, juce::Font::bold));
    reverbTypeLabel.setText("Algorithm", juce::dontSendNotification);
    errorLabel.setColour(juce::Label::textColourId, juce::Colour(danger));
    errorLabel.setMinimumHorizontalScale(0.7f);

    const std::array<juce::Component*, 12> controls {
        &inputCombo, &outputCombo, &refreshButton, &connectButton,
        &identifyButton, &pullButton, &pushButton, &panicButton, &muteButton,
        &reverbSwitch, &reverbTypeCombo, &liveWriteButton
    };
    for (auto* component : controls)
        addAndMakeVisible(*component);

    for (auto* component : { static_cast<juce::Component*>(&toneGroupCombo),
                             static_cast<juce::Component*>(&toneSearchEditor),
                             static_cast<juce::Component*>(&toneResultCombo),
                             static_cast<juce::Component*>(&tonePreviousButton),
                             static_cast<juce::Component*>(&toneNextButton),
                             static_cast<juce::Component*>(&tonePositionLabel),
                             static_cast<juce::Component*>(&toneLoadButton) })
        addAndMakeVisible(*component);

    for (int part = 0; part < static_cast<int>(partButtons.size()); ++part) {
        auto& button = partButtons[static_cast<std::size_t>(part)];
        button.setButtonText(juce::String(part + 1));
        button.setTooltip("Route MIDI from this plug-in instance to FA Part "
                          + juce::String(part + 1));
        button.onClick = [this, part] { selectTrackPart(part); };
        addAndMakeVisible(button);
    }

    toneGroupCombo.addItem("All tones", 1);
    toneGroupCombo.addItem("SN Acoustic", 2);
    toneGroupCombo.addItem("SN Synth", 3);
    toneGroupCombo.addItem("SN Drum", 4);
    toneGroupCombo.addItem("PCM Synth", 5);
    toneGroupCombo.addItem("PCM Drum", 6);
    toneGroupCombo.addItem("GM2 Tones", 7);
    toneGroupCombo.addItem("GM2 Drums", 8);
    toneGroupCombo.setSelectedId(1, juce::dontSendNotification);
    toneSearchEditor.setMultiLine(false);
    toneSearchEditor.setReturnKeyStartsNewLine(false);
    toneSearchEditor.setTextToShowWhenEmpty("Search name or category...", juce::Colour(mutedText));
    toneSearchEditor.setColour(juce::TextEditor::backgroundColourId, juce::Colour(background));
    toneSearchEditor.setColour(juce::TextEditor::textColourId, juce::Colour(text));
    toneSearchEditor.setColour(juce::TextEditor::outlineColourId, juce::Colour(panelBorder));
    currentToneLabel.setColour(juce::Label::textColourId, juce::Colour(primary));
    currentToneLabel.setMinimumHorizontalScale(0.65f);
    tonePositionLabel.setColour(juce::Label::textColourId, juce::Colour(mutedText));
    tonePositionLabel.setJustificationType(juce::Justification::centred);
    toneResultCombo.setTextWhenNothingSelected("No matching tone");
    toneLoadButton.setColour(juce::TextButton::buttonColourId, juce::Colour(0xff235f50));
    toneLoadButton.setTooltip("Explicitly writes the selected tone to this Part and verifies it by read-back.");
    tonePreviousButton.setButtonText(utf8("\xE2\x86\x90"));
    toneNextButton.setButtonText(utf8("\xE2\x86\x92"));
    tonePreviousButton.setTooltip("Load the previous tone from the filtered list");
    toneNextButton.setTooltip("Load the next tone from the filtered list");

    for (int typeIndex = 0; typeIndex <= 6; ++typeIndex)
        reverbTypeCombo.addItem("Type " + juce::String(typeIndex), typeIndex + 1);

    configureSlider(levelSlider, levelLabel, "Level");
    configureSlider(panSlider, panLabel, "Pan");
    configureSlider(cutoffSlider, cutoffLabel, "Cutoff");
    configureSlider(resonanceSlider, resonanceLabel, "Resonance");
    configureSlider(attackSlider, attackLabel, "Attack");
    configureSlider(releaseSlider, releaseLabel, "Release");
    configureSlider(reverbSendSlider, reverbSendLabel, "Reverb Send");

    logEditor.setMultiLine(true);
    logEditor.setReadOnly(true);
    logEditor.setScrollbarsShown(true);
    logEditor.setColour(juce::TextEditor::backgroundColourId, juce::Colour(background));
    logEditor.setColour(juce::TextEditor::textColourId, juce::Colour(mutedText));
    logEditor.setFont(juce::FontOptions(12.0f));
    addAndMakeVisible(logEditor);

    pullButton.setColour(juce::TextButton::buttonColourId, juce::Colour(0xff235f50));
    pushButton.setColour(juce::TextButton::buttonColourId, juce::Colour(0xff774f20));
    panicButton.setColour(juce::TextButton::buttonColourId, juce::Colour(0xff703b45));
    liveWriteButton.setColour(juce::ToggleButton::textColourId, juce::Colour(warning));
    liveWriteButton.setTooltip("When enabled, later knob and DAW automation changes are sent immediately. "
                               "It is reset to OFF whenever a project state is loaded.");
    pullButton.setTooltip("Read the selected Part and Studio Reverb from the FA temporary buffer.");
    pushButton.setTooltip("Write the valid project snapshot to the FA temporary buffer and verify by read-back.");

    refreshButton.onClick = [this] {
        processor.refreshMidiDevices();
        refreshPortLists();
    };
    connectButton.onClick = [this] {
        if (processor.uiStatus().connected)
            processor.disconnectMidi();
        else
            processor.connectMidi(selectedInputIdentifier(), selectedOutputIdentifier());
    };
    identifyButton.onClick = [this] { processor.requestIdentity(); };
    pullButton.onClick = [this] { processor.pullSelectedPartFromFA(); };
    pushButton.onClick = [this] { showPushConfirmation(); };
    panicButton.onClick = [this] { processor.panic(); };
    toneGroupCombo.onChange = [this] { rebuildToneResults(false); };
    toneSearchEditor.onTextChange = [this] { rebuildToneResults(false); };
    toneResultCombo.onChange = [this] {
        refreshToneNavigation();
        refreshStatus();
    };
    toneLoadButton.onClick = [this] {
        if (const auto* tone = selectedToneEntry())
            applyTone(*tone);
    };
    tonePreviousButton.onClick = [this] { stepTone(-1); };
    toneNextButton.onClick = [this] { stepTone(1); };

    reverbSwitchAttachment = std::make_unique<ButtonAttachment>(
        processor.parameters(), FA07EditorAudioProcessor::reverbSwitchParameterId(), reverbSwitch);
    reverbTypeAttachment = std::make_unique<ComboAttachment>(
        processor.parameters(), FA07EditorAudioProcessor::reverbTypeParameterId(), reverbTypeCombo);
    liveWriteAttachment = std::make_unique<ButtonAttachment>(
        processor.parameters(), FA07EditorAudioProcessor::liveWriteParameterId(), liveWriteButton);
    rebuildPartAttachments();
    rebuildToneResults(true);

    processor.addListener(this);
    refreshPortLists();
    refreshStatus();
    fa07LogChanged();
    startTimerHz(4);
}

FA07EditorAudioProcessorEditor::~FA07EditorAudioProcessorEditor()
{
    stopTimer();
    processor.removeListener(this);
    setLookAndFeel(nullptr);
}

void FA07EditorAudioProcessorEditor::configureSlider(juce::Slider& slider,
                                                      juce::Label& label,
                                                      const juce::String& labelText)
{
    slider.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
    slider.setTextBoxStyle(juce::Slider::TextBoxBelow, false, 72, 22);
    slider.setDoubleClickReturnValue(false, 0.0);
    slider.setName(labelText);
    label.setText(labelText, juce::dontSendNotification);
    label.setColour(juce::Label::textColourId, juce::Colour(mutedText));
    label.setJustificationType(juce::Justification::centred);
    addAndMakeVisible(slider);
    addAndMakeVisible(label);
}

void FA07EditorAudioProcessorEditor::paint(juce::Graphics& graphics)
{
    graphics.fillAll(juce::Colour(background));
    graphics.setGradientFill(juce::ColourGradient(
        juce::Colour(0xff172028), 0.0f, 0.0f,
        juce::Colour(background), 0.0f, static_cast<float>(getHeight()), false));
    graphics.fillRect(getLocalBounds());

    drawPanel(graphics, connectionPanel, "Hardware connection - opening ports sends no data");
    drawPanel(graphics, partPanel, "Track MIDI routing - choose one FA Part for this plug-in instance");
    drawPanel(graphics, tonePanel, "Tone browser - numeric catalog + optional local labels");
    drawPanel(graphics, editorPanel, "Temporary Studio Set - large controls for the selected part");
    drawPanel(graphics, logPanel, "Diagnostic log");
}

void FA07EditorAudioProcessorEditor::resized()
{
    auto area = getLocalBounds().reduced(16);
    auto header = area.removeFromTop(50);
    titleLabel.setBounds(header.removeFromLeft(230));
    subtitleLabel.setBounds(header.removeFromLeft(390));
    statusLabel.setBounds(header.removeFromRight(210).reduced(6, 7));

    area.removeFromTop(8);
    connectionPanel = area.removeFromTop(108);
    auto connection = connectionPanel.reduced(12);
    connection.removeFromTop(25);
    auto row = connection.removeFromTop(32);
    inputLabel.setBounds(row.removeFromLeft(80));
    inputCombo.setBounds(row.removeFromLeft(245));
    row.removeFromLeft(12);
    outputLabel.setBounds(row.removeFromLeft(85));
    outputCombo.setBounds(row.removeFromLeft(245));
    row.removeFromLeft(12);
    refreshButton.setBounds(row.removeFromLeft(80));
    row.removeFromLeft(8);
    connectButton.setBounds(row.removeFromLeft(90));

    row = connection.removeFromTop(35);
    deviceLabel.setBounds(row.removeFromLeft(270));
    snapshotLabel.setBounds(row.removeFromLeft(330));
    errorLabel.setBounds(row);

    area.removeFromTop(8);
    partPanel = area.removeFromTop(124);
    auto partArea = partPanel.reduced(12);
    partArea.removeFromTop(25);
    partLabel.setBounds(partArea.removeFromTop(22));
    partArea.removeFromTop(3);
    const auto buttonGap = 4;
    auto firstPartRow = partArea.removeFromTop(23);
    partArea.removeFromTop(buttonGap);
    auto secondPartRow = partArea.removeFromTop(23);
    auto placePartRow = [buttonGap](juce::Rectangle<int> bounds,
                                    std::array<juce::TextButton, 16>& buttons,
                                    int firstIndex) {
        const auto totalGaps = buttonGap * 7;
        const auto buttonWidth = (bounds.getWidth() - totalGaps) / 8;
        for (int column = 0; column < 8; ++column) {
            const auto index = firstIndex + column;
            auto width = column == 7 ? bounds.getWidth() : buttonWidth;
            buttons[static_cast<std::size_t>(index)].setBounds(bounds.removeFromLeft(width));
            if (column != 7)
                bounds.removeFromLeft(buttonGap);
        }
    };
    placePartRow(firstPartRow, partButtons, 0);
    placePartRow(secondPartRow, partButtons, 8);

    area.removeFromTop(8);
    auto actionRow = area.removeFromTop(44);
    identifyButton.setBounds(actionRow.removeFromLeft(90).reduced(0, 4));
    actionRow.removeFromLeft(6);
    pullButton.setBounds(actionRow.removeFromLeft(118).reduced(0, 4));
    actionRow.removeFromLeft(6);
    pushButton.setBounds(actionRow.removeFromLeft(112).reduced(0, 4));
    actionRow.removeFromLeft(6);
    muteButton.setBounds(actionRow.removeFromLeft(100).reduced(0, 5));
    actionRow.removeFromLeft(6);
    liveWriteButton.setBounds(actionRow.removeFromLeft(104).reduced(0, 5));
    actionRow.removeFromLeft(14);
    reverbSwitch.setBounds(actionRow.removeFromLeft(130).reduced(0, 5));
    actionRow.removeFromLeft(6);
    reverbTypeLabel.setBounds(actionRow.removeFromLeft(64));
    reverbTypeCombo.setBounds(actionRow.removeFromLeft(92).reduced(0, 5));
    panicButton.setBounds(actionRow.removeFromRight(85).reduced(0, 4));

    area.removeFromTop(8);
    tonePanel = area.removeFromTop(108);
    auto tone = tonePanel.reduced(12);
    tone.removeFromTop(25);
    auto currentToneRow = tone.removeFromTop(24);
    tonePreviousButton.setBounds(currentToneRow.removeFromLeft(34));
    currentToneRow.removeFromLeft(6);
    tonePositionLabel.setBounds(currentToneRow.removeFromRight(70));
    currentToneRow.removeFromRight(6);
    toneNextButton.setBounds(currentToneRow.removeFromRight(34));
    currentToneRow.removeFromRight(6);
    currentToneLabel.setBounds(currentToneRow);
    tone.removeFromTop(3);
    auto toneRow = tone.removeFromTop(32);
    toneGroupCombo.setBounds(toneRow.removeFromLeft(155));
    toneRow.removeFromLeft(8);
    toneSearchEditor.setBounds(toneRow.removeFromLeft(225));
    toneRow.removeFromLeft(8);
    toneLoadButton.setBounds(toneRow.removeFromRight(110));
    toneRow.removeFromRight(8);
    toneResultCombo.setBounds(toneRow);

    area.removeFromTop(8);
    editorPanel = area.removeFromTop(200);

    auto editor = editorPanel.reduced(12);
    editor.removeFromTop(28);
    auto knobRow = editor;
    auto placeSlider = [](juce::Rectangle<int>& row, int columnsRemaining,
                          juce::Slider& slider, juce::Label& label) {
        auto column = row.removeFromLeft(row.getWidth() / columnsRemaining);
        label.setBounds(column.removeFromTop(22));
        const auto diameter = juce::jmin(column.getWidth(), column.getHeight());
        slider.setBounds(column.withSizeKeepingCentre(diameter, column.getHeight()).reduced(4, 0));
    };
    placeSlider(knobRow, 7, levelSlider, levelLabel);
    placeSlider(knobRow, 6, panSlider, panLabel);
    placeSlider(knobRow, 5, cutoffSlider, cutoffLabel);
    placeSlider(knobRow, 4, resonanceSlider, resonanceLabel);
    placeSlider(knobRow, 3, attackSlider, attackLabel);
    placeSlider(knobRow, 2, releaseSlider, releaseLabel);
    placeSlider(knobRow, 1, reverbSendSlider, reverbSendLabel);

    area.removeFromTop(8);
    logPanel = area;
    auto logBounds = logPanel.reduced(12);
    logBounds.removeFromTop(27);
    logEditor.setBounds(logBounds);
}

void FA07EditorAudioProcessorEditor::refreshPortLists()
{
    const auto oldInput = selectedInputIdentifier().isNotEmpty()
        ? selectedInputIdentifier() : processor.desiredInputIdentifier();
    const auto oldOutput = selectedOutputIdentifier().isNotEmpty()
        ? selectedOutputIdentifier() : processor.desiredOutputIdentifier();

    inputDevices = processor.availableMidiInputs();
    outputDevices = processor.availableMidiOutputs();
    inputCombo.clear(juce::dontSendNotification);
    outputCombo.clear(juce::dontSendNotification);

    int selectedInputId = 0;
    for (std::size_t index = 0; index < inputDevices.size(); ++index) {
        const auto itemId = static_cast<int>(index) + 1;
        inputCombo.addItem(inputDevices[index].name, itemId);
        if (inputDevices[index].identifier == oldInput
            || (oldInput.isEmpty() && inputDevices[index].name.containsIgnoreCase("FA")
                && !inputDevices[index].name.containsIgnoreCase("CTRL")))
            selectedInputId = itemId;
    }

    int selectedOutputId = 0;
    for (std::size_t index = 0; index < outputDevices.size(); ++index) {
        const auto itemId = static_cast<int>(index) + 1;
        outputCombo.addItem(outputDevices[index].name, itemId);
        if (outputDevices[index].identifier == oldOutput
            || (oldOutput.isEmpty() && outputDevices[index].name.containsIgnoreCase("FA")
                && !outputDevices[index].name.containsIgnoreCase("CTRL")))
            selectedOutputId = itemId;
    }

    if (selectedInputId == 0 && inputDevices.size() == 1)
        selectedInputId = 1;
    if (selectedOutputId == 0 && outputDevices.size() == 1)
        selectedOutputId = 1;
    inputCombo.setSelectedId(selectedInputId, juce::dontSendNotification);
    outputCombo.setSelectedId(selectedOutputId, juce::dontSendNotification);
}

void FA07EditorAudioProcessorEditor::refreshStatus()
{
    const auto status = processor.uiStatus();
    const auto snapshotBecameValid = status.selectedPartValid && !lastSelectedPartValid;
    lastSelectedPartValid = status.selectedPartValid;
    if (snapshotBecameValid)
        rebuildToneResults(true);

    const auto connectionText = status.identifying ? juce::String("Identifying...")
        : (status.pulling ? juce::String("Pulling...") : status.connectionText);
    statusLabel.setText(connectionText, juce::dontSendNotification);
    statusLabel.setJustificationType(juce::Justification::centred);
    statusLabel.setColour(juce::Label::backgroundColourId,
                          juce::Colour(status.connected ? (status.identified ? primary : warning) : panelBorder));
    statusLabel.setColour(juce::Label::textColourId,
                          status.connected && status.identified ? juce::Colour(background) : juce::Colour(text));
    deviceLabel.setText(status.deviceText, juce::dontSendNotification);
    snapshotLabel.setText(status.snapshotText + (status.liveWriteEnabled ? "  |  LIVE WRITE ON" : ""),
                          juce::dontSendNotification);
    snapshotLabel.setColour(juce::Label::textColourId,
                            juce::Colour(status.selectedPartValid ? primary : mutedText));
    errorLabel.setText(status.lastError, juce::dontSendNotification);

    connectButton.setButtonText(status.connected ? "Disconnect" : "Connect");
    const auto operationInProgress = status.identifying || status.pulling || status.pushInProgress;
    identifyButton.setEnabled(status.connected && !operationInProgress);
    pullButton.setEnabled(status.identified && !operationInProgress);
    pushButton.setEnabled(status.identified && status.selectedPartValid
                          && status.snapshotMatchesDevice && !operationInProgress);
    inputCombo.setEnabled(!status.connected);
    outputCombo.setEnabled(!status.connected);
    liveWriteButton.setEnabled(status.identified && status.selectedPartValid
                               && status.snapshotMatchesDevice && !operationInProgress);
    const auto canEditPart = status.identified && status.selectedPartValid
        && status.snapshotMatchesDevice && !operationInProgress;
    const std::array<juce::Component*, 8> partControls {
        &levelSlider, &panSlider, &cutoffSlider, &resonanceSlider,
        &attackSlider, &releaseSlider, &reverbSendSlider, &muteButton
    };
    for (auto* control : partControls)
        control->setEnabled(canEditPart);
    reverbSwitch.setEnabled(status.identified && status.reverbValid
                            && status.snapshotMatchesDevice && !operationInProgress);
    reverbTypeCombo.setEnabled(reverbSwitch.isEnabled());
    refreshPartButtons();
    refreshCurrentToneLabel();
    refreshToneNavigation();

    if (attachedPart != processor.selectedPartIndex()) {
        rebuildPartAttachments();
        rebuildToneResults(true);
    }
}

void FA07EditorAudioProcessorEditor::selectTrackPart(int partIndex)
{
    const auto statusBefore = processor.uiStatus();
    if (statusBefore.identifying || statusBefore.pulling || statusBefore.pushInProgress)
        return;

    processor.setSelectedPartIndex(partIndex);
    if (processor.selectedPartIndex() != juce::jlimit(0, 15, partIndex))
        return;
    rebuildPartAttachments();
    rebuildToneResults(true);
    refreshStatus();

    const auto status = processor.uiStatus();
    if (status.identified && (!status.selectedPartValid || !status.receiveChannelVerified))
        processor.pullSelectedPartFromFA();
}

void FA07EditorAudioProcessorEditor::refreshPartButtons()
{
    const auto status = processor.uiStatus();
    const auto selectedPart = juce::jlimit(0, 15, status.selectedPartIndex);
    const auto operationInProgress = status.identifying || status.pulling || status.pushInProgress;

    const auto arrow = utf8("  \xE2\x86\x92  ");
    auto routeText = "THIS ABLETON TRACK" + arrow + "FA PART "
        + juce::String(selectedPart + 1) + arrow + "MIDI CH "
        + juce::String(status.selectedPartReceiveChannel);
    routeText += status.receiveChannelVerified ? "  (verified from FA)" : "  (fallback; Pull verifies it)";
    if (status.receiveChannelVerified && !status.selectedPartSwitchOn)
        routeText += "  |  WARNING: PART SWITCH IS OFF";
    partLabel.setText(routeText, juce::dontSendNotification);
    partLabel.setColour(juce::Label::textColourId,
                        juce::Colour(status.receiveChannelVerified && !status.selectedPartSwitchOn
                                         ? danger : primary));

    for (int part = 0; part < static_cast<int>(partButtons.size()); ++part) {
        auto& button = partButtons[static_cast<std::size_t>(part)];
        const auto selected = part == selectedPart;
        const auto valid = (status.validPartsMask
                            & (std::uint16_t { 1 } << part)) != 0;
        button.setButtonText("PART " + juce::String(part + 1).paddedLeft('0', 2));
        button.setColour(juce::TextButton::buttonColourId,
                         juce::Colour(selected ? primary : (valid ? 0xff235f50 : panelBorder)));
        button.setColour(juce::TextButton::textColourOffId,
                         juce::Colour(selected ? background : text));
        button.setEnabled(!operationInProgress);
    }
}

void FA07EditorAudioProcessorEditor::rebuildPartAttachments()
{
    levelAttachment.reset();
    panAttachment.reset();
    cutoffAttachment.reset();
    resonanceAttachment.reset();
    attackAttachment.reset();
    releaseAttachment.reset();
    reverbSendAttachment.reset();
    muteAttachment.reset();

    const auto part = processor.selectedPartIndex();
    attachedPart = part;
    auto& state = processor.parameters();
    levelAttachment = std::make_unique<SliderAttachment>(
        state, FA07EditorAudioProcessor::partParameterId(part, FA07EditorAudioProcessor::PartParameter::level), levelSlider);
    panAttachment = std::make_unique<SliderAttachment>(
        state, FA07EditorAudioProcessor::partParameterId(part, FA07EditorAudioProcessor::PartParameter::pan), panSlider);
    cutoffAttachment = std::make_unique<SliderAttachment>(
        state, FA07EditorAudioProcessor::partParameterId(part, FA07EditorAudioProcessor::PartParameter::cutoff), cutoffSlider);
    resonanceAttachment = std::make_unique<SliderAttachment>(
        state, FA07EditorAudioProcessor::partParameterId(part, FA07EditorAudioProcessor::PartParameter::resonance), resonanceSlider);
    attackAttachment = std::make_unique<SliderAttachment>(
        state, FA07EditorAudioProcessor::partParameterId(part, FA07EditorAudioProcessor::PartParameter::attack), attackSlider);
    releaseAttachment = std::make_unique<SliderAttachment>(
        state, FA07EditorAudioProcessor::partParameterId(part, FA07EditorAudioProcessor::PartParameter::release), releaseSlider);
    reverbSendAttachment = std::make_unique<SliderAttachment>(
        state, FA07EditorAudioProcessor::partParameterId(part, FA07EditorAudioProcessor::PartParameter::reverbSend), reverbSendSlider);
    muteAttachment = std::make_unique<ButtonAttachment>(
        state, FA07EditorAudioProcessor::partParameterId(part, FA07EditorAudioProcessor::PartParameter::mute), muteButton);
}

const fa07::tones::ToneEntry* FA07EditorAudioProcessorEditor::selectedToneEntry() const
{
    const auto index = toneResultCombo.getSelectedId() - 1;
    return juce::isPositiveAndBelow(index, static_cast<int>(toneResultEntries.size()))
        ? toneResultEntries[static_cast<std::size_t>(index)] : nullptr;
}

void FA07EditorAudioProcessorEditor::applyTone(const fa07::tones::ToneEntry& tone)
{
    processor.selectToneForSelectedPart(
        tone.midi.bankMsb, tone.midi.bankLsb, tone.midi.program);
    refreshCurrentToneLabel();
    refreshToneNavigation();
}

void FA07EditorAudioProcessorEditor::stepTone(int direction)
{
    if (toneResultEntries.empty() || direction == 0)
        return;

    const auto selectedId = toneResultCombo.getSelectedId();
    int nextId = 0;
    if (selectedId <= 0)
        nextId = direction > 0 ? 1 : static_cast<int>(toneResultEntries.size());
    else
        nextId = selectedId + (direction > 0 ? 1 : -1);

    if (!juce::isPositiveAndBelow(nextId - 1,
                                  static_cast<int>(toneResultEntries.size())))
        return;

    toneResultCombo.setSelectedId(nextId, juce::dontSendNotification);
    if (const auto* tone = selectedToneEntry())
        applyTone(*tone);
}

void FA07EditorAudioProcessorEditor::refreshToneNavigation()
{
    const auto count = static_cast<int>(toneResultEntries.size());
    const auto selectedId = toneResultCombo.getSelectedId();
    const auto status = processor.uiStatus();
    const auto operationInProgress = status.identifying || status.pulling || status.pushInProgress;
    const auto canLoad = status.identified && status.selectedPartValid
        && status.snapshotMatchesDevice && !operationInProgress && count > 0;

    if (selectedId > 0 && selectedId <= count)
        tonePositionLabel.setText(juce::String(selectedId) + " / " + juce::String(count),
                                  juce::dontSendNotification);
    else
        tonePositionLabel.setText(count > 0 ? "- / " + juce::String(count) : "0 / 0",
                                  juce::dontSendNotification);

    tonePreviousButton.setEnabled(canLoad && (selectedId <= 0 || selectedId > 1));
    toneNextButton.setEnabled(canLoad && (selectedId <= 0 || selectedId < count));
    toneLoadButton.setEnabled(canLoad && selectedToneEntry() != nullptr);
}

void FA07EditorAudioProcessorEditor::rebuildToneResults(bool selectCurrentTone)
{
    const auto* previous = selectedToneEntry();
    const auto current = processor.selectedPartTone();
    const auto* currentEntry = fa07::tones::findFactoryTone({
        static_cast<std::uint8_t>(current.msb),
        static_cast<std::uint8_t>(current.lsb),
        static_cast<std::uint8_t>(current.program)
    });
    std::optional<fa07::tones::ToneTuple> preferredTuple;
    if (const auto* preferred = selectCurrentTone ? currentEntry : previous)
        preferredTuple = preferred->midi;
    const auto query = toneSearchEditor.getText().trim();
    const auto filter = toneGroupCombo.getSelectedId();

    toneResultCombo.clear(juce::dontSendNotification);
    toneResultEntries.clear();
    int preferredId = 0;
    for (const auto& entry : fa07::tones::factoryToneCatalog()) {
        if (!toneMatchesFilter(entry, filter))
            continue;
        const auto name = utf8(entry.name);
        const auto category = utf8(entry.category);
        if (query.isNotEmpty() && !name.containsIgnoreCase(query)
            && !category.containsIgnoreCase(query))
            continue;

        toneResultEntries.push_back(&entry);
        const auto itemId = static_cast<int>(toneResultEntries.size());
        toneResultCombo.addItem(toneKind(entry) + " | " + category + " | " + name, itemId);
        if (preferredTuple.has_value() && entry.midi == *preferredTuple)
            preferredId = itemId;
    }

    if (preferredId == 0 && !toneResultEntries.empty()
        && (!selectCurrentTone || currentEntry != nullptr))
        preferredId = 1;
    toneResultCombo.setSelectedId(preferredId, juce::dontSendNotification);
    refreshCurrentToneLabel();
    refreshToneNavigation();
}

void FA07EditorAudioProcessorEditor::refreshCurrentToneLabel()
{
    const auto status = processor.uiStatus();
    if (status.pushInProgress) {
        currentToneLabel.setText("Part " + juce::String(processor.selectedPartIndex() + 1)
                                     + ": writing change and verifying read-back...",
                                 juce::dontSendNotification);
        currentToneLabel.setColour(juce::Label::textColourId, juce::Colour(warning));
        return;
    }
    if (!status.selectedPartValid) {
        currentToneLabel.setText("Current tone: Pull from FA to read Part "
                                     + juce::String(processor.selectedPartIndex() + 1),
                                 juce::dontSendNotification);
        currentToneLabel.setColour(juce::Label::textColourId, juce::Colour(mutedText));
        return;
    }

    const auto current = processor.selectedPartTone();
    const auto tuple = fa07::tones::ToneTuple {
        static_cast<std::uint8_t>(current.msb),
        static_cast<std::uint8_t>(current.lsb),
        static_cast<std::uint8_t>(current.program)
    };
    const auto* entry = fa07::tones::findFactoryTone(tuple);
    auto description = entry != nullptr
        ? toneKind(*entry) + " | " + utf8(entry->category) + " | " + utf8(entry->name)
        : juce::String("User / EXP / unlisted tone");
    description << "  [MSB " << current.msb << ", LSB " << current.lsb
                << ", PC " << (current.program + 1) << "]";
    currentToneLabel.setText("Current Part " + juce::String(processor.selectedPartIndex() + 1)
                                 + ": " + description,
                             juce::dontSendNotification);
    currentToneLabel.setColour(juce::Label::textColourId,
                               juce::Colour(entry != nullptr ? primary : warning));
}

void FA07EditorAudioProcessorEditor::showPushConfirmation()
{
    const auto part = processor.selectedPartIndex() + 1;
    const auto options = juce::MessageBoxOptions()
        .withIconType(juce::MessageBoxIconType::WarningIcon)
        .withTitle("Push snapshot to FA")
        .withMessage("This writes the current Tone assignment and eight editable Part "
                     + juce::String(part)
                     + " parameters, plus the valid Reverb snapshot, to the FA temporary buffer. "
                       "It does not write User Memory. Continue?")
        .withButton("Push to FA")
        .withButton("Cancel");

    juce::AlertWindow::showAsync(options,
        [safe = juce::Component::SafePointer<FA07EditorAudioProcessorEditor>(this)](int result) {
            if (safe != nullptr && result == 1)
                safe->processor.pushSelectedSnapshotToFA();
        });
}

juce::String FA07EditorAudioProcessorEditor::selectedInputIdentifier() const
{
    const auto index = inputCombo.getSelectedId() - 1;
    return juce::isPositiveAndBelow(index, static_cast<int>(inputDevices.size()))
        ? inputDevices[static_cast<std::size_t>(index)].identifier : juce::String {};
}

juce::String FA07EditorAudioProcessorEditor::selectedOutputIdentifier() const
{
    const auto index = outputCombo.getSelectedId() - 1;
    return juce::isPositiveAndBelow(index, static_cast<int>(outputDevices.size()))
        ? outputDevices[static_cast<std::size_t>(index)].identifier : juce::String {};
}

void FA07EditorAudioProcessorEditor::fa07StatusChanged()
{
    refreshPortLists();
    refreshStatus();
}

void FA07EditorAudioProcessorEditor::fa07LogChanged()
{
    logEditor.setText(processor.diagnosticLog(), false);
    logEditor.moveCaretToEnd();
}

void FA07EditorAudioProcessorEditor::timerCallback()
{
    refreshStatus();
}
