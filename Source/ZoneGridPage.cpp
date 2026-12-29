#include "ZoneGridPage.h"

#include <algorithm>

namespace {

constexpr auto kBackground = 0xff16212e;
constexpr auto kBorder = 0xff24323f;
constexpr auto kHeadingText = 0xffa9bacb;
constexpr auto kZoneText = 0xffdde6ef;
constexpr auto kRowStripe = 0x12ffffff;

constexpr int kRowHeight = 30;
constexpr int kHeaderHeight = 34;
constexpr int kZoneColumnWidth = 62;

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
        const auto body = value.startsWithChar('-') ? value.substring(1) : value;
        return body.isNotEmpty() && body.containsOnly("0123456789");
    };
    if (!numeric(lowText) || !numeric(highText))
        return false;

    low = lowText.getIntValue();
    high = highText.getIntValue();
    return high > low;
}

/** "Zone Reverb Send Level (CC#91)" reads as "Reverb Send" in a column head. */
juce::String shortHeading(std::string_view name)
{
    auto text = juce::String(std::string(name));
    const auto bracket = text.indexOfChar('(');
    if (bracket > 0)
        text = text.substring(0, bracket);
    text = text.trim();
    if (text.startsWith("Zone "))
        text = text.substring(5);
    if (text.startsWith("Receive "))
        text = "Rx " + text.substring(8);
    if (text.endsWith(" Level"))
        text = text.dropLastCharacters(6);
    if (text.endsWith(" Switch"))
        text = text.dropLastCharacters(7) + " Sw";
    if (text.endsWith(" Offset"))
        text = text.dropLastCharacters(7);
    return text;
}

} // namespace

ZoneGridPage::ZoneGridPage(Fantom0EditorAudioProcessor& processorIn,
                           std::vector<Column> columnsIn,
                           RowMode rowModeIn)
    : processor(processorIn),
      rowMode(rowModeIn),
      rowCount(rowModeIn == RowMode::zones ? 16 : fantom0::blocks::kPartialCount),
      columns(std::move(columnsIn))
{
    for (int row = 0; row < rowCount; ++row) {
        auto& label = rowLabels[static_cast<std::size_t>(row)];
        label.setText(rowMode == RowMode::zones
                          ? juce::String(row + 1)
                          : "P" + juce::String(row + 1),
                      juce::dontSendNotification);
        label.setJustificationType(juce::Justification::centredRight);
        label.setColour(juce::Label::textColourId, juce::Colour(kZoneText));
        label.setFont(juce::FontOptions(13.0f));
        addAndMakeVisible(label);
    }

    for (auto& column : columns) {
        const auto info = fantom0::blocks::blockInfo(column.block);
        const auto found = std::find_if(
            info.parameters.begin(), info.parameters.end(),
            [&column](const fantom0::params::Parameter& candidate) {
                return candidate.offset == column.offset;
            });
        headings.push_back(column.heading.isNotEmpty()
            ? column.heading
            : (found != info.parameters.end() ? shortHeading(found->name) : juce::String("?")));

        for (int row = 0; row < rowCount; ++row)
            buildCell(column, row);
    }

    refresh();
}

ZoneGridPage::~ZoneGridPage() = default;

int ZoneGridPage::zoneFor(int row) const
{
    return rowMode == RowMode::zones ? row : processor.selectedZoneIndex();
}

int ZoneGridPage::partialFor(int row) const noexcept
{
    return rowMode == RowMode::zones ? 0 : row;
}

void ZoneGridPage::buildCell(const Column& column, int row)
{
    const auto info = fantom0::blocks::blockInfo(column.block);
    const auto found = std::find_if(
        info.parameters.begin(), info.parameters.end(),
        [&column](const fantom0::params::Parameter& candidate) {
            return candidate.offset == column.offset;
        });
    if (found == info.parameters.end())
        return;

    auto cell = std::make_unique<Cell>();
    cell->parameter = &(*found);
    cell->block = column.block;
    cell->row = row;

    const auto labels = valueLabels(found->labels);
    const auto span = found->maximum - found->minimum + 1;

    if (labels.size() > 1 && labels.size() == span) {
        cell->usesCombo = true;
        for (int index = 0; index < labels.size(); ++index)
            cell->combo.addItem(labels[index], index + 1);
        cell->combo.onChange = [this, raw = cell.get()] {
            if (!loading && raw->combo.getSelectedId() > 0)
                processor.writeSceneParameter(
                    raw->block, zoneFor(raw->row), raw->parameter->offset,
                    raw->parameter->byteCount,
                    raw->parameter->minimum + raw->combo.getSelectedId() - 1,
                    partialFor(raw->row));
        };
        addAndMakeVisible(cell->combo);
    } else {
        int low = 0;
        int high = 0;
        if (parseDisplayRange(found->labels, low, high)
            && (high - low) == (found->maximum - found->minimum)) {
            cell->displayShift = low - found->minimum;
        }

        cell->slider.setSliderStyle(juce::Slider::IncDecButtons);
        cell->slider.setTextBoxStyle(juce::Slider::TextBoxLeft, false, 48, 22);
        cell->slider.setIncDecButtonsMode(juce::Slider::incDecButtonsDraggable_Vertical);
        cell->slider.setRange(found->minimum, found->maximum, 1.0);
        if (cell->displayShift != 0) {
            const auto shift = cell->displayShift;
            cell->slider.textFromValueFunction = [shift](double value) {
                return juce::String(static_cast<int>(value) + shift);
            };
            cell->slider.valueFromTextFunction = [shift](const juce::String& text) {
                return static_cast<double>(text.getIntValue() - shift);
            };
        }
        cell->slider.onValueChange = [this, raw = cell.get()] {
            if (!loading)
                processor.writeSceneParameter(
                    raw->block, zoneFor(raw->row), raw->parameter->offset,
                    raw->parameter->byteCount, static_cast<int>(raw->slider.getValue()),
                    partialFor(raw->row));
        };
        addAndMakeVisible(cell->slider);
    }

    cells.push_back(std::move(cell));
}

