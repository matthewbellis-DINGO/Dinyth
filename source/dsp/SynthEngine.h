#pragma once

#include <array>
#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_dsp/juce_dsp.h>
#include "EngineParams.h"
#include "Lfo.h"
#include "SynthParts.h"

namespace dsp
{
    // A value that moves in a straight line across a chunk, so smoothed knobs change every
    // sample instead of in steps (steps would zipper)
    struct Ramp
    {
        float start = 0.0f, step = 0.0f;
        float at (int i) const { return start + step * (float) (i + 1); }
        float end (int n) const { return at (n - 1); }
        F4 four (int i) const { return F4 (start) + F4 (step) * F4 ((float) (i + 1), (float) (i + 2), (float) (i + 3), (float) (i + 4)); }
        // Turned all the way down, for the whole chunk
        bool isSilent (int n) const { return ! (start > 0.0f || end (n) > 0.0f); }
    };

    // Room for one chunk, padded so four can always be written at once
    struct ChunkArray
    {
        alignas (16) float data[maxChunk + 4];
        operator float*() { return data; }
        operator const float*() const { return data; }
    };

    // Settings worked out by the engine for one short chunk of audio, shared by every voice.
    // The arrays hold one value per sample, so smoothed knobs change every sample.
    struct VoiceChunk
    {
        float sampleRate = 192000.0f;         // the voices run at 4x the host's rate
        ChunkArray sawLevel, pulseLevel, subLevel, noiseLevel;
        bool sawOn = true, pulseOn = false, subOn = false, noiseOn = false; // false: turned all the way down
        ChunkArray duty;                      // the pulse's width, PWM included
        int stack = 1;
        float detuneRatio[4] { 1.0f, 1.0f, 1.0f, 1.0f };
        float panLeft[4] { 0.707f, 0.707f, 0.707f, 0.707f };
        float panRight[4] { 0.707f, 0.707f, 0.707f, 0.707f };
        float stackGain = 1.0f;
        ChunkArray pitch;                     // semitones: octave, tune, bend and vibrato
        ChunkArray cutoffOct;                 // log2 of the cutoff in Hz, the LFO included
        int filterMode = 0;
        ChunkArray ladderK, svfK;
        ChunkArray ladderIn, svfIn;           // the filter drive, on the way in...
        ChunkArray makeup;                    // ...and back down on the way out
        ChunkArray filterEnvOct, keyTrack, filterVelOct;
        ChunkArray tremolo, ampVel;
        Ramp pitchEnvSemis;
        ChunkArray vintage;
        float vintageStart = 0.0f;
        float noiseScale = 1.4f;              // keeps the noise the same loudness at any sample rate
        float noiseToneG = 1.0f;              // the noise's gentle top-end roll-off
        float copyGainCoef = 0.0f;            // how fast stack copies fade in and out (per sample)
        float modeFadeStep = 0.0f;            // how fast a filter type switch crossfades (per sample)
        float wanderCoef = 0.0f;              // how fast the analogue wander moves (per sample)
        float velocityCoef = 0.0f;            // how fast a new velocity takes over on a sounding voice
        float fastReleaseCoef = 0.0f;         // for All Sound Off: a quick fade instead of a hard cut
        float glideCoef = 0.0f;               // 0 = jump straight to the new note
        Envelope ampTemplate, filterTemplate; // envelope times (only the coefficients are copied)
        float pitchEnvCoef = 0.0f;
    };

    // One voice's part-finished chunk, between the oscillators and the filters
    struct VoiceWork
    {
        ChunkArray left, right;                    // into the filters
        ChunkArray ladderG, ladderSolve, svfG, svfSolve;
        ChunkArray amp;                            // envelope, velocity, tremolo and drive makeup
        ChunkArray ladderOut[2], low[2], band[2], high[2];
    };

    // One note being played
    class Voice
    {
    public:
        void prepare (int index);

        // Starts (or restarts) a note. retrigger: restart the envelopes. glideFrom: where the pitch starts.
        void start (int note, float velocity, float glideFrom, bool retrigger, bool resetPhase, int stack, bool poly = false);
        // Moves a held note to a new pitch without restarting it (legato)
        void slideTo (int note, float velocity);
        void release();
        void fadeOut();  // a quick 5 ms fade (All Sound Off)
        void kill();     // instant silence (only when nothing is playing, e.g. on prepare)
        // Takes a sounding voice for a new note (all 8 are busy): the old note fades out over
        // `fadeSamples`, then the new one starts from silence with its own attack
        void steal (int note, float velocity, float glideFrom, int stack, int fadeSamples);
        bool isStealing() const { return stealLeft > 0; }
        // Gives a sounding note a quick 3 ms fade to silence (its voice was needed: the new note
        // starts at once on a spare voice)
        void fadeOutForSteal (int fadeSamples);
        bool isSounding() const { return isActive() && ! (stealLeft > 0 && pendingNote < 0); }
        int stealSamplesLeft() const { return stealLeft; }
        void startStolenNote(); // the fade has finished

