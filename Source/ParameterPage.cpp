#include "ParameterPage.h"

#include <algorithm>
#include <cstdlib>

namespace {

constexpr auto kPanelBackground = 0xff16212e;
constexpr auto kPanelBorder = 0xff24323f;
constexpr auto kSectionText = 0xff7d8fa3;
constexpr auto kRowText = 0xffa9bacb;

constexpr int kRowHeight = 30;
constexpr int kSectionHeader = 24;
constexpr int kLabelWidth = 250;

/** Splits a labels field such as "OFF, ON" or "MONO, POLY, TONE". */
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

/** True for a labels field that is a display range such as "-64 - 63".
    Roland also prints ranges this editor must not treat as numbers, such as
    the pan range "L64 - 63R", so the match has to be strict.
*/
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
    if (lowText.isEmpty() || highText.isEmpty())
        return false;

    const auto numeric = [](const juce::String& value) {
        if (value.isEmpty())
            return false;
        const auto body = value.startsWithChar('-') ? value.substring(1) : value;
        return body.isNotEmpty() && body.containsOnly("0123456789");
    };
    if (!numeric(lowText) || !numeric(highText))
        return false;

    low = lowText.getIntValue();
    high = highText.getIntValue();
    return high > low;
}

} // namespace

ParameterPage::ParameterPage(Fantom0EditorAudioProcessor& processorIn,
                             fantom0::blocks::BlockId blockIn,
                             std::vector<Group> groups)
    : processor(processorIn), block(blockIn)
{
    for (auto& group : groups) {
        Section section;
        section.title = group.title;

        const auto groupBlock = group.block.value_or(block);
        const auto info = fantom0::blocks::blockInfo(groupBlock);
        for (const auto offset : group.offsets) {
            const auto found = std::find_if(
                info.parameters.begin(), info.parameters.end(),
                [offset](const fantom0::params::Parameter& candidate) {
                    return candidate.offset == offset;
                });
            if (found != info.parameters.end())
                buildRow(section, *found, groupBlock);
        }

        if (!section.rows.empty())
            sections.push_back(std::move(section));
    }

    refresh();
}

ParameterPage::~ParameterPage() = default;

void ParameterPage::buildRow(Section& section, const fantom0::params::Parameter& parameter,
                             fantom0::blocks::BlockId rowBlock)
{
    auto row = std::make_unique<Row>();
    row->parameter = &parameter;
    row->block = rowBlock;

    auto title = juce::String(std::string(parameter.name));
    // The CC or RPN number in brackets is useful but not worth the width.
    const auto bracket = title.indexOfChar('(');
    if (bracket > 0)
        title = title.substring(0, bracket).trim();
    row->name.setText(title, juce::dontSendNotification);
    row->name.setColour(juce::Label::textColourId, juce::Colour(kRowText));
    row->name.setFont(juce::FontOptions(13.0f));
    addAndMakeVisible(row->name);

    const auto labels = valueLabels(parameter.labels);
    const auto span = parameter.maximum - parameter.minimum + 1;

    if (labels.size() > 1 && labels.size() == span) {
        row->usesCombo = true;
        for (int index = 0; index < labels.size(); ++index)
            row->combo.addItem(labels[index], index + 1);
        row->combo.onChange = [this, raw = row.get()] {
            if (!loading && raw->combo.getSelectedId() > 0)
                writeRow(*raw, raw->parameter->minimum + raw->combo.getSelectedId() - 1);
        };
        addAndMakeVisible(row->combo);
    } else {
        int low = 0;
        int high = 0;
        if (parseDisplayRange(parameter.labels, low, high)
            && (high - low) == (parameter.maximum - parameter.minimum)) {
            row->hasDisplayRange = true;
            row->displayMinimum = low;
        }

        row->slider.setSliderStyle(juce::Slider::LinearHorizontal);
        row->slider.setTextBoxStyle(juce::Slider::TextBoxRight, false, 72, 22);
        row->slider.setRange(parameter.minimum, parameter.maximum, 1.0);
        if (row->hasDisplayRange) {
            const auto shift = row->displayMinimum - parameter.minimum;
            row->slider.textFromValueFunction = [shift](double value) {
                return juce::String(static_cast<int>(value) + shift);
            };
            row->slider.valueFromTextFunction = [shift](const juce::String& text) {
                return static_cast<double>(text.getIntValue() - shift);
            };
        }
        row->slider.onValueChange = [this, raw = row.get()] {
            if (!loading)
                writeRow(*raw, static_cast<int>(raw->slider.getValue()));
        };
        addAndMakeVisible(row->slider);
    }

    section.rows.push_back(std::move(row));
}

void ParameterPage::writeRow(const Row& row, int rawValue)
{
    processor.writeSceneParameter(row.block, processor.selectedZoneIndex(),
                                  row.parameter->offset, row.parameter->byteCount,
                                  rawValue);
}

void ParameterPage::refresh()
{
    const auto zone = processor.selectedZoneIndex();

    // Setting a control fires its callback, which would write the value we
    // just read straight back to the instrument.
    loading = true;
    for (auto& section : sections) {
        for (auto& row : section.rows) {
            const auto valid = processor.sceneBlockValid(row->block, zone);
            const auto value = processor.sceneParameterValue(
                row->block, zone, row->parameter->offset, row->parameter->byteCount);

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
    }
    loading = false;
}

juce::Point<int> ParameterPage::preferredSize() const
{
    auto height = 24;
    for (const auto& section : sections)
        height += kSectionHeader + static_cast<int>(section.rows.size()) * kRowHeight + 8;
    return { kLabelWidth + 260, height };
}

void ParameterPage::resized()
{
    auto area = getLocalBounds().reduced(12);

    for (auto& section : sections) {
        auto header = area.removeFromTop(kSectionHeader);
        juce::ignoreUnused(header);

        for (auto& row : section.rows) {
            auto line = area.removeFromTop(kRowHeight);
            row->name.setBounds(line.removeFromLeft(kLabelWidth));
            if (row->usesCombo)
                row->combo.setBounds(line.removeFromLeft(230).reduced(0, 3));
            else
                row->slider.setBounds(line.reduced(0, 3));
        }
        area.removeFromTop(8);
    }
}

void ParameterPage::paint(juce::Graphics& graphics)
{
    graphics.setColour(juce::Colour(kPanelBackground));
    graphics.fillRoundedRectangle(getLocalBounds().toFloat(), 6.0f);
    graphics.setColour(juce::Colour(kPanelBorder));
    graphics.drawRoundedRectangle(getLocalBounds().toFloat().reduced(0.5f), 6.0f, 1.0f);

    auto area = getLocalBounds().reduced(12);
    graphics.setFont(juce::FontOptions(11.0f, juce::Font::bold));
    for (auto& section : sections) {
        auto header = area.removeFromTop(kSectionHeader);
        graphics.setColour(juce::Colour(kSectionText));
        graphics.drawText(section.title.toUpperCase(), header, juce::Justification::centredLeft);
        area.removeFromTop(static_cast<int>(section.rows.size()) * kRowHeight + 8);
    }
}
