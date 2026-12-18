#include "helpers/render_helpers.h"
#include <catch2/catch_test_macros.hpp>
#include <cstdio>
#include <juce_dsp/juce_dsp.h>

// The things that separate a good synth from a toy: in tune, no clicks, no stuck notes, sounds
// the same at any sample rate or buffer size, no aliasing, and light on the CPU.

namespace
{
    struct Take
    {
        std::vector<float> l, r;
        double rate = 48000.0;

        int at (double seconds) const { return juce::jlimit (0, (int) l.size() - 1, (int) (seconds * rate)); }
    };

    using Messages = std::vector<std::pair<double, juce::MidiMessage>>;

    Take renderAt (PluginProcessor& plugin, double rate, int blockSize, double seconds, const std::vector<render::Note>& notes,
                   const Messages& extra = {}, const std::function<void (double time)>& beforeBlock = {},
                   const std::function<int (long long)>& sizeAt = {})
    {
        plugin.setPlayHead (nullptr);
        plugin.setPlayConfigDetails (0, 2, rate, sizeAt ? 2048 : blockSize);
        plugin.prepareToPlay (rate, sizeAt ? 2048 : blockSize);
        Take take;
        take.rate = rate;
        const auto total = (long long) (seconds * rate);
        take.l.resize ((size_t) total);
        take.r.resize ((size_t) total);
        juce::AudioBuffer<float> buffer (2, 2048);
        juce::MidiBuffer midi;

        for (long long start = 0; start < total;)
        {
            const auto length = (int) std::min<long long> (sizeAt ? sizeAt (start) : blockSize, total - start);
            if (beforeBlock)
                beforeBlock ((double) start / rate);
            midi.clear();
            auto inBlock = [&] (double t) {
                const auto s = (long long) (t * rate);
                return s >= start && s < start + length ? (int) (s - start) : -1;
            };
            for (auto& n : notes)
            {
                if (auto s = inBlock (n.start); s >= 0)
                    midi.addEvent (juce::MidiMessage::noteOn (1, n.note, n.velocity), s);
                if (auto s = inBlock (n.start + n.length); s >= 0)
                    midi.addEvent (juce::MidiMessage::noteOff (1, n.note), s);
            }
            for (auto& [t, m] : extra)
                if (auto s = inBlock (t); s >= 0)
                    midi.addEvent (m, s);

            buffer.setSize (2, length, false, false, true);
            buffer.clear();
            plugin.processBlock (buffer, midi);
            std::copy (buffer.getReadPointer (0), buffer.getReadPointer (0) + length, take.l.begin() + start);
            std::copy (buffer.getReadPointer (1), buffer.getReadPointer (1) + length, take.r.begin() + start);
            start += length;
        }
        return take;
    }

    void set (PluginProcessor& plugin, const std::vector<std::pair<const char*, float>>& values)
    {
        for (auto& [id, v] : values)
            render::setParam (plugin, id, v);
    }

    // A plain, steady tone with nothing moving: a saw through a low filter, so it's nearly a sine
    // and any click stands out
    void cleanTone (PluginProcessor& plugin, float cutoff = 300.0f)
    {
        set (plugin, { { Params::ID::sawLevel, 1.0f }, { Params::ID::pulseLevel, 0.0f }, { Params::ID::subLevel, 0.0f },
                       { Params::ID::noiseLevel, 0.0f }, { Params::ID::cutoff, cutoff }, { Params::ID::resonance, 0.0f },
                       { Params::ID::filterEnv, 0.0f }, { Params::ID::keyTrack, 0.0f }, { Params::ID::filterVel, 0.0f },
                       { Params::ID::filterDrive, 0.0f }, { Params::ID::vintage, 0.0f }, { Params::ID::chorusMode, 0.0f },
                       { Params::ID::aAttack, 0.005f }, { Params::ID::aSustain, 1.0f }, { Params::ID::aRelease, 0.05f },
                       { Params::ID::ampVel, 0.0f }, { Params::ID::uniVoices, 0.0f } });
    }

