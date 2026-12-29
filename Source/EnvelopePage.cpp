#include "EnvelopePage.h"

#include <algorithm>

namespace {

constexpr auto kBackground = 0xff16212e;
constexpr auto kBorder = 0xff24323f;
constexpr auto kGraphFill = 0xff0f1923;
constexpr auto kGraphBorder = 0xff243242;
constexpr auto kGuide = 0xff2b3a48;
constexpr auto kAccent = 0xff46d39a;
constexpr auto kLabel = 0xffa9bacb;
constexpr auto kMuted = 0xff7d8fa3;

constexpr int kHeaderHeight = 38;
constexpr int kTitleHeight = 24;
constexpr int kReadoutHeight = 44;
constexpr int kGap = 12;
constexpr float kHandleRadius = 5.0f;

} // namespace

EnvelopePage::EnvelopePage(Fantom0EditorAudioProcessor& processorIn)
    : processor(processorIn), envelopes(shapes())
{
    for (int index = 0; index < fantom0::blocks::kPartialCount; ++index) {
        auto& button = partialButtons[static_cast<std::size_t>(index)];
        button.setButtonText("Partial " + juce::String(index + 1));
        button.onClick = [this, index] {
            selectedPartial = index;
            refresh();
            resized();
        };
        addAndMakeVisible(button);
    }
    refresh();
}

EnvelopePage::~EnvelopePage() = default;

std::array<EnvelopePage::Shape, 3> EnvelopePage::shapes()
{
    using Block = fantom0::blocks::BlockId;
    return { {
        { Block::pitchEnv, "Pitch",
          { 0x08, 0x0C, 0x10, 0x14 },
          { 0x18, 0x1C, 0x20, 0x24, 0x28 },
          true, false, -511, 511 },
        { Block::filterEnv, "Filter",
          { 0x08, 0x0C, 0x10, 0x14 },
          { 0x18, 0x1C, 0x20, 0x24, 0x28 },
          false, false, 0, 1023 },
        // The amp envelope carries no level 0 or 4: it begins and ends silent.
        { Block::ampEnv, "Amp",
          { 0x04, 0x08, 0x0C, 0x10 },
          { 0x14, 0x18, 0x1C },
          false, true, 0, 1023 }
    } };
}

const fantom0::params::Parameter* EnvelopePage::parameterAt(
    fantom0::blocks::BlockId block, std::uint32_t offset) const
{
    const auto info = fantom0::blocks::blockInfo(block);
    const auto found = std::find_if(
        info.parameters.begin(), info.parameters.end(),
        [offset](const fantom0::params::Parameter& candidate) {
            return candidate.offset == offset;
        });
    return found == info.parameters.end() ? nullptr : &(*found);
}

int EnvelopePage::valueAt(const Shape& shape, std::uint32_t offset) const
{
    const auto* parameter = parameterAt(shape.block, offset);
    if (parameter == nullptr)
        return 0;
    const auto raw = processor.sceneParameterValue(
        shape.block, processor.selectedZoneIndex(), offset,
        parameter->byteCount, selectedPartial);
    // The table stores the wire range; a bipolar level is centred on its span.
    return shape.bipolar ? raw - (parameter->maximum + parameter->minimum) / 2 : raw;
}

void EnvelopePage::writeValue(const Shape& shape, std::uint32_t offset, int value)
{
    const auto* parameter = parameterAt(shape.block, offset);
    if (parameter == nullptr)
        return;
    const auto centre = (parameter->maximum + parameter->minimum) / 2;
    const auto wire = shape.bipolar ? value + centre : value;
    processor.writeSceneParameter(
        shape.block, processor.selectedZoneIndex(), offset,
        parameter->byteCount,
        juce::jlimit(parameter->minimum, parameter->maximum, wire),
        selectedPartial);
}

juce::Rectangle<int> EnvelopePage::graphBounds(int index) const
{
    auto area = getLocalBounds().reduced(14);
    area.removeFromTop(kHeaderHeight);
    const auto width = (area.getWidth() - 2 * kGap) / 3;
    auto column = area.withX(area.getX() + index * (width + kGap)).withWidth(width);
    column.removeFromTop(kTitleHeight);
    column.removeFromBottom(kReadoutHeight);
    return column;
}

