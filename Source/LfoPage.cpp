#include "LfoPage.h"

#include <algorithm>

namespace {

constexpr auto kBackground = 0xff16212e;
constexpr auto kBorder = 0xff24323f;
constexpr auto kAccent = 0xff46d39a;
constexpr auto kRowText = 0xffa9bacb;
constexpr auto kMuted = 0xff7d8fa3;

constexpr int kHeaderHeight = 38;
constexpr int kTitleHeight = 24;
constexpr int kRowHeight = 28;
constexpr int kLabelWidth = 128;
constexpr int kGap = 16;

// LFO 2 repeats LFO 1's layout this far along the block.
constexpr std::uint32_t kLfoStride = 0x4F;
// The sixteen steps and sixteen step curves start here within one LFO; they
// are a step sequence rather than LFO settings and belong on their own page.
constexpr std::uint32_t kStepsBegin = 0x1F;

juce::StringArray valueLabels(std::string_view labels)
{
    auto text = juce::String(std::string(labels));
    if (text.isEmpty())
        return {};
    auto tokens = juce::StringArray::fromTokens(text, ",", "");
    tokens.trim();
    tokens.removeEmptyStrings();
    return tokens;
}

bool parseDisplayRange(std::string_view labels, int& low, int& high)
{
    const auto text = juce::String(std::string(labels)).trim();
    if (text.isEmpty())
        return false;
    const auto separator = text.indexOfChar(1, '-');
    if (separator <= 0)
        return false;
    const auto lowText = text.substring(0, separator).trim();
    const auto highText = text.substring(separator + 1).trim();
    const auto numeric = [](const juce::String& value) {
        if (value.isEmpty())
            return false;
        const auto body = value.startsWithChar('-') || value.startsWithChar('+')
            ? value.substring(1) : value;
        return body.isNotEmpty() && body.containsOnly("0123456789");
    };
    if (!numeric(lowText) || !numeric(highText))
        return false;
    low = lowText.getIntValue();
    high = highText.getIntValue();
    return high > low;
}

} // namespace

LfoPage::LfoPage(Fantom0EditorAudioProcessor& processorIn)
    : processor(processorIn)
{
    for (int index = 0; index < fantom0::blocks::kPartialCount; ++index) {
        auto& button = partialButtons[static_cast<std::size_t>(index)];
        button.setButtonText("Partial " + juce::String(index + 1));
        button.onClick = [this, index] {
            selectedPartial = index;
            refresh();
        };
        addAndMakeVisible(button);
    }

    const auto info = fantom0::blocks::blockInfo(fantom0::blocks::BlockId::partialLfo);
    for (const auto& parameter : info.parameters) {
        if (parameter.offset >= kStepsBegin && parameter.offset < kLfoStride)
            continue;                                   // LFO 1's step sequence
        if (parameter.offset >= kLfoStride + kStepsBegin)
            continue;                                   // LFO 2's step sequence
        buildRow(parameter, parameter.offset < kLfoStride ? 0 : 1);
    }

    refresh();
}

LfoPage::~LfoPage() = default;

void LfoPage::buildRow(const fantom0::params::Parameter& parameter, int lfo)
{
    auto row = std::make_unique<Row>();
    row->parameter = &parameter;
    row->offset = parameter.offset;
    row->lfo = lfo;

    auto title = juce::String(std::string(parameter.name));
    row->name.setText(title, juce::dontSendNotification);
    row->name.setColour(juce::Label::textColourId, juce::Colour(kRowText));
    row->name.setFont(juce::FontOptions(12.0f));
    addAndMakeVisible(row->name);

    const auto labels = valueLabels(parameter.labels);
    const auto span = parameter.maximum - parameter.minimum + 1;

    if (labels.size() > 1 && labels.size() == span) {
        row->usesCombo = true;
        for (int index = 0; index < labels.size(); ++index)
            row->combo.addItem(labels[index], index + 1);
        row->combo.onChange = [this, raw = row.get()] {
            if (!loading && raw->combo.getSelectedId() > 0)
                processor.writeSceneParameter(
                    fantom0::blocks::BlockId::partialLfo, processor.selectedZoneIndex(),
                    raw->offset, raw->parameter->byteCount,
                    raw->parameter->minimum + raw->combo.getSelectedId() - 1,
                    selectedPartial);
        };
        addAndMakeVisible(row->combo);
    } else {
        int low = 0;
        int high = 0;
        if (parseDisplayRange(parameter.labels, low, high)
            && (high - low) == (parameter.maximum - parameter.minimum))
            row->displayShift = low - parameter.minimum;

        row->slider.setSliderStyle(juce::Slider::IncDecButtons);
        row->slider.setTextBoxStyle(juce::Slider::TextBoxLeft, false, 58, 22);
        row->slider.setIncDecButtonsMode(juce::Slider::incDecButtonsDraggable_Vertical);
        row->slider.setRange(parameter.minimum, parameter.maximum, 1.0);
        if (row->displayShift != 0) {
            const auto shift = row->displayShift;
            row->slider.textFromValueFunction = [shift](double value) {
                return juce::String(static_cast<int>(value) + shift);
            };
            row->slider.valueFromTextFunction = [shift](const juce::String& text) {
                return static_cast<double>(text.getIntValue() - shift);
            };
        }
        row->slider.onValueChange = [this, raw = row.get()] {
            if (!loading)
                processor.writeSceneParameter(
                    fantom0::blocks::BlockId::partialLfo, processor.selectedZoneIndex(),
                    raw->offset, raw->parameter->byteCount,
                    static_cast<int>(raw->slider.getValue()), selectedPartial);
        };
        addAndMakeVisible(row->slider);
    }

    rows.push_back(std::move(row));
}

