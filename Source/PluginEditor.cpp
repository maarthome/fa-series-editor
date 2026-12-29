#include "PluginEditor.h"
#include "EngineNotice.h"
#include "EnvelopePage.h"
#include "LfoPage.h"

#include "Core/FantomAddresses.h"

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
    if (fantom0::tones::factoryToneCsvOverlayApplied())
        return;

    // windowsLocalAppData exists only in the Windows JUCE build; the fallback
    // keeps the protocol core and this editor compilable on other platforms.
#if JUCE_WINDOWS
    constexpr auto appDataLocation = juce::File::windowsLocalAppData;
#else
    constexpr auto appDataLocation = juce::File::userApplicationDataDirectory;
#endif
    const auto csvFile = juce::File::getSpecialLocation(appDataLocation)
        .getChildFile("FANTOM-0 Editor")
        .getChildFile("tones.csv");
    if (!csvFile.existsAsFile())
        return;

    const auto size = csvFile.getSize();
    if (size <= 0 || size > maxUserToneCsvBytes)
        return;

    const auto csv = csvFile.loadFileAsString().toStdString();
    static_cast<void>(fantom0::tones::applyFactoryToneCsvOverlay(csv));
}

bool toneMatchesFilter(const fantom0::tones::ToneEntry& entry, int filterId)
{
    using fantom0::tones::ToneGroup;
    using fantom0::tones::ToneType;
    switch (filterId) {
    case 2: return entry.group == ToneGroup::user;
    case 3: return entry.group == ToneGroup::zenCore;
    case 4: return entry.group == ToneGroup::snAcoustic;
    case 5: return entry.group == ToneGroup::toneWheel;
    case 6: return entry.group == ToneGroup::modelExpansion;
    default: return true;
    }
}

juce::String toneKind(const fantom0::tones::ToneEntry& entry)
{
    using fantom0::tones::ToneGroup;
    switch (entry.group) {
    case ToneGroup::user: return "USER";
    case ToneGroup::zenCore: return "ZEN";
    case ToneGroup::snAcoustic: return "SN-A";
    case ToneGroup::toneWheel: return "VTW";
    case ToneGroup::modelExpansion: return "MDL";
    }
    return "?";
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


namespace {

// Every Tone Partial parameter belongs to exactly one section. Returning a
// section for each name, rather than testing a list of predicates, is what
// stops a parameter falling through a gap and disappearing from the editor.
enum PartialSection {
    partialWave, partialPitch, partialPan, partialFilter, partialAmp,
    partialDelay, partialOutput, partialMatrix, partialMore, partialSectionTotal
};

[[nodiscard]] int partialSectionCount() noexcept { return partialSectionTotal; }

[[nodiscard]] juce::String partialSectionName(int section)
{
    switch (section) {
    case partialWave: return "Wave";
    case partialPitch: return "Pitch";
    case partialPan: return "Pan";
    case partialFilter: return "Filter";
    case partialAmp: return "Amp";
    case partialDelay: return "Delay";
    case partialOutput: return "Output";
    case partialMatrix: return "Matrix control";
    default: return "More";
    }
}

[[nodiscard]] int partialSectionOf(std::string_view name)
{
    const auto has = [name](std::string_view needle) {
        return name.find(needle) != std::string_view::npos;
    };
    if (name.starts_with("TVF")) return partialFilter;
    if (name.starts_with("TVA") || name == "Envelope Mode") return partialAmp;
    if (name.starts_with("Wave") || name.starts_with("FXM")
        || name == "Gain" || name == "Level") return partialWave;
    if (has("Tune") || has("Pitch") || name.starts_with("Vibrato")) return partialPitch;
    if (has("Pan")) return partialPan;
    if (name.starts_with("Delay")) return partialDelay;
    if (has("Send") || name.starts_with("Output") || name.starts_with("Receive")
        || name.starts_with("Redamper") || name.starts_with("Bias")
        || name.starts_with("Soft EQ")) return partialOutput;
    if (name.starts_with("Source") || name.starts_with("Destination")
        || name.starts_with("Sens")) return partialMatrix;
    return partialMore;
}

} // namespace

namespace {
// How much of the editor panel the zone's large controls keep.
constexpr int kKnobBandHeight = 236;
}

Fantom0EditorAudioProcessorEditor::Fantom0EditorAudioProcessorEditor(Fantom0EditorAudioProcessor& processorIn)
    : AudioProcessorEditor(&processorIn), processor(processorIn)
{
    applyLocalToneNameOverlay();
    setOpaque(true);
    setResizable(true, true);
    setResizeLimits(1280, 860, 2400, 1600);
    setSize(1680, 1120);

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

    titleLabel.setText("FANTOM-0 EDITOR", juce::dontSendNotification);
    titleLabel.setMinimumHorizontalScale(0.6f);
    titleLabel.setColour(juce::Label::textColourId, juce::Colour(text));
    titleLabel.setFont(juce::FontOptions(25.0f, juce::Font::bold));
    addAndMakeVisible(titleLabel);

    subtitleLabel.setText("Unofficial Roland FANTOM-06 / 07 / 08  |  16-Zone editor",
                          juce::dontSendNotification);
    subtitleLabel.setColour(juce::Label::textColourId, juce::Colour(mutedText));
    subtitleLabel.setFont(juce::FontOptions(13.0f));
    addAndMakeVisible(subtitleLabel);

    for (auto* label : { &statusLabel, &deviceLabel, &snapshotLabel, &errorLabel,
                         &inputLabel, &outputLabel, &zoneLabel, &reverbTypeLabel,
                         &currentToneLabel }) {
        label->setColour(juce::Label::textColourId, juce::Colour(text));
        addAndMakeVisible(*label);
    }
    inputLabel.setText("MIDI Input", juce::dontSendNotification);
    outputLabel.setText("MIDI Output", juce::dontSendNotification);
    zoneLabel.setText("THIS TRACK -> ZONE 1  |  MIDI CH 1 (fallback)",
                      juce::dontSendNotification);
    zoneLabel.setColour(juce::Label::textColourId, juce::Colour(primary));
    zoneLabel.setFont(juce::FontOptions(14.0f, juce::Font::bold));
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

    for (int zone = 0; zone < static_cast<int>(zoneButtons.size()); ++zone) {
        auto& button = zoneButtons[static_cast<std::size_t>(zone)];
        button.setButtonText(juce::String(zone + 1));
        button.setTooltip("Route MIDI from this plug-in instance to FANTOM Zone "
                          + juce::String(zone + 1));
        button.onClick = [this, zone] { selectTrackPart(zone); };
        addAndMakeVisible(button);
    }

    toneGroupCombo.addItem("All tones", 1);
    toneGroupCombo.addItem("User", 2);
    toneGroupCombo.addItem("ZEN-Core preset", 3);
    toneGroupCombo.addItem("SN Acoustic", 4);
    toneGroupCombo.addItem("Virtual ToneWheel", 5);
    toneGroupCombo.addItem("Model Expansion", 6);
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
    toneLoadButton.setTooltip("Explicitly writes the selected tone to this Zone and verifies it by read-back.");
    tonePreviousButton.setButtonText(utf8("\xE2\x86\x90"));
    toneNextButton.setButtonText(utf8("\xE2\x86\x92"));
    tonePreviousButton.setTooltip("Load the previous tone from the filtered list");
    toneNextButton.setTooltip("Load the next tone from the filtered list");

    for (int typeIndex = 0; typeIndex < fantom0::addresses::kReverbTypeCount; ++typeIndex) {
        const auto name = fantom0::addresses::kReverbTypeNames[static_cast<std::size_t>(typeIndex)];
        reverbTypeCombo.addItem(juce::String(std::string(name)), typeIndex + 1);
    }

    pageViewport.setScrollBarsShown(true, true);
    pageViewport.setScrollBarThickness(10);
    addChildComponent(pageViewport);
    buildPages();

    configureSlider(levelSlider, levelLabel, "Level");
    configureSlider(panSlider, panLabel, "Pan");
    configureSlider(cutoffSlider, cutoffLabel, "Cutoff");
    configureSlider(resonanceSlider, resonanceLabel, "Resonance");
    configureSlider(attackSlider, attackLabel, "Attack");
    configureSlider(decaySlider, decayLabel, "Decay");
    configureSlider(releaseSlider, releaseLabel, "Release");
    configureSlider(reverbSendSlider, reverbSendLabel, "Reverb Send");
    configureSlider(chorusSendSlider, chorusSendLabel, "Chorus Send");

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
    liveWriteButton.setTooltip("On by default: knob and DAW automation changes are sent to the "
                               "Temporary Scene immediately, with no Push. Writes only start once "
                               "the selected Zone has been pulled. "
                               "It is reset to OFF whenever a project state is loaded.");
    pullButton.setTooltip("Read the selected Zone and Scene Reverb from the FANTOM temporary Scene.");
    pushButton.setTooltip("Write the valid project snapshot to the FANTOM temporary Scene and verify by read-back.");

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
    pullButton.onClick = [this] { processor.pullSelectedZoneFromDevice(); };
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
        processor.parameters(), Fantom0EditorAudioProcessor::reverbSwitchParameterId(), reverbSwitch);
    reverbTypeAttachment = std::make_unique<ComboAttachment>(
        processor.parameters(), Fantom0EditorAudioProcessor::reverbTypeParameterId(), reverbTypeCombo);
    liveWriteAttachment = std::make_unique<ButtonAttachment>(
        processor.parameters(), Fantom0EditorAudioProcessor::liveWriteParameterId(), liveWriteButton);
    rebuildZoneAttachments();
    rebuildToneResults(true);

    processor.addListener(this);
    refreshPortLists();
    refreshStatus();
    fantomLogChanged();

    // Last, so that the knob page's controls - which configureSlider above
    // makes visible - are hidden again when another tab is the active one.
    setActiveTopTab(activeTopTab);

    startTimerHz(4);
}