std::vector<juce::Point<float>> EnvelopePage::pointsFor(int index) const
{
    const auto& shape = envelopes[static_cast<std::size_t>(index)];
    const auto bounds = graphBounds(index).toFloat().reduced(10.0f);

    std::array<int, 4> times {};
    for (std::size_t stage = 0; stage < times.size(); ++stage)
        times[stage] = std::max(1, valueAt(shape, shape.timeOffsets[stage]));
    const auto total = static_cast<float>(times[0] + times[1] + times[2] + times[3]);

    std::vector<int> levels;
    if (shape.startsAtSilence)
        levels.push_back(shape.levelMinimum);
    for (const auto offset : shape.levelOffsets)
        levels.push_back(valueAt(shape, offset));
    if (shape.startsAtSilence)
        levels.push_back(shape.levelMinimum);

    const auto span = static_cast<float>(shape.levelMaximum - shape.levelMinimum);
    const auto yFor = [&](int level) {
        const auto unit = (static_cast<float>(level - shape.levelMinimum)) / span;
        return bounds.getBottom() - unit * bounds.getHeight();
    };

    std::vector<juce::Point<float>> points;
    points.push_back({ bounds.getX(), yFor(levels.front()) });
    auto elapsed = 0.0f;
    for (std::size_t stage = 0; stage < times.size(); ++stage) {
        elapsed += static_cast<float>(times[stage]);
        const auto x = bounds.getX() + (elapsed / total) * bounds.getWidth();
        const auto level = stage + 1 < levels.size()
            ? levels[stage + 1]
            : levels.back();
        points.push_back({ x, yFor(level) });
    }
    return points;
}

void EnvelopePage::drawGraph(juce::Graphics& graphics, int index)
{
    const auto& shape = envelopes[static_cast<std::size_t>(index)];
    const auto bounds = graphBounds(index);

    graphics.setColour(juce::Colour(kGraphFill));
    graphics.fillRoundedRectangle(bounds.toFloat(), 6.0f);
    graphics.setColour(juce::Colour(kGraphBorder));
    graphics.drawRoundedRectangle(bounds.toFloat().reduced(0.5f), 6.0f, 1.0f);

    // Without the block, every value reads zero, which for a bipolar envelope
    // would draw a confident flat line at the bottom of the range. Say the
    // tone has not been read instead of drawing a lie.
    if (!processor.sceneBlockValid(shape.block, processor.selectedZoneIndex(),
                                   selectedPartial)) {
        graphics.setColour(juce::Colour(kMuted));
        graphics.setFont(juce::FontOptions(12.0f));
        graphics.drawFittedText("Not read yet", bounds,
                                juce::Justification::centred, 1);
        return;
    }

    const auto inner = bounds.toFloat().reduced(10.0f);
    const auto guideY = shape.bipolar
        ? inner.getCentreY()
        : inner.getBottom();
    graphics.setColour(juce::Colour(kGuide));
    const float dashes[] { 5.0f, 5.0f };
    juce::Line<float> guide { inner.getX(), guideY, inner.getRight(), guideY };
    graphics.drawDashedLine(guide, dashes, 2, 1.5f);

    const auto points = pointsFor(index);
    if (points.size() < 2)
        return;

    juce::Path path;
    path.startNewSubPath(points.front());
    for (std::size_t step = 1; step < points.size(); ++step)
        path.lineTo(points[step]);
    graphics.setColour(juce::Colour(kAccent));
    graphics.strokePath(path, juce::PathStrokeType(2.5f));

    for (std::size_t step = 1; step < points.size(); ++step)
        graphics.fillEllipse(juce::Rectangle<float>(kHandleRadius * 2.0f,
                                                    kHandleRadius * 2.0f)
                                 .withCentre(points[step]));
}

void EnvelopePage::refresh()
{
    repaint();
}

juce::Point<int> EnvelopePage::preferredSize() const
{
    // A minimum, not a target: the viewport grows the page to the panel when
    // the panel is larger. Asking for more than the panel would push the
    // readouts under the fold.
    return { 760, kHeaderHeight + kTitleHeight + 160 + kReadoutHeight + 28 };
}

void EnvelopePage::resized()
{
    auto header = getLocalBounds().reduced(14).removeFromTop(kHeaderHeight);
    header.removeFromRight(header.getWidth() / 2);
    const auto width = header.getWidth() / fantom0::blocks::kPartialCount;
    for (auto& button : partialButtons)
        button.setBounds(header.removeFromLeft(width).reduced(2, 5));
}

