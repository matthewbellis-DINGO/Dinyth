#include "PresetManager.h"
#include "Params.h"

// Dinyth's built-in sounds. Each lists only what differs from Init, then its own level (dB):
// that sets how loud the preset is, so they all match (the loudest 300 ms of the test phrase at
// -21.5 dB, which leaves room for 8-note chords at full velocity without the limiter), and leaves
// your Volume knob alone.
// Values are real values: Hz, seconds, 0-1 for percent, and list positions for choices.
//
// Choice positions, for reference:
//   oscOctave 0..4 = -2..+2 (2 is 0)        uniVoices 0..3 = 1..4 copies
//   filterMode 0 24 dB, 1 12 dB, 2 Band, 3 High
//   lfoShape 0 Tri, 1 Sine, 2 Saw Down, 3 Saw Up, 4 Square, 5 Random Steps, 6 Random Smooth
//   lfoDivision 5 = 1/4, 8 = 1/8, 10 = 1/16       voiceMode 0 Poly, 1 Mono, 2 Legato
//   arpMode 0 Up, 1 Down, 2 Up-Down, 3 Random, 4 As Played   arpRate 1 = 1/8, 3 = 1/16
//   chorusMode 0 Off, 1 I, 2 II, 3 I + II     delayTime 2 = 1/8, 3 = 1/8., 5 = 1/4
//   pumpRate 0 1/2, 1 1/4, 2 1/8

using namespace Params::ID;