void ZoneGridPage::refresh()
{
    loading = true;
    for (auto& cell : cells) {
        const auto zone = zoneFor(cell->row);
        const auto partial = partialFor(cell->row);
        const auto valid = processor.sceneBlockValid(cell->block, zone, partial);
        const auto value = processor.sceneParameterValue(
            cell->block, zone, cell->parameter->offset, cell->parameter->byteCount, partial);

        if (cell->usesCombo) {
            const auto item = value - cell->parameter->minimum + 1;
            if (item >= 1 && item <= cell->combo.getNumItems())
                cell->combo.setSelectedId(item, juce::dontSendNotification);
            cell->combo.setEnabled(valid);
        } else {
            cell->slider.setValue(value, juce::dontSendNotification);
            cell->slider.setEnabled(valid);
        }
    }
    loading = false;
}

juce::Point<int> ZoneGridPage::preferredSize() const
{
    auto width = kZoneColumnWidth + 16;
    for (const auto& column : columns)
        width += column.width;
    return { width, kHeaderHeight + rowCount * kRowHeight + 16 };
}

void ZoneGridPage::resized()
{
    auto area = getLocalBounds().reduced(8);
    area.removeFromTop(kHeaderHeight);

    const auto rowsTop = area.getY();
    for (int row = 0; row < rowCount; ++row) {
        rowLabels[static_cast<std::size_t>(row)].setBounds(
            area.getX(), rowsTop + row * kRowHeight, kZoneColumnWidth - 8, kRowHeight);
    }

    std::size_t cellIndex = 0;
    auto x = area.getX() + kZoneColumnWidth;
    for (const auto& column : columns) {
        for (int row = 0; row < rowCount; ++row) {
            if (cellIndex >= cells.size())
                break;
            auto& cell = cells[cellIndex++];
            const juce::Rectangle<int> bounds {
                x, rowsTop + row * kRowHeight, column.width - 4, kRowHeight - 4
            };
            if (cell->usesCombo)
                cell->combo.setBounds(bounds);
            else
                cell->slider.setBounds(bounds);
        }
        x += column.width;
    }
}

void ZoneGridPage::paint(juce::Graphics& graphics)
{
    graphics.setColour(juce::Colour(kBackground));
    graphics.fillRoundedRectangle(getLocalBounds().toFloat(), 6.0f);
    graphics.setColour(juce::Colour(kBorder));
    graphics.drawRoundedRectangle(getLocalBounds().toFloat().reduced(0.5f), 6.0f, 1.0f);

    auto area = getLocalBounds().reduced(8);
    auto header = area.removeFromTop(kHeaderHeight);

    // Alternate row shading, which is what makes a 16-row grid readable.
    for (int row = 0; row < rowCount; row += 2) {
        graphics.setColour(juce::Colour(kRowStripe));
        graphics.fillRect(area.getX(), area.getY() + row * kRowHeight,
                          area.getWidth(), kRowHeight);
    }

    graphics.setFont(juce::FontOptions(11.0f, juce::Font::bold));
    graphics.setColour(juce::Colour(kHeadingText));
    graphics.drawText(rowMode == RowMode::zones ? "ZONE" : "PARTIAL",
                      header.getX(), header.getY(),
                      kZoneColumnWidth - 8, header.getHeight(),
                      juce::Justification::centredRight);

    auto x = header.getX() + kZoneColumnWidth;
    for (std::size_t index = 0; index < columns.size(); ++index) {
        graphics.drawFittedText(headings[index], x, header.getY(),
                                columns[index].width - 4, header.getHeight(),
                                juce::Justification::centredLeft, 2, 0.8f);
        x += columns[index].width;
    }
}
