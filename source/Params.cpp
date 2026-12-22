#include "Params.h"

namespace Params
{
    namespace
    {
        using Layout = juce::AudioProcessorValueTreeState::ParameterLayout;
        using Float = juce::AudioParameterFloat;
        using Choice = juce::AudioParameterChoice;
        using Bool = juce::AudioParameterBool;
        using Int = juce::AudioParameterInt;

        enum class Unit { percent, bipolar, seconds, hertz, semitones, decibels, milliseconds, hpf, glide, duty };

        juce::String formatValue (float v, Unit unit)
        {
            switch (unit)
            {
                case Unit::percent: return juce::String (juce::roundToInt (v * 100.0f)) + "%";
                case Unit::bipolar:
                {
                    const auto p = juce::roundToInt (v * 100.0f);
                    return (p > 0 ? "+" : "") + juce::String (p) + "%";
                }
                case Unit::seconds:
                    if (v < 1.0f)
                        return juce::String (juce::roundToInt (v * 1000.0f)) + " ms";
                    return juce::String (v, 2) + " s";
                case Unit::hertz:
                    if (v < 100.0f)
                        return juce::String (v, 2) + " Hz";
                    if (v < 1000.0f)
                        return juce::String (juce::roundToInt (v)) + " Hz";
                    return juce::String (v / 1000.0f, 1) + " kHz";
                case Unit::semitones:
                {
                    const auto s = juce::roundToInt (v);
                    return (s > 0 ? "+" : "") + juce::String (s) + " st";
                }
                case Unit::decibels: return juce::String (v, 1) + " dB";
                case Unit::milliseconds: return juce::String (juce::roundToInt (v)) + " ms";
                case Unit::hpf:
                    if (hpfIsOff (v))
                        return "Off";
                    return juce::String (juce::roundToInt (hpfHz (v))) + " Hz";
                case Unit::glide:
                {
                    const auto s = glideSeconds (v);
                    if (s < 0.0005f)
                        return "Off";
                    if (s < 1.0f)
                        return juce::String (juce::roundToInt (s * 1000.0f)) + " ms";
                    return juce::String (s, 2) + " s";
                }
                case Unit::duty: return juce::String (juce::roundToInt (pulseDuty (v) * 100.0f)) + "%";
            }
            return juce::String (v);
        }

        // What a value typed into the host means (the opposite of formatValue)
        float parseValue (const juce::String& text, Unit unit)
        {
            auto v = text.retainCharacters ("0123456789.-+").getFloatValue();
            const auto off = text.trim().equalsIgnoreCase ("off");
            switch (unit)
            {
                case Unit::percent:
                case Unit::bipolar: return v / 100.0f;
                case Unit::seconds: return text.containsIgnoreCase ("ms") ? v / 1000.0f : v;
                case Unit::hertz: return text.containsIgnoreCase ("k") ? v * 1000.0f : v;
                case Unit::semitones:
                case Unit::decibels:
                case Unit::milliseconds: return v;
                case Unit::hpf: // shown in Hz, stored as 0 to 1 (20 Hz to 1 kHz)
                    if (off || v <= 0.0f)
                        return 0.0f;
                    return juce::jlimit (0.005f, 1.0f, std::log (v / 20.0f) / std::log (50.0f));
                case Unit::glide: // shown in ms or s, stored as 0 to 1 (cubed, up to 2 s)
                {
                    if (off || v <= 0.0f)
                        return 0.0f;
                    const auto secs = text.containsIgnoreCase ("ms") ? v / 1000.0f : v;
                    return juce::jlimit (0.0f, 1.0f, std::cbrt (secs / 2.0f));
                }
                case Unit::duty: // shown as the pulse's duty in %, stored as 0 (50%) to 1 (5%)
                    return juce::jlimit (0.0f, 1.0f, (0.5f - v / 100.0f) / 0.45f);
            }
            return v;
        }

        // A float setting. centre (optional) is the value that sits in the middle of the knob.
        void addFloat (Layout& layout, const char* id, const char* name, float min, float max, float def,
                       Unit unit, float centre = -1.0f)
        {
            juce::NormalisableRange<float> range (min, max);
            if (centre > min && centre < max)
                range.setSkewForCentre (centre);

            auto attributes = juce::AudioParameterFloatAttributes()
                                  .withStringFromValueFunction ([unit] (float v, int) { return formatValue (v, unit); })
                                  .withValueFromStringFunction ([unit] (const juce::String& text) { return parseValue (text, unit); });

            layout.add (std::make_unique<Float> (juce::ParameterID { id, 1 }, name, range, def, attributes));
        }

