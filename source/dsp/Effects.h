#pragma once

#include "DspHelpers.h"
#include "EngineParams.h"

// The effects rack, in the order the sound goes through it:
// Phaser -> Chorus -> Tape -> Delay -> Reverb -> Pump -> Volume -> Limiter
// (Drive runs inside the synth engine, at the voices' oversampled rate: 4x at 44.1/48 kHz.)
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
        // While Dinyth sleeps: move the sweep on as if it had been running (it never sounds different)
        void skip (int numSamples);

    private:
        float sampleRate = 48000.0f;
        DelayLine line[2];
        OnePoleLowpass tone[2][2];
        float phase1 = 0.0f, phase2 = 0.25f;
        float lastStep = 0.0f; // the sweep's step in the last block that ran (0 = it wasn't running)
        Smoother wet, depthSamples; // the depth glides when the mode changes, so it never clicks
        int lastMode = 0;
        bool started = false;
    };

    // A 6-stage phaser: all-pass filters swept up and down make moving notches (the "swoosh")
    class Phaser
    {
    public:
        void prepare (float sampleRate);
        void reset();
        void process (float* left, float* right, int numSamples, float rate, float depth, float feedback, float mix, bool on);
        void skip (int numSamples);

    private:
        static constexpr int stages = 6;
        float lastStep = 0.0f;
        float coefNow[2] {}, coefStep[2] {};
        unsigned coefClock = 0;
        bool coefFresh = true;
        float sampleRate = 48000.0f;
        float state[2][stages] {};
        float lastOut[2] {};
        float phase = 0.0f;
        Smoother wet, octaves, feedbackAmount; // depth and feedback glide, so moving them never clicks
        bool firstBlock = true, fresh = true;
    };

    // Tape: a short delay whose length wanders slowly (wow) and quickly (flutter), so the
    // pitch warbles like a cassette, plus a little dulling and grit as it "ages".
    class TapeWobble
    {
    public:
        void prepare (float sampleRate);
        void reset();
        void process (float* left, float* right, int numSamples, float wow, float flutter, float age, bool on, float presetLevelDb);
        void skip (int numSamples);

    private:
        void advanceWobble(); // one sample of the wow and flutter clocks
        float sampleRate = 48000.0f;
        bool running = false;
        DelayLine line[2];
        OnePoleLowpass tone[2];
        OnePoleLowpass wowNoise;
        Random random { 0x7a9e0001u };
        float wowPhase = 0.0f, flutterPhase = 0.0f, flutterPhase2 = 0.0f;
        float randomTarget = 0.0f, drift = 0.0f;
        int randomCountdown = 0;
        unsigned toneClock = 0;
        bool started = false;
        Smoother wet, depthWow, depthFlutter, ageAmount;
        // How far the tape has "caught" (0 to 1): the delay and the worn sound grow from nothing
        // when it's switched on, so there's never a mix of dry and late sound (which would swish)
        Smoother engaging, engaged;
        SmoothClipper clip[2];
        Smoother soundDb; // the preset's level, for the grit's makeup gain
    };

    // Echoes locked to the tempo, with optional ping-pong between the left and right
    class StereoDelay
    {
    public:
        void prepare (float sampleRate);
        void reset();
        void process (float* left, float* right, int numSamples, float delaySeconds, float feedback, float tone,
                      float mix, bool pingPong, bool on);
        // Everything in the lines becomes silence (without clearing them all at once)
        void forget()
        {
            staleAge = 0;
            split.reset();
            for (int ch = 0; ch < 2; ++ch) // (a bad number may have reached these too)
            {
                damp[ch].reset();
                lowCut[ch].reset();
            }
        }
        // True once nothing you could hear can come out: only silence has gone in for as far
        // back as the echoes reach now (or the lines are empty)
        bool isEmpty() const
        {
            const auto reach = (int) std::max ({ time.value, headTarget, crossfade < 1.0f ? fadeFromTime : 0.0f }) + 8;
            return samplesSinceOff >= line[0].size() || quietWrites >= reach;
        }
        // Going to sleep: what's older than the silence is treated as silence too, in case the
        // delay time is turned up later and would reach back to it
        void forgetOlderThanSilence()
        {
            if (quietWrites < line[0].size())
                staleAge = staleAge >= 0 ? std::min (staleAge, quietWrites) : quietWrites;
        }

    private:
        float sampleRate = 48000.0f;
        DelayLine line[2];
        OnePoleLowpass damp[2];
        OnePoleHighpass lowCut[2];
        MixSplit split;
        Smoother time, wet, inputGain, feedbackAmount, toneKnob, pingPongAmount;
        bool firstBlock = true;
        int samplesSinceOff = 0;  // once the lines have been fed silence for their whole length, they're empty
        int quietWrites = 0;      // how long only silence has gone into the lines (while on)
        int staleAge = -1;        // switched back on early: sound this old (or older) is from before
        unsigned toneClock = 0;
        float tunedTone = -1.0f;
        // A big jump in delay time (a new note value) crossfades from the old echoes to the new
        // ones instead of sliding the pitch; small changes (tempo drifting) just glide
        float headTarget = 0.0f, fadeFromTime = 0.0f, crossfade = 1.0f;
    };

    // A lush plate reverb, after Jon Dattorro's classic 1997 design ("Effect Design, Part 1")
    class PlateReverb
    {
    public:
        void prepare (float sampleRate);
        void reset();
        void process (float* left, float* right, int numSamples, float size, float tone, float preDelayMs, float mix, bool on);
        void skip (int numSamples);
        void forget(); // empties the tank now (it's small)
        // True once nothing you could hear is left anywhere in the tank
        bool isEmpty() const { return ! hasTail || quietRun >= emptyAfter; }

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
        float modLeftNow = 0.0f, modRightNow = 0.0f, modLeftStep = 0.0f, modRightStep = 0.0f;
        unsigned modClock = 0;
        bool modFresh = true;
        int taps[14] {};
        MixSplit split;
        Smoother wet, sizeAmount, preDelaySamples, inputGain, toneKnob;
        bool firstBlock = true, everRun = false;
        bool hasTail = false;
        int quietRun = 0, emptyAfter = 1; // samples of silence everywhere in the tank, and how many make it empty
        int clearing = -1;   // switched off: emptying the lines one per block (-1 = all empty)
        unsigned toneClock = 0;
        float tunedTone = -1.0f, damping = 0.5f;
        void clearOneLine (int index);
        static constexpr int lineCount = 14;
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
        double internalBeat = 0.0, clockEnd = 0.0, lastCycle = 0.0;
        bool wasPlaying = false;
        // When the beat jumps (the song starts, loops or jumps, or the rate changes) the dip
        // crossfades to its new place instead of snapping
        float lastDuck = 0.0f, duckFrom = 0.0f, duckBlend = 1.0f;
        double lastBar = 0.0;
        bool started = false;
        Smoother gain, depth;
    };

    // A safety limiter that looks 1.5 ms ahead: it turns the sound down smoothly before a peak
    // arrives instead of clamping it, so it never clips or crackles. Never lets the output go
    // over -0.3 dB. Delays the sound by latencySamples() (reported to the host).
    class Limiter
    {
    public:
        void prepare (float sampleRate);
        void reset();
        void process (float* left, float* right, int numSamples);
        int latencySamples() const { return length - 1; }
        float lowestGain = 1.0f; // how hard it has had to work (read and reset by the processor)
        static constexpr float ceiling = 0.966f; // nothing louder ever gets out

    private:
        int length = 72;                       // the look-ahead, in samples
        std::vector<float> delayLeft, delayRight, box; // the sound waits length - 1 samples
        std::vector<long long> minIndex;       // a running minimum of the needed gain over the look-ahead
        std::vector<float> minValue;
        int minHead = 0, minTail = 0;
        long long counter = 0;
        int pos = 0, delayPos = 0;
        double boxSum = 0.0;
        float gain = 1.0f, releaseCoef = 0.0f;
    };

    // The whole rack
    class FxChain
    {
    public:
        void prepare (double sampleRate, int maxBlockSize);
        void reset();
        void process (float* left, float* right, int numSamples, const EngineParams& params, const TempoInfo& tempo);

        int latencySamples() const { return limiter.latencySamples(); }
        // Nothing left ringing in the effects with memory (delay and reverb): safe to stop
        // processing until the next note. The others remember under 50 ms.
        bool isEmpty() const { return delay.isEmpty() && reverb.isEmpty(); }
        void prepareForSleep() { delay.forgetOlderThanSilence(); }
        // Drops everything still in the effects (after a bypass, it's all from before). The
        // output was silent, so starting again from silence can't click.
        void forgetTails()
        {
            delay.forget();
            reverb.forget();
            chorus.reset(); // these are small (a few ms of sound)
            phaser.reset();
            tape.reset();
            limiter.reset();
            dcBlock[0].reset();
            dcBlock[1].reset();
        }
        // While Dinyth sleeps (only when isEmpty): the effects' slow sweeps keep moving, and the
        // pump keeps time (it runs on the silent block, which is cheap), so waking up sounds
        // exactly as if it had never slept
        void skip (float* silentLeft, float* silentRight, int numSamples, const EngineParams& params, const TempoInfo& tempo);

        // The most the limiter turned the sound down since the last call, in dB (0 = never)
        float takeLimiterReductionDb()
        {
            const auto db = -20.0f * std::log10 (std::max (limiter.lowestGain, 1.0e-6f));
            limiter.lowestGain = 1.0f;
            return db;
        }

    private:
        float sampleRate = 48000.0f;
        JunoChorus chorus;
        Phaser phaser;
        TapeWobble tape;
        StereoDelay delay;
        PlateReverb reverb;
        Pump pump;
        Limiter limiter;
        OnePoleHighpass dcBlock[2]; // the drive and the tape can push the wave off-centre
        Smoother volume;
        Smoother presetLevel;
        bool firstBlock = true;
    };
}
