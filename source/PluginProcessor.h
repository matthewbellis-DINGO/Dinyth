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
    // Bypassed: a 5 ms fade, then silence. Coming back, everything from before is let go (keys and the pedal may
    // have been released while we weren't listening) and old echoes are forgotten.
    void processBlockBypassed (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    using AudioProcessor::processBlock;
    using AudioProcessor::processBlockBypassed;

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
    // The on-screen keyboard. Its state lives on the screen's thread; clicks reach the audio
    // thread through a lock-free queue, and the host's notes come back the same way to light
    // up the keys (call updateKeyboardDisplay from the screen's timer)
    juce::MidiKeyboardState keyboardState;
    void updateKeyboardDisplay();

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

    // Random was pressed and its sound is still being made
    bool isMakingRandom() const { return randomWanted; }

    // Waits until a Random sound being measured in the background has arrived (tests only: the
    // plugin picks it up on the screen's timer)
    void finishMeasuringForTests();
    void collectRandomForTests() { applyMeasurements(); } // what the timer does
    int randomSoundsReadyForTests() const;

    // Fills `p` from the settings (public so the tests can use it)
    void readParams (EngineParams& p) const;
    // The settings the last block used (for tests)
    const EngineParams& getLastParamsForTests() const { return params; }
    // Tests compare the sound with and without the idle sleep: it must never change what you hear
    void setSleepAllowedForTests (bool allowed) { sleepAllowed = allowed; }
    // Cuts the voices but not the effects (tests: what do the echoes do on their own?)
    void stopVoicesForTests() { engine.reset(); }
    bool isSleepingForTests() const { return sleeping; }

private:
    // A private copy of Dinyth that only measures sounds (no measurer of its own)
    struct MeterTag {};
    explicit PluginProcessor (MeterTag);
    struct Measurer;
    // The level that makes a sound as loud as the factory ones; `tooQuietBy`: how far under it
    // still is (dB), if big chords leave no room to turn it up; 10 if it won't settle
    static float measureWith (PluginProcessor& meter, const PresetManager::Values& values, float& tooQuietBy,
                              const std::function<bool()>& giveUp);
    void applyMeasurements(); // on the screen's thread: hands over a Random sound, keeps a few ready
    bool randomWanted = false; // pressed, and not here yet
    int randomWantedOver = 0;  // which sound was loaded when it was pressed

    struct KeyEvent
    {
        int note = 0;
        float velocity = 0.0f; // 0 = let go
    };
    struct KeyQueue // one writer thread, one reader thread, never blocks
    {
        static constexpr int size = 512;
        juce::AbstractFifo fifo { size };
        std::array<KeyEvent, size> events;
        bool push (KeyEvent e)
        {
            const auto scope = fifo.write (1);
            if (scope.blockSize1 + scope.blockSize2 < 1)
                return false;
            events[(size_t) (scope.blockSize1 > 0 ? scope.startIndex1 : scope.startIndex2)] = e;
            return true;
        }
        template <typename F>
        void popAll (F&& f)
        {
            const auto scope = fifo.read (fifo.getNumReady());
            for (int i = 0; i < scope.blockSize1; ++i)
                f (events[(size_t) (scope.startIndex1 + i)]);
            for (int i = 0; i < scope.blockSize2; ++i)
                f (events[(size_t) (scope.startIndex2 + i)]);
        }
    };
    struct KeyboardListener : juce::MidiKeyboardState::Listener
    {
        explicit KeyboardListener (PluginProcessor& p) : owner (p) {}
        void handleNoteOn (juce::MidiKeyboardState*, int, int note, float velocity) override;
        void handleNoteOff (juce::MidiKeyboardState*, int, int note, float) override;
        PluginProcessor& owner;
    };
    KeyQueue screenToAudio, audioToScreen;
    KeyboardListener keyboardListener { *this };
    bool showingHostNotes = false; // set while the screen copies the host's notes onto the keys
    std::atomic<bool> displayMissedNotes { false };

    struct RawParams;
    std::unique_ptr<RawParams> raw;

    dsp::SynthEngine engine;
    dsp::Arpeggiator arp;
    dsp::FxChain fx;
    EngineParams params, fresh;
    int quietSamples = 0;   // how long the output has been silent with nothing playing
    bool sleeping = false;
    bool hostWasPlaying = false;
    bool resumingFromBypass = false;
    float bypassGain = 1.0f; // fades to 0 going into bypass
    void playParts (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi);
    void fadeForBypass (juce::AudioBuffer<float>& buffer, float target);
    double hostPpqEnd = 0.0; // where the song had got to at the end of the last block it played
    long long countedBars = 0;  // our own bar count, for hosts that don't give one
    double lastBarStartPpq = 0.0;
    bool sleepAllowed = true;
    juce::AudioBuffer<float> work;
    // MIDI kept in a buffer that never grows (the audio thread mustn't allocate). A flood of
    // messages (a stuck controller, a MIDI loop) fills it: then knobs and new notes are dropped
    // first, and if even note-offs don't fit, everything is let go so nothing can hang.
    struct MidiStore
    {
        static constexpr int capacity = 1024, keptForNoteOffs = 128;
        juce::MidiBuffer buffer;
        int count = 0;
        bool overflowed = false;
        void prepare()
        {
            buffer.ensureSize ((size_t) (capacity + 2) * 16); // (an event takes 9 bytes)
            clear();
        }
        void clear()
        {
            buffer.clear();
            count = 0;
            overflowed = false;
        }
        void add (const juce::uint8* data, int numBytes, int position);
        void add (const juce::MidiMessage& m, int position) { add (m.getRawData(), m.getRawDataSize(), position); }
        // Call when everything is in: the "let go of everything" for a flood, at the end of the block
        void finish (int numSamples)
        {
            if (overflowed)
                buffer.addEvent (juce::MidiMessage::allNotesOff (1), numSamples - 1);
        }
    };
    MidiStore pendingMidi; // notes that came in a block with no samples, played at the start of the next
    MidiStore incoming;    // this block's MIDI: pending + host + on-screen keyboard (ours, never the host's)
    // A block bigger than we keep room for is played in parts
    static constexpr int biggestPart = 8192;
    void processPart (juce::AudioBuffer<float>& buffer, const juce::MidiBuffer& midi, int offset, bool lastPart);

    static constexpr int scopeSize = 2048;
    std::vector<std::atomic<float>> scopeBuffer = std::vector<std::atomic<float>> (scopeSize); // read by the screen while audio writes
    std::atomic<int> scopeWrite { 0 };
    std::atomic<int> activeVoices { 0 };
    std::atomic<float> lfoFade { 1.0f }, limiterReductionDb { 0.0f };
    double internalPpq = 0.0;
    std::atomic<double> songBpm { 60.0 }; // the last tempo the host gave (for the tail)

    std::atomic<int> editorWidth { 1100 }, editorHeight { 720 };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PluginProcessor)

    std::unique_ptr<Measurer> measurer; // last, so it goes first
};
