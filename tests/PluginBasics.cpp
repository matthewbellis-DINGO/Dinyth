#include "helpers/test_helpers.h"
#include <PluginProcessor.h>
#include <catch2/catch_test_macros.hpp>

TEST_CASE ("Plugin instance", "[instance]")
{
    PluginProcessor plugin;

    SECTION ("name")
    {
        CHECK (plugin.getName() == juce::String (PRODUCT_NAME_WITHOUT_VERSION));
    }

    SECTION ("program name")
    {
        // Steinberg's VST3 validator fails plugins whose programs have no name
        CHECK (plugin.getProgramName (0).isNotEmpty());
    }
}

TEST_CASE ("Processing a block never makes noise or nonsense on its own", "[instance]")
{
    PluginProcessor plugin;
    plugin.prepareToPlay (48000.0, 512);

    juce::AudioBuffer<float> buffer (2, 512);
    buffer.clear();
    juce::MidiBuffer midi;
    plugin.processBlock (buffer, midi);

    for (int channel = 0; channel < buffer.getNumChannels(); ++channel)
        for (int sample = 0; sample < buffer.getNumSamples(); ++sample)
            CHECK (std::isfinite (buffer.getSample (channel, sample)));
}