        void addChoice (Layout& layout, const char* id, const char* name, const juce::StringArray& choices, int def)
        {
            layout.add (std::make_unique<Choice> (juce::ParameterID { id, 1 }, name, choices, def));
        }

        void addBool (Layout& layout, const char* id, const char* name, bool def)
        {
            layout.add (std::make_unique<Bool> (juce::ParameterID { id, 1 }, name, def));
        }

        struct Text
        {
            const char* id;
            const char* name;
            const char* help;
        };

        // The label and the help-bar text for every control
        const std::vector<Text>& texts()
        {
            static const std::vector<Text> list {
                { ID::oscOctave, "Octave", "Octave: moves the whole sound up or down in octaves. -1 or -2 for basses, +1 for bright leads." },
                { ID::oscTune, "Tune", "Tune: shifts the pitch in semitones. +7 plays a fifth above the key you press." },
                { ID::sawLevel, "Saw", "Saw: the bright, buzzy sawtooth wave. The starting point of most synth sounds." },
                { ID::pulseLevel, "Pulse", "Pulse: a hollow, reedy square wave. Mix it with the saw for a fatter tone." },
                { ID::pulseWidth, "Width", "Width: the pulse wave's shape. 50% is a hollow square; turning it up makes it thinner and nasal." },
                { ID::pwmDepth, "PWM", "PWM: lets the LFO sweep the pulse width, for a moving, chorus-like shimmer. Needs Pulse turned up." },
                { ID::subLevel, "Sub", "Sub: a square wave one octave below. Adds weight. The secret to a fat Juno sound." },
                { ID::noiseLevel, "Noise", "Noise: a hiss. A little adds breath to pads; a lot makes wind and hi-hats." },
                { ID::uniVoices, "Stack", "Stack: plays 1 to 4 copies of the oscillators per note. With Detune it makes a thick supersaw." },
                { ID::uniDetune, "Detune", "Detune: spreads the stacked copies out of tune with each other. More = wider and more wobbly." },
                { ID::uniWidth, "Spread", "Spread: pans the stacked copies left and right. Only works with Stack above 1." },
                { ID::vintage, "Vintage", "Vintage: makes each voice slightly different and drifting, like an old analogue synth." },
                { ID::hpfCutoff, "HPF", "HPF: a high-pass filter that thins out the bass. Raise it to make pads sit above the bassline." },
                { ID::filterMode, "Type", "Type: 24 dB is the warm, classic Juno/Moog filter. 12 dB is brighter, Band is nasal, High removes bass." },
                { ID::cutoff, "Cutoff", "Cutoff: the filter's brightness. Turn it down for dark and muffled, up for bright and open." },
                { ID::resonance, "Reso", "Reso: boosts the notes right at the cutoff, making a whistle or squelch. High = acid." },
                { ID::filterEnv, "Env", "Env: how much the filter envelope opens (right) or closes (left) the cutoff on each note." },
                { ID::keyTrack, "Key", "Key: makes higher notes brighter, like a real instrument. 100% follows the keyboard exactly." },
                { ID::filterVel, "Velocity", "Velocity: hitting keys harder makes the sound brighter." },
                { ID::filterDrive, "Drive", "Drive: pushes the filter harder for a warmer, grittier, more analogue sound." },
                { ID::fAttack, "Attack", "Attack: how long the filter takes to open when you press a key." },
                { ID::fDecay, "Decay", "Decay: how long the filter takes to fall back to the Sustain level." },
                { ID::fSustain, "Sustain", "Sustain: where the filter stays while you hold the key." },
                { ID::fRelease, "Release", "Release: how long the filter takes to close after you let go." },
                { ID::aAttack, "Attack", "Attack: how long the sound takes to fade in. Short for plucks, long for swelling pads." },
                { ID::aDecay, "Decay", "Decay: how long the volume takes to fall to the Sustain level." },
                { ID::aSustain, "Sustain", "Sustain: the volume while you hold the key. 0% makes a pluck that dies away." },
                { ID::aRelease, "Release", "Release: how long the sound rings after you let go." },
                { ID::ampVel, "Velocity", "Velocity: how much harder playing makes the sound louder. 0% is the same volume every time." },
                { ID::pEnvAmount, "Amount", "Amount: bends each note's pitch at the start, then it falls back. Big amounts make zaps and lasers." },
                { ID::pEnvDecay, "Decay", "Decay: how fast the pitch bend falls back to the note. Short = a click or zap, long = a slide." },
                { ID::lfoShape, "Shape", "Shape: the LFO's wave. Triangle and Sine wobble smoothly, Saw ramps, Square jumps, Random wanders." },
                { ID::lfoSync, "Sync", "Sync: locks the LFO to Waveform's tempo, so wobbles land on the beat." },
                { ID::lfoRate, "Rate", "Rate: how fast the LFO wobbles, in wobbles per second (Hz)." },
                { ID::lfoDivision, "Rate", "Rate: how fast the LFO wobbles in note lengths, locked to the song's tempo." },
                { ID::lfoDelay, "Delay", "Delay: the LFO fades in slowly after you start playing, like a singer's late vibrato." },
                { ID::lfoRetrig, "Retrig", "Retrig: restarts the LFO each time you start a new phrase, so every wobble starts the same way." },
                { ID::lfoPitch, "Vibrato", "Vibrato: how much the LFO wobbles the pitch. A little sounds human, a lot sounds like a siren." },
                { ID::lfoFilter, "Filter", "Filter: how much the LFO sweeps the cutoff. With Sync on, this makes wobble bass." },
                { ID::lfoAmp, "Tremolo", "Tremolo: how much the LFO pulses the volume." },
                { ID::voiceMode, "Mode", "Mode: Poly plays chords (8 notes). Mono plays one note at a time. Legato is Mono with smooth slides." },
                { ID::glide, "Glide", "Glide: slides the pitch from one note to the next. In Legato mode it only slides when notes overlap." },
                { ID::bendRange, "Bend", "Bend: how far the pitch bend moves the pitch, in semitones." },
                { ID::modWheelVib, "Mod Wheel", "Mod Wheel: how much vibrato the mod wheel (or joystick) adds." },
                { ID::arpOn, "Arp", "Arp: plays the notes you hold one after another, in time with the song." },
                { ID::arpMode, "Mode", "Mode: the order the arp plays your notes in." },
                { ID::arpRate, "Rate", "Rate: how fast the arp steps, as a note length. 1/16 is the classic speed." },
                { ID::arpOctaves, "Octaves", "Octaves: repeats the pattern 1, 2 or 3 octaves up. Makes small chords sound huge." },
                { ID::arpGate, "Gate", "Gate: how long each arp note lasts. Short is choppy and plucky, long is smooth." },
                { ID::arpSwing, "Swing", "Swing: delays every second step for a bouncy, shuffled groove." },
                { ID::arpHold, "Hold", "Hold: keeps the arp playing after you let go. Press a new chord to change it." },
                { ID::driveOn, "Drive", "Drive: tape-style saturation. Warms and thickens the whole sound." },
                { ID::driveAmount, "Amount", "Amount: how hard the saturation is pushed. Low is warm, high is crunchy." },
                { ID::driveTone, "Tone", "Tone: darker (left) or brighter (right) saturation." },
                { ID::chorusMode, "Chorus", "Chorus: the famous Juno chorus. I is gentle and wide, II is deeper and swirly, I + II is a fast shimmer." },
                { ID::phaserOn, "Phaser", "Phaser: a swooshing, jet-plane sweep. Very Tame Impala." },
                { ID::phaserRate, "Rate", "Rate: how fast the phaser sweeps." },
                { ID::phaserDepth, "Depth", "Depth: how wide the sweep goes." },
                { ID::phaserFeedback, "Feedback", "Feedback: makes the sweep sharper and more resonant." },
                { ID::phaserMix, "Mix", "Mix: how much of the phaser you hear. 50% gives the deepest notches." },
                { ID::tapeOn, "Tape", "Tape: makes the sound wobble and warble like an old cassette." },
                { ID::tapeWow, "Wow", "Wow: slow, seasick pitch drift." },
                { ID::tapeFlutter, "Flutter", "Flutter: fast, fine pitch wobble." },
                { ID::tapeAge, "Age", "Age: dulls the top end and adds a little grit, like a worn tape." },
                { ID::delayOn, "Delay", "Delay: echoes in time with the song." },
                { ID::delayTime, "Time", "Time: the gap between echoes, as a note length. 1/8. (dotted eighth) is a classic." },
                { ID::delayFeedback, "Feedback", "Feedback: how many echoes you hear. High values repeat for a long time." },
                { ID::delayTone, "Tone", "Tone: darker (left) or brighter (right) echoes." },
                { ID::delayMix, "Mix", "Mix: how loud the echoes are." },
                { ID::delayPingPong, "Ping-Pong", "Ping-Pong: bounces the echoes between left and right." },
                { ID::reverbOn, "Reverb", "Reverb: a lush plate reverb that puts the sound in a big space." },
                { ID::reverbSize, "Size", "Size: how long the reverb tail rings. High = a huge hall." },
                { ID::reverbTone, "Tone", "Tone: darker (left) or brighter (right) reverb." },
                { ID::reverbPreDelay, "Pre-Delay", "Pre-Delay: a short gap before the reverb starts, which keeps the notes clear." },
                { ID::reverbMix, "Mix", "Mix: how much reverb you hear." },
                { ID::pumpOn, "Pump", "Pump: ducks the volume on every beat, like sidechain compression to a kick." },
                { ID::pumpAmount, "Amount", "Amount: how deep the duck goes." },
                { ID::pumpRate, "Rate", "Rate: how often it pumps. 1/4 is every beat, like a four-to-the-floor kick." },
                { ID::macroTone, "Tone", "Tone: makes the sound darker (left) or brighter (right) by moving the filter." },
                { ID::macroMotion, "Motion", "Motion: adds movement: filter wobble, vibrato and pulse shimmer from the LFO." },
                { ID::macroSpace, "Space", "Space: adds delay and reverb, even if they're switched off on the FX page." },
                { ID::macroCharacter, "Character", "Character: adds tape warble, drive and vintage drift for an older, dirtier sound." },
                { ID::masterVolume, "Volume", "Volume: Dinyth's overall output level. A limiter stops it ever clipping." },
            };
            return list;
        }

