#pragma once

// A plain copy of every setting, taken once per audio block, so the audio code never touches
// the parameter objects directly. Values are the real ones (Hz, seconds, indexes), not 0 to 1.
struct EngineParams
{
    // Oscillators
    int octave = 0;          // -2 to +2
    int tune = 0;            // semitones
    float sawLevel = 1.0f, pulseLevel = 0.0f, pulseWidth = 0.0f, pwmDepth = 0.0f;
    float subLevel = 0.0f, noiseLevel = 0.0f;

    // Stack
    int stackVoices = 1;
    float detune = 0.3f, spread = 0.7f, vintage = 0.25f;

    // Filter
    float hpf = 0.0f;        // 0 to 1 (see Params::hpfHz)
    int filterMode = 0;
    float cutoff = 7000.0f, resonance = 0.1f, filterEnv = 0.25f, keyTrack = 0.5f;
    float filterVel = 0.2f, filterDrive = 0.2f;

    // Envelopes
    float fAttack = 0.005f, fDecay = 0.6f, fSustain = 0.4f, fRelease = 0.4f;
    float aAttack = 0.003f, aDecay = 0.5f, aSustain = 1.0f, aRelease = 0.3f, ampVel = 0.5f;
    float pEnvAmount = 0.0f, pEnvDecay = 0.15f;

    // LFO
    int lfoShape = 0;
    bool lfoSync = false;
    float lfoRate = 4.0f;
    int lfoDivision = 8;
    float lfoDelay = 0.0f;
    bool lfoRetrig = false;
    float lfoPitch = 0.0f, lfoFilter = 0.0f, lfoAmp = 0.0f;

    // Voice
    int voiceMode = 0;       // 0 poly, 1 mono, 2 legato
    float glide = 0.0f;      // 0 to 1 (see Params::glideSeconds)
    float bendRange = 2.0f;
    float modWheelVib = 0.5f;

    // Arpeggiator
    bool arpOn = false;
    int arpMode = 0, arpRate = 3, arpOctaves = 1;
    float arpGate = 0.6f, arpSwing = 0.0f;
    bool arpHold = false;
    bool arpWasRunning = false; // not a knob: the arp was already playing a pattern before this block

    // Effects
    bool driveOn = false;
    float driveAmount = 0.3f, driveTone = 0.5f;
    int chorusMode = 0;
    bool phaserOn = false;
    float phaserRate = 0.3f, phaserDepth = 0.7f, phaserFeedback = 0.4f, phaserMix = 0.5f;
    bool tapeOn = false;
    float tapeWow = 0.3f, tapeFlutter = 0.2f, tapeAge = 0.3f;
    bool delayOn = false;
    int delayTime = 3;
    float delayFeedback = 0.35f, delayTone = 0.5f, delayMix = 0.25f;
    bool delayPingPong = true;
    bool reverbOn = false;
    float reverbSize = 0.6f, reverbTone = 0.5f, reverbPreDelay = 20.0f, reverbMix = 0.3f;
    bool pumpOn = false;
    float pumpAmount = 0.5f;
    int pumpRate = 1;

    // Macros and master
    float macroTone = 0.0f, macroMotion = 0.0f, macroSpace = 0.0f, macroCharacter = 0.0f;
    float masterVolumeDb = 0.0f;
    float presetLevelDb = 0.0f; // not a knob: the preset's own level, so presets match in loudness
};

// What the song is doing right now (from the DAW), used by everything that syncs to tempo
struct TempoInfo
{
    double bpm = 120.0;
    double ppqAtBlockStart = 0.0; // position in beats (quarter notes)
    bool isPlaying = false;
    double beatsPerBar = 4.0;     // from the time signature (3/4 = 3, 6/8 = 3)
    double barStartPpq = 0.0;     // where the current bar began
    long long barCount = 0;       // which bar that is (for LFO cycles several bars long)
    // Set by the plugin: when the song isn't playing, ppqAtBlockStart is Dinyth's own clock,
    // shared by the arp, pump and synced LFO so they stay in time with each other. (Tests that
    // drive one part on its own leave it off, and that part keeps a clock of its own.)
    bool hasOwnClock = false;
    // The own clock restarts during this block, at this sample (a key started a new phrase):
    // before it, the clock ran on from ppqBeforeRestart; from it, ppqAtBlockStart applies
    // (so that sample is beat 0). -1 = no restart. Splitting at the sample keeps the sound the
    // same whatever the host's buffer size.
    int restartSample = -1;
    double ppqBeforeRestart = 0.0;

    // The start of the bar that a beat is in
    double barStartOf (double beat) const
    {
        const auto length = beatsPerBar > 0.0 ? beatsPerBar : 4.0;
        return barStartPpq + std::floor ((beat - barStartPpq) / length + 1.0e-9) * length;
    }

    // Where the clock is at a sample of this block
    double ppqAt (double sample, double beatsPerSample) const
    {
        const auto start = restartSample >= 0 && sample < restartSample ? ppqBeforeRestart : ppqAtBlockStart;
        return start + sample * beatsPerSample;
    }
};
