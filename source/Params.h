#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

// Every setting Dinyth has. The DAW saves, automates and undoes these.
// IDs and choice lists are saved in projects and presets: never rename or reorder them, only add.
namespace Params
{
    namespace ID
    {
        // Oscillators
        inline constexpr const char* oscOctave = "oscOctave";
        inline constexpr const char* oscTune = "oscTune";
        inline constexpr const char* sawLevel = "sawLevel";
        inline constexpr const char* pulseLevel = "pulseLevel";
        inline constexpr const char* pulseWidth = "pulseWidth";
        inline constexpr const char* pwmDepth = "pwmDepth";
        inline constexpr const char* subLevel = "subLevel";
        inline constexpr const char* noiseLevel = "noiseLevel";

        // Unison stack
        inline constexpr const char* uniVoices = "uniVoices";
        inline constexpr const char* uniDetune = "uniDetune";
        inline constexpr const char* uniWidth = "uniWidth";
        inline constexpr const char* vintage = "vintage";

        // Filter
        inline constexpr const char* hpfCutoff = "hpfCutoff";
        inline constexpr const char* filterMode = "filterMode";
        inline constexpr const char* cutoff = "cutoff";
        inline constexpr const char* resonance = "resonance";
        inline constexpr const char* filterEnv = "filterEnv";
        inline constexpr const char* keyTrack = "keyTrack";
        inline constexpr const char* filterVel = "filterVel";
        inline constexpr const char* filterDrive = "filterDrive";

        // Envelopes
        inline constexpr const char* fAttack = "fAttack";
        inline constexpr const char* fDecay = "fDecay";
        inline constexpr const char* fSustain = "fSustain";
        inline constexpr const char* fRelease = "fRelease";
        inline constexpr const char* aAttack = "aAttack";
        inline constexpr const char* aDecay = "aDecay";
        inline constexpr const char* aSustain = "aSustain";
        inline constexpr const char* aRelease = "aRelease";
        inline constexpr const char* ampVel = "ampVel";
        inline constexpr const char* pEnvAmount = "pEnvAmount";
        inline constexpr const char* pEnvDecay = "pEnvDecay";

        // LFO
        inline constexpr const char* lfoShape = "lfoShape";
        inline constexpr const char* lfoSync = "lfoSync";
        inline constexpr const char* lfoRate = "lfoRate";
        inline constexpr const char* lfoDivision = "lfoDivision";
        inline constexpr const char* lfoDelay = "lfoDelay";
        inline constexpr const char* lfoRetrig = "lfoRetrig";
        inline constexpr const char* lfoPitch = "lfoPitch";
        inline constexpr const char* lfoFilter = "lfoFilter";
        inline constexpr const char* lfoAmp = "lfoAmp";

        // Voice
        inline constexpr const char* voiceMode = "voiceMode";
        inline constexpr const char* glide = "glide";
        inline constexpr const char* bendRange = "bendRange";
        inline constexpr const char* modWheelVib = "modWheelVib";

        // Arpeggiator
        inline constexpr const char* arpOn = "arpOn";
        inline constexpr const char* arpMode = "arpMode";
        inline constexpr const char* arpRate = "arpRate";
        inline constexpr const char* arpOctaves = "arpOctaves";
        inline constexpr const char* arpGate = "arpGate";
        inline constexpr const char* arpSwing = "arpSwing";
        inline constexpr const char* arpHold = "arpHold";

        // Effects
        inline constexpr const char* driveOn = "driveOn";
        inline constexpr const char* driveAmount = "driveAmount";
        inline constexpr const char* driveTone = "driveTone";
        inline constexpr const char* chorusMode = "chorusMode";
        inline constexpr const char* phaserOn = "phaserOn";
        inline constexpr const char* phaserRate = "phaserRate";
        inline constexpr const char* phaserDepth = "phaserDepth";
        inline constexpr const char* phaserFeedback = "phaserFeedback";
        inline constexpr const char* phaserMix = "phaserMix";
        inline constexpr const char* tapeOn = "tapeOn";
        inline constexpr const char* tapeWow = "tapeWow";
        inline constexpr const char* tapeFlutter = "tapeFlutter";
        inline constexpr const char* tapeAge = "tapeAge";
        inline constexpr const char* delayOn = "delayOn";
        inline constexpr const char* delayTime = "delayTime";
        inline constexpr const char* delayFeedback = "delayFeedback";
        inline constexpr const char* delayTone = "delayTone";
        inline constexpr const char* delayMix = "delayMix";
        inline constexpr const char* delayPingPong = "delayPingPong";
        inline constexpr const char* reverbOn = "reverbOn";
        inline constexpr const char* reverbSize = "reverbSize";
        inline constexpr const char* reverbTone = "reverbTone";
        inline constexpr const char* reverbPreDelay = "reverbPreDelay";
        inline constexpr const char* reverbMix = "reverbMix";
        inline constexpr const char* pumpOn = "pumpOn";
        inline constexpr const char* pumpAmount = "pumpAmount";
        inline constexpr const char* pumpRate = "pumpRate";