Fantom0EditorAudioProcessorEditor::~Fantom0EditorAudioProcessorEditor()
{
    stopTimer();
    processor.removeListener(this);
    setLookAndFeel(nullptr);
}

void Fantom0EditorAudioProcessorEditor::configureSlider(juce::Slider& slider,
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

void Fantom0EditorAudioProcessorEditor::paint(juce::Graphics& graphics)
{
    graphics.fillAll(juce::Colour(background));
    graphics.setGradientFill(juce::ColourGradient(
        juce::Colour(0xff172028), 0.0f, 0.0f,
        juce::Colour(background), 0.0f, static_cast<float>(getHeight()), false));
    graphics.fillRect(getLocalBounds());

    drawPanel(graphics, connectionPanel, "Hardware connection - opening ports sends no data");
    drawPanel(graphics, zonePanel, "Select the zone to edit - also this plug-in instance's MIDI target");
    if (!tonePanel.isEmpty())
        drawPanel(graphics, tonePanel, "Tone for this zone");
    const auto indices = pageIndicesForTopTab(activeTopTab);
    const auto onKnobPage = activeSubTab < static_cast<int>(indices.size())
        && pages[static_cast<std::size_t>(indices[static_cast<std::size_t>(activeSubTab)])]
               .component == nullptr;
    if (activeTopTab == 1) {
        const auto engine = processor.selectedZoneEngine();
        const auto zoneName = "Zone " + juce::String(processor.selectedZoneIndex() + 1);
        const auto engineText = juce::String(std::string(
            fantom0::engines::engineName(engine)));
        const auto heading = engine == fantom0::engines::ToneEngine::unknown
            ? zoneName + " - pull the scene to read which tone it plays"
            : (fantom0::engines::engineIsEditable(engine)
                   ? zoneName + " - " + engineText + " tone"
                   : zoneName + " - " + engineText
                         + " tone, which this editor cannot edit");
        drawPanel(graphics, editorPanel.withHeight(
                      juce::jmin(editorPanel.getHeight(), kKnobBandHeight)), heading);
    }
    drawPanel(graphics, logPanel, "Diagnostic log");
}

void Fantom0EditorAudioProcessorEditor::buildPages()
{
    constexpr int kScene = 0;
    constexpr int kZone = 1;
    constexpr int kPartial = 2;

    using Block = fantom0::blocks::BlockId;
    using Column = ZoneGridPage::Column;
    using Group = ParameterPage::Group;

    // Scope first, screens second. A zone is not a smaller scene and a
    // partial is not a smaller zone: each level has its own selector and its
    // own set of screens, so the question "what am I editing" is answered by
    // the top row before any screen is chosen.
    const std::array<const char*, kTopTabCount> topNames {
        "SCENE", "ZONE", "PARTIAL"
    };
    for (int index = 0; index < kTopTabCount; ++index) {
        auto& button = topTabButtons[static_cast<std::size_t>(index)];
        button.setButtonText(topNames[static_cast<std::size_t>(index)]);
        button.onClick = [this, index] { setActiveTopTab(index); };
        addAndMakeVisible(button);
    }

    const auto addGrid = [this](int topTab, juce::String name, std::vector<Column> columns,
                                ZoneGridPage::RowMode rowMode = ZoneGridPage::RowMode::zones) {
        auto grid = std::make_unique<ZoneGridPage>(processor, std::move(columns), rowMode);
        auto* raw = grid.get();
        pages.push_back({ topTab, std::move(name), std::move(grid), [raw] { raw->refresh(); } });
    };
    const auto addRows = [this](int topTab, juce::String name,
                                Block block, std::vector<Group> groups) {
        auto page = std::make_unique<ParameterPage>(processor, block, std::move(groups));
        auto* raw = page.get();
        pages.push_back({ topTab, std::move(name), std::move(page), [raw] { raw->refresh(); } });
    };

    // COMMON
    addRows(kScene, "Scene common", Block::sceneCommon, { { "Scene", { 0x10, 0x12, 0x13 } } });

    // ZONES - all 16 zones as rows, one sub-page per parameter family.
    addGrid(kScene, "Zones", {
        { Block::zone, 0x04, "Rx Sw", 74 },   { Block::zone, 0x05, "Mute", 78 },
        { Block::zone, 0x07, "Volume", 86 },  { Block::zone, 0x08, "Pan", 86 },
        { Block::zone, 0x03, "MIDI Ch", 86 }, { Block::zone, 0x27, "Voice Assign", 92 },
        { Block::zone, 0x0B, "Mono/Poly", 88 }, { Block::zone, 0x0C, "Legato", 80 },
        { Block::zone, 0x1A, "Vel Sens", 86 }, { Block::zone, 0x25, "Output", 82 },
        { Block::zone, 0x23, "Chorus", 86 },  { Block::zone, 0x24, "Reverb", 86 }
    });
    addGrid(kScene, "Zone EQ", {
        { Block::zoneEq, 0x00, "Input Gain", 92 }, { Block::zoneEq, 0x01, "Low Gain", 88 },
        { Block::zoneEq, 0x02, "Mid Freq", 88 },   { Block::zoneEq, 0x03, "Mid Gain", 88 },
        { Block::zoneEq, 0x04, "Mid Q", 84 },      { Block::zoneEq, 0x05, "High Freq", 90 },
        { Block::zoneEq, 0x06, "High Gain", 90 },  { Block::zoneEq, 0x07, "Low Freq", 88 },
        { Block::zoneEq, 0x08, "EQ Sw", 76 }
    });
    addGrid(kScene, "Pitch / vibrato", {
        { Block::zone, 0x19, "Octave", 84 },   { Block::zone, 0x09, "Coarse", 84 },
        { Block::zone, 0x0A, "Fine", 84 },     { Block::zone, 0x0D, "Bend Range", 94 },
        { Block::zone, 0x28, "Bend Mode", 90 }, { Block::zone, 0x43, "Bend Hold", 86 },
        { Block::zone, 0x0E, "Porta Sw", 86 }, { Block::zone, 0x0F, "Porta Time", 92 },
        { Block::zone, 0x16, "Vib Rate", 86 }, { Block::zone, 0x17, "Vib Depth", 88 },
        { Block::zone, 0x18, "Vib Delay", 88 }
    });
    addGrid(kScene, "Scales", {
        { Block::zone, 0x29, "Scale Type", 104 }, { Block::zone, 0x2A, "Key", 76 },
        { Block::zone, 0x2B, "C", 72 },  { Block::zone, 0x2C, "C#", 72 },
        { Block::zone, 0x2D, "D", 72 },  { Block::zone, 0x2E, "D#", 72 },
        { Block::zone, 0x2F, "E", 72 },  { Block::zone, 0x30, "F", 72 },
        { Block::zone, 0x31, "F#", 72 }, { Block::zone, 0x32, "G", 72 },
        { Block::zone, 0x33, "G#", 72 }, { Block::zone, 0x34, "A", 72 },
        { Block::zone, 0x35, "A#", 72 }, { Block::zone, 0x36, "B", 72 }
    });
    addGrid(kScene, "Offsets / filters", {
        { Block::zone, 0x11, "Cutoff", 82 },  { Block::zone, 0x12, "Reson", 82 },
        { Block::zone, 0x13, "Attack", 82 },  { Block::zone, 0x14, "Decay", 82 },
        { Block::zone, 0x15, "Release", 82 }, { Block::zone, 0x37, "Rx PC", 72 },
        { Block::zone, 0x38, "Rx BS", 72 },   { Block::zone, 0x39, "Rx PB", 72 },
        { Block::zone, 0x3A, "Rx PA", 72 },   { Block::zone, 0x3B, "Rx CA", 72 },
        { Block::zone, 0x3C, "Rx MD", 72 },   { Block::zone, 0x3D, "Rx VO", 72 },
        { Block::zone, 0x3E, "Rx PN", 72 },   { Block::zone, 0x3F, "Rx EX", 72 },
        { Block::zone, 0x40, "Rx HD", 72 }
    });

    // EFFECTS
    // One screen: a scene has one reverb and one chorus, and they are set
    // against each other.
    addRows(kScene, "Scene effects", Block::reverb, {
        { "Reverb", { 0x00, 0x01, 0x02 } },
        { "Chorus", { 0x00, 0x01, 0x02, 0x03 }, Block::chorus }
    });

    // ZONE CONTROL, grouped the way the panel is: the eight knobs on one
    // page and the eight sliders on another, rather than seven numbered
    // slices of one address range.
    {
        const auto range = [](std::uint32_t first, std::uint32_t count) {
            std::vector<Column> columns;
            for (std::uint32_t step = 0; step < count; ++step)
                columns.push_back({ Block::zoneControl, first + step, {}, 94 });
            return columns;
        };
        const auto pick = [](std::initializer_list<std::uint32_t> offsets) {
            std::vector<Column> columns;
            for (const auto offset : offsets)
                columns.push_back({ Block::zoneControl, offset, {}, 102 });
            return columns;
        };

        addGrid(kScene, "Knobs 1-8", range(0x14, 8));
        addGrid(kScene, "Sliders 1-8", range(0x1C, 8));
        addGrid(kScene, "Controllers",
                pick({ 0x0C, 0x0D, 0x0E, 0x0F, 0x10, 0x11, 0x2C, 0x2D, 0x2E, 0x2F }));
        addGrid(kScene, "Zone switches", pick({ 0x00, 0x01, 0x02, 0x08, 0x09 }));
        addGrid(kScene, "Key and velocity", pick({ 0x04, 0x05, 0x06, 0x07 }));
        addGrid(kScene, "External MIDI",
                pick({ 0x33, 0x34, 0x35, 0x37, 0x39, 0x3B, 0x3D, 0x3F, 0x40, 0x41 }));
        addGrid(kScene, "External offsets",
                pick({ 0x42, 0x43, 0x45, 0x47, 0x49, 0x4B, 0x4D, 0x4F, 0x50, 0x52, 0x54 }));
        // The sixteen ASCII bytes of the external zone's name. A text field
        // would be better; until then they stay reachable rather than lost.
        addGrid(kScene, "External name", range(0x5C, 16));
    }

    // TONE - the Temporary Z-Core Tone of the selected zone. Partial-scoped
    // blocks use the same grid with partials as rows, so the four partials of
    // a tone are compared the way sixteen zones are.
    // One screen for the zone: its large controls stay at the top and the
    // tone's own settings sit under them, rather than being three tabs.
    addRows(kZone, "Zone", Block::toneCommon, {
        { "Tone common", { 0x10, 0x11, 0x12 } },
        { "Partial mix table", { 0x00, 0x01 }, Block::tonePmt }
    });
    {
        auto page = std::make_unique<EnvelopePage>(processor);
        auto* raw = page.get();
        pages.push_back({ kPartial, "Envelopes", std::move(page), [raw] { raw->refresh(); } });
    }
    {
        auto page = std::make_unique<LfoPage>(processor);
        auto* raw = page.get();
        pages.push_back({ kPartial, "LFOs", std::move(page), [raw] { raw->refresh(); } });
    }
    {
        // One page per section of the partial, named for what it holds.
        const auto addSection = [&](Block block, const juce::String& name,
                                    bool (*belongs)(std::string_view),
                                    int section) {
            const auto info = fantom0::blocks::blockInfo(block);
            std::vector<Column> columns;
            for (const auto& parameter : info.parameters) {
                if (!belongs(parameter.name))
                    continue;
                if (section >= 0 && partialSectionOf(parameter.name) != section)
                    continue;
                columns.push_back({ block, parameter.offset, {}, 94 });
            }
            if (columns.empty())
                return;
            // A section wider than about a dozen columns is split, but the
            // pages are numbered within the section rather than pretending to
            // be separate partials.
            constexpr int perPage = 11;
            int pageNumber = 1;
            const auto total = (static_cast<int>(columns.size()) + perPage - 1) / perPage;
            for (std::size_t first = 0; first < columns.size(); first += perPage) {
                const auto last = std::min(first + perPage, columns.size());
                std::vector<Column> slice(columns.begin() + static_cast<long>(first),
                                          columns.begin() + static_cast<long>(last));
                const auto title = total <= 1
                    ? name
                    : name + " " + juce::String(pageNumber) + "/" + juce::String(total);
                ++pageNumber;
                addGrid(kPartial, title, std::move(slice), ZoneGridPage::RowMode::partials);
            }
        };

        // Grouped by what each parameter does. Eight pages called "Osc" told
        // the reader nothing. One function assigns every parameter to exactly
        // one section, so nothing can be dropped by a gap between predicates.
        for (int section = 0; section < partialSectionCount(); ++section) {
            const auto wanted = section;
            addSection(Block::tonePartial, partialSectionName(section),
                       [](std::string_view) { return true; }, wanted);
        }

        const auto addPartialPages = [&](Block block, const juce::String& prefix,
                                         int perPage) {
            const auto info = fantom0::blocks::blockInfo(block);
            int pageNumber = 1;
            std::vector<Column> columns;
            const auto flush = [&] {
                if (columns.empty())
                    return;
                const auto name = pageNumber == 1 && static_cast<int>(info.parameters.size())
                                      <= perPage
                    ? prefix
                    : prefix + " " + juce::String(pageNumber);
                ++pageNumber;
                addGrid(kPartial, name, std::move(columns), ZoneGridPage::RowMode::partials);
                columns.clear();
            };
            for (const auto& parameter : info.parameters) {
                columns.push_back({ block, parameter.offset, {}, 94 });
                if (static_cast<int>(columns.size()) == perPage)
                    flush();
            }
            flush();
        };

        addPartialPages(Block::partialEq, "Partial EQ", 11);
        juce::ignoreUnused(addPartialPages);
    }

    // SELECTED ZONE keeps the original large-knob page; it has no component.

}

juce::Point<int> Fantom0EditorAudioProcessorEditor::activePreferredSize(
    juce::Component* component) const
{
    if (auto* grid = dynamic_cast<ZoneGridPage*>(component))
        return grid->preferredSize();
    if (auto* rows = dynamic_cast<ParameterPage*>(component))
        return rows->preferredSize();
    if (auto* envelopes = dynamic_cast<EnvelopePage*>(component))
        return envelopes->preferredSize();
    if (auto* lfos = dynamic_cast<LfoPage*>(component))
        return lfos->preferredSize();
    if (dynamic_cast<EngineNotice*>(component) != nullptr)
        return { 0, 0 };
    return { 0, 0 };
}

std::vector<int> Fantom0EditorAudioProcessorEditor::pageIndicesForTopTab(int topTab) const
{
    std::vector<int> indices;
    for (int index = 0; index < static_cast<int>(pages.size()); ++index) {
        if (pages[static_cast<std::size_t>(index)].topTab == topTab)
            indices.push_back(index);
    }
    return indices;
}

void Fantom0EditorAudioProcessorEditor::setActiveTopTab(int index)
{
    activeTopTab = juce::jlimit(0, kTopTabCount - 1, index);
    activeSubTab = 0;

    // The tone blocks are about 2 KB and only these pages need them, so they
    // are read when the tab is opened rather than on every Pull.
    if (activeTopTab == 1) {
        // Opening the zone screen, point the filter at the group this zone's
        // tone is actually in, rather than leaving it on "All tones".
        const auto tone = processor.selectedZoneTone();
        const auto group = [msb = tone.msb]() {
            switch (msb) {
            case 87: return 3;   // ZEN-Core preset
            case 93: case 101: return 3;
            case 89: return 4;   // SN Acoustic
            case 91: return 5;   // Virtual ToneWheel
            case 97: return 6;   // Model Expansion
            default: return 1;   // All tones
            }
        }();
        const auto user = tone.msb == 87 && tone.lsb == 0;
        toneGroupCombo.setSelectedId(user ? 2 : group, juce::sendNotificationSync);
    }

    if (activeTopTab == 1 || activeTopTab == 2) {
        if (!processor.selectedZoneToneLoaded())
            processor.pullSelectedZoneTone();
        // Land on the notice rather than on empty grids when this zone's tone
        // belongs to an engine the editor cannot read.
        if (!fantom0::engines::engineIsEditable(processor.selectedZoneEngine()))
            activeSubTab = 0;
    }

    subTabButtons.clear();
    const auto indices = pageIndicesForTopTab(activeTopTab);
    for (std::size_t position = 0; position < indices.size(); ++position) {
        auto button = std::make_unique<juce::TextButton>(
            pages[static_cast<std::size_t>(indices[position])].subName);
        const auto sub = static_cast<int>(position);
        button->onClick = [this, sub] { setActiveSubTab(sub); };
        addAndMakeVisible(button.get());
        subTabButtons.push_back(std::move(button));
    }

    resized();
}

void Fantom0EditorAudioProcessorEditor::setActiveSubTab(int index)
{
    const auto indices = pageIndicesForTopTab(activeTopTab);
    activeSubTab = juce::jlimit(0, juce::jmax(0, static_cast<int>(indices.size()) - 1), index);
    layOutTabContent();
    repaint();
}

void Fantom0EditorAudioProcessorEditor::layOutTabContent()
{
    const auto accent = juce::Colour(0xff46d39a);
    for (int index = 0; index < kTopTabCount; ++index) {
        auto& button = topTabButtons[static_cast<std::size_t>(index)];
        const auto selected = index == activeTopTab;
        button.setColour(juce::TextButton::buttonColourId,
                         juce::Colour(selected ? 0xff16212e : 0xff101a26));
        button.setColour(juce::TextButton::textColourOffId,
                         selected ? accent : juce::Colour(0xff7d8fa3));
    }
    for (std::size_t index = 0; index < subTabButtons.size(); ++index) {
        const auto selected = static_cast<int>(index) == activeSubTab;
        subTabButtons[index]->setColour(juce::TextButton::buttonColourId,
                                        juce::Colour(selected ? 0xff1d2b3a : 0xff101a26));
        subTabButtons[index]->setColour(juce::TextButton::textColourOffId,
                                        selected ? accent : juce::Colour(0xff7d8fa3));
    }

    const std::array<juce::Component*, 7> toneBrowser {
        &toneGroupCombo, &toneSearchEditor, &toneResultCombo, &tonePreviousButton,
        &toneNextButton, &tonePositionLabel, &toneLoadButton
    };
    for (auto* control : toneBrowser)
        control->setVisible(activeTopTab == 1);
    currentToneLabel.setVisible(activeTopTab == 1);

    const auto indices = pageIndicesForTopTab(activeTopTab);
    const auto activeIndex = (activeSubTab >= 0 && activeSubTab < static_cast<int>(indices.size()))
        ? indices[static_cast<std::size_t>(activeSubTab)]
        : -1;

    // The original knob page is made of the editor's own children, so it is
    // hidden rather than moved when another page is in front.
    const auto showKnobs = activeTopTab == 1;
    const std::array<juce::Component*, 19> knobPage {
        &levelSlider, &panSlider, &cutoffSlider, &resonanceSlider, &attackSlider,
        &decaySlider, &releaseSlider, &reverbSendSlider, &chorusSendSlider, &muteButton,
        &levelLabel, &panLabel, &cutoffLabel, &resonanceLabel, &attackLabel,
        &decayLabel, &releaseLabel, &reverbSendLabel, &chorusSendLabel
    };
    for (auto* control : knobPage)
        control->setVisible(showKnobs);

    auto* active = activeIndex >= 0
        ? pages[static_cast<std::size_t>(activeIndex)].component.get()
        : nullptr;

    if (active == nullptr) {
        pageViewport.setViewedComponent(nullptr, false);
        pageViewport.setVisible(false);
        return;
    }

    // In the zone scope the large controls keep a band at the top of the
    // panel and the page takes what is left.
    pageViewport.setBounds(showKnobs ? editorPanel.withTrimmedTop(kKnobBandHeight)
                                     : editorPanel);
    pageViewport.setVisible(true);

    // Size the page to what it needs, or to the panel when that is larger, so
    // scroll bars appear only when the window is genuinely too small.
    const auto preferred = activePreferredSize(active);
    active->setSize(juce::jmax(preferred.x, editorPanel.getWidth() - 12),
                    juce::jmax(preferred.y, editorPanel.getHeight() - 12));
    if (pageViewport.getViewedComponent() != active)
        pageViewport.setViewedComponent(active, false);

    if (pages[static_cast<std::size_t>(activeIndex)].refresh)
        pages[static_cast<std::size_t>(activeIndex)].refresh();
}

void Fantom0EditorAudioProcessorEditor::resized()
{
    auto area = getLocalBounds().reduced(16);
    auto header = area.removeFromTop(50);
    titleLabel.setBounds(header.removeFromLeft(560));
    subtitleLabel.setBounds(header.removeFromLeft(320));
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
    zonePanel = area.removeFromTop(124);
    auto zoneArea = zonePanel.reduced(12);
    zoneArea.removeFromTop(25);
    zoneLabel.setBounds(zoneArea.removeFromTop(22));
    zoneArea.removeFromTop(3);
    const auto buttonGap = 4;
    auto firstZoneRow = zoneArea.removeFromTop(23);
    zoneArea.removeFromTop(buttonGap);
    auto secondZoneRow = zoneArea.removeFromTop(23);
    auto placeZoneRow = [buttonGap](juce::Rectangle<int> bounds,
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
    placeZoneRow(firstZoneRow, zoneButtons, 0);
    placeZoneRow(secondZoneRow, zoneButtons, 8);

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
    // Two strips: the area, then the page within it.
    tabStrip = area.removeFromTop(30);
    {
        auto strip = tabStrip;
        const auto width = strip.getWidth() / kTopTabCount;
        for (auto& button : topTabButtons)
            button.setBounds(strip.removeFromLeft(width).reduced(1, 0));
    }
    area.removeFromTop(3);
    // The Tone area has far more pages than the others; one row of tabs would
    // squeeze them to unreadable slivers, so the strip wraps instead.
    constexpr int kMaxTabsPerRow = 9;
    constexpr int kSubTabRowHeight = 26;
    const auto subTabCount = static_cast<int>(subTabButtons.size()) > 1
        ? static_cast<int>(subTabButtons.size()) : 0;
    for (std::size_t index = 0; index < subTabButtons.size(); ++index)
        subTabButtons[index]->setVisible(subTabButtons.size() > 1);
    const auto subTabRows = subTabCount <= kMaxTabsPerRow
        ? 1
        : (subTabCount + kMaxTabsPerRow - 1) / kMaxTabsPerRow;
    subTabStrip = area.removeFromTop(kSubTabRowHeight * subTabRows);
    if (subTabCount > 0) {
        const auto perRow = (subTabCount + subTabRows - 1) / subTabRows;
        for (int index = 0; index < subTabCount; ++index) {
            const auto row = index / perRow;
            const auto column = index % perRow;
            const auto width = subTabStrip.getWidth() / perRow;
            subTabButtons[static_cast<std::size_t>(index)]->setBounds(
                juce::Rectangle<int> { subTabStrip.getX() + column * width,
                                       subTabStrip.getY() + row * kSubTabRowHeight,
                                       width, kSubTabRowHeight }.reduced(1, 1));
        }
    }

    // The tone browser belongs with the zone's other parameters, so it sits
    // below the tabs in the content area rather than above them.
    const auto showToneBrowser = activeTopTab == 1;
    if (showToneBrowser)
        area.removeFromTop(8);
    tonePanel = showToneBrowser ? area.removeFromTop(108) : juce::Rectangle<int>();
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

    // Sixteen rows need about 530px. The log keeps a readable minimum and the
    // grid takes the rest, so a default-size window shows the whole scene.
    constexpr int kLogHeight = 132;
    editorPanel = area.removeFromTop(juce::jmax(300, area.getHeight() - kLogHeight));
    layOutTabContent();

    auto editor = editorPanel.withHeight(juce::jmin(editorPanel.getHeight(),
                                                    kKnobBandHeight)).reduced(12);
    editor.removeFromTop(28);
    auto knobRow = editor;
    auto placeSlider = [](juce::Rectangle<int>& row, int columnsRemaining,
                          juce::Slider& slider, juce::Label& label) {
        auto column = row.removeFromLeft(row.getWidth() / columnsRemaining);
        label.setBounds(column.removeFromTop(22));
        const auto diameter = juce::jmin(column.getWidth(), column.getHeight());
        slider.setBounds(column.withSizeKeepingCentre(diameter, column.getHeight()).reduced(4, 0));
    };
    placeSlider(knobRow, 9, levelSlider, levelLabel);
    placeSlider(knobRow, 8, panSlider, panLabel);
    placeSlider(knobRow, 7, cutoffSlider, cutoffLabel);
    placeSlider(knobRow, 6, resonanceSlider, resonanceLabel);
    placeSlider(knobRow, 5, attackSlider, attackLabel);
    placeSlider(knobRow, 4, decaySlider, decayLabel);
    placeSlider(knobRow, 3, releaseSlider, releaseLabel);
    placeSlider(knobRow, 2, reverbSendSlider, reverbSendLabel);
    placeSlider(knobRow, 1, chorusSendSlider, chorusSendLabel);

    area.removeFromTop(8);
    logPanel = area;
    auto logBounds = logPanel.reduced(12);
    logBounds.removeFromTop(27);
    logEditor.setBounds(logBounds);
}

void Fantom0EditorAudioProcessorEditor::refreshPortLists()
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
            || (oldInput.isEmpty() && inputDevices[index].name.containsIgnoreCase("FANTOM")
                && !inputDevices[index].name.containsIgnoreCase("CTRL")))
            selectedInputId = itemId;
    }

    int selectedOutputId = 0;
    for (std::size_t index = 0; index < outputDevices.size(); ++index) {
        const auto itemId = static_cast<int>(index) + 1;
        outputCombo.addItem(outputDevices[index].name, itemId);
        if (outputDevices[index].identifier == oldOutput
            || (oldOutput.isEmpty() && outputDevices[index].name.containsIgnoreCase("FANTOM")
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

void Fantom0EditorAudioProcessorEditor::refreshStatus()
{
    const auto status = processor.uiStatus();
    const auto snapshotBecameValid = status.selectedZoneValid && !lastSelectedZoneValid;
    lastSelectedZoneValid = status.selectedZoneValid;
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

    // The scene being edited is the single most useful thing on screen, so it
    // becomes the headline as soon as a Pull has read it.
    if (status.sceneName.isNotEmpty()) {
        titleLabel.setText(status.sceneName.toUpperCase(), juce::dontSendNotification);
        subtitleLabel.setText("FANTOM-0 EDITOR  |  Temporary Scene  |  16-Zone editor",
                              juce::dontSendNotification);
    } else {
        titleLabel.setText("FANTOM-0 EDITOR", juce::dontSendNotification);
        subtitleLabel.setText("Unofficial Roland FANTOM-06 / 07 / 08  |  16-Zone editor",
                              juce::dontSendNotification);
    }
    snapshotLabel.setText(status.snapshotText + (status.liveWriteEnabled ? "  |  LIVE WRITE ON" : ""),
                          juce::dontSendNotification);
    snapshotLabel.setColour(juce::Label::textColourId,
                            juce::Colour(status.selectedZoneValid ? primary : mutedText));
    errorLabel.setText(status.lastError, juce::dontSendNotification);

    connectButton.setButtonText(status.connected ? "Disconnect" : "Connect");
    const auto operationInProgress = status.identifying || status.pulling || status.pushInProgress;
    identifyButton.setEnabled(status.connected && !operationInProgress);
    pullButton.setEnabled(status.identified && !operationInProgress);
    pushButton.setEnabled(status.identified && status.selectedZoneValid
                          && status.snapshotMatchesDevice && !operationInProgress);
    inputCombo.setEnabled(!status.connected);
    outputCombo.setEnabled(!status.connected);
    liveWriteButton.setEnabled(status.identified && status.selectedZoneValid
                               && status.snapshotMatchesDevice && !operationInProgress);
    const auto canEditPart = status.identified && status.selectedZoneValid
        && status.snapshotMatchesDevice && !operationInProgress;
    const std::array<juce::Component*, 10> zoneControls {
        &levelSlider, &panSlider, &cutoffSlider, &resonanceSlider,
        &attackSlider, &decaySlider, &releaseSlider, &reverbSendSlider,
        &chorusSendSlider, &muteButton
    };
    for (auto* control : zoneControls)
        control->setEnabled(canEditPart);
    reverbSwitch.setEnabled(status.identified && status.reverbValid
                            && status.snapshotMatchesDevice && !operationInProgress);
    reverbTypeCombo.setEnabled(reverbSwitch.isEnabled());
    refreshZoneButtons();
    refreshCurrentToneLabel();
    refreshToneNavigation();

    if (attachedPart != processor.selectedZoneIndex()) {
        rebuildZoneAttachments();
        rebuildToneResults(true);
    }
}

void Fantom0EditorAudioProcessorEditor::selectTrackPart(int zoneIndex)
{
    const auto statusBefore = processor.uiStatus();
    if (statusBefore.identifying || statusBefore.pulling || statusBefore.pushInProgress)
        return;

    processor.setSelectedZoneIndex(zoneIndex);
    if (processor.selectedZoneIndex() != juce::jlimit(0, 15, zoneIndex))
        return;
    rebuildZoneAttachments();
    rebuildToneResults(true);
    refreshStatus();

    const auto status = processor.uiStatus();
    if (status.identified && (!status.selectedZoneValid || !status.receiveChannelVerified))
        processor.pullSelectedZoneFromDevice();
}

void Fantom0EditorAudioProcessorEditor::refreshZoneButtons()
{
    const auto status = processor.uiStatus();
    const auto selectedPart = juce::jlimit(0, 15, status.selectedZoneIndex);
    const auto operationInProgress = status.identifying || status.pulling || status.pushInProgress;

    const auto arrow = utf8("  \xE2\x86\x92  ");
    auto routeText = "THIS DAW TRACK" + arrow + "ZONE "
        + juce::String(selectedPart + 1) + arrow + "MIDI CH "
        + juce::String(status.selectedZoneReceiveChannel);
    routeText += status.receiveChannelVerified ? "  (verified from FANTOM)" : "  (fallback; Pull verifies it)";
    if (status.receiveChannelVerified && !status.selectedZoneSwitchOn)
        routeText += "  |  WARNING: PART SWITCH IS OFF";
    zoneLabel.setText(routeText, juce::dontSendNotification);
    zoneLabel.setColour(juce::Label::textColourId,
                        juce::Colour(status.receiveChannelVerified && !status.selectedZoneSwitchOn
                                         ? danger : primary));

    for (int zone = 0; zone < static_cast<int>(zoneButtons.size()); ++zone) {
        auto& button = zoneButtons[static_cast<std::size_t>(zone)];
        const auto selected = zone == selectedPart;
        const auto valid = (status.validZonesMask
                            & (std::uint16_t { 1 } << zone)) != 0;
        button.setButtonText("PART " + juce::String(zone + 1).paddedLeft('0', 2));
        button.setColour(juce::TextButton::buttonColourId,
                         juce::Colour(selected ? primary : (valid ? 0xff235f50 : panelBorder)));
        button.setColour(juce::TextButton::textColourOffId,
                         juce::Colour(selected ? background : text));
        button.setEnabled(!operationInProgress);
    }
}

void Fantom0EditorAudioProcessorEditor::rebuildZoneAttachments()
{
    levelAttachment.reset();
    panAttachment.reset();
    cutoffAttachment.reset();
    resonanceAttachment.reset();
    attackAttachment.reset();
    releaseAttachment.reset();
    reverbSendAttachment.reset();
    muteAttachment.reset();

    const auto zone = processor.selectedZoneIndex();
    attachedPart = zone;
    auto& state = processor.parameters();
    levelAttachment = std::make_unique<SliderAttachment>(
        state, Fantom0EditorAudioProcessor::zoneParameterId(zone, Fantom0EditorAudioProcessor::ZoneParameter::level), levelSlider);
    panAttachment = std::make_unique<SliderAttachment>(
        state, Fantom0EditorAudioProcessor::zoneParameterId(zone, Fantom0EditorAudioProcessor::ZoneParameter::pan), panSlider);
    cutoffAttachment = std::make_unique<SliderAttachment>(
        state, Fantom0EditorAudioProcessor::zoneParameterId(zone, Fantom0EditorAudioProcessor::ZoneParameter::cutoff), cutoffSlider);
    resonanceAttachment = std::make_unique<SliderAttachment>(
        state, Fantom0EditorAudioProcessor::zoneParameterId(zone, Fantom0EditorAudioProcessor::ZoneParameter::resonance), resonanceSlider);
    attackAttachment = std::make_unique<SliderAttachment>(
        state, Fantom0EditorAudioProcessor::zoneParameterId(zone, Fantom0EditorAudioProcessor::ZoneParameter::attack), attackSlider);
    decayAttachment = std::make_unique<SliderAttachment>(
        state, Fantom0EditorAudioProcessor::zoneParameterId(zone, Fantom0EditorAudioProcessor::ZoneParameter::decay), decaySlider);
    releaseAttachment = std::make_unique<SliderAttachment>(
        state, Fantom0EditorAudioProcessor::zoneParameterId(zone, Fantom0EditorAudioProcessor::ZoneParameter::release), releaseSlider);
    reverbSendAttachment = std::make_unique<SliderAttachment>(
        state, Fantom0EditorAudioProcessor::zoneParameterId(zone, Fantom0EditorAudioProcessor::ZoneParameter::reverbSend), reverbSendSlider);
    chorusSendAttachment = std::make_unique<SliderAttachment>(
        state, Fantom0EditorAudioProcessor::zoneParameterId(zone, Fantom0EditorAudioProcessor::ZoneParameter::chorusSend), chorusSendSlider);
    muteAttachment = std::make_unique<ButtonAttachment>(
        state, Fantom0EditorAudioProcessor::zoneParameterId(zone, Fantom0EditorAudioProcessor::ZoneParameter::mute), muteButton);
}

const fantom0::tones::ToneEntry* Fantom0EditorAudioProcessorEditor::selectedToneEntry() const
{
    const auto index = toneResultCombo.getSelectedId() - 1;
    return juce::isPositiveAndBelow(index, static_cast<int>(toneResultEntries.size()))
        ? toneResultEntries[static_cast<std::size_t>(index)] : nullptr;
}

void Fantom0EditorAudioProcessorEditor::applyTone(const fantom0::tones::ToneEntry& tone)
{
    processor.selectToneForSelectedPart(
        tone.midi.bankMsb, tone.midi.bankLsb, tone.midi.program);
    refreshCurrentToneLabel();
    refreshToneNavigation();
}

void Fantom0EditorAudioProcessorEditor::stepTone(int direction)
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

void Fantom0EditorAudioProcessorEditor::refreshToneNavigation()
{
    const auto count = static_cast<int>(toneResultEntries.size());
    const auto selectedId = toneResultCombo.getSelectedId();
    const auto status = processor.uiStatus();
    const auto operationInProgress = status.identifying || status.pulling || status.pushInProgress;
    const auto canLoad = status.identified && status.selectedZoneValid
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

void Fantom0EditorAudioProcessorEditor::rebuildToneResults(bool selectCurrentTone)
{
    const auto* previous = selectedToneEntry();
    const auto current = processor.selectedZoneTone();
    const auto* currentEntry = fantom0::tones::findFactoryTone({
        static_cast<std::uint8_t>(current.msb),
        static_cast<std::uint8_t>(current.lsb),
        static_cast<std::uint8_t>(current.program)
    });
    std::optional<fantom0::tones::ToneTuple> preferredTuple;
    if (const auto* preferred = selectCurrentTone ? currentEntry : previous)
        preferredTuple = preferred->midi;
    const auto query = toneSearchEditor.getText().trim();
    const auto filter = toneGroupCombo.getSelectedId();

    toneResultCombo.clear(juce::dontSendNotification);
    toneResultEntries.clear();
    int preferredId = 0;
    for (const auto& entry : fantom0::tones::factoryToneCatalog()) {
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

void Fantom0EditorAudioProcessorEditor::refreshCurrentToneLabel()
{
    const auto status = processor.uiStatus();
    if (status.pushInProgress) {
        currentToneLabel.setText("Zone " + juce::String(processor.selectedZoneIndex() + 1)
                                     + ": writing change and verifying read-back...",
                                 juce::dontSendNotification);
        currentToneLabel.setColour(juce::Label::textColourId, juce::Colour(warning));
        return;
    }
    if (!status.selectedZoneValid) {
        currentToneLabel.setText("Current tone: Pull from FANTOM to read Zone "
                                     + juce::String(processor.selectedZoneIndex() + 1),
                                 juce::dontSendNotification);
        currentToneLabel.setColour(juce::Label::textColourId, juce::Colour(mutedText));
        return;
    }

    const auto current = processor.selectedZoneTone();
    const auto tuple = fantom0::tones::ToneTuple {
        static_cast<std::uint8_t>(current.msb),
        static_cast<std::uint8_t>(current.lsb),
        static_cast<std::uint8_t>(current.program)
    };
    const auto* entry = fantom0::tones::findFactoryTone(tuple);
    auto description = entry != nullptr
        ? toneKind(*entry) + " | " + utf8(entry->category) + " | " + utf8(entry->name)
        : juce::String("User / EXP / unlisted tone");
    description << "  [MSB " << current.msb << ", LSB " << current.lsb
                << ", PC " << (current.program + 1) << "]";
    currentToneLabel.setText("Current Zone " + juce::String(processor.selectedZoneIndex() + 1)
                                 + ": " + description,
                             juce::dontSendNotification);
    currentToneLabel.setColour(juce::Label::textColourId,
                               juce::Colour(entry != nullptr ? primary : warning));
}

void Fantom0EditorAudioProcessorEditor::showPushConfirmation()
{
    const auto zone = processor.selectedZoneIndex() + 1;
    const auto options = juce::MessageBoxOptions()
        .withIconType(juce::MessageBoxIconType::WarningIcon)
        .withTitle("Push snapshot to FANTOM")
        .withMessage("This writes the current Tone assignment and eight editable Zone "
                     + juce::String(zone)
                     + " parameters, plus the valid Reverb snapshot, to the FANTOM temporary Scene. "
                       "It does not write User Memory. Continue?")
        .withButton("Push to FANTOM")
        .withButton("Cancel");

    juce::AlertWindow::showAsync(options,
        [safe = juce::Component::SafePointer<Fantom0EditorAudioProcessorEditor>(this)](int result) {
            if (safe != nullptr && result == 1)
                safe->processor.pushSelectedSnapshotToDevice();
        });
}

juce::String Fantom0EditorAudioProcessorEditor::selectedInputIdentifier() const
{
    const auto index = inputCombo.getSelectedId() - 1;
    return juce::isPositiveAndBelow(index, static_cast<int>(inputDevices.size()))
        ? inputDevices[static_cast<std::size_t>(index)].identifier : juce::String {};
}

juce::String Fantom0EditorAudioProcessorEditor::selectedOutputIdentifier() const
{
    const auto index = outputCombo.getSelectedId() - 1;
    return juce::isPositiveAndBelow(index, static_cast<int>(outputDevices.size()))
        ? outputDevices[static_cast<std::size_t>(index)].identifier : juce::String {};
}

void Fantom0EditorAudioProcessorEditor::fantomStatusChanged()
{
    refreshPortLists();
    refreshStatus();
}

void Fantom0EditorAudioProcessorEditor::fantomLogChanged()
{
    logEditor.setText(processor.diagnosticLog(), false);
    logEditor.moveCaretToEnd();
}

void Fantom0EditorAudioProcessorEditor::timerCallback()
{
    refreshStatus();
}