    double rmsDb (const Take& t, double from, double to)
    {
        double sum = 0.0;
        const auto a = t.at (from), b = t.at (to);
        for (int i = a; i < b; ++i)
            sum += (double) t.l[(size_t) i] * t.l[(size_t) i] + (double) t.r[(size_t) i] * t.r[(size_t) i];
        return 10.0 * std::log10 (sum / std::max (1, 2 * (b - a)) + 1.0e-30);
    }

    // The steepest step from one sample to the next in a stretch of time. A click is a sudden
    // step far steeper than the sound itself ever makes.
    double steepest (const Take& t, double from, double to)
    {
        double most = 0.0;
        for (int i = std::max (1, t.at (from)); i < t.at (to); ++i)
            most = std::max ({ most, (double) std::abs (t.l[(size_t) i] - t.l[(size_t) i - 1]),
                               (double) std::abs (t.r[(size_t) i] - t.r[(size_t) i - 1]) });
        return most;
    }

    // How much steeper the moment of a change is than the steady sound either side of it.
    // About 1 is smooth; a click shows up as 5, 10, 50...
    double clickScore (const Take& t, double when, bool silentBefore = false, bool silentAfter = false)
    {
        const auto before = silentBefore ? 0.0 : steepest (t, when - 0.25, when - 0.02);
        const auto after = silentAfter ? 0.0 : steepest (t, when + 0.25, when + 0.45);
        const auto around = steepest (t, when - 0.02, when + 0.25);
        return around / std::max ({ before, after, 1.0e-9 });
    }

    // Frequency of a near-sine from its rising zero crossings
    double measureHz (const Take& t, double from, double to)
    {
        double mean = 0.0;
        const auto a = t.at (from), b = t.at (to);
        for (int i = a; i < b; ++i)
            mean += t.l[(size_t) i];
        mean /= (b - a);
        double first = -1.0, last = -1.0;
        int crossings = 0;
        for (int i = a + 1; i < b; ++i)
        {
            const auto x0 = t.l[(size_t) i - 1] - mean, x1 = t.l[(size_t) i] - mean;
            if (x0 < 0.0 && x1 >= 0.0)
            {
                const auto when = (i - 1) + x0 / (x0 - x1);
                if (first < 0.0)
                    first = when;
                last = when;
                ++crossings;
            }
        }
        return crossings > 1 ? (crossings - 1) * t.rate / (last - first) : 0.0;
    }

    // Average power spectrum (FFT frames of 2^order samples)
    std::vector<double> spectrum (const Take& t, double from, double to, int order = 12)
    {
        juce::dsp::FFT fft (order);
        const auto size = 1 << order;
        std::vector<float> frame ((size_t) size * 2);
        std::vector<double> power ((size_t) size / 2, 0.0);
        juce::dsp::WindowingFunction<float> window ((size_t) size, juce::dsp::WindowingFunction<float>::blackman, false);
        for (auto start = t.at (from); start + size <= t.at (to); start += size / 2)
        {
            for (int i = 0; i < size; ++i)
                frame[(size_t) i] = 0.5f * (t.l[(size_t) (start + i)] + t.r[(size_t) (start + i)]);
            std::fill (frame.begin() + size, frame.end(), 0.0f);
            window.multiplyWithWindowingTable (frame.data(), (size_t) size);
            fft.performFrequencyOnlyForwardTransform (frame.data());
            for (int k = 0; k < size / 2; ++k)
                power[(size_t) k] += (double) frame[(size_t) k] * frame[(size_t) k];
        }
        return power;
    }

    // Where the middle of the sound's energy is, in Hz (higher = brighter). One FFT over the
    // whole stretch, so it's measured the same way at every sample rate.
    double centroidHz (const Take& t, double from, double to)
    {
        constexpr int order = 19;
        const auto size = 1 << order;
        juce::dsp::FFT fft (order);
        std::vector<float> frame ((size_t) size * 2, 0.0f);
        for (int i = t.at (from), k = 0; i < t.at (to) && k < size; ++i, ++k)
            frame[(size_t) k] = 0.5f * (t.l[(size_t) i] + t.r[(size_t) i]);
        fft.performFrequencyOnlyForwardTransform (frame.data());
        const auto binHz = t.rate / size;
        double sum = 0.0, weighted = 0.0;
        for (int k = 1; k < size / 2 && k * binHz < 16000.0; ++k)
        {
            const auto power = (double) frame[(size_t) k] * frame[(size_t) k];
            sum += power;
            weighted += power * k * binHz;
        }
        return sum > 0.0 ? weighted / sum : 0.0;
    }