        // Macros and master
        inline constexpr const char* macroTone = "macroTone";
        inline constexpr const char* macroMotion = "macroMotion";
        inline constexpr const char* macroSpace = "macroSpace";
        inline constexpr const char* macroCharacter = "macroCharacter";
        inline constexpr const char* masterVolume = "masterVolume";
    }

    // Choice lists (append only)
    inline const juce::StringArray octaveChoices { "-2", "-1", "0", "+1", "+2" };
    inline const juce::StringArray stackChoices { "1", "2", "3", "4" };
    inline const juce::StringArray filterModeChoices { "24 dB Low", "12 dB Low", "Band", "High" };
    inline const juce::StringArray lfoShapeChoices { "Triangle", "Sine", "Saw Down", "Saw Up", "Square", "Random Steps", "Random Smooth" };
    inline const juce::StringArray lfoDivisionChoices { "4 bars", "2 bars", "1 bar", "1/2", "1/4.", "1/4", "1/4T", "1/8.", "1/8", "1/8T", "1/16", "1/16T", "1/32" };
    inline const juce::StringArray voiceModeChoices { "Poly", "Mono", "Legato" };
    inline const juce::StringArray bendRangeChoices { "1", "2", "3", "5", "7", "12" };
    inline const juce::StringArray arpModeChoices { "Up", "Down", "Up-Down", "Random", "As Played" };
    inline const juce::StringArray arpRateChoices { "1/4", "1/8", "1/8T", "1/16", "1/16T", "1/32" };
    inline const juce::StringArray arpOctaveChoices { "1", "2", "3" };
    inline const juce::StringArray chorusChoices { "Off", "I", "II", "I + II" };
    inline const juce::StringArray delayTimeChoices { "1/16", "1/8T", "1/8", "1/8.", "1/4T", "1/4", "1/4.", "1/2" };
    inline const juce::StringArray pumpRateChoices { "1/2", "1/4", "1/8" };

    // Length of each division in beats (quarter notes), matching the lists above
    inline double lfoDivisionBeats (int index)
    {
        static const double beats[] = { 16.0, 8.0, 4.0, 2.0, 1.5, 1.0, 2.0 / 3.0, 0.75, 0.5, 1.0 / 3.0, 0.25, 1.0 / 6.0, 0.125 };
        return beats[juce::jlimit (0, 12, index)];
    }
    inline double arpRateBeats (int index)
    {
        static const double beats[] = { 1.0, 0.5, 1.0 / 3.0, 0.25, 1.0 / 6.0, 0.125 };
        return beats[juce::jlimit (0, 5, index)];
    }
    inline double delayTimeBeats (int index)
    {
        static const double beats[] = { 0.25, 1.0 / 3.0, 0.5, 0.75, 2.0 / 3.0, 1.0, 1.5, 2.0 };
        return beats[juce::jlimit (0, 7, index)];
    }
    inline double pumpRateBeats (int index)
    {
        static const double beats[] = { 2.0, 1.0, 0.5 };
        return beats[juce::jlimit (0, 2, index)];
    }

    // What someone means by a number typed without a unit: the unit the knob is showing, unless
    // that would make no sense (400 on a knob showing 1.20 s is 400 ms)
    juce::String withUnit (const juce::String& typed, const juce::String& shown);

    // Shared mappings from knob position to the real value (DSP and display both use these)
    inline float hpfHz (float normalised) { return 20.0f * std::pow (50.0f, normalised); } // 20 Hz to 1 kHz
    inline bool hpfIsOff (float normalised) { return normalised < 0.005f; }
    inline float glideSeconds (float normalised) { return 2.0f * normalised * normalised * normalised; }
    inline float pulseDuty (float normalised) { return 0.5f - 0.45f * normalised; } // 50% square to 5% thin
    inline float vibratoSemitones (float normalised) { return 12.0f * normalised * normalised; }

    // The short explanation shown in the help bar when the mouse is over a control
    juce::String helpFor (const juce::String& paramID);

    // A friendly name for a control (what the knob is labelled with)
    juce::String shortName (const juce::String& paramID);

    juce::AudioProcessorValueTreeState::ParameterLayout createLayout();
}
