#pragma once

#include "Core/FantomSceneBlocks.h"
#include "PluginProcessor.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <memory>
#include <vector>

/** All 16 zones at once: zones are rows, parameters are columns.

    This is the shape a 16-zone workstation actually wants - the whole scene
    visible, one line per zone - rather than a page per zone. Columns are named
    by offset and everything else (control type, range, value labels, signed
    display) comes from the generated address-map table, so a column is a data
    change rather than new code.
*/
class ZoneGridPage final : public juce::Component {
public:
    struct Column final {
        fantom0::blocks::BlockId block {};
        std::uint32_t offset {};
        juce::String heading;   // empty takes the table's own name
        int width { 86 };
    };

    ZoneGridPage(Fantom0EditorAudioProcessor& processor, std::vector<Column> columns);
    ~ZoneGridPage() override;

    void refresh();

    void resized() override;
    void paint(juce::Graphics& graphics) override;

private:
    struct Cell final {
        const fantom0::params::Parameter* parameter {};
        fantom0::blocks::BlockId block {};
        int zone {};
        juce::Slider slider;
        juce::ComboBox combo;
        bool usesCombo {};
        int displayShift {};
    };

    void buildCell(const Column& column, int zone);

    Fantom0EditorAudioProcessor& processor;
    std::vector<Column> columns;
    std::vector<juce::String> headings;
    std::vector<std::unique_ptr<Cell>> cells;
    std::array<juce::Label, 16> zoneLabels;
    bool loading {};

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(ZoneGridPage)
};
