#pragma once

#include "Core/FantomSceneBlocks.h"
#include "PluginProcessor.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <array>
#include <memory>
#include <vector>

/** Both LFOs of one partial, side by side.

    The block holds two identical LFOs at a stride of 0x4F, so showing one at
    a time would hide the comparison that matters - the two are almost always
    set against each other. The step sequence (sixteen steps and curves per
    LFO) is a separate page: it is a different kind of editing.
*/
class LfoPage final : public juce::Component {
public:
    explicit LfoPage(Fantom0EditorAudioProcessor& processor);
    ~LfoPage() override;

    void refresh();
    [[nodiscard]] juce::Point<int> preferredSize() const;

    void resized() override;
    void paint(juce::Graphics& graphics) override;

private:
    struct Row final {
        const fantom0::params::Parameter* parameter {};
        std::uint32_t offset {};
        int lfo {};
        juce::Label name;
        juce::Slider slider;
        juce::ComboBox combo;
        bool usesCombo {};
        int displayShift {};
    };

    void buildRow(const fantom0::params::Parameter& parameter, int lfo);

    Fantom0EditorAudioProcessor& processor;
    std::array<juce::TextButton, fantom0::blocks::kPartialCount> partialButtons;
    std::vector<std::unique_ptr<Row>> rows;
    int selectedPartial { 0 };
    bool loading {};

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(LfoPage)
};
