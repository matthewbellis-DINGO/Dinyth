#pragma once

#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_dsp/juce_dsp.h>
#include "EngineParams.h"
#include "Lfo.h"
#include "SynthParts.h"

namespace dsp
{
    // Settings worked out by the engine for one short chunk of audio, shared by every voice
    struct VoiceChunk
    {
        float sampleRate = 96000.0f;          // the voices run at twice the host's rate
        float sawLevel = 1.0f, pulseLevel = 0.0f, subLevel = 0.0f, noiseLevel = 0.0f;
        float pulseWidth = 0.0f, pwmDepth = 0.0f;
        int stack = 1;
        float detuneRatio[4] { 1.0f, 1.0f, 1.0f, 1.0f };
        float panLeft[4] { 0.707f, 0.707f, 0.707f, 0.707f };
        float panRight[4] { 0.707f, 0.707f, 0.707f, 0.707f };
        float stackGain = 1.0f;
        float pitchOffset = 0.0f;             // semitones: octave and tune
        float cutoffOct = 12.0f;              // log2 of the cutoff in Hz
        int filterMode = 0;
        float ladderK = 0.0f, svfK = 2.0f, drive = 1.0f;
        float filterEnvOct = 0.0f, keyTrack = 0.5f, filterVelOct = 0.0f;
        float lfoFilterOct = 0.0f, lfoAmp = 0.0f;
        float ampVel = 0.5f;
        float pitchEnvSemis = 0.0f;
        float vintage = 0.0f;
        float noiseScale = 1.4f;              // keeps the noise the same loudness at any sample rate
        float copyGainCoef = 0.0f;            // how fast stack copies fade in and out (per sample)
        float modeFadeStep = 0.0f;            // how fast a filter type switch crossfades (per sample)
        float wanderCoef = 0.0f;              // how fast the analogue wander moves (per sample)
        float glideCoef = 0.0f;               // 0 = jump straight to the new note
        const float* lfo = nullptr;           // per sample, -1 to 1
        const float* pitchMod = nullptr;      // per sample, semitones (bend and vibrato)
        Envelope ampTemplate, filterTemplate; // envelope times (only the coefficients are copied)
        float pitchEnvCoef = 0.0f;
    };

    // One note being played
    class Voice
    {
    public:
        void prepare (int index);

        // Starts (or restarts) a note. retrigger: restart the envelopes. glideFrom: where the pitch starts.
        void start (int note, float velocity, float glideFrom, bool retrigger, bool resetPhase, int stack);
        // Moves a held note to a new pitch without restarting it (legato)
        void slideTo (int note, float velocity);
        void release();
        void kill();

        bool isActive() const { return ampEnv.isActive(); }
        bool isReleasing() const { return ampEnv.stage == Envelope::Stage::release; }
        float level() const { return ampEnv.level; }
        float currentPitch() const { return pitch; }

        void render (float* left, float* right, int numSamples, const VoiceChunk& chunk);

        int note = -1;
        bool keyDown = false;    // the key is still held
        bool sustained = false;  // let go, but held by the sustain pedal
        uint64_t startedAt = 0;  // for stealing the oldest note

    private:
        static float fastTan (float x);

        DcoOscillator osc[4];
        LadderFilter ladder[2];
        SvfFilter svf[2];
        Envelope ampEnv, filterEnv;
        DecayEnvelope pitchEnv;
        OnePoleLowpass noiseTone;
        Random random;      // for the analogue wander and the start phases
        Random noiseSource; // separate, so the noise never changes the other random choices

        float velocity = 1.0f;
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
    };

    // The synth itself: voices, note handling (poly, mono, legato, glide), the LFO and the
    // oversampling that keeps everything clean. Effects run afterwards, in FxChain.
    class SynthEngine
    {
    public:
        static constexpr int maxVoices = 8;
        static constexpr float outputGain = 0.33f;

        void prepare (double sampleRate, int maxBlockSize);
        void reset();

        // Plays the MIDI in `midi` and writes the voices into `buffer` (replacing what's there)
        void process (juce::AudioBuffer<float>& buffer, const juce::MidiBuffer& midi,
                      const EngineParams& params, const TempoInfo& tempo);

        int activeVoiceCount() const;

    private:
        void processSlice (int start, int numSamples, const juce::MidiBuffer& midi, const EngineParams& params);
        void renderVoices (int osStart, int osEnd, const EngineParams& params);
        void prepareChunk (const EngineParams& params, int osPosition, int length);
        void handleMidi (const juce::MidiMessage& message, const EngineParams& params);
        void noteOn (int note, float velocity, const EngineParams& params);
        void noteOff (int note, const EngineParams& params);
        void allNotesOff (bool hard);
        Voice* findVoiceFor (int note);

        double sampleRate = 48000.0;
        float osRate = 96000.0f;
        int maxBlock = 512;

        Voice voices[maxVoices];
        uint64_t noteCounter = 0;
        std::vector<int> heldNotes;      // keys down, oldest first (mono and legato)
        std::vector<float> heldVelocities;
        float lastPitch = -1.0f;
        int lastVoiceMode = 0;
        bool sustainPedal = false;
        float modWheel = 0.0f;
        float bendTarget = 0.0f;
        Smoother bend;

        Lfo lfo;
        OnePoleLowpass lfoSmooth;

        // Smoothed copies of the knobs that would click if they jumped
        Smoother sCutoff, sReso, sSaw, sPulse, sSub, sNoise, sWidth, sPwm, sDrive, sEnvAmt, sLfoFilter, sHpf;
        Smoother sLfoAmp, sAmpVel, sKeyTrack, sFilterVel;
        bool firstChunk = true;

        std::unique_ptr<juce::dsp::Oversampling<float>> oversampler;
        juce::AudioBuffer<float> mix;
        float* osLeft = nullptr;
        float* osRight = nullptr;
        std::vector<float> lfoBuffer, pitchModBuffer;
        VoiceChunk chunk;

        // The global high-pass filter and the drive (both run at the high rate)
        OnePoleHighpass hpf[2];
        OnePoleLowpass driveTone[2];
        Smoother driveAmount, driveMix;

        TempoInfo blockTempo;
        int blockStartSample = 0;
    };
}
