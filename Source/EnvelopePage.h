#pragma once

#include "Core/FantomSceneBlocks.h"
#include "PluginProcessor.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <array>
#include <memory>
#include <optional>
#include <vector>

/** Pitch, filter and amp envelopes of one partial, side by side.

    Three stacked pages would hide exactly the comparison that matters when
    shaping a sound, so all three are drawn at once. Each graph is live: the
    breakpoints come from the cached block and a drag writes straight back to
    the Temporary Scene.

    The three do not share a vertical scale, because they cannot. Pitch levels
    are bipolar (-511 to +511) and are drawn around a centre line; filter and
    amp levels are 0 to 1023 and sit on a baseline. The amp envelope has only
    three levels - it starts and ends at silence - and no depth parameter.
*/
class EnvelopePage final : public juce::Component {
public:
    explicit EnvelopePage(Fantom0EditorAudioProcessor& processor);
    ~EnvelopePage() override;

    void refresh();
    [[nodiscard]] juce::Point<int> preferredSize() const;

    void resized() override;
    void paint(juce::Graphics& graphics) override;
    void mouseDown(const juce::MouseEvent& event) override;
    void mouseDrag(const juce::MouseEvent& event) override;
    void mouseUp(const juce::MouseEvent& event) override;

private:
    struct Shape final {
        fantom0::blocks::BlockId block {};
        juce::String name;
        std::array<std::uint32_t, 4> timeOffsets {};
        // Offsets of the levels that exist. Pitch and filter have five
        // (L0..L4); amp has three (L1..L3) and implies silence either end.
        std::vector<std::uint32_t> levelOffsets;
        bool bipolar {};
        bool startsAtSilence {};
        int levelMinimum {};
        int levelMaximum {};
    };

    struct Handle final {
        int graph {};
        int point {};     // 0 is the first drawn point
        juce::Point<float> position;
    };

    [[nodiscard]] static std::array<Shape, 3> shapes();
    [[nodiscard]] int valueAt(const Shape& shape, std::uint32_t offset) const;
    void writeValue(const Shape& shape, std::uint32_t offset, int value);
    [[nodiscard]] const fantom0::params::Parameter* parameterAt(
        fantom0::blocks::BlockId block, std::uint32_t offset) const;
    [[nodiscard]] juce::Rectangle<int> graphBounds(int index) const;
    [[nodiscard]] std::vector<juce::Point<float>> pointsFor(int index) const;
    void drawGraph(juce::Graphics& graphics, int index);

    Fantom0EditorAudioProcessor& processor;
    std::array<Shape, 3> envelopes;
    std::array<juce::TextButton, fantom0::blocks::kPartialCount> partialButtons;
    int selectedPartial { 0 };
    std::optional<Handle> dragging;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(EnvelopePage)
};
