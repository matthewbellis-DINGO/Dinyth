#pragma once

#include <juce_audio_basics/juce_audio_basics.h>
#include "EngineParams.h"
#include "DspHelpers.h"

namespace dsp
{
    // The arpeggiator: turns the keys you hold into a pattern of single notes, in time with the
    // song. It sits in front of the synth and rewrites the incoming MIDI. When it's off, the
    // MIDI passes straight through.
    class Arpeggiator
    {
    public:
        void prepare (double sampleRate);
        void reset();

        // Reads the incoming MIDI and returns what the synth should play (its own buffer, so the
        // host's buffer is never swapped or grown on the audio thread)
        const juce::MidiBuffer& process (const juce::MidiBuffer& midi, int numSamples, const EngineParams& params, const TempoInfo& tempo);

        // For the screen: the note the arp is playing now (-1 for none)
        int playingNote() const { return currentNote.load(); }

        // Playing a pattern right now (audio thread only)
        bool isRunning() const { return running; }
        bool anyKeyDown() const { return ! physical.empty(); }

    private:
        struct Held
        {
            int note;
            float velocity;
            int count = 1; // held from more than one place (keyboard + clip) counts more than once
        };

        void handleNoteOn (int note, float velocity, bool hold, bool playing, double beat, double stepBeats, double lateBeats, float swing);
        void startRunning (bool hostPlaying, double beat, double stepBeats, double lateBeats, float swing);
        void fixFirstNote (int sample, double beat, double bpm, const EngineParams& params);
        void addPhysical (int note, float velocity);
        bool releasePhysical (int note); // true when no source holds it any more
        void handleNoteOff (int note, int sample, bool hold);
        void stopAll (int sample);
        void advanceTo (int target, double startBeat, double beatsPerSample, const EngineParams& params);
        void playStep (int sample, double stepBeat, const EngineParams& params, double stepBeats);
        double stepTime (long index, double stepBeats, float swing) const;
        void lineUpWithSong (double beat, double stepBeats, double tolerance, float swing);
        void buildPattern (const EngineParams& params);

        double sampleRate = 48000.0;
        std::vector<Held> physical; // keys down now, in the order pressed
        std::vector<Held> playing;  // what the arp plays: the keys down, or the held chord
        std::vector<Held> base, pattern; // scratch space for building the pattern (each step
                                         // keeps the velocity of the key it came from)
        juce::MidiBuffer output;

        // The sustain pedal. With the arp on it holds the keys you let go of (until it comes up)
        // instead of reaching the synth, where it would make every arp note ring on.
        bool pedalDown = false;
        void pedalUp (int sample, bool hold);

        bool wasOn = false, wasHold = false;
        int stepsPlayed = 0;        // since the pattern started
        double firstStepBeat = 0.0;
        bool wasHostPlaying = false;
        bool running = false;
        int noteOn = -1;
        double noteOffBeat = 0.0;
        long stepIndex = 0;         // which grid step comes next (odd steps get the swing)
        long patternIndex = 0;      // where in the pattern we are
        double origin = 0.0;        // where the grid starts (this bar, when following the song)
        double barLength = 4.0;     // the grid starts again at every bar line (0 = never: our own clock)
        TempoInfo song;             // this block's song position and time signature
        void scheduleNext (double stepBeats, float swing);
        double nextStepBeat = 0.0;
        double lastStepBeats = 0.25;
        double internalBeat = 0.0;  // our own clock, for when the song isn't playing
        double clockEnd = 0.0;      // where the clock we used should be at the start of the next block
        double lastStepClock = -1.0e9; // when the last note started, on our own clock
        double blockInternalBeat = 0.0, blockBeatsPerSample = 0.0;
        int lastRandom = -1;
        Random random { 0xa5a5f00du };
        std::atomic<int> currentNote { -1 };
    };
}
