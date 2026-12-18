#pragma once

#include "DspHelpers.h"
#include "EngineParams.h"

// The effects rack, in the order the sound goes through it:
// Phaser -> Chorus -> Tape -> Delay -> Reverb -> Pump -> Volume -> Limiter
// (Drive runs inside the synth engine, at the doubled sample rate.)
namespace dsp
{
    // Juno-style chorus: two short delays swept by a slow triangle, in opposite directions
    // on the left and right, which gives the famous wide shimmer.
    class JunoChorus
    {
    public:
        void prepare (float sampleRate);
        void reset();
        void process (float* left, float* right, int numSamples, int mode);

    private:
        float sampleRate = 48000.0f;
        DelayLine line[2];
        OnePoleLowpass tone[2][2];
        float phase1 = 0.0f, phase2 = 0.25f;
        Smoother wet, depthSamples; // the depth glides when the mode changes, so it never clicks
        int lastMode = 0;
    };

    // A 6-stage phaser: all-pass filters swept up and down make moving notches (the "swoosh")
    class Phaser
    {
    public:
        void prepare (float sampleRate);
        void reset();
        void process (float* left, float* right, int numSamples, float rate, float depth, float feedback, float mix, bool on);

    private:
        static constexpr int stages = 6;
        float sampleRate = 48000.0f;
        float state[2][stages] {};
        float lastOut[2] {};
        float phase = 0.0f;
        Smoother wet;
    };

    // Tape: a short delay whose length wanders slowly (wow) and quickly (flutter), so the
    // pitch warbles like a cassette, plus a little dulling and grit as it "ages".
    class TapeWobble
    {
    public:
        void prepare (float sampleRate);
        void reset();
        void process (float* left, float* right, int numSamples, float wow, float flutter, float age, bool on);

    private:
        float sampleRate = 48000.0f;
        DelayLine line[2];
        OnePoleLowpass tone[2];
        OnePoleLowpass wowNoise;
        Random random { 0x7a9e0001u };
        float wowPhase = 0.0f, flutterPhase = 0.0f, flutterPhase2 = 0.0f;
        float randomTarget = 0.0f;
        int randomCountdown = 0;
        int toneClock = 0;
        Smoother wet, depthWow, depthFlutter, ageAmount;
    };

    // Echoes locked to the tempo, with optional ping-pong between the left and right
    class StereoDelay
    {
    public:
        void prepare (float sampleRate);
        void reset();
        void process (float* left, float* right, int numSamples, float delaySeconds, float feedback, float tone,
                      float mix, bool pingPong, bool on);

    private:
        float sampleRate = 48000.0f;
        DelayLine line[2];
        OnePoleLowpass damp[2];
        OnePoleHighpass lowCut[2];
        Smoother time, wet;
        bool firstBlock = true;
        bool hasEchoes = false;
    };

    // A lush plate reverb, after Jon Dattorro's classic 1997 design ("Effect Design, Part 1")
    class PlateReverb
    {
    public:
        void prepare (float sampleRate);
        void reset();
        void process (float* left, float* right, int numSamples, float size, float tone, float preDelayMs, float mix, bool on);

    private:
        struct Allpass
        {
            DelayLine line;
            int length = 1;
            void prepare (int samples) { length = std::max (2, samples); line.setMaxSamples (length + 64); }
            float process (float x, float g)
            {
                const auto delayed = line.readInt (length);
                const auto t = x - g * delayed;
                line.push (t);
                return delayed + g * t;
            }
            // A modulated version: the length moves by `offset` samples
            float processModulated (float x, float g, float offset)
            {
                const auto delayed = line.read ((float) length + offset);
                const auto t = x - g * delayed;
                line.push (t);
                return delayed + g * t;
            }
        };

        struct Delay
        {
            DelayLine line;
            int length = 1;
            void prepare (int samples) { length = std::max (2, samples); line.setMaxSamples (length + 4); }
            float output() const { return line.readInt (length); }
        };

        int scaled (int samplesAt29761) const;

        float sampleRate = 48000.0f;
        DelayLine preDelay;
        OnePoleLowpass bandwidth;
        Allpass input[4];
        Allpass modLeft, modRight, allpassLeft, allpassRight;
        Delay delayLeft1, delayLeft2, delayRight1, delayRight2;
        float dampLeft = 0.0f, dampRight = 0.0f;
        float feedLeft = 0.0f, feedRight = 0.0f;
        float lfoPhase = 0.0f;
        int taps[14] {};
        Smoother wet;
        bool hasTail = false;
    };

    // Ducks the volume on every beat, like a synth sidechained to a kick drum
    class Pump
    {
    public:
        void prepare (float sampleRate);
        void reset();
        void process (float* left, float* right, int numSamples, float amount, double cycleBeats, const TempoInfo& tempo, bool on);

    private:
        float sampleRate = 48000.0f;
        double internalBeat = 0.0;
        Smoother gain, depth;
    };

    // A safety limiter: never lets the output go over -0.3 dB
    class Limiter
    {
    public:
        void prepare (float sampleRate);
        void reset();
        void process (float* left, float* right, int numSamples);

    private:
        float envelope = 0.0f, releaseCoef = 0.999f;
        static constexpr float ceiling = 0.966f;
    };

    // The whole rack
    class FxChain
    {
    public:
        void prepare (double sampleRate, int maxBlockSize);
        void reset();
        void process (float* left, float* right, int numSamples, const EngineParams& params, const TempoInfo& tempo);

    private:
        float sampleRate = 48000.0f;
        JunoChorus chorus;
        Phaser phaser;
        TapeWobble tape;
        StereoDelay delay;
        PlateReverb reverb;
        Pump pump;
        Limiter limiter;
        Smoother volume;
    };
}