    int presetIndex (const juce::String& name)
    {
        for (int i = 0; i < (int) factoryPresets().size(); ++i)
            if (factoryPresets()[(size_t) i].name == name)
                return i;
        return -1;
    }
}

TEST_CASE ("In tune: every octave at every sample rate", "[quality]")
{
    double worstCents = 0.0;
    juce::String where;
    for (auto rate : { 44100.0, 48000.0, 96000.0 })
        for (auto note : { 33, 45, 57, 69, 81, 93 })
        {
            const auto expected = 440.0 * std::pow (2.0, (note - 69) / 12.0);
            PluginProcessor plugin;
            cleanTone (plugin, (float) expected);
            auto take = renderAt (plugin, rate, 512, 1.6, { { 0.0, 1.6, note } });
            const auto hz = measureHz (take, 0.3, 1.5);
            const auto cents = 1200.0 * std::log2 (hz / expected);
            if (std::abs (cents) > worstCents)
            {
                worstCents = std::abs (cents);
                where = juce::String (rate) + " Hz, note " + juce::String (note);
            }
        }
    std::printf ("[quality] tuning: worst %.3f cents out (%s)\n", worstCents, where.toRawUTF8());
    INFO (where);
    CHECK (worstCents < 0.5);

    // With Vintage at its default the pitch drifts a little on purpose, like an old synth
    PluginProcessor plugin;
    cleanTone (plugin, 440.0f);
    render::setParam (plugin, Params::ID::vintage, 0.25f);
    auto take = renderAt (plugin, 48000.0, 512, 6.0, { { 0.0, 6.0, 69 } });
    double lowest = 1.0e9, highest = 0.0;
    for (double t = 0.5; t < 5.5; t += 0.5)
    {
        const auto cents = 1200.0 * std::log2 (measureHz (take, t, t + 0.5) / 440.0);
        lowest = std::min (lowest, cents);
        highest = std::max (highest, cents);
    }
    std::printf ("[quality] Vintage 25%%: pitch drifts between %+.2f and %+.2f cents\n", lowest, highest);
    CHECK (std::max (std::abs (lowest), std::abs (highest)) < 10.0);
}

TEST_CASE ("No clicks when notes start, stop or get stolen", "[quality]")
{
    struct Case
    {
        const char* name;
        std::function<void (PluginProcessor&)> setup;
        std::vector<render::Note> notes;
        double when;
        bool silentBefore = false, silentAfter = false;
    };
    std::vector<render::Note> eight;
    const int steps[8] = { 0, 2, 3, 5, 7, 8, 10, 12 };
    for (int i = 0; i < 8; ++i)
        eight.push_back ({ 0.05 * i, 3.0, 45 + steps[i] });
    auto nine = eight;
    nine.push_back ({ 1.5, 1.0, 59 });

    const std::vector<Case> cases {
        { "Note starts (fastest attack)", [] (PluginProcessor& p) { render::setParam (p, Params::ID::aAttack, 0.001f); }, { { 1.0, 1.5, 45 } }, 1.0, true, false },
        { "Note starts (default attack)", [] (PluginProcessor&) {}, { { 1.0, 1.5, 45 } }, 1.0, true, false },
        { "Note ends (fastest release)", [] (PluginProcessor& p) { render::setParam (p, Params::ID::aRelease, 0.005f); }, { { 0.0, 1.0, 45 } }, 1.0, false, true },
        { "Note ends (default release)", [] (PluginProcessor&) {}, { { 0.0, 1.0, 45 } }, 1.0, false, true },
        { "A 9th note steals a voice", [] (PluginProcessor&) {}, nine, 1.5 },
        { "Same note played again", [] (PluginProcessor&) {}, { { 0.0, 1.0, 45 }, { 1.0, 1.5, 45 } }, 1.0 },
        { "Mono: next note retriggers", [] (PluginProcessor& p) { render::setParam (p, Params::ID::voiceMode, 1.0f); }, { { 0.0, 1.1, 45 }, { 1.0, 1.5, 52 } }, 1.0 },
        { "Legato: slide to the next note", [] (PluginProcessor& p) { render::setParam (p, Params::ID::voiceMode, 2.0f); }, { { 0.0, 1.1, 45 }, { 1.0, 1.5, 52 } }, 1.0 },
    };

    for (auto& c : cases)
    {
        PluginProcessor plugin;
        cleanTone (plugin);
        c.setup (plugin);
        auto take = renderAt (plugin, 48000.0, 512, 3.0, c.notes);
        const auto score = clickScore (take, c.when, c.silentBefore, c.silentAfter);
        std::printf ("[quality] click score %-34s %.2f\n", c.name, score);
        INFO (c.name);
        CHECK (score < 3.0);
    }
}