        const Text* findText (const juce::String& id)
        {
            for (auto& t : texts())
                if (id == t.id)
                    return &t;
            return nullptr;
        }
    }

    juce::String helpFor (const juce::String& paramID)
    {
        if (auto* t = findText (paramID))
            return t->help;
        return {};
    }

    juce::String shortName (const juce::String& paramID)
    {
        if (auto* t = findText (paramID))
            return t->name;
        return paramID;
    }

    Layout createLayout()
    {
        Layout layout;

        // The names the DAW shows in its automation lists
        addChoice (layout, ID::oscOctave, "Osc Octave", octaveChoices, 2);
        layout.add (std::make_unique<Int> (juce::ParameterID { ID::oscTune, 1 }, "Osc Tune", -12, 12, 0,
            juce::AudioParameterIntAttributes().withStringFromValueFunction ([] (int v, int) {
                return (v > 0 ? "+" : "") + juce::String (v) + " st";
            })));
        addFloat (layout, ID::sawLevel, "Saw Level", 0.0f, 1.0f, 1.0f, Unit::percent);
        addFloat (layout, ID::pulseLevel, "Pulse Level", 0.0f, 1.0f, 0.0f, Unit::percent);
        addFloat (layout, ID::pulseWidth, "Pulse Width", 0.0f, 1.0f, 0.0f, Unit::duty);
        addFloat (layout, ID::pwmDepth, "PWM Depth", 0.0f, 1.0f, 0.0f, Unit::percent);
        addFloat (layout, ID::subLevel, "Sub Level", 0.0f, 1.0f, 0.0f, Unit::percent);
        addFloat (layout, ID::noiseLevel, "Noise Level", 0.0f, 1.0f, 0.0f, Unit::percent);

        addChoice (layout, ID::uniVoices, "Stack Voices", stackChoices, 0);
        addFloat (layout, ID::uniDetune, "Stack Detune", 0.0f, 1.0f, 0.3f, Unit::percent);
        addFloat (layout, ID::uniWidth, "Stack Spread", 0.0f, 1.0f, 0.7f, Unit::percent);
        addFloat (layout, ID::vintage, "Vintage", 0.0f, 1.0f, 0.25f, Unit::percent);

        addFloat (layout, ID::hpfCutoff, "HPF", 0.0f, 1.0f, 0.0f, Unit::hpf);
        addChoice (layout, ID::filterMode, "Filter Type", filterModeChoices, 0);
        addFloat (layout, ID::cutoff, "Cutoff", 20.0f, 20000.0f, 7000.0f, Unit::hertz, 1000.0f);
        addFloat (layout, ID::resonance, "Resonance", 0.0f, 1.0f, 0.1f, Unit::percent);
        addFloat (layout, ID::filterEnv, "Filter Env Amount", -1.0f, 1.0f, 0.25f, Unit::bipolar);
        addFloat (layout, ID::keyTrack, "Key Track", 0.0f, 1.0f, 0.5f, Unit::percent);
        addFloat (layout, ID::filterVel, "Filter Velocity", 0.0f, 1.0f, 0.2f, Unit::percent);
        addFloat (layout, ID::filterDrive, "Filter Drive", 0.0f, 1.0f, 0.2f, Unit::percent);

        addFloat (layout, ID::fAttack, "Filter Attack", 0.001f, 10.0f, 0.005f, Unit::seconds, 0.4f);
        addFloat (layout, ID::fDecay, "Filter Decay", 0.005f, 15.0f, 0.6f, Unit::seconds, 0.8f);
        addFloat (layout, ID::fSustain, "Filter Sustain", 0.0f, 1.0f, 0.4f, Unit::percent);
        addFloat (layout, ID::fRelease, "Filter Release", 0.005f, 15.0f, 0.4f, Unit::seconds, 0.8f);
        addFloat (layout, ID::aAttack, "Amp Attack", 0.001f, 10.0f, 0.003f, Unit::seconds, 0.4f);
        addFloat (layout, ID::aDecay, "Amp Decay", 0.005f, 15.0f, 0.5f, Unit::seconds, 0.8f);
        addFloat (layout, ID::aSustain, "Amp Sustain", 0.0f, 1.0f, 1.0f, Unit::percent);
        addFloat (layout, ID::aRelease, "Amp Release", 0.005f, 15.0f, 0.3f, Unit::seconds, 0.8f);
        addFloat (layout, ID::ampVel, "Amp Velocity", 0.0f, 1.0f, 0.5f, Unit::percent);
        addFloat (layout, ID::pEnvAmount, "Pitch Env Amount", -24.0f, 24.0f, 0.0f, Unit::semitones);
        addFloat (layout, ID::pEnvDecay, "Pitch Env Decay", 0.005f, 2.0f, 0.15f, Unit::seconds, 0.15f);

        addChoice (layout, ID::lfoShape, "LFO Shape", lfoShapeChoices, 0);
        addBool (layout, ID::lfoSync, "LFO Sync", false);
        addFloat (layout, ID::lfoRate, "LFO Rate", 0.05f, 30.0f, 4.0f, Unit::hertz, 3.0f);
        addChoice (layout, ID::lfoDivision, "LFO Rate (Sync)", lfoDivisionChoices, 8);
        addFloat (layout, ID::lfoDelay, "LFO Delay", 0.0f, 5.0f, 0.0f, Unit::seconds, 1.0f);
        addBool (layout, ID::lfoRetrig, "LFO Retrigger", false);
        addFloat (layout, ID::lfoPitch, "LFO Vibrato", 0.0f, 1.0f, 0.0f, Unit::percent);
        addFloat (layout, ID::lfoFilter, "LFO Filter", 0.0f, 1.0f, 0.0f, Unit::percent);
        addFloat (layout, ID::lfoAmp, "LFO Tremolo", 0.0f, 1.0f, 0.0f, Unit::percent);

        addChoice (layout, ID::voiceMode, "Voice Mode", voiceModeChoices, 0);
        addFloat (layout, ID::glide, "Glide", 0.0f, 1.0f, 0.0f, Unit::glide);
        addChoice (layout, ID::bendRange, "Bend Range", bendRangeChoices, 1);
        addFloat (layout, ID::modWheelVib, "Mod Wheel Vibrato", 0.0f, 1.0f, 0.5f, Unit::percent);

        addBool (layout, ID::arpOn, "Arp On", false);
        addChoice (layout, ID::arpMode, "Arp Mode", arpModeChoices, 0);
        addChoice (layout, ID::arpRate, "Arp Rate", arpRateChoices, 3);
        addChoice (layout, ID::arpOctaves, "Arp Octaves", arpOctaveChoices, 0);
        addFloat (layout, ID::arpGate, "Arp Gate", 0.05f, 1.0f, 0.6f, Unit::percent);
        addFloat (layout, ID::arpSwing, "Arp Swing", 0.0f, 1.0f, 0.0f, Unit::percent);
        addBool (layout, ID::arpHold, "Arp Hold", false);

        addBool (layout, ID::driveOn, "Drive On", false);
        addFloat (layout, ID::driveAmount, "Drive Amount", 0.0f, 1.0f, 0.3f, Unit::percent);
        addFloat (layout, ID::driveTone, "Drive Tone", 0.0f, 1.0f, 0.5f, Unit::percent);
        addChoice (layout, ID::chorusMode, "Chorus", chorusChoices, 0);
        addBool (layout, ID::phaserOn, "Phaser On", false);
        addFloat (layout, ID::phaserRate, "Phaser Rate", 0.03f, 5.0f, 0.3f, Unit::hertz, 0.5f);
        addFloat (layout, ID::phaserDepth, "Phaser Depth", 0.0f, 1.0f, 0.7f, Unit::percent);
        addFloat (layout, ID::phaserFeedback, "Phaser Feedback", 0.0f, 0.95f, 0.4f, Unit::percent);
        addFloat (layout, ID::phaserMix, "Phaser Mix", 0.0f, 1.0f, 0.5f, Unit::percent);
        addBool (layout, ID::tapeOn, "Tape On", false);
        addFloat (layout, ID::tapeWow, "Tape Wow", 0.0f, 1.0f, 0.3f, Unit::percent);
        addFloat (layout, ID::tapeFlutter, "Tape Flutter", 0.0f, 1.0f, 0.2f, Unit::percent);
        addFloat (layout, ID::tapeAge, "Tape Age", 0.0f, 1.0f, 0.3f, Unit::percent);
        addBool (layout, ID::delayOn, "Delay On", false);
        addChoice (layout, ID::delayTime, "Delay Time", delayTimeChoices, 3);
        addFloat (layout, ID::delayFeedback, "Delay Feedback", 0.0f, 0.95f, 0.35f, Unit::percent);
        addFloat (layout, ID::delayTone, "Delay Tone", 0.0f, 1.0f, 0.5f, Unit::percent);
        addFloat (layout, ID::delayMix, "Delay Mix", 0.0f, 1.0f, 0.25f, Unit::percent);
        addBool (layout, ID::delayPingPong, "Delay Ping-Pong", true);
        addBool (layout, ID::reverbOn, "Reverb On", false);
        addFloat (layout, ID::reverbSize, "Reverb Size", 0.0f, 1.0f, 0.6f, Unit::percent);
        addFloat (layout, ID::reverbTone, "Reverb Tone", 0.0f, 1.0f, 0.5f, Unit::percent);
        addFloat (layout, ID::reverbPreDelay, "Reverb Pre-Delay", 0.0f, 200.0f, 20.0f, Unit::milliseconds);
        addFloat (layout, ID::reverbMix, "Reverb Mix", 0.0f, 1.0f, 0.3f, Unit::percent);
        addBool (layout, ID::pumpOn, "Pump On", false);
        addFloat (layout, ID::pumpAmount, "Pump Amount", 0.0f, 1.0f, 0.5f, Unit::percent);
        addChoice (layout, ID::pumpRate, "Pump Rate", pumpRateChoices, 1);

        addFloat (layout, ID::macroTone, "Macro Tone", -1.0f, 1.0f, 0.0f, Unit::bipolar);
        addFloat (layout, ID::macroMotion, "Macro Motion", 0.0f, 1.0f, 0.0f, Unit::percent);
        addFloat (layout, ID::macroSpace, "Macro Space", 0.0f, 1.0f, 0.0f, Unit::percent);
        addFloat (layout, ID::macroCharacter, "Macro Character", 0.0f, 1.0f, 0.0f, Unit::percent);
        addFloat (layout, ID::masterVolume, "Volume", -30.0f, 12.0f, 0.0f, Unit::decibels);

        return layout;
    }
}

juce::String Params::withUnit (const juce::String& typed, const juce::String& shown)
{
    if (typed.containsAnyOf ("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ%"))
        return typed;
    const auto v = typed.getDoubleValue();
    if (shown.endsWithIgnoreCase ("ms"))
        return typed + " ms";
    if (shown.endsWithIgnoreCase (" s"))
        return typed + (v > 20.0 ? " ms" : " s");
    if (shown.endsWithIgnoreCase ("kHz"))
        return typed + (v > 20.0 ? " Hz" : " kHz");
    return typed;
}
