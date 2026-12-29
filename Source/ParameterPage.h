#pragma once

#include "Core/FantomSceneBlocks.h"
#include "PluginProcessor.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <memory>
#include <optional>
#include <vector>

/** One page of Scene parameters, built from the generated address-map table.

    The page is told which block it edits and which parameter offsets to show,
    in order; everything else - control type, range, value labels, signed
    display - comes from the table. Adding parameters to a page is therefore a
    data change, not new code.

    Values are read from the raw block bytes the instrument returned, and each
    edit is written straight into the Temporary Scene.
*/
class ParameterPage final : public juce::Component {
public:
    struct Group final {
        juce::String title;
        std::vector<std::uint32_t> offsets;
        // A group may name its own block, so one page can hold parameters
        // from two of them - reverb and chorus belong on one screen even
        // though Roland stores them separately.
        std::optional<fantom0::blocks::BlockId> block;
    };

    ParameterPage(Fantom0EditorAudioProcessor& processor,
                  fantom0::blocks::BlockId block,
                  std::vector<Group> groups);
    ~ParameterPage() override;

    /** Reloads every control from the processor's cached block bytes. */
    void refresh();

    /** Height needed for every section and row, so the editor can scroll it. */
    [[nodiscard]] juce::Point<int> preferredSize() const;

    void resized() override;
    void paint(juce::Graphics& graphics) override;

private:
    struct Row final {
        const fantom0::params::Parameter* parameter {};
        fantom0::blocks::BlockId block {};
        juce::Label name;
        juce::Slider slider;
        juce::ComboBox combo;
        bool usesCombo {};
        // Display mapping for ranges Roland prints as "-64 - 63": the raw byte
        // stays as stored, only the number shown changes.
        bool hasDisplayRange {};
        int displayMinimum {};
    };

    struct Section final {
        juce::String title;
        std::vector<std::unique_ptr<Row>> rows;
    };

    void buildRow(Section& section, const fantom0::params::Parameter& parameter,
                  fantom0::blocks::BlockId rowBlock);
    void writeRow(const Row& row, int rawValue);

    Fantom0EditorAudioProcessor& processor;
    fantom0::blocks::BlockId block;
    std::vector<Section> sections;
    bool loading {};

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(ParameterPage)
};