TEST_CASE ("No clicks when a knob or switch moves while a note plays", "[quality]")
{
    struct Change
    {
        const char* name;
        std::vector<std::pair<const char*, float>> from, to;
        float cutoff = 300.0f;
    };
    using namespace Params::ID;
    const std::vector<Change> changes {
        { "Cutoff 300 Hz to 1.5 kHz", { { cutoff, 300.0f } }, { { cutoff, 1500.0f } }, 300.0f },
        { "Resonance 0 to full", { { resonance, 0.0f } }, { { resonance, 1.0f } }, 600.0f },
        { "Volume -30 to +12 dB", { { masterVolume, -30.0f } }, { { masterVolume, 12.0f } } },
        { "Octave up", { { oscOctave, 2.0f } }, { { oscOctave, 3.0f } } },
        { "Tune +7", { { oscTune, 0.0f } }, { { oscTune, 7.0f } } },
        { "Saw to pulse", { { sawLevel, 1.0f }, { pulseLevel, 0.0f } }, { { sawLevel, 0.0f }, { pulseLevel, 1.0f } } },
        { "Sub on", { { subLevel, 0.0f } }, { { subLevel, 1.0f } } },
        { "Noise on", { { noiseLevel, 0.0f } }, { { noiseLevel, 0.5f } }, 2000.0f },
        { "Stack 1 to 4", { { uniVoices, 0.0f } }, { { uniVoices, 3.0f } } },
        { "Stack 4 to 1", { { uniVoices, 3.0f } }, { { uniVoices, 0.0f } } },
        { "Stack 2 to 3", { { uniVoices, 1.0f } }, { { uniVoices, 2.0f } } },
        { "Stack spread", { { uniVoices, 3.0f }, { uniWidth, 0.0f } }, { { uniWidth, 1.0f } } },
        { "Stack detune", { { uniVoices, 3.0f }, { uniDetune, 0.1f } }, { { uniDetune, 0.9f } } },
        { "Velocity amount", { { ampVel, 0.0f } }, { { ampVel, 1.0f } } },
        { "Key tracking", { { keyTrack, 0.0f } }, { { keyTrack, 1.0f } } },
        { "Filter velocity", { { filterVel, 0.0f } }, { { filterVel, 1.0f } } },
        { "Filter 24 dB to 12 dB", { { filterMode, 0.0f } }, { { filterMode, 1.0f } } },
        { "Filter low to band", { { filterMode, 1.0f } }, { { filterMode, 2.0f } } },
        { "Filter band to high", { { filterMode, 2.0f } }, { { filterMode, 3.0f } }, 1000.0f },
        { "Filter high to 24 dB", { { filterMode, 3.0f } }, { { filterMode, 0.0f } }, 1000.0f },
        { "Filter 12 dB to 24 dB", { { filterMode, 1.0f } }, { { filterMode, 0.0f } } },
        { "High-pass up", { { hpfCutoff, 0.0f } }, { { hpfCutoff, 0.5f } } },
        { "Drive on", { { driveOn, 0.0f } }, { { driveOn, 1.0f } } },
        { "Chorus off to I", { { chorusMode, 0.0f } }, { { chorusMode, 1.0f } } },
        { "Chorus I to II", { { chorusMode, 1.0f } }, { { chorusMode, 2.0f } } },
        { "Chorus II to I+II", { { chorusMode, 2.0f } }, { { chorusMode, 3.0f } } },
        { "Chorus I+II to off", { { chorusMode, 3.0f } }, { { chorusMode, 0.0f } } },
        { "Phaser on", { { phaserOn, 0.0f } }, { { phaserOn, 1.0f } } },
        { "Tape on", { { tapeOn, 0.0f } }, { { tapeOn, 1.0f } } },
        { "Tape off", { { tapeOn, 1.0f } }, { { tapeOn, 0.0f } } },
        { "Delay on", { { delayOn, 0.0f } }, { { delayOn, 1.0f } } },
        { "Delay time change", { { delayOn, 1.0f }, { delayTime, 3.0f } }, { { delayTime, 5.0f } } },
        { "Reverb on", { { reverbOn, 0.0f } }, { { reverbOn, 1.0f } } },
        { "Reverb off", { { reverbOn, 1.0f } }, { { reverbOn, 0.0f } } },
        { "Tone macro full", { { macroTone, 0.0f } }, { { macroTone, 1.0f } } },
        { "Character macro full", { { macroCharacter, 0.0f } }, { { macroCharacter, 1.0f } } },
        { "Space macro full", { { macroSpace, 0.0f } }, { { macroSpace, 1.0f } } },
        { "Glide on", { { glide, 0.0f } }, { { glide, 0.5f } } },
        { "LFO to volume", { { lfoAmp, 0.0f }, { lfoShape, 1.0f } }, { { lfoAmp, 0.5f } } },
    };

    for (auto& c : changes)
    {
        PluginProcessor plugin;
        cleanTone (plugin, c.cutoff);
        set (plugin, c.from);
        bool done = false;
        auto take = renderAt (plugin, 48000.0, 512, 2.6, { { 0.0, 2.6, 45 } }, {}, [&] (double t) {
            if (! done && t >= 1.0)
            {
                set (plugin, c.to);
                done = true;
            }
        });
        const auto when = std::ceil (1.0 * 48000.0 / 512.0) * 512.0 / 48000.0;
        const auto score = clickScore (take, when);
        std::printf ("[quality] click score %-34s %.2f\n", c.name, score);
        if (juce::SystemStats::getEnvironmentVariable ("DINYTH_CLICK_DEBUG", {}) == c.name)
        {
            int at = 0;
            double most = 0.0;
            for (int i = take.at (when - 0.02); i < take.at (when + 0.25); ++i)
                for (auto* ch : { &take.l, &take.r })
                    if (std::abs ((*ch)[(size_t) i] - (*ch)[(size_t) i - 1]) > most)
                    {
                        most = std::abs ((*ch)[(size_t) i] - (*ch)[(size_t) i - 1]);
                        at = i;
                    }
            std::printf ("    steepest at %.4f s (%d samples after the change)\n", at / 48000.0, at - take.at (when));
            for (int i = at - 6; i <= at + 6; ++i)
                std::printf ("    %d: %+.5f %+.5f\n", i - at, take.l[(size_t) i], take.r[(size_t) i]);
        }
        INFO (c.name);
        CHECK (score < 3.0);
    }
}