void EnvelopePage::paint(juce::Graphics& graphics)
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
    graphics.setColour(juce::Colour(kMuted));
    graphics.setFont(juce::FontOptions(11.0f));
    graphics.drawText("Times and levels are raw 0-1023; Roland publishes no ms",
                      header.removeFromRight(header.getWidth() / 2),
                      juce::Justification::centredRight);

    const auto width = (area.getWidth() - 2 * kGap) / 3;
    for (int index = 0; index < 3; ++index) {
        const auto& shape = envelopes[static_cast<std::size_t>(index)];
        auto column = area.withX(area.getX() + index * (width + kGap)).withWidth(width);
        auto title = column.removeFromTop(kTitleHeight);

        graphics.setColour(juce::Colour(kAccent));
        graphics.setFont(juce::FontOptions(13.0f));
        graphics.drawText(shape.name, title, juce::Justification::centredLeft);
        if (shape.startsAtSilence) {
            graphics.setColour(juce::Colour(kMuted));
            graphics.setFont(juce::FontOptions(11.0f));
            graphics.drawText("no depth", title, juce::Justification::centredRight);
        }

        drawGraph(graphics, index);

        auto readout = column.removeFromBottom(kReadoutHeight);
        readout.removeFromTop(8);
        graphics.setFont(juce::FontOptions(11.0f));
        const auto cell = readout.getWidth() / 4;
        for (int stage = 0; stage < 4; ++stage) {
            const auto value = valueAt(shape, shape.timeOffsets[static_cast<std::size_t>(stage)]);
            graphics.setColour(juce::Colour(kLabel));
            graphics.drawText("T" + juce::String(stage + 1) + " " + juce::String(value),
                              readout.getX() + stage * cell, readout.getY(),
                              cell, 16, juce::Justification::centredLeft);
        }
        for (std::size_t level = 0; level < shape.levelOffsets.size() && level < 4; ++level) {
            const auto value = valueAt(shape, shape.levelOffsets[level]);
            const auto name = shape.startsAtSilence
                ? "L" + juce::String(static_cast<int>(level) + 1)
                : "L" + juce::String(static_cast<int>(level));
            graphics.setColour(juce::Colour(kLabel));
            graphics.drawText(name + " " + juce::String(value),
                              readout.getX() + static_cast<int>(level) * cell,
                              readout.getY() + 17, cell, 16,
                              juce::Justification::centredLeft);
        }
    }
}

void EnvelopePage::mouseDown(const juce::MouseEvent& event)
{
    dragging.reset();
    for (int index = 0; index < 3; ++index) {
        const auto points = pointsFor(index);
        for (std::size_t step = 1; step < points.size(); ++step) {
            if (points[step].getDistanceFrom(event.position) <= 11.0f) {
                dragging = Handle { index, static_cast<int>(step), points[step] };
                return;
            }
        }
    }
}

void EnvelopePage::mouseDrag(const juce::MouseEvent& event)
{
    if (!dragging.has_value())
        return;

    const auto index = dragging->graph;
    const auto& shape = envelopes[static_cast<std::size_t>(index)];
    const auto inner = graphBounds(index).toFloat().reduced(10.0f);
    const auto stage = dragging->point - 1;   // the stage ending at this point
    if (stage < 0 || stage > 3)
        return;

    // Vertical sets the level this stage arrives at, where there is one to set.
    const auto unit = juce::jlimit(0.0f, 1.0f,
        (inner.getBottom() - event.position.y) / inner.getHeight());
    const auto level = shape.levelMinimum
        + juce::roundToInt(unit * static_cast<float>(shape.levelMaximum - shape.levelMinimum));
    const auto levelIndex = shape.startsAtSilence ? stage : stage + 1;
    if (levelIndex >= 0 && levelIndex < static_cast<int>(shape.levelOffsets.size()))
        writeValue(shape, shape.levelOffsets[static_cast<std::size_t>(levelIndex)], level);

    // Horizontal sets the duration of the stage leading to it, against the
    // total currently drawn, so the other stages keep their values.
    const auto points = pointsFor(index);
    if (stage > 0 && stage < static_cast<int>(points.size())) {
        const auto previousX = points[static_cast<std::size_t>(stage)].x;
        const auto reach = juce::jmax(1.0f, inner.getRight() - previousX);
        const auto fraction = juce::jlimit(0.02f, 1.0f,
            (event.position.x - previousX) / reach);
        const auto* parameter = parameterAt(shape.block,
                                            shape.timeOffsets[static_cast<std::size_t>(stage)]);
        if (parameter != nullptr) {
            const auto time = juce::roundToInt(fraction * static_cast<float>(parameter->maximum));
            writeValue(shape, shape.timeOffsets[static_cast<std::size_t>(stage)], time);
        }
    }

    repaint();
}

void EnvelopePage::mouseUp(const juce::MouseEvent&)
{
    dragging.reset();
}