const std::vector<FactoryPreset>& factoryPresets()
{
    static const std::vector<FactoryPreset> list {
        //======================================================================== Basics
        { "Init", "Basics", {}, -7.8f },

        //======================================================================== Tame
        // The main synth from "Nangs": a Juno with lots of sub, the filter wobbling in 1/16ths
        { "Currents Wobble", "Tame", { { subLevel, 0.6f }, { cutoff, 1100.0f }, { resonance, 0.15f }, { filterEnv, 0.1f },
            { lfoShape, 2.0f }, { lfoSync, 1.0f }, { lfoDivision, 10.0f }, { lfoFilter, 0.35f },
            { aRelease, 0.35f }, { chorusMode, 2.0f },
            { reverbOn, 1.0f }, { reverbSize, 0.55f }, { reverbMix, 0.18f }, { vintage, 0.35f } }, -6.0f },

        // "Reality in Motion" brass: square plus sub, the filter shut and the envelope wide open
        { "Fremantle Brass", "Tame", { { sawLevel, 0.0f }, { pulseLevel, 1.0f }, { pulseWidth, 0.3f }, { subLevel, 0.25f },
            { hpfCutoff, 0.4f }, { cutoff, 90.0f }, { resonance, 0.05f }, { filterEnv, 1.0f }, { keyTrack, 0.4f },
            { fAttack, 0.25f }, { fDecay, 2.0f }, { fSustain, 0.3f }, { fRelease, 0.6f },
            { aAttack, 0.25f }, { aDecay, 2.0f }, { aSustain, 0.6f }, { aRelease, 0.6f },
            { lfoPitch, 0.09f }, { lfoRate, 2.2f }, { chorusMode, 2.0f },
            { driveOn, 1.0f }, { driveAmount, 0.15f },
            { reverbOn, 1.0f }, { reverbSize, 0.92f }, { reverbMix, 0.38f } }, -6.4f },

        // The thin, whistly bridge pad: one saw, resonant filter, high-pass, chorus and big reverb
        { "Bridge Pad", "Tame", { { cutoff, 160.0f }, { resonance, 0.42f }, { filterEnv, 0.5f }, { hpfCutoff, 0.5f },
            { fAttack, 0.05f }, { fDecay, 1.8f }, { fSustain, 0.45f }, { fRelease, 1.5f },
            { aAttack, 0.03f }, { aDecay, 1.5f }, { aSustain, 0.85f }, { aRelease, 1.6f },
            { chorusMode, 2.0f }, { reverbOn, 1.0f }, { reverbSize, 0.85f }, { reverbMix, 0.5f } }, -2.3f },

        // CS-80 style brass: saw and sub, a slow swell and a wide vibrato
        { "Vibrato Brass", "Tame", { { subLevel, 0.5f }, { cutoff, 90.0f }, { resonance, 0.3f }, { filterEnv, 0.75f },
            { fAttack, 0.6f }, { fDecay, 2.5f }, { fSustain, 0.6f }, { fRelease, 0.6f },
            { aAttack, 0.8f }, { aSustain, 1.0f }, { aRelease, 0.6f },
            { lfoShape, 1.0f }, { lfoRate, 5.0f }, { lfoPitch, 0.16f }, { lfoDelay, 0.3f },
            { chorusMode, 2.0f }, { reverbOn, 1.0f }, { reverbSize, 0.75f }, { reverbMix, 0.3f } }, -4.7f },

        // The warm main pad from "Yes I'm Changing": a little sub, a dark filter, delay and width
        { "Changing Pad", "Tame", { { subLevel, 0.2f }, { hpfCutoff, 0.2f }, { cutoff, 260.0f }, { resonance, 0.2f },
            { filterEnv, 0.35f }, { fAttack, 0.2f }, { fDecay, 2.0f }, { fSustain, 0.5f }, { fRelease, 1.0f },
            { aAttack, 0.05f }, { aRelease, 0.9f }, { uniVoices, 1.0f }, { uniDetune, 0.18f },
            { chorusMode, 1.0f }, { delayOn, 1.0f }, { delayTime, 2.0f }, { delayMix, 0.18f }, { delayFeedback, 0.3f },
            { reverbOn, 1.0f }, { reverbMix, 0.25f } }, -3.7f },

        // The same pad turned brassy for the big ending
        { "Changing Brass", "Tame", { { subLevel, 0.2f }, { hpfCutoff, 0.2f }, { cutoff, 1200.0f }, { resonance, 0.4f },
            { filterEnv, 0.5f }, { fAttack, 0.1f }, { fDecay, 2.5f }, { fSustain, 0.0f }, { fRelease, 0.8f },
            { aAttack, 0.1f }, { aDecay, 2.5f }, { aSustain, 0.0f }, { aRelease, 0.8f },
            { chorusMode, 2.0f }, { delayOn, 1.0f }, { delayTime, 2.0f }, { delayMix, 0.15f },
            { reverbOn, 1.0f }, { reverbMix, 0.25f } }, -1.0f },

        // A breathy pad swept by a slow phaser, like a jet flying over
        { "Jet Pad", "Tame", { { pulseLevel, 0.6f }, { pulseWidth, 0.4f }, { noiseLevel, 0.06f }, { cutoff, 2200.0f },
            { resonance, 0.15f }, { filterEnv, 0.0f }, { aAttack, 0.6f }, { aRelease, 2.0f },
            { uniVoices, 1.0f }, { uniDetune, 0.25f },
            { phaserOn, 1.0f }, { phaserRate, 0.12f }, { phaserDepth, 0.85f }, { phaserFeedback, 0.55f }, { phaserMix, 0.5f },
            { chorusMode, 1.0f }, { reverbOn, 1.0f }, { reverbSize, 0.8f }, { reverbMix, 0.35f } }, 4.0f },

        // A Pro One style lead: one gliding sawtooth, a late vibrato and echoes
        { "Glide Lead", "Tame", { { voiceMode, 2.0f }, { glide, 0.42f }, { subLevel, 0.2f }, { cutoff, 2400.0f }, { resonance, 0.25f },
            { filterEnv, 0.3f }, { fDecay, 0.4f }, { fSustain, 0.5f }, { aRelease, 0.25f },
            { lfoShape, 1.0f }, { lfoRate, 5.2f }, { lfoPitch, 0.08f }, { lfoDelay, 0.6f },
            { tapeOn, 1.0f }, { tapeWow, 0.2f }, { tapeFlutter, 0.15f }, { tapeAge, 0.2f },
            { delayOn, 1.0f }, { delayTime, 3.0f }, { delayMix, 0.22f },
            { reverbOn, 1.0f }, { reverbMix, 0.2f } }, -3.1f },

        // Juno keys through a worn tape machine
        { "Tape Memory", "Tame", { { pulseLevel, 0.5f }, { cutoff, 1800.0f }, { filterEnv, 0.35f }, { fDecay, 0.9f }, { fSustain, 0.3f },
            { aDecay, 2.5f }, { aSustain, 0.35f }, { aRelease, 0.6f },
            { chorusMode, 1.0f }, { tapeOn, 1.0f }, { tapeWow, 0.45f }, { tapeFlutter, 0.3f }, { tapeAge, 0.45f },
            { reverbOn, 1.0f }, { reverbMix, 0.25f }, { vintage, 0.5f } }, -2.1f },

        // Hollow pulse keys with a phaser slowly turning
        { "Psych Keys", "Tame", { { sawLevel, 0.0f }, { pulseLevel, 1.0f }, { pulseWidth, 0.15f }, { subLevel, 0.3f },
            { cutoff, 1500.0f }, { filterEnv, 0.3f }, { fDecay, 0.7f }, { fSustain, 0.35f },
            { aDecay, 1.8f }, { aSustain, 0.5f }, { aRelease, 0.5f },
            { phaserOn, 1.0f }, { phaserRate, 0.25f }, { phaserFeedback, 0.5f },
            { chorusMode, 1.0f }, { reverbOn, 1.0f }, { reverbMix, 0.22f } }, -3.5f },

        //======================================================================== Pads
        // Classic Juno strings: saw and a shimmering pulse, slow in and out, chorus II
        { "Sunset Strings", "Pads", { { pulseLevel, 0.5f }, { pwmDepth, 0.45f }, { lfoRate, 0.7f }, { hpfCutoff, 0.3f },
            { cutoff, 4200.0f }, { resonance, 0.0f }, { filterEnv, 0.0f },
            { aAttack, 0.5f }, { aRelease, 1.5f }, { chorusMode, 2.0f },
            { reverbOn, 1.0f }, { reverbSize, 0.7f }, { reverbMix, 0.3f } }, -1.4f },

        { "Warm Blanket", "Pads", { { pulseLevel, 0.6f }, { pulseWidth, 0.2f }, { uniVoices, 1.0f }, { uniDetune, 0.25f },
            { cutoff, 1400.0f }, { resonance, 0.12f }, { filterEnv, 0.15f }, { fAttack, 1.0f }, { fDecay, 3.0f },
            { aAttack, 1.2f }, { aRelease, 2.5f }, { chorusMode, 1.0f },
            { reverbOn, 1.0f }, { reverbSize, 0.75f }, { reverbMix, 0.4f } }, -1.6f },

        { "Glass Choir", "Pads", { { sawLevel, 0.3f }, { pulseLevel, 0.8f }, { pulseWidth, 0.6f }, { noiseLevel, 0.08f },
            { filterMode, 1.0f }, { cutoff, 2500.0f }, { resonance, 0.35f }, { filterEnv, 0.0f },
            { lfoShape, 1.0f }, { lfoRate, 0.25f }, { lfoFilter, 0.25f },
            { aAttack, 1.5f }, { aRelease, 3.0f }, { chorusMode, 2.0f },
            { reverbOn, 1.0f }, { reverbSize, 0.9f }, { reverbMix, 0.45f }, { reverbPreDelay, 40.0f } }, -5.2f },

        // The filter takes three seconds to open, so held chords bloom
        { "Slow Bloom", "Pads", { { subLevel, 0.3f }, { uniVoices, 2.0f }, { uniDetune, 0.3f },
            { cutoff, 150.0f }, { resonance, 0.25f }, { filterEnv, 0.65f },
            { fAttack, 3.0f }, { fDecay, 4.0f }, { fSustain, 0.7f }, { fRelease, 3.0f },
            { aAttack, 0.8f }, { aRelease, 3.0f },
            { phaserOn, 1.0f }, { phaserRate, 0.08f }, { phaserMix, 0.4f },
            { reverbOn, 1.0f }, { reverbSize, 0.85f }, { reverbMix, 0.4f } }, -4.1f },

        { "Dream Wash", "Pads", { { pulseLevel, 0.4f }, { pwmDepth, 0.6f }, { lfoRate, 0.4f }, { uniVoices, 1.0f }, { uniDetune, 0.35f },
            { cutoff, 3000.0f }, { filterEnv, 0.0f }, { hpfCutoff, 0.35f },
            { aAttack, 2.0f }, { aRelease, 4.0f }, { chorusMode, 3.0f },
            { tapeOn, 1.0f }, { tapeWow, 0.35f }, { tapeFlutter, 0.1f },
            { delayOn, 1.0f }, { delayTime, 5.0f }, { delayFeedback, 0.5f }, { delayMix, 0.25f },
            { reverbOn, 1.0f }, { reverbSize, 0.95f }, { reverbMix, 0.5f } }, -2.3f },

        //======================================================================== Keys
        { "Juno Piano", "Keys", { { pulseLevel, 0.6f }, { pulseWidth, 0.1f }, { cutoff, 1200.0f }, { resonance, 0.05f },
            { filterEnv, 0.4f }, { fDecay, 0.8f }, { fSustain, 0.2f }, { fRelease, 0.4f },
            { aDecay, 1.6f }, { aSustain, 0.3f }, { aRelease, 0.4f }, { ampVel, 0.7f }, { filterVel, 0.5f },
            { chorusMode, 1.0f }, { reverbOn, 1.0f }, { reverbMix, 0.18f } }, 2.0f },

        // A square through a dark filter, with a gentle electric-piano tremolo
        { "Velvet EP", "Keys", { { sawLevel, 0.0f }, { pulseLevel, 1.0f }, { cutoff, 800.0f }, { resonance, 0.15f },
            { filterEnv, 0.3f }, { fDecay, 0.5f }, { fSustain, 0.2f }, { keyTrack, 0.8f },
            { aDecay, 2.2f }, { aSustain, 0.3f }, { aRelease, 0.5f }, { ampVel, 0.7f },
            { lfoShape, 1.0f }, { lfoRate, 4.5f }, { lfoAmp, 0.3f },
            { chorusMode, 1.0f }, { reverbOn, 1.0f }, { reverbMix, 0.2f } }, -4.4f },

        // A buzzy organ: steady volume, no filter movement, a fast chorus like a spinning speaker
        { "Drone Organ", "Keys", { { pulseLevel, 0.8f }, { subLevel, 0.7f }, { cutoff, 3200.0f }, { resonance, 0.0f },
            { filterEnv, 0.0f }, { keyTrack, 0.0f }, { aAttack, 0.008f }, { aRelease, 0.12f },
            { ampVel, 0.0f }, { chorusMode, 3.0f }, { driveOn, 1.0f }, { driveAmount, 0.2f },
            { reverbOn, 1.0f }, { reverbMix, 0.15f } }, -7.2f },

        { "Harpsi Pluck", "Keys", { { sawLevel, 0.6f }, { pulseLevel, 0.8f }, { pulseWidth, 0.75f }, { oscOctave, 3.0f },
            { cutoff, 2000.0f }, { filterEnv, 0.4f }, { fDecay, 0.3f }, { fSustain, 0.1f },
            { aDecay, 1.2f }, { aSustain, 0.0f }, { aRelease, 0.4f },
            { chorusMode, 1.0f }, { reverbOn, 1.0f }, { reverbMix, 0.2f } }, 0.6f },

        //======================================================================== Leads
        { "Mono Saw Lead", "Leads", { { voiceMode, 1.0f }, { subLevel, 0.3f }, { uniVoices, 1.0f }, { uniDetune, 0.15f },
            { cutoff, 3500.0f }, { resonance, 0.2f }, { filterEnv, 0.2f }, { fDecay, 0.4f },
            { aRelease, 0.2f }, { lfoShape, 1.0f }, { lfoRate, 5.5f }, { lfoPitch, 0.07f }, { lfoDelay, 0.5f },
            { delayOn, 1.0f }, { delayTime, 3.0f }, { delayMix, 0.2f }, { reverbOn, 1.0f }, { reverbMix, 0.15f } }, -3.1f },

        { "Square Glide", "Leads", { { voiceMode, 2.0f }, { glide, 0.38f }, { sawLevel, 0.0f }, { pulseLevel, 1.0f },
            { cutoff, 2600.0f }, { resonance, 0.15f }, { filterEnv, 0.15f }, { aRelease, 0.2f },
            { delayOn, 1.0f }, { delayTime, 2.0f }, { delayPingPong, 1.0f }, { delayMix, 0.25f },
            { reverbOn, 1.0f }, { reverbMix, 0.15f } }, -5.8f },

        // Four detuned saws spread wide: the big trance and house lead
        { "Supersaw", "Leads", { { uniVoices, 3.0f }, { uniDetune, 0.5f }, { uniWidth, 1.0f }, { cutoff, 7500.0f },
            { resonance, 0.05f }, { filterEnv, 0.1f }, { aRelease, 0.4f }, { hpfCutoff, 0.2f },
            { reverbOn, 1.0f }, { reverbSize, 0.65f }, { reverbMix, 0.25f },
            { delayOn, 1.0f }, { delayTime, 3.0f }, { delayMix, 0.15f } }, -7.9f },

        { "Wah Lead", "Leads", { { voiceMode, 1.0f }, { pulseLevel, 0.5f }, { cutoff, 500.0f }, { resonance, 0.55f },
            { filterEnv, 0.55f }, { fAttack, 0.08f }, { fDecay, 0.5f }, { fSustain, 0.3f },
            { filterVel, 0.6f }, { aRelease, 0.15f }, { driveOn, 1.0f }, { driveAmount, 0.35f },
            { delayOn, 1.0f }, { delayMix, 0.18f } }, -3.6f },

        //======================================================================== Bass
        { "Juno Sub Bass", "Bass", { { oscOctave, 1.0f }, { sawLevel, 0.4f }, { subLevel, 1.0f }, { cutoff, 320.0f },
            { resonance, 0.1f }, { filterEnv, 0.3f }, { fDecay, 0.25f }, { fSustain, 0.2f },
            { aRelease, 0.12f }, { voiceMode, 2.0f }, { glide, 0.2f }, { vintage, 0.15f } }, -6.3f },

        { "Rubber Bass", "Bass", { { oscOctave, 1.0f }, { sawLevel, 0.0f }, { pulseLevel, 0.9f }, { pulseWidth, 0.25f }, { subLevel, 0.5f },
            { cutoff, 220.0f }, { resonance, 0.5f }, { filterEnv, 0.55f }, { fDecay, 0.18f }, { fSustain, 0.1f },
            { aRelease, 0.1f }, { filterDrive, 0.5f }, { voiceMode, 1.0f } }, -2.6f },

        // Squelchy 303-style acid: high resonance, a snappy filter envelope and slides
        { "Acid Line", "Bass", { { cutoff, 260.0f }, { resonance, 0.82f }, { filterEnv, 0.7f }, { fDecay, 0.22f }, { fSustain, 0.0f },
            { filterVel, 0.5f }, { aRelease, 0.08f }, { voiceMode, 2.0f }, { glide, 0.3f },
            { filterDrive, 0.6f }, { driveOn, 1.0f }, { driveAmount, 0.35f },
            { delayOn, 1.0f }, { delayTime, 3.0f }, { delayMix, 0.15f } }, -6.3f },

        // A short, round bass for 4/4 house, pumping to the beat
        { "Rolling House", "Bass", { { oscOctave, 1.0f }, { subLevel, 0.7f }, { cutoff, 420.0f }, { resonance, 0.2f },
            { filterEnv, 0.45f }, { fDecay, 0.14f }, { fSustain, 0.0f },
            { aDecay, 0.3f }, { aSustain, 0.0f }, { aRelease, 0.1f }, { voiceMode, 1.0f },
            { pumpOn, 1.0f }, { pumpAmount, 0.45f } }, 3.3f },

        // Two detuned saws beating against each other: the drum & bass Reese
        { "Reese", "Bass", { { oscOctave, 1.0f }, { uniVoices, 1.0f }, { uniDetune, 0.4f }, { uniWidth, 0.3f },
            { cutoff, 900.0f }, { resonance, 0.15f }, { filterEnv, 0.0f }, { aRelease, 0.15f },
            { voiceMode, 2.0f }, { filterDrive, 0.5f }, { driveOn, 1.0f }, { driveAmount, 0.3f },
            { phaserOn, 1.0f }, { phaserRate, 0.1f }, { phaserMix, 0.35f } }, -5.8f },

        // The filter wobbles in 1/8ths, locked to the song
        { "Wobble Bass", "Bass", { { oscOctave, 1.0f }, { subLevel, 0.6f }, { cutoff, 180.0f }, { resonance, 0.45f },
            { filterEnv, 0.0f }, { lfoShape, 1.0f }, { lfoSync, 1.0f }, { lfoDivision, 8.0f }, { lfoFilter, 0.6f },
            { lfoRetrig, 1.0f }, { aRelease, 0.1f }, { voiceMode, 2.0f },
            { filterDrive, 0.6f }, { driveOn, 1.0f }, { driveAmount, 0.4f } }, -5.3f },

        //======================================================================== Plucks & Arps
        { "Juno Pluck", "Plucks & Arps", { { cutoff, 420.0f }, { resonance, 0.15f }, { filterEnv, 0.55f }, { fDecay, 0.25f }, { fSustain, 0.0f },
            { aDecay, 0.6f }, { aSustain, 0.0f }, { aRelease, 0.3f },
            { chorusMode, 1.0f }, { delayOn, 1.0f }, { delayTime, 3.0f }, { delayMix, 0.25f },
            { reverbOn, 1.0f }, { reverbMix, 0.15f } }, 3.2f },

        { "Bell Pluck", "Plucks & Arps", { { sawLevel, 0.3f }, { pulseLevel, 0.9f }, { pulseWidth, 0.7f }, { oscOctave, 3.0f },
            { cutoff, 1500.0f }, { filterEnv, 0.5f }, { fDecay, 0.2f }, { fSustain, 0.0f },
            { aDecay, 1.4f }, { aSustain, 0.0f }, { aRelease, 1.0f },
            { reverbOn, 1.0f }, { reverbSize, 0.75f }, { reverbMix, 0.35f } }, -1.0f },

        // Hold a chord: it sparkles up and down two octaves
        { "Arp Sparkle", "Plucks & Arps", { { arpOn, 1.0f }, { arpMode, 2.0f }, { arpRate, 3.0f }, { arpOctaves, 1.0f }, { arpGate, 0.5f },
            { pulseLevel, 0.6f }, { cutoff, 700.0f }, { filterEnv, 0.5f }, { fDecay, 0.2f }, { fSustain, 0.0f },
            { aDecay, 0.4f }, { aSustain, 0.0f }, { aRelease, 0.25f }, { chorusMode, 1.0f },
            { delayOn, 1.0f }, { delayTime, 3.0f }, { delayMix, 0.3f }, { reverbOn, 1.0f }, { reverbMix, 0.2f } }, 8.2f },

        // A bouncy disco arp that pumps with the beat
        { "Disco Arp", "Plucks & Arps", { { arpOn, 1.0f }, { arpMode, 0.0f }, { arpRate, 3.0f }, { arpGate, 0.4f }, { arpSwing, 0.2f },
            { sawLevel, 0.0f }, { pulseLevel, 1.0f }, { subLevel, 0.4f }, { oscOctave, 1.0f },
            { cutoff, 600.0f }, { resonance, 0.3f }, { filterEnv, 0.45f }, { fDecay, 0.15f }, { fSustain, 0.0f },
            { aDecay, 0.25f }, { aSustain, 0.0f }, { aRelease, 0.1f },
            { pumpOn, 1.0f }, { pumpAmount, 0.4f } }, 0.5f },

        // A rave chord stab: three detuned saws, a short snap and a room
        { "Chord Stab", "Plucks & Arps", { { uniVoices, 2.0f }, { uniDetune, 0.3f }, { cutoff, 1800.0f }, { resonance, 0.2f },
            { filterEnv, 0.4f }, { fDecay, 0.2f }, { fSustain, 0.0f },
            { aDecay, 0.35f }, { aSustain, 0.0f }, { aRelease, 0.2f },
            { reverbOn, 1.0f }, { reverbSize, 0.45f }, { reverbMix, 0.25f } }, 3.2f },

        //======================================================================== FX
        // Each note starts two octaves up and dives: pew pew
        { "Laser Zap", "FX", { { pEnvAmount, 23.4f }, { pEnvDecay, 0.09f }, { cutoff, 5000.0f }, { resonance, 0.3f },
            { aDecay, 0.35f }, { aSustain, 0.0f }, { aRelease, 0.2f },
            { delayOn, 1.0f }, { delayTime, 2.0f }, { delayFeedback, 0.45f }, { delayMix, 0.3f } }, 2.3f },

        // A slow, wide pitch sweep up and down
        { "Siren", "FX", { { voiceMode, 1.0f }, { lfoShape, 0.0f }, { lfoRate, 0.4f }, { lfoPitch, 0.7f },
            { pulseLevel, 0.5f }, { cutoff, 3000.0f }, { resonance, 0.3f },
            { delayOn, 1.0f }, { delayMix, 0.25f }, { reverbOn, 1.0f }, { reverbMix, 0.3f } }, 4.0f },

        // Pure noise through a resonant band-pass that wanders around
        { "Wind Tunnel", "FX", { { sawLevel, 0.0f }, { noiseLevel, 1.0f }, { filterMode, 2.0f }, { cutoff, 800.0f }, { resonance, 0.7f },
            { filterEnv, 0.0f }, { keyTrack, 1.0f }, { lfoShape, 6.0f }, { lfoRate, 0.3f }, { lfoFilter, 0.5f },
            { aAttack, 1.0f }, { aRelease, 2.0f },
            { reverbOn, 1.0f }, { reverbSize, 0.9f }, { reverbMix, 0.45f } }, 2.7f },

        // Random filter jumps on every 1/16, bouncing between the speakers
        { "Bleep Machine", "FX", { { sawLevel, 0.0f }, { pulseLevel, 1.0f }, { cutoff, 900.0f }, { resonance, 0.65f },
            { filterEnv, 0.0f }, { lfoShape, 5.0f }, { lfoSync, 1.0f }, { lfoDivision, 10.0f }, { lfoFilter, 0.55f },
            { delayOn, 1.0f }, { delayTime, 1.0f }, { delayFeedback, 0.5f }, { delayPingPong, 1.0f }, { delayMix, 0.3f },
            { reverbOn, 1.0f }, { reverbMix, 0.2f } }, -9.1f },
    };
    return list;
}