TEST_CASE ("No stuck notes", "[quality]")
{
    struct Case
    {
        const char* name;
        std::vector<std::pair<const char*, float>> settings;
        std::vector<render::Note> notes;
        Messages extra;
    };
    const auto cc = [] (int number, int value) { return juce::MidiMessage::controllerEvent (1, number, value); };
    using namespace Params::ID;
    const std::vector<Case> cases {
        { "All notes off (what a DAW sends on stop)", {}, { { 0.0, 9.0, 48 }, { 0.0, 9.0, 55 } }, { { 1.0, cc (123, 0) } } },
        { "All sound off", {}, { { 0.0, 9.0, 48 } }, { { 1.0, cc (120, 0) } } },
        { "Sustain pedal, then let go", {}, { { 0.0, 0.5, 48 }, { 0.2, 0.5, 52 } }, { { 0.1, cc (64, 127) }, { 1.5, cc (64, 0) } } },
        { "Sustain pedal, then all notes off", {}, { { 0.0, 0.5, 48 } }, { { 0.1, cc (64, 127) }, { 1.5, cc (123, 0) } } },
        { "Same note on twice, then off twice", {}, { { 0.0, 1.0, 48 }, { 0.3, 0.9, 48 } }, {} },
        { "Note on with velocity 0 ends a note", {}, { { 0.0, 9.0, 48 } }, { { 1.0, juce::MidiMessage::noteOn (1, 48, (juce::uint8) 0) } } },
        { "Notes on other MIDI channels", {}, {}, { { 0.0, juce::MidiMessage::noteOn (5, 48, 0.8f) }, { 1.0, juce::MidiMessage::noteOff (5, 48) },
                                                    { 0.0, juce::MidiMessage::noteOn (16, 55, 0.8f) }, { 1.0, juce::MidiMessage::noteOff (16, 55) } } },
        { "Arp, then all notes off", { { arpOn, 1.0f } }, { { 0.0, 9.0, 48 }, { 0.0, 9.0, 52 } }, { { 1.0, cc (123, 0) } } },
        { "Arp with Hold, then all notes off", { { arpOn, 1.0f }, { arpHold, 1.0f } }, { { 0.0, 0.5, 48 }, { 0.0, 0.5, 52 } }, { { 1.0, cc (123, 0) } } },
        { "Mono, overlapping notes", { { voiceMode, 1.0f } }, { { 0.0, 1.0, 48 }, { 0.5, 1.0, 52 }, { 0.7, 0.2, 55 } }, {} },
        { "Legato, overlapping notes", { { voiceMode, 2.0f } }, { { 0.0, 1.0, 48 }, { 0.5, 1.0, 52 }, { 0.7, 0.2, 55 } }, {} },
        { "Switching Poly to Mono while holding", {}, { { 0.0, 1.0, 48 }, { 0.0, 1.0, 52 } }, {} },
    };

    for (auto& c : cases)
    {
        PluginProcessor plugin;
        set (plugin, c.settings);
        const bool switchMode = juce::String (c.name).startsWith ("Switching");
        auto take = renderAt (plugin, 48000.0, 512, 4.0, c.notes, c.extra, [&] (double t) {
            if (switchMode && t >= 0.5 && t < 0.52)
                render::setParam (plugin, voiceMode, 1.0f);
        });
        const auto heardAtStart = rmsDb (take, 0.05, 0.4);
        const auto tail = rmsDb (take, 3.5, 4.0);
        std::printf ("[quality] stuck notes: %-42s level at the end %6.1f dB, voices %d\n", c.name, tail, plugin.getActiveVoices());
        INFO (c.name);
        CHECK (heardAtStart > -50.0);
        CHECK (tail < -100.0);
        CHECK (plugin.getActiveVoices() == 0);
    }
}