        bool isActive() const { return ampEnv.isActive() || stealLeft > 0; }
        bool isReleasing() const { return ampEnv.stage == Envelope::Stage::release; }
        float level() const { return (float) ampEnv.level; }
        float currentPitch() const { return pitch; }

        // Samples [from, numSamples) of a chunk, in three steps, so that the filters (the slow
        // part) can run on every voice at once in the middle. Each voice comes out exactly the
        // same whichever voices it shares the filters with.
        void renderSources (int numSamples, const VoiceChunk& chunk, VoiceWork& work, int from = 0);
        void addFilterLanes (VoiceWork& work, FilterLane* ladders, int& ladderCount, FilterLane* svfs, int& svfCount);
        void finish (float* left, float* right, int numSamples, const VoiceChunk& chunk, const VoiceWork& work, int from = 0);

        int note = -1;
        bool keyDown = false;    // the key is still held
        bool sustained = false;  // let go, but held by the sustain pedal
        uint64_t startedAt = 0;  // for stealing the oldest note
        int keyCount = 0;        // the same key held from two places (keyboard + clip) counts twice

    private:
        DcoOscillator osc[4];
        LadderFilter ladder[2];
        SvfFilter svf[2];
        Envelope ampEnv, filterEnv;
        DecayEnvelope pitchEnv;
        OnePoleLowpass noiseTone;
        Random random;      // for the analogue wander and the start phases
        Random noiseSource;
        uint32_t noiseIndex = 0, noiseStarts = 0; // which voice, and how many notes it has started // separate, so the noise never changes the other random choices

        float velocity = 1.0f;
        // Velocity glides over 3 ms when a sounding voice is retriggered at a new velocity
        // (mono, a repeated note, a steal), so the level and brightness never jump
        float velocityCurve = 1.0f, velocityNow = 1.0f, velocityCurveTarget = 1.0f;
        float pitch = 60.0f, targetPitch = 60.0f;
        float driftPitch = 0.0f, driftCutoff = 0.0f;
        float copyDrift[4] {};
        float wander = 0.0f, wanderTarget = 0.0f;
        float wanderTime = 0.0f;     // seconds to the next wander target (the same at any sample rate or buffer size)

        // Stack copies fade in and out when the Stack setting changes mid-note
        float copyGainLeft[4] {}, copyGainRight[4] {};
        bool snapCopyGains = true;
        bool stereoFilters = false;  // once a note goes stereo, it stays stereo

        // Switching the filter type crossfades from the old one to the new one
        int filterMode = -1, fadeFromMode = 0;
        float modeFade = 1.0f;
        bool fastFade = false;
        bool ladderRuns = true, svfRuns = false; // which filters this chunk needs

        // A steal in progress: the old note fading, and the note waiting to start
        int stealLeft = 0, stealLength = 1;
        int pendingNote = -1, pendingStack = 1;
        float pendingVelocity = 1.0f, pendingGlide = -1.0f;
    };

    // The synth itself: voices, note handling (poly, mono, legato, glide), the LFO and the
    // oversampling that keeps everything clean. Effects run afterwards, in FxChain.
    class SynthEngine
    {
    public:
        static constexpr int maxVoices = 8;  // notes sounding at once
        static constexpr int voiceSlots = 10; // + 2 spare, where a stolen note fades out
        // The voices run at about 176-192 kHz whatever the host's rate: 4x at 44.1 and 48 kHz,
        // 2x at 88.2 and 96 kHz, 1x above that (worked out in prepare)
        int osOrder = 2, osFactor = 4;
        int chunkSize = 64; // knob updates: every 16 host samples' worth
        static constexpr float outputGain = 0.33f;

        void prepare (double sampleRate, int maxBlockSize);
        void reset();

        // Plays the MIDI in `midi` and writes the voices into `buffer` (replacing what's there)
        void process (juce::AudioBuffer<float>& buffer, const juce::MidiBuffer& midi,
                      const EngineParams& params, const TempoInfo& tempo);

        int activeVoiceCount() const;
        int latencySamples() const { return oversampler != nullptr ? (int) std::lround (oversampler->getLatencyInSamples()) : 0; }
        // After the processor skipped silent blocks: smoothed knobs jump to where they are now
        void wakeUp() { firstChunk = firstSlice = true; }
        float lfoFade() const { return lfo.fade; } // how far the LFO's delayed fade-in has got (0 to 1)