void LfoPage::refresh()
{
    loading = true;
    const auto zone = processor.selectedZoneIndex();
    const auto valid = processor.sceneBlockValid(
        fantom0::blocks::BlockId::partialLfo, zone, selectedPartial);

    for (auto& row : rows) {
        const auto value = processor.sceneParameterValue(
            fantom0::blocks::BlockId::partialLfo, zone, row->offset,
            row->parameter->byteCount, selectedPartial);
        if (row->usesCombo) {
            const auto item = value - row->parameter->minimum + 1;
            if (item >= 1 && item <= row->combo.getNumItems())
                row->combo.setSelectedId(item, juce::dontSendNotification);
            row->combo.setEnabled(valid);
        } else {
            row->slider.setValue(value, juce::dontSendNotification);
            row->slider.setEnabled(valid);
        }
    }
    loading = false;
    repaint();
}

juce::Point<int> LfoPage::preferredSize() const
{
    auto tallest = 0;
    for (int lfo = 0; lfo < 2; ++lfo) {
        const auto count = static_cast<int>(std::count_if(
            rows.begin(), rows.end(),
            [lfo](const std::unique_ptr<Row>& row) { return row->lfo == lfo; }));
        tallest = std::max(tallest, count);
    }
    return { 2 * (kLabelWidth + 190) + kGap + 28,
             kHeaderHeight + kTitleHeight + tallest * kRowHeight + 28 };
}

void LfoPage::resized()
{
    auto area = getLocalBounds().reduced(14);
    auto header = area.removeFromTop(kHeaderHeight);
    auto selector = header.removeFromLeft(header.getWidth() / 2);
    const auto buttonWidth = selector.getWidth() / fantom0::blocks::kPartialCount;
    for (auto& button : partialButtons)
        button.setBounds(selector.removeFromLeft(buttonWidth).reduced(2, 5));

    const auto columnWidth = (area.getWidth() - kGap) / 2;
    for (int lfo = 0; lfo < 2; ++lfo) {
        auto column = area.withX(area.getX() + lfo * (columnWidth + kGap))
                          .withWidth(columnWidth);
        column.removeFromTop(kTitleHeight);
        for (auto& row : rows) {
            if (row->lfo != lfo)
                continue;
            auto line = column.removeFromTop(kRowHeight);
            row->name.setBounds(line.removeFromLeft(kLabelWidth));
            if (row->usesCombo)
                row->combo.setBounds(line.removeFromLeft(190).reduced(0, 3));
            else
                row->slider.setBounds(line.removeFromLeft(190).reduced(0, 3));
        }
    }
}

void LfoPage::paint(juce::Graphics& graphics)
{
    graphics.setColour(juce::Colour(kBackground));
    graphics.fillRoundedRectangle(getLocalBounds().toFloat(), 6.0f);
    graphics.setColour(juce::Colour(kBorder));
    graphics.drawRoundedRectangle(getLocalBounds().toFloat().reduced(0.5f), 6.0f, 1.0f);

    for (int index = 0; index < fantom0::blocks::kPartialCount; ++index) {
        const auto selected = index == selectedPartial;
        auto& button = partialButtons[static_cast<std::size_t>(index)];
        button.setColour(juce::TextButton::buttonColourId,
                         juce::Colour(selected ? 0xff214536 : 0xff182330));
        button.setColour(juce::TextButton::textColourOffId,
                         juce::Colour(selected ? kAccent : kMuted));
    }

    auto area = getLocalBounds().reduced(14);
    auto header = area.removeFromTop(kHeaderHeight);
    header.removeFromLeft(header.getWidth() / 2);
    graphics.setColour(juce::Colour(kMuted));
    graphics.setFont(juce::FontOptions(11.0f));
    graphics.drawText("Rate is raw 0-1023 unless Rate Sync is on, when it is a note value",
                      header, juce::Justification::centredRight);

    const auto columnWidth = (area.getWidth() - kGap) / 2;
    graphics.setFont(juce::FontOptions(13.0f));
    for (int lfo = 0; lfo < 2; ++lfo) {
        auto column = area.withX(area.getX() + lfo * (columnWidth + kGap))
                          .withWidth(columnWidth);
        graphics.setColour(juce::Colour(kAccent));
        graphics.drawText("LFO " + juce::String(lfo + 1),
                          column.removeFromTop(kTitleHeight),
                          juce::Justification::centredLeft);
    }
}