TEST_CASE ("Sounds the same at every sample rate", "[quality][presets]")
{
    double worstLoud = 0.0, worstBright = 0.0;
    juce::String loudWhere, brightWhere;
    for (int i = 0; i < (int) factoryPresets().size(); ++i)
    {
        const auto& name = factoryPresets()[(size_t) i].name;
        double loud48 = 0.0, bright48 = 0.0;
        for (auto rate : { 48000.0, 44100.0, 96000.0 })
        {
            PluginProcessor plugin;
            plugin.presets.loadFactory (i);
            auto take = renderAt (plugin, rate, 512, 4.0, render::phrase());
            const auto loud = rmsDb (take, 0.0, 4.0);
            const auto bright = centroidHz (take, 0.0, 4.0);
            if (juce::approximatelyEqual (rate, 48000.0))
            {
                loud48 = loud;
                bright48 = bright;
                continue;
            }
            const auto loudDiff = std::abs (loud - loud48);
            const auto brightDiff = std::abs (bright / bright48 - 1.0) * 100.0;
            const auto where = name + " at " + juce::String (rate);
            if (juce::SystemStats::getEnvironmentVariable ("DINYTH_VERBOSE", {}).isNotEmpty())
                std::printf ("    %-22s %6.0f Hz: loudness %+.2f dB, brightness %+.1f%%\n", name.toRawUTF8(), rate, loud - loud48, (bright / bright48 - 1.0) * 100.0);
            if (loudDiff > worstLoud)
            {
                worstLoud = loudDiff;
                loudWhere = where;
            }
            if (brightDiff > worstBright)
            {
                worstBright = brightDiff;
                brightWhere = where;
            }
        }
    }
    std::printf ("[quality] sample rates vs 48 kHz: loudness within %.2f dB (%s), brightness within %.1f%% (%s)\n",
                 worstLoud, loudWhere.toRawUTF8(), worstBright, brightWhere.toRawUTF8());
    CHECK (worstLoud < 0.5);
    CHECK (worstBright < 5.0);
}