    private:
        void processSlice (int start, int numSamples, const juce::MidiBuffer& midi, const EngineParams& params, bool lastSlice);
        void renderVoices (int osStart, int osEnd, const EngineParams& params);
        void renderTogether (Voice* const* list, int count, float* left, float* right, int length, int from);
        void prepareChunk (const EngineParams& params, int osPosition, int length);
        void handleMidi (const juce::MidiMessage& message, const EngineParams& params);
        void noteOn (int note, float velocity, const EngineParams& params);
        void noteOff (int note, const EngineParams& params);
        void allNotesOff (bool hard);
        void resetControllers();
        Ramp smoothed (Smoother& s, float target, int length);
        Voice* findVoiceFor (int note);

        double sampleRate = 48000.0;
        float osRate = 96000.0f;
        int maxBlock = 512;

        Voice voices[voiceSlots];
        uint64_t noteCounter = 0;
        struct HeldKey
        {
            int note = 0;
            float velocity = 0.0f;
            int count = 1; // how many sources hold it (a keyboard and a clip, say)
        };
        std::vector<HeldKey> heldKeys;   // keys down now, oldest first, whether or not they still sound
        std::array<HeldKey, 128> heldBefore {};
        void holdKey (int note, float velocity);
        bool letGoOfKey (int note);
        void changeVoiceMode (const EngineParams& params);
        Voice* voiceToSteal();
        std::pair<float, float> vibratoDepths (const EngineParams& params, float motion) const;
        float lastPitch = -1.0f;
        // Poly glide: notes struck together (each within 30 ms of the last) are one chord. A note
        // glides from the nearest note of the chord (or single note) before, never from a note
        // of its own chord. Fixed size: the audio thread never allocates.
        struct NoteGroup
        {
            static constexpr int capacity = 16;
            float pitches[capacity] {};
            int count = 0;
            void add (float pitch)
            {
                if (count < capacity)
                    pitches[count++] = pitch;
            }
            float nearestTo (float pitch) const
            {
                auto best = -1.0f;
                for (int i = 0; i < count; ++i)
                    if (best < 0.0f || std::abs (pitches[i] - pitch) < std::abs (best - pitch))
                        best = pitches[i];
                return best;
            }
        };
        NoteGroup previousChord, currentChord;
        long long sampleClock = 0;      // host samples since prepare
        long long eventTime = 0;        // when the MIDI being handled happens, on that clock
        long long lastNoteOnTime = -1000000;
        int lastVoiceMode = 0;
        bool sustainPedal = false;
        float modWheel = 0.0f;
        float bendTarget = 0.0f;
        Smoother bend;

        Lfo lfo;
        OnePoleLowpass lfoSmooth;

        // Smoothed copies of the knobs that would click if they jumped. They follow the knob at
        // the same speed whatever the chunk length (so the buffer size never changes anything).
        Smoother sCutoff, sReso, sSaw, sPulse, sSub, sNoise, sWidth, sPwm, sDrive, sEnvAmt, sLfoFilter;
        Smoother sLfoAmp, sPitchEnv, sVibrato, sWheelVibrato, sAmpVel, sKeyTrack, sFilterVel, sVintage;
        float smoothPerSample = 0.0f, smoothChunk = 0.0f, bendPerSample = 0.0f;
        bool firstChunk = true, firstSlice = true;

        // The LFO crossfades over a few ms whenever it would jump (retrigger, shape change,
        // locking to the song after a loop or start), so sounding notes never click
        float lfoLast = 0.0f, lfoBlendFrom = 0.0f, lfoBlend = 1.0f, lfoBlendStep = 1.0f / 1536.0f;
        int lastLfoShape = -1;
        double lastLfoCycle = -1.0;
        int stealFadeSamples = 576; // 3 ms at the voices' rate (set in prepare)

        std::unique_ptr<juce::dsp::Oversampling<float>> oversampler;
        juce::AudioBuffer<float> mix;
        float* osLeft = nullptr;
        float* osRight = nullptr;
        ChunkArray lfoBuffer, lfoWhole; // with the delayed fade-in, and without it (for the mod wheel)
        VoiceChunk chunk;
        std::array<float, 13> chunkSettings {}; // the knobs the slower sums in `chunk` were done for
        bool chunkSettingsKnown = false;
        VoiceWork voiceWork[voiceSlots];

        // The global high-pass filter and the drive (both run at the high rate). Their cutoffs
        // glide sample by sample and the filters are retuned every 16 samples.
        OnePoleHighpass hpf[2];
        OnePoleLowpass driveTone[2];
        SmoothClipper driveClip[2];
        Smoother driveSoundDb; // the preset's level, for Drive's makeup gain
        bool quiet = false; // no voices, and nothing left in the high-pass, drive or downsampling filters
        Smoother driveAmount, driveMix, hpfKnob, driveToneKnob;
        float tunedHpf = -1.0f, tunedDriveTone = -1.0f;
        unsigned filterClock = 0;

        TempoInfo blockTempo;
        int blockStartSample = 0;
    };
}
