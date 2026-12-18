#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_utils/juce_audio_utils.h>
#include "Params.h"
#include "PresetManager.h"
#include "dsp/Arpeggiator.h"
#include "dsp/Effects.h"
#include "dsp/SynthEngine.h"

class PluginProcessor : public juce::AudioProcessor
{
public:
    PluginProcessor();
    ~PluginProcessor() override;

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;

    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;

    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    using AudioProcessor::processBlock;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override;

    const juce::String getName() const override;

    bool acceptsMidi() const override;
    bool producesMidi() const override;
    bool isMidiEffect() const override;
    double getTailLengthSeconds() const override;

    int getNumPrograms() override;
    int getCurrentProgram() override;
    void setCurrentProgram (int index) override;
    const juce::String getProgramName (int index) override;
    void changeProgramName (int index, const juce::String& newName) override;

    // The DAW saves the plugin with the project through these
    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;

    // The plugin's settings (see Params.h). Saved with the DAW project.
    juce::AudioProcessorValueTreeState apvts { *this, nullptr, "PluginState", Params::createLayout() };
    PresetManager presets { apvts };

    // The on-screen keyboard plays through this
    juce::MidiKeyboardState keyboardState;

    // Call after any change that isn't a setting (loading a file, an edit...): tells the DAW
    // there's something new to save. Without it the DAW can close the project without saving.
    void markChanged();

    // The window's size, saved with the project
    juce::Point<int> getEditorSize() const { return { editorWidth.load(), editorHeight.load() }; }
    void setEditorSize (int width, int height) { editorWidth.store (width); editorHeight.store (height); }

    // The last bit of output, for the oscilloscope (call from the message thread)
    void copyScope (std::vector<float>& destination);
    int getActiveVoices() const { return activeVoices.load(); }
    int getArpNote() const { return arp.playingNote(); }
    float getLfoFade() const { return lfoFade.load(); }
    // The most the safety limiter had to turn the sound down since the last call (dB)
    float takeLimiterReductionDb() { return limiterReductionDb.exchange (0.0f); }

    // Fills `p` from the settings (public so the tests can use it)
    void readParams (EngineParams& p) const;
    // The settings the last block used (for tests)
    const EngineParams& getLastParamsForTests() const { return params; }

private:
    struct RawParams;
    std::unique_ptr<RawParams> raw;

    dsp::SynthEngine engine;
    dsp::Arpeggiator arp;
    dsp::FxChain fx;
    EngineParams params, fresh;
    int quietSamples = 0;   // how long the output has been silent with nothing playing
    bool sleeping = false;
    juce::AudioBuffer<float> work;
    juce::MidiBuffer pendingMidi; // notes that came in a block with no samples, played at the start of the next
    juce::MidiBuffer incoming;    // this block's MIDI: pending + host + on-screen keyboard (ours, never the host's)

    static constexpr int scopeSize = 2048;
    std::vector<std::atomic<float>> scopeBuffer = std::vector<std::atomic<float>> (scopeSize); // read by the screen while audio writes
    std::atomic<int> scopeWrite { 0 };
    std::atomic<int> activeVoices { 0 };
    std::atomic<float> lfoFade { 1.0f }, limiterReductionDb { 0.0f };
    double internalPpq = 0.0;

    std::atomic<int> editorWidth { 1100 }, editorHeight { 720 };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PluginProcessor)
};