TEST_CASE ("Sounds the same at every buffer size", "[quality][presets]")
{
    // Waveform can use any buffer size, and changes it between blocks. The sound shouldn't change.
    double worst = -200.0;
    juce::String where;
    juce::Random random (42);
    for (int i = 0; i < (int) factoryPresets().size(); ++i)
    {
        PluginProcessor reference;
        reference.presets.loadFactory (i);
        auto a = renderAt (reference, 48000.0, 512, 3.5, render::phrase());
        const auto level = rmsDb (a, 0.0, 3.5);

        for (int variant = 0; variant < 2; ++variant)
        {
            PluginProcessor other;
            other.presets.loadFactory (i);
            auto b = variant == 0 ? renderAt (other, 48000.0, 64, 3.5, render::phrase())
                                  : renderAt (other, 48000.0, 512, 3.5, render::phrase(), {}, {}, [&] (long long) { return 1 + random.nextInt (2048); });
            Take diff = a;
            for (size_t k = 0; k < diff.l.size(); ++k)
            {
                diff.l[k] -= b.l[k];
                diff.r[k] -= b.r[k];
            }
            const auto nullDb = rmsDb (diff, 0.0, 3.5) - level;
            if (juce::SystemStats::getEnvironmentVariable ("DINYTH_VERBOSE", {}).isNotEmpty())
                std::printf ("    %-22s %s: %.1f dB\n", factoryPresets()[(size_t) i].name.toRawUTF8(), variant == 0 ? "64" : "random", nullDb);
            if (nullDb > worst)
            {
                worst = nullDb;
                where = factoryPresets()[(size_t) i].name + (variant == 0 ? " (64 samples)" : " (random sizes)");
            }
        }
    }
    std::printf ("[quality] buffer sizes: the biggest difference from 512 is %.1f dB below the sound (%s)\n", worst, where.toRawUTF8());
    CHECK (worst < -50.0); // 0.3%: far below anything you could hear
}

TEST_CASE ("High notes stay clean at 44.1 kHz too", "[quality]")
{
    for (auto rate : { 44100.0, 48000.0 })
        for (auto pulse : { false, true })
        {
            PluginProcessor plugin;
            set (plugin, { { Params::ID::cutoff, 20000.0f }, { Params::ID::vintage, 0.0f }, { Params::ID::filterEnv, 0.0f },
                           { Params::ID::resonance, 0.0f }, { Params::ID::subLevel, 0.0f }, { Params::ID::chorusMode, 0.0f } });
            if (pulse)
                set (plugin, { { Params::ID::sawLevel, 0.0f }, { Params::ID::pulseLevel, 1.0f }, { Params::ID::pulseWidth, 0.6f } });
            auto take = renderAt (plugin, rate, 512, 2.0, { { 0.0, 2.0, 96 } });
            const auto power = spectrum (take, 0.2, 1.9, 15);
            const auto binHz = rate / 32768.0;
            // Find the real pitch, then count everything that isn't a harmonic of it
            auto f0 = 2093.0;
            size_t best = 0;
            for (auto k = (size_t) (f0 * 0.97 / binHz); k < (size_t) (f0 * 1.03 / binHz); ++k)
                if (power[k] > power[best])
                    best = k;
            f0 = best * binHz;
            double total = 0.0, inharmonic = 0.0;
            for (size_t k = 1; k < power.size() && k * binHz < 16000.0; ++k)
            {
                const auto f = k * binHz;
                const auto nearest = std::round (f / f0) * f0;
                total += power[k];
                if (std::abs (f - nearest) > 40.0)
                    inharmonic += power[k];
            }
            const auto db = 10.0 * std::log10 (inharmonic / total);
            std::printf ("[quality] aliasing, C7 %s at %.1f kHz: %.1f dB\n", pulse ? "pulse" : "saw", rate / 1000.0, db);
            CHECK (db < -40.0);
        }
}

