#pragma once

#include "PluginProcessor.h"

#include <juce_gui_basics/juce_gui_basics.h>

/** Shown on the Tone pages when the selected zone plays an engine this editor
    cannot edit. Saying which engine it is beats an empty page, and beats
    showing another engine's bytes as if they were this zone's tone.
*/
class EngineNotice final : public juce::Component {
public:
    explicit EngineNotice(Fantom0EditorAudioProcessor& processorIn)
        : processor(processorIn) {}

    void refresh() { repaint(); }

    void paint(juce::Graphics& graphics) override
    {
        graphics.setColour(juce::Colour(0xff16212e));
        graphics.fillRoundedRectangle(getLocalBounds().toFloat(), 6.0f);
        graphics.setColour(juce::Colour(0xff24323f));
        graphics.drawRoundedRectangle(getLocalBounds().toFloat().reduced(0.5f), 6.0f, 1.0f);

        const auto engine = processor.selectedZoneEngine();
        const auto zone = processor.selectedZoneIndex() + 1;
        auto area = getLocalBounds().reduced(40);

        juce::String headline;
        juce::String detail;
        if (engine == fantom0::engines::ToneEngine::unknown) {
            headline = "Zone " + juce::String(zone) + ": pull the scene first";
            detail = "The engine is read from the zone's tone bank, which arrives "
                     "with Pull.";
        } else {
            headline = "Zone " + juce::String(zone) + " plays a "
                + juce::String(std::string(fantom0::engines::engineName(engine)))
                + " tone";
            detail = "Only Z-Core tones can be edited here. A "
                + juce::String(std::string(fantom0::engines::engineName(engine)))
                + " tone lives in its own temporary area with a different set of "
                  "parameters, so this page would otherwise show you a tone you "
                  "are not hearing.";
        }

        graphics.setColour(juce::Colour(0xffdde6ef));
        graphics.setFont(juce::FontOptions(19.0f, juce::Font::plain));
        graphics.drawText(headline, area.removeFromTop(30),
                          juce::Justification::centredTop);
        area.removeFromTop(10);
        graphics.setColour(juce::Colour(0xff7d8fa3));
        graphics.setFont(juce::FontOptions(14.0f));
        graphics.drawFittedText(detail, area.removeFromTop(70),
                                juce::Justification::centredTop, 3);
    }

private:
    Fantom0EditorAudioProcessor& processor;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(EngineNotice)
};