TEST_CASE ("Light on the CPU, and no slow-down as sounds fade to silence", "[quality][cpu]")
{
    auto timeIt = [] (const std::function<void()>& f) {
        const auto start = juce::Time::getMillisecondCounterHiRes();
        f();
        return (juce::Time::getMillisecondCounterHiRes() - start) / 1000.0;
    };

    // The heaviest patch: 8 notes, Stack of 4, every effect on
    for (auto rate : { 44100.0, 48000.0, 96000.0 })
    {
        PluginProcessor plugin;
        plugin.presets.loadFactory (presetIndex ("Supersaw"));
        set (plugin, { { Params::ID::reverbOn, 1.0f }, { Params::ID::delayOn, 1.0f }, { Params::ID::phaserOn, 1.0f },
                       { Params::ID::tapeOn, 1.0f }, { Params::ID::chorusMode, 2.0f }, { Params::ID::driveOn, 1.0f } });
        std::vector<render::Note> chord;
        for (int i = 0; i < 8; ++i)
            chord.push_back ({ 0.0, 5.0, 48 + i * 3 });
        const auto seconds = timeIt ([&] { renderAt (plugin, rate, 512, 5.0, chord); });
        std::printf ("[quality] CPU, heaviest patch at %.1f kHz: %.1f%% of one core here\n", rate / 1000.0, seconds / 5.0 * 100.0);
        CHECK (seconds < 5.0);
    }

    // A long reverb and delay tail fading away: tiny numbers mustn't slow it down
    {
        PluginProcessor plugin;
        set (plugin, { { Params::ID::reverbOn, 1.0f }, { Params::ID::reverbSize, 1.0f }, { Params::ID::reverbMix, 0.6f },
                       { Params::ID::delayOn, 1.0f }, { Params::ID::delayFeedback, 0.9f }, { Params::ID::chorusMode, 1.0f } });
        std::vector<double> perSecond;
        double t0 = juce::Time::getMillisecondCounterHiRes(), lastT = 0.0;
        auto take = renderAt (plugin, 48000.0, 512, 40.0, { { 0.0, 0.5, 60 }, { 0.0, 0.5, 64 } }, {}, [&] (double t) {
            if (t >= lastT + 1.0)
            {
                const auto now = juce::Time::getMillisecondCounterHiRes();
                perSecond.push_back ((now - t0) / 1000.0);
                t0 = now;
                lastT += 1.0;
            }
        });
        const auto early = (perSecond[2] + perSecond[3] + perSecond[4]) / 3.0;
        double late = 0.0;
        for (size_t k = perSecond.size() - 5; k < perSecond.size(); ++k)
            late = std::max (late, perSecond[k]);
        std::printf ("[quality] fading tail: %.2f%% of a core early on, %.2f%% after 35 s (level then %.0f dB)\n",
                     early * 100.0, late * 100.0, rmsDb (take, 38.0, 40.0));
        CHECK (late < early * 1.5 + 0.002);
    }

    // Doing nothing should cost almost nothing
    {
        PluginProcessor plugin;
        const auto seconds = timeIt ([&] { renderAt (plugin, 48000.0, 512, 10.0, {}); });
        std::printf ("[quality] CPU with no notes playing: %.2f%% of one core\n", seconds / 10.0 * 100.0);
        CHECK (seconds < 0.5);
    }
}
