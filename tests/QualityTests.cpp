#include "helpers/render_helpers.h"
#include <catch2/catch_test_macros.hpp>
#include <cstdio>
#include <set>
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
    // and any click stands out. Velocity, key tracking and filter velocity stay at their
    // defaults: a test that switches off what it's testing can't fail.
    void cleanTone (PluginProcessor& plugin, float cutoff = 300.0f)
    {
        set (plugin, { { Params::ID::sawLevel, 1.0f }, { Params::ID::pulseLevel, 0.0f }, { Params::ID::subLevel, 0.0f },
                       { Params::ID::noiseLevel, 0.0f }, { Params::ID::cutoff, cutoff }, { Params::ID::resonance, 0.0f },
                       { Params::ID::filterEnv, 0.0f }, { Params::ID::filterDrive, 0.0f }, { Params::ID::vintage, 0.0f },
                       { Params::ID::chorusMode, 0.0f }, { Params::ID::aAttack, 0.005f }, { Params::ID::aSustain, 1.0f },
                       { Params::ID::aRelease, 0.05f }, { Params::ID::uniVoices, 0.0f } });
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

    // Loudness of what you can hear (under 16 kHz): at 96 kHz, bright noise also has a lot above
    // 24 kHz, which nobody hears and 48 kHz can't hold
    double audibleDb (const Take& t, double from, double to)
    {
        constexpr int order = 19;
        const auto size = 1 << order;
        juce::dsp::FFT fft (order);
        double sum = 0.0;
        for (auto* side : { &t.l, &t.r })
        {
            std::vector<float> frame ((size_t) size * 2, 0.0f);
            for (int i = t.at (from), k = 0; i < t.at (to) && k < size; ++i, ++k)
                frame[(size_t) k] = (*side)[(size_t) i];
            fft.performFrequencyOnlyForwardTransform (frame.data());
            for (int k = 1; k < size / 2 && k * t.rate / size < 16000.0; ++k)
                sum += (double) frame[(size_t) k] * frame[(size_t) k];
        }
        // (energy per second, so the sample rate cancels out)
        return 10.0 * std::log10 (sum / t.rate + 1.0e-30);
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
            render::setParam (plugin, Params::ID::keyTrack, 0.0f);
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
    nine.push_back ({ 1.5, 1.0, 59, 1.0f });
    using namespace Params::ID;

    const std::vector<Case> cases {
        { "Note starts (fastest attack)", [] (PluginProcessor& p) { render::setParam (p, Params::ID::aAttack, 0.001f); }, { { 1.0, 1.5, 45 } }, 1.0, true, false },
        { "Note starts (default attack)", [] (PluginProcessor&) {}, { { 1.0, 1.5, 45 } }, 1.0, true, false },
        { "Note ends (fastest release)", [] (PluginProcessor& p) { render::setParam (p, Params::ID::aRelease, 0.005f); }, { { 0.0, 1.0, 45 } }, 1.0, false, true },
        { "Note ends (default release)", [] (PluginProcessor&) {}, { { 0.0, 1.0, 45 } }, 1.0, false, true },
        { "A 9th note steals a voice", [] (PluginProcessor&) {}, nine, 1.5 },
        { "Same note played again, softer", [] (PluginProcessor&) {}, { { 0.0, 1.0, 45, 1.0f }, { 1.0, 1.5, 45, 0.3f } }, 1.0 },
        { "Same note played again, harder", [] (PluginProcessor&) {}, { { 0.0, 1.0, 45, 0.3f }, { 1.0, 1.5, 45, 1.0f } }, 1.0 },
        { "Mono: next note retriggers, harder", [] (PluginProcessor& p) { render::setParam (p, voiceMode, 1.0f); }, { { 0.0, 1.1, 45, 0.3f }, { 1.0, 1.5, 52, 1.0f } }, 1.0 },
        { "Mono: same key, soft then hard", [] (PluginProcessor& p) { render::setParam (p, voiceMode, 1.0f); }, { { 0.0, 1.0, 45, 0.3f }, { 1.0, 1.5, 45, 1.0f } }, 1.0 },
        { "Mono: full velocity sensitivity", [] (PluginProcessor& p) { render::setParam (p, voiceMode, 1.0f); render::setParam (p, ampVel, 1.0f); render::setParam (p, filterVel, 1.0f); },
          { { 0.0, 1.1, 45, 1.0f }, { 1.0, 1.5, 47, 0.2f } }, 1.0 },
        { "Legato: slide to the next note", [] (PluginProcessor& p) { render::setParam (p, voiceMode, 2.0f); }, { { 0.0, 1.1, 45, 0.5f }, { 1.0, 1.5, 52, 0.9f } }, 1.0 },
        { "Legato glide with full key tracking", [] (PluginProcessor& p) { render::setParam (p, voiceMode, 2.0f); render::setParam (p, glide, 0.5f); render::setParam (p, keyTrack, 1.0f); },
          { { 0.0, 1.1, 45 }, { 1.0, 1.5, 57 } }, 1.0 },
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

namespace
{
    // What has to be switched on for a setting to be heard at all
    std::vector<std::pair<const char*, float>> contextFor (const juce::String& id)
    {
        using namespace Params::ID;
        std::vector<std::pair<const char*, float>> c;
        auto add = [&] (const char* other, float v) {
            if (id != other)
                c.push_back ({ other, v });
        };
        if (id.startsWith ("phaser")) add (phaserOn, 1.0f);
        if (id.startsWith ("tape")) add (tapeOn, 1.0f);
        if (id.startsWith ("delay")) add (delayOn, 1.0f);
        if (id.startsWith ("reverb")) add (reverbOn, 1.0f);
        if (id.startsWith ("pump")) add (pumpOn, 1.0f);
        if (id.startsWith ("drive")) add (driveOn, 1.0f);
        if (id.startsWith ("arp"))
        {
            add (arpOn, 1.0f);
            // Arp notes come and go in every window, each starting at a new point in its wave:
            // a 10 ms attack keeps those starts smooth, so the fine click finder hears the move
            add (aAttack, 0.01f);
        }
        if (id.startsWith ("lfo") || id == pwmDepth)
        {
            add (lfoFilter, 0.3f);
            add (lfoAmp, 0.3f);
            add (lfoPitch, 0.1f);
            add (lfoShape, 1.0f);
        }
        if (id == lfoDivision) add (lfoSync, 1.0f);
        if (id == fAttack || id == fDecay || id == fSustain || id == fRelease) add (filterEnv, 0.5f);
        if (id == fAttack) add (fSustain, 1.0f); // so the filter ends where its attack peaks
        if (id.startsWith ("uni")) add (uniVoices, 3.0f);
        if (id == pulseWidth || id == pwmDepth)
        {
            add (pulseLevel, 1.0f);
            add (sawLevel, 0.0f);
        }
        return c;
    }

    // Like clickScore, but works out for itself when one side is silent (below -80 dB). If
    // everything is that quiet there's nothing to hear, so the score is 0.
    double clickScoreAuto (const Take& t, double when)
    {
        const auto quietBefore = rmsDb (t, when - 0.25, when - 0.02) < -80.0;
        const auto quietAround = rmsDb (t, when - 0.02, when + 0.25) < -80.0;
        const auto quietAfter = rmsDb (t, when + 0.25, when + 0.45) < -80.0;
        if (quietAround)
            return 0.0;
        return clickScore (t, when, quietBefore, quietAfter);
    }

    // For changes where the new sound fades away (a pluck preset): a click is instant, so look
    // at the first 30 ms against the stretches either side of it
    double clickScoreQuick (const Take& t, double when)
    {
        if (rmsDb (t, when - 0.005, when + 0.03) < -80.0)
            return 0.0;
        const auto before = rmsDb (t, when - 0.25, when - 0.005) < -80.0 ? 0.0 : steepest (t, when - 0.25, when - 0.005);
        const auto after = rmsDb (t, when + 0.03, when + 0.25) < -80.0 ? 0.0 : steepest (t, when + 0.03, when + 0.25);
        return steepest (t, when - 0.005, when + 0.03) / std::max ({ before, after, 1.0e-9 });
    }

    // A much fussier click finder: the third difference picks out the top of the spectrum,
    // where a smooth tone has almost nothing and even a tiny step shows up
    double crackle (const Take& t, double from, double to)
    {
        double most = 0.0;
        for (int i = std::max (3, t.at (from)); i < t.at (to); ++i)
            for (auto* ch : { &t.l, &t.r })
            {
                const auto& x = *ch;
                const auto d3 = (double) x[(size_t) i] - 3.0 * x[(size_t) i - 1] + 3.0 * x[(size_t) i - 2] - x[(size_t) i - 3];
                most = std::max (most, std::abs (d3));
            }
        return most;
    }

    // The fine click finder: the biggest step (sudden jump) around `when` that isn't in the
    // sound anyway, as dB below the sound's peak. A step of size A makes a third difference of
    // 2A, so the extra third difference / 2 is the step. It finds steps far too small for the
    // click score above (which misses anything under about 4%).
    // (The windows before and after are half a second, so a slow LFO's own corners, like a
    // saw wave's jump back, count as part of the sound.)
    double stepDb (const Take& t, double when)
    {
        const auto before = crackle (t, when - 0.5, when - 0.02);
        const auto after = crackle (t, when + 0.25, when + 0.75);
        const auto excess = crackle (t, when - 0.02, when + 0.25) - std::max (before, after);
        float peak = 1.0e-9f;
        for (int i = t.at (when - 0.02); i < t.at (when + 0.25); ++i)
            peak = std::max ({ peak, std::abs (t.l[(size_t) i]), std::abs (t.r[(size_t) i]) });
        return excess > 0.0 ? 20.0 * std::log10 (excess / 2.0 / peak) : -200.0;
    }
    constexpr double stepLimitDb = -60.0; // a step 60 dB under the sound (0.1%) is the most allowed
}

TEST_CASE ("Key tracking follows the glide: no filter jump when a slide starts", "[quality]")
{
    // The same legato slide with full key tracking and with none. If the filter jumped to the new
    // note instead of gliding with the pitch, the tracked one would crackle at the start of the slide.
    auto crackleAtSlide = [] (float keyTrack) {
        PluginProcessor plugin;
        cleanTone (plugin, 400.0f);
        set (plugin, { { Params::ID::voiceMode, 2.0f }, { Params::ID::glide, 0.5f }, { Params::ID::keyTrack, keyTrack },
                       { Params::ID::resonance, 0.6f } });
        auto take = renderAt (plugin, 48000.0, 512, 2.0, { { 0.0, 1.1, 45 }, { 1.0, 1.0, 57 } });
        return crackle (take, 0.98, 1.1) / std::max (crackle (take, 0.6, 0.95), 1.0e-9);
    };
    const auto tracked = crackleAtSlide (1.0f), untracked = crackleAtSlide (0.0f);
    std::printf ("[quality] slide crackle: key tracking %.2f, none %.2f\n", tracked, untracked);
    CHECK (tracked < untracked * 2.0 + 1.0);
}

TEST_CASE ("Every setting can move while a note plays, at every sample rate", "[quality][knobs]")
{
    struct Setup
    {
        double rate;
        int block;
    };
    const Setup setups[] = { { 44100.0, 512 }, { 48000.0, 512 }, { 96000.0, 512 }, { 48000.0, 64 } };

    struct Move
    {
        juce::String id;
        float from, to; // 0 to 1
    };
    std::vector<Move> moves;
    {
        PluginProcessor plugin;
        for (auto* p : plugin.getParameters())
        {
            auto* ranged = dynamic_cast<juce::RangedAudioParameter*> (p);
            if (ranged == nullptr)
                continue;
            const auto id = ranged->getParameterID();
            if (auto* choice = dynamic_cast<juce::AudioParameterChoice*> (ranged))
            {
                // Every switch to the next choice, and from the last back to the first
                const auto n = choice->choices.size();
                for (int i = 0; i < n; ++i)
                    moves.push_back ({ id, ranged->convertTo0to1 ((float) i), ranged->convertTo0to1 ((float) ((i + 1) % n)) });
            }
            else if (dynamic_cast<juce::AudioParameterBool*> (ranged) != nullptr)
            {
                moves.push_back ({ id, 0.0f, 1.0f });
                moves.push_back ({ id, 1.0f, 0.0f });
            }
            else
            {
                moves.push_back ({ id, 0.2f, 0.8f });
                moves.push_back ({ id, 0.8f, 0.2f });
            }
        }
    }

    struct Result
    {
        double score;
        juce::String what;
    };
    std::vector<Result> results, fussy;
    for (auto& setup : setups)
        for (auto& move : moves)
        {
            PluginProcessor plugin;
            cleanTone (plugin);
            set (plugin, contextFor (move.id));
            auto* param = plugin.apvts.getParameter (move.id);
            param->setValueNotifyingHost (move.from);
            bool done = false;
            auto take = renderAt (plugin, setup.rate, setup.block, 2.6, { { 0.0, 2.6, 45 } }, {}, [&] (double t) {
                if (! done && t >= 1.0)
                {
                    param->setValueNotifyingHost (move.to);
                    done = true;
                }
            });
            const auto when = std::ceil (1.0 * setup.rate / setup.block) * setup.block / setup.rate;
            const auto score = clickScoreAuto (take, when);
            fussy.push_back ({ stepDb (take, when), move.id + " " + param->getText (move.from, 20) + " -> " + param->getText (move.to, 20)
                                                       + " (" + juce::String (setup.rate / 1000.0, 1) + " kHz, " + juce::String (setup.block) + ")" });
            results.push_back ({ score, move.id + " " + param->getText (move.from, 20) + " -> " + param->getText (move.to, 20)
                                            + " (" + juce::String (setup.rate / 1000.0, 1) + " kHz, " + juce::String (setup.block) + ")" });
        }

    std::sort (results.begin(), results.end(), [] (const Result& a, const Result& b) { return a.score > b.score; });
    int failures = 0;
    for (auto& r : results)
        if (r.score >= 2.0)
        {
            std::printf ("[quality] knob move %-62s click score %.2f\n", r.what.toRawUTF8(), r.score);
            failures += r.score >= 2.0 ? 1 : 0;
        }
    std::printf ("[quality] knob moves: %d moves, worst click score %.2f (%s)\n", (int) results.size(), results.front().score,
                 results.front().what.toRawUTF8());
    CHECK (failures == 0);

    std::sort (fussy.begin(), fussy.end(), [] (const Result& a, const Result& b) { return a.score > b.score; });
    std::printf ("[quality] fine click finder: biggest step %.1f dB under the sound (%s), limit %.0f dB\n", fussy.front().score,
                 fussy.front().what.toRawUTF8(), stepLimitDb);
    for (auto& f : fussy)
    {
        INFO (f.what << ": a step " << f.score << " dB under the sound");
        CHECK (f.score < stepLimitDb);
    }
}

TEST_CASE ("The fine click finder really finds small clicks", "[quality]")
{
    // A clean held note, then the same with a step 50 dB under the sound added at 1 s (far too
    // small for the click score): the finder must catch it, and must pass the clean one
    PluginProcessor plugin;
    cleanTone (plugin);
    auto take = renderAt (plugin, 48000.0, 512, 2.6, { { 0.0, 2.6, 45 } });
    float peak = 0.0f;
    for (auto v : take.l)
        peak = std::max (peak, std::abs (v));
    auto stepped = take;
    const auto size = peak * (float) std::pow (10.0, -50.0 / 20.0);
    for (int i = take.at (1.0); i < (int) take.l.size(); ++i)
    {
        stepped.l[(size_t) i] += size;
        stepped.r[(size_t) i] += size;
    }
    const auto clean = stepDb (take, 1.0), withStep = stepDb (stepped, 1.0);
    std::printf ("[quality] fine click finder check: clean %.1f dB, with a -50 dB step %.1f dB\n", clean, withStep);
    CHECK (clean < stepLimitDb);
    CHECK (withStep > stepLimitDb);
    CHECK (std::abs (withStep - -50.0) < 3.0);
}

TEST_CASE ("Changing preset while a chord plays doesn't click", "[quality][presets]")
{
    std::vector<std::pair<double, juce::String>> worst;
    for (int i = 0; i < (int) factoryPresets().size(); ++i)
    {
        if (factoryPresets()[(size_t) i].category == "Drums")
            continue; // the held keys hit the drum: a sudden start is what a drum is
        PluginProcessor plugin;
        bool done = false;
        auto take = renderAt (plugin, 48000.0, 512, 2.6, { { 0.0, 2.6, 48 }, { 0.0, 2.6, 55 }, { 0.0, 2.6, 60 } }, {}, [&] (double t) {
            if (! done && t >= 1.0)
            {
                plugin.presets.loadFactory (i);
                done = true;
            }
        });
        const auto when = std::ceil (48000.0 / 512.0) * 512.0 / 48000.0;
        worst.push_back ({ clickScoreQuick (take, when), factoryPresets()[(size_t) i].name });
    }
    std::sort (worst.begin(), worst.end(), [] (auto& a, auto& b) { return a.first > b.first; });
    for (auto& w : worst)
        if (w.first >= 2.0)
            std::printf ("[quality] preset change to %-24s click score %.2f\n", w.second.toRawUTF8(), w.first);
    std::printf ("[quality] preset changes: worst click score %.2f (%s)\n", worst.front().first, worst.front().second.toRawUTF8());
    CHECK (worst.front().first < 2.0);
}

TEST_CASE ("No clicks from the LFO, panic messages or quick switches", "[quality]")
{
    struct Case
    {
        const char* name;
        std::vector<std::pair<const char*, float>> settings;
        std::vector<render::Note> notes;
        Messages extra;
        int block = 512;
        std::function<void (PluginProcessor&, double)> during = {};
    };
    using namespace Params::ID;
    // Note A rings out (long release) while note B starts slowly at 1 s: A's tail must not click
    // when the new phrase restarts the LFO
    const std::vector<render::Note> tailThenNew { { 0.0, 0.7, 45 }, { 1.0, 1.6, 52 } };
    const std::vector<Case> cases {
        { "LFO delay restarts while a note rings", { { lfoDelay, 0.6f }, { lfoAmp, 0.6f }, { lfoFilter, 0.3f }, { lfoShape, 1.0f },
                                                    { lfoRate, 6.0f }, { aRelease, 3.0f }, { aAttack, 0.8f } }, tailThenNew, {} },
        { "LFO retrig while a note rings", { { lfoRetrig, 1.0f }, { lfoAmp, 0.6f }, { lfoFilter, 0.3f }, { lfoShape, 4.0f },
                                            { lfoRate, 3.0f }, { aRelease, 3.0f }, { aAttack, 0.8f } }, tailThenNew, {} },
        { "All Sound Off fades (no hard cut)", {}, { { 0.0, 3.0, 45 } }, { { 1.0, juce::MidiMessage::allSoundOff (1) } } },
        { "Filter type switched twice in 3 ms", {}, { { 0.0, 3.0, 45 } }, {}, 64,
          [] (PluginProcessor& p, double t) {
              if (t >= 1.0 && t < 1.0014)
                  render::setParam (p, filterMode, 1.0f);
              if (t >= 1.003 && t < 1.0044)
                  render::setParam (p, filterMode, 0.0f);
          } },
    };
    for (auto& c : cases)
    {
        PluginProcessor plugin;
        cleanTone (plugin);
        set (plugin, c.settings);
        auto take = renderAt (plugin, 48000.0, c.block, 3.0, c.notes, c.extra, [&] (double t) {
            if (c.during)
                c.during (plugin, t);
        });
        const auto score = clickScoreAuto (take, 1.0);
        std::printf ("[quality] click score %-38s %.2f\n", c.name, score);
        INFO (c.name);
        CHECK (score < 2.0);
    }
}

TEST_CASE ("No zipper noise when knobs sweep continuously", "[quality][knobs]")
{
    // Each knob swept smoothly across most of its range over a second, updated every block as a
    // host's automation would be. A stepped (zippered) knob leaves a fizz of tiny clicks; a smooth
    // one is no fizzier than the sound at either end of the sweep.
    using namespace Params::ID;
    struct Sweep
    {
        const char* id;
        std::vector<std::pair<const char*, float>> context;
    };
    const std::vector<Sweep> sweeps {
        { cutoff, {} }, { resonance, {} }, { masterVolume, {} }, { pulseWidth, { { pulseLevel, 1.0f }, { sawLevel, 0.0f } } },
        { sawLevel, {} }, { subLevel, {} }, { filterDrive, {} }, { hpfCutoff, {} }, { macroTone, {} }, { lfoAmp, { { lfoShape, 1.0f } } },
        { driveAmount, { { driveOn, 1.0f } } }, { driveTone, { { driveOn, 1.0f } } }, { phaserDepth, { { phaserOn, 1.0f } } },
        { phaserFeedback, { { phaserOn, 1.0f } } }, { reverbTone, { { reverbOn, 1.0f } } }, { reverbSize, { { reverbOn, 1.0f } } },
        { delayTone, { { delayOn, 1.0f } } }, { delayFeedback, { { delayOn, 1.0f } } }, { tapeAge, { { tapeOn, 1.0f } } },
        { ampVel, {} }, { keyTrack, {} }, { vintage, {} }, { macroCharacter, {} },
    };
    std::vector<std::pair<double, juce::String>> results;
    for (auto& sweep : sweeps)
        for (auto block : { 64, 512 })
        {
            PluginProcessor plugin;
            cleanTone (plugin, 600.0f);
            set (plugin, sweep.context);
            auto* param = plugin.apvts.getParameter (sweep.id);
            param->setValueNotifyingHost (0.15f);
            auto take = renderAt (plugin, 48000.0, block, 3.0, { { 0.0, 3.0, 45 } }, {}, [&] (double t) {
                if (t >= 1.0 && t <= 2.0)
                    param->setValueNotifyingHost (0.15f + 0.7f * (float) (t - 1.0));
            });
            const auto during = crackle (take, 1.05, 1.95);
            const auto ends = std::max (crackle (take, 0.6, 0.95), crackle (take, 2.25, 2.9));
            results.push_back ({ during / std::max (ends, 1.0e-9), juce::String (sweep.id) + " (block " + juce::String (block) + ")" });
        }
    std::sort (results.begin(), results.end(), [] (auto& a, auto& b) { return a.first > b.first; });
    for (size_t k = 0; k < results.size() && k < 6; ++k)
        std::printf ("[quality] sweep fizz %-32s %.2f\n", results[k].second.toRawUTF8(), results[k].first);
    CHECK (results.front().first < 2.0);
}

TEST_CASE ("The delay changing time twice in a row doesn't click", "[quality]")
{
    PluginProcessor plugin;
    cleanTone (plugin);
    set (plugin, { { Params::ID::delayOn, 1.0f }, { Params::ID::delayMix, 0.6f }, { Params::ID::delayFeedback, 0.5f } });
    auto take = renderAt (plugin, 48000.0, 64, 3.0, { { 0.0, 3.0, 45 } }, {}, [&] (double t) {
        if (t >= 1.0 && t < 1.0014)
            render::setParam (plugin, Params::ID::delayTime, 6.0f);
        if (t >= 1.02 && t < 1.0214)
            render::setParam (plugin, Params::ID::delayTime, 1.0f);
    });
    const auto score = clickScoreAuto (take, 1.0);
    std::printf ("[quality] click score delay time changed twice in 20 ms   %.2f\n", score);
    CHECK (score < 2.0);
}

TEST_CASE ("Changing from one preset to the next while playing doesn't click", "[quality][presets]")
{
    std::vector<std::pair<double, juce::String>> scores, restruck;
    const auto n = (int) factoryPresets().size();
    for (int i = 0; i < n; ++i)
    {
        if (factoryPresets()[(size_t) ((i + 1) % n)].category == "Drums")
            continue; // (hitting a drum is meant to be sudden)
        PluginProcessor plugin;
        plugin.presets.loadFactory (i);
        bool done = false;
        auto take = renderAt (plugin, 48000.0, 512, 2.6, { { 0.0, 2.6, 48 }, { 0.0, 2.6, 55 }, { 0.0, 2.6, 60 } }, {}, [&] (double t) {
            if (! done && t >= 1.0)
            {
                plugin.presets.loadFactory ((i + 1) % n);
                done = true;
            }
        });
        const auto when = std::ceil (48000.0 / 512.0) * 512.0 / 48000.0;
        const auto pair = factoryPresets()[(size_t) i].name + " -> " + factoryPresets()[(size_t) ((i + 1) % n)].name;
        // Going between Poly and Mono or Legato strikes the held notes again while the old ones let
        // go, so for a moment both are there and their steepest edges can land together. If that
        // doubles the steepness, it's fine only if the old sound plus the new notes struck on
        // their own explain it: a click would come on top.
        PluginProcessor fresh;
        fresh.presets.loadFactory (i);
        const auto oldMode = juce::roundToInt (fresh.apvts.getRawParameterValue (Params::ID::voiceMode)->load());
        fresh.presets.loadFactory ((i + 1) % n);
        const auto newMode = juce::roundToInt (fresh.apvts.getRawParameterValue (Params::ID::voiceMode)->load());
        if ((oldMode == 0) != (newMode == 0))
        {
            auto struck = renderAt (fresh, 48000.0, 512, 0.5, { { 0.1, 0.4, 48 }, { 0.1, 0.4, 55 }, { 0.1, 0.4, 60 } });
            const auto both = steepest (take, when - 0.25, when - 0.02) + steepest (struck, 0.1, 0.37);
            const auto explained = steepest (take, when - 0.02, when + 0.25) / std::max (both, 1.0e-9);
            const auto score = clickScoreQuick (take, when);
            restruck.push_back ({ score, pair });
            INFO (pair << ": click score " << score << ", " << explained << " of old and new together");
            CHECK ((score < 2.0 || explained < 1.1));
            if (score >= 2.0)
                std::printf ("[quality] preset change %s: click score %.2f, but only %.2f of the old and new notes together\n", pair.toRawUTF8(), score, explained);
        }
        else
            scores.push_back ({ clickScoreQuick (take, when), pair });
        if (juce::SystemStats::getEnvironmentVariable ("DINYTH_CLICK_DEBUG", {}) == factoryPresets()[(size_t) i].name)
        {
            std::printf ("    before %.6f around %.6f after %.6f\n", steepest (take, when - 0.25, when - 0.02),
                         steepest (take, when - 0.02, when + 0.25), steepest (take, when + 0.25, when + 0.45));
            int at = 0;
            double most = 0.0;
            for (int k = take.at (when - 0.02); k < take.at (when + 0.25); ++k)
                if (std::abs (take.l[(size_t) k] - take.l[(size_t) k - 1]) > most)
                {
                    most = std::abs (take.l[(size_t) k] - take.l[(size_t) k - 1]);
                    at = k;
                }
            std::printf ("    steepest %d samples after the change; rms before %.1f dB, after %.1f dB\n", at - take.at (when),
                         rmsDb (take, when - 0.25, when - 0.02), rmsDb (take, when + 0.25, when + 0.45));
            for (int k = at - 4; k <= at + 4; ++k)
                std::printf ("      %+.6f\n", take.l[(size_t) k]);
        }
    }
    std::sort (scores.begin(), scores.end(), [] (auto& a, auto& b) { return a.first > b.first; });
    for (auto& s : scores)
        if (s.first >= 1.5)
            std::printf ("[quality] preset change %-44s click score %.2f\n", s.second.toRawUTF8(), s.first);
    std::printf ("[quality] preset to preset: worst click score %.2f (%s)\n", scores.front().first, scores.front().second.toRawUTF8());
    CHECK (scores.front().first < 1.5);
    std::sort (restruck.begin(), restruck.end(), [] (auto& a, auto& b) { return a.first > b.first; });
    std::printf ("[quality] preset to preset, Poly to Mono or back (%d): worst click score %.2f (%s)\n", (int) restruck.size(),
                 restruck.front().first, restruck.front().second.toRawUTF8());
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
            const auto loud = audibleDb (take, 0.0, 4.0);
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
    CHECK (worst < -60.0);
}

TEST_CASE ("High notes stay clean, driven and resonant too", "[quality]")
{
    // Everything under 16 kHz that isn't a harmonic of the note is aliasing. Checked with the
    // default filter, and with Filter Drive and Resonance up (where the soft clipper works hardest).
    struct Patch { const char* name; float drive, resonance, cutoff, globalDrive, mode; double limit; };
    const Patch patches[] = {
        { "plain", -1.0f, 0.0f, 20000.0f, 0.0f, 0.0f, -73.0 },
        { "drive 50%", 0.5f, 0.3f, 20000.0f, 0.0f, 0.0f, -75.0 },
        { "drive 100%, resonance 70%", 1.0f, 0.7f, 20000.0f, 0.0f, 0.0f, -57.0 },
        { "drive 100%, resonance 70%, 5 kHz", 1.0f, 0.7f, 5000.0f, 0.0f, 0.0f, -57.0 },
        { "12 dB filter, drive 100%, resonance 70%", 1.0f, 0.7f, 20000.0f, 0.0f, 1.0f, -67.0 },
        { "Drive 60%", -1.0f, 0.0f, 20000.0f, 0.6f, 0.0f, -74.0 },
    };
    for (auto& patch : patches)
        for (auto rate : { 44100.0, 48000.0 })
            for (auto note : { 84, 96 })
                for (auto pulse : { false, true })
                {
                    PluginProcessor plugin;
                    set (plugin, { { Params::ID::cutoff, patch.cutoff }, { Params::ID::vintage, 0.0f }, { Params::ID::filterEnv, 0.0f },
                                   { Params::ID::resonance, patch.resonance }, { Params::ID::subLevel, 0.0f }, { Params::ID::chorusMode, 0.0f },
                                   { Params::ID::filterMode, patch.mode } });
                    if (patch.drive >= 0.0f)
                        set (plugin, { { Params::ID::filterDrive, patch.drive } });
                    if (patch.globalDrive > 0.0f)
                        set (plugin, { { Params::ID::driveOn, 1.0f }, { Params::ID::driveAmount, patch.globalDrive } });
                    if (pulse)
                        set (plugin, { { Params::ID::sawLevel, 0.0f }, { Params::ID::pulseLevel, 1.0f }, { Params::ID::pulseWidth, 0.6f } });
                    auto take = renderAt (plugin, rate, 512, 2.0, { { 0.0, 2.0, note } });
                    const auto power = spectrum (take, 0.2, 1.9, 15);
                    const auto binHz = rate / 32768.0;
                    // Find the real pitch, then count everything that isn't a harmonic of it
                    auto f0 = juce::MidiMessage::getMidiNoteInHertz (note);
                    size_t best = 0;
                    for (auto k = (size_t) (f0 * 0.97 / binHz); k < (size_t) (f0 * 1.03 / binHz); ++k)
                        if (power[k] > power[best])
                            best = k;
                    // (between two bins: take the centre of the peak)
                    double weight = 0.0, centre = 0.0;
                    for (auto k = best - 2; k <= best + 2; ++k)
                    {
                        weight += power[k];
                        centre += power[k] * (double) k;
                    }
                    f0 = centre / weight * binHz;
                    double total = 0.0, inharmonic = 0.0;
                    for (size_t k = 1; k < power.size() && (double) k * binHz < 16000.0; ++k)
                    {
                        const auto f = (double) k * binHz;
                        const auto nearest = std::round (f / f0) * f0;
                        total += power[k];
                        if (std::abs (f - nearest) > 40.0)
                            inharmonic += power[k];
                    }
                    const auto db = 10.0 * std::log10 (inharmonic / total);
                    std::printf ("[quality] aliasing, %s %s, %s at %.1f kHz: %.1f dB\n", note == 84 ? "C6" : "C7", pulse ? "pulse" : "saw", patch.name, rate / 1000.0, db);
                    INFO (patch.name << ", note " << note << (pulse ? " pulse" : " saw") << " at " << rate);
                    CHECK (db < patch.limit);
                }
}

TEST_CASE ("Light on the CPU, and no slow-down as sounds fade to silence", "[quality][cpu]")
{
    auto timeIt = [] (const std::function<void()>& f) {
        const auto start = juce::Time::getMillisecondCounterHiRes();
        f();
        return (juce::Time::getMillisecondCounterHiRes() - start) / 1000.0;
    };

    // The heaviest patch: 8 notes, Stack of 4, every effect on. Best of 3 runs: the fastest run is
    // the real cost; slower ones are the shared machine busy with something else.
    for (auto rate : { 44100.0, 48000.0, 96000.0 })
    {
        double seconds = 1.0e9;
        for (int run = 0; run < 3; ++run)
        {
            PluginProcessor plugin;
            plugin.presets.loadFactory (presetIndex ("Supersaw"));
            set (plugin, { { Params::ID::reverbOn, 1.0f }, { Params::ID::delayOn, 1.0f }, { Params::ID::phaserOn, 1.0f },
                           { Params::ID::tapeOn, 1.0f }, { Params::ID::chorusMode, 2.0f }, { Params::ID::driveOn, 1.0f } });
            std::vector<render::Note> chord;
            for (int i = 0; i < 8; ++i)
                chord.push_back ({ 0.0, 5.0, 48 + i * 3 });
            seconds = std::min (seconds, timeIt ([&] { renderAt (plugin, rate, 512, 5.0, chord); }));
        }
        std::printf ("[quality] CPU, heaviest patch at %.1f kHz: %.1f%% of one core here\n", rate / 1000.0, seconds / 5.0 * 100.0);
        CHECK (seconds < 0.5 * render::cpuAllowance()); // 10% of one core here, for the heaviest patch there is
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
        // Medians of 5 seconds each: a real slow-down from tiny numbers hits every late second
        // (usually 10x or more); one second slowed by the machine doing something else mustn't count
        auto median = [] (std::vector<double> v) {
            std::sort (v.begin(), v.end());
            return v[v.size() / 2];
        };
        const auto early = median ({ perSecond.begin() + 2, perSecond.begin() + 7 });
        const auto late = median ({ perSecond.end() - 5, perSecond.end() });
        std::printf ("[quality] fading tail: %.2f%% of a core early on, %.2f%% after 35 s (level then %.0f dB)\n",
                     early * 100.0, late * 100.0, rmsDb (take, 38.0, 40.0));
        CHECK (late < early * 1.5 + 0.002);
    }

    // Doing nothing should cost almost nothing
    {
        PluginProcessor plugin;
        const auto seconds = timeIt ([&] { renderAt (plugin, 48000.0, 512, 10.0, {}); });
        std::printf ("[quality] CPU with no notes playing: %.2f%% of one core\n", seconds / 10.0 * 100.0);
        CHECK (seconds < 0.2 * render::cpuAllowance()); // 2%
    }
}

TEST_CASE ("A stolen voice fades out, and the new note gets its own attack", "[quality][voices]")
{
    // Hold 8 notes (every voice busy), then play a 9th: it takes the oldest voice. The old note
    // must fade out quickly instead of vanishing, and the new note must start from silence with
    // its own slow attack, exactly like a note on a free voice.
    auto goertzel = [] (const Take& t, double from, double to, double hz) {
        const auto s0 = t.at (from), n = t.at (to) - t.at (from);
        const auto w = 2.0 * juce::MathConstants<double>::pi * hz / t.rate;
        const auto c = 2.0 * std::cos (w);
        double q1 = 0.0, q2 = 0.0;
        for (int i = 0; i < n; ++i)
        {
            const auto hann = 0.5 - 0.5 * std::cos (2.0 * juce::MathConstants<double>::pi * i / (n - 1));
            const auto q0 = c * q1 - q2 + 0.5 * (t.l[(size_t) (s0 + i)] + t.r[(size_t) (s0 + i)]) * hann;
            q2 = q1;
            q1 = q0;
        }
        return (q1 * q1 + q2 * q2 - q1 * q2 * c) / ((double) n * n);
    };
    const int held[8] = { 48, 52, 55, 59, 60, 64, 67, 71 };
    const auto newHz = 440.0 * std::pow (2.0, (75 - 69) / 12.0);
    double attackShape[2] {};
    for (int steal = 0; steal < 2; ++steal)
    {
        PluginProcessor plugin;
        set (plugin, { { Params::ID::aAttack, 1.2f }, { Params::ID::aRelease, 2.0f }, { Params::ID::cutoff, 3000.0f },
                       { Params::ID::vintage, 0.0f } });
        std::vector<render::Note> notes;
        for (int i = 0; i < (steal == 1 ? 8 : 7); ++i)
            notes.push_back ({ 0.01 * i, 5.0, held[i], 0.4f + 0.07f * (float) i });
        notes.push_back ({ 3.0, 2.0, 75, 0.8f });
        auto take = renderAt (plugin, 48000.0, 512, 5.5, notes);
        // How far the new note has risen in its first 80 ms, against 1.6 s later
        attackShape[steal] = 10.0 * std::log10 (goertzel (take, 3.0, 3.08, newHz) / goertzel (take, 4.6, 4.68, newHz));
        if (steal == 1)
        {
            const auto score = clickScore (take, 3.0);
            std::printf ("[quality] voice steal: click score %.2f; new note's first 80 ms %.1f dB (free voice %.1f dB)\n",
                         score, attackShape[1], attackShape[0]);
            CHECK (score < 1.5);
        }
    }
    CHECK (std::abs (attackShape[1] - attackShape[0]) < 2.0);
}

TEST_CASE ("A note that has to steal a voice starts on time", "[quality][voices]")
{
    // 8 quiet notes held, then a loud 9th: it must start exactly when a note on a free voice
    // would (the old note fades out on a spare voice, it doesn't make the new one wait)
    double onset[2] {};
    for (int steal = 0; steal < 2; ++steal)
    {
        PluginProcessor plugin;
        set (plugin, { { Params::ID::ampVel, 1.0f }, { Params::ID::aAttack, 0.001f }, { Params::ID::vintage, 0.0f },
                       { Params::ID::sawLevel, 0.0f }, { Params::ID::pulseLevel, 1.0f }, { Params::ID::cutoff, 18000.0f } });
        std::vector<render::Note> notes;
        for (int i = 0; i < (steal == 1 ? 8 : 7); ++i)
            notes.push_back ({ 0.01 * i, 5.0, 40 + i, 0.05f });
        notes.push_back ({ 3.0, 1.0, 72, 1.0f });
        auto take = renderAt (plugin, 48000.0, 512, 3.5, notes);
        float peak = 0.0f;
        for (int i = take.at (3.0); i < take.at (3.3); ++i)
            peak = std::max (peak, std::abs (take.l[(size_t) i]));
        for (int i = take.at (2.99); i < take.at (3.3); ++i)
            if (std::abs (take.l[(size_t) i]) > 0.3f * peak)
            {
                onset[steal] = i / take.rate;
                break;
            }
    }
    std::printf ("[quality] stolen note starts %.2f ms after a free one\n", (onset[1] - onset[0]) * 1000.0);
    CHECK (onset[0] > 2.99);
    CHECK (std::abs (onset[1] - onset[0]) < 0.0003);
}

namespace
{
    // Energy in a narrow band around a frequency (dB), from the average spectrum
    double bandDb (const Take& t, double from, double to, double hz, double width = 0.02)
    {
        constexpr int order = 12;
        const auto power = spectrum (t, from, to, order);
        const auto binHz = t.rate / (1 << order);
        double sum = 0.0;
        for (int k = (int) std::floor (hz * (1.0 - width) / binHz); k <= (int) std::ceil (hz * (1.0 + width) / binHz); ++k)
            if (k > 0 && k < (int) power.size())
                sum += power[(size_t) k];
        return 10.0 * std::log10 (sum + 1.0e-30);
    }

    double noteHz (int note) { return 440.0 * std::pow (2.0, (note - 69) / 12.0); }
}

TEST_CASE ("A note starts the same on a fresh voice as on one that played before", "[quality][voices]")
{
    // A slow filter swell with a long filter release. The first note's filter is still letting
    // go when its voice is used again: the new note must still swell up from closed.
    auto setUp = [] (PluginProcessor& plugin) {
        cleanTone (plugin, 200.0f);
        set (plugin, { { Params::ID::filterEnv, 1.0f }, { Params::ID::fAttack, 0.5f }, { Params::ID::fDecay, 1.0f },
                       { Params::ID::fSustain, 1.0f }, { Params::ID::fRelease, 3.0f }, { Params::ID::aRelease, 0.05f },
                       { Params::ID::delayOn, 0.0f }, { Params::ID::reverbOn, 0.0f }, { Params::ID::pEnvAmount, 0.0f } });
    };
    PluginProcessor reused, fresh;
    setUp (reused);
    setUp (fresh);
    auto a = renderAt (reused, 48000.0, 512, 1.4, { { 0.0, 0.3, 48 }, { 1.0, 0.4, 52 } });
    auto b = renderAt (fresh, 48000.0, 512, 1.4, { { 1.0, 0.4, 52 } });
    const auto onsetReused = rmsDb (a, 1.0, 1.06), onsetFresh = rmsDb (b, 1.0, 1.06);
    const auto laterReused = rmsDb (a, 1.2, 1.3), laterFresh = rmsDb (b, 1.2, 1.3);
    std::printf ("[quality] a note's first 60 ms: %.1f dB on a used voice, %.1f dB on a fresh one\n", onsetReused, onsetFresh);
    CHECK (std::abs (onsetReused - onsetFresh) < 1.0);
    CHECK (std::abs (laterReused - laterFresh) < 1.0);
}

TEST_CASE ("In Poly, notes struck together never glide from each other", "[quality][voices]")
{
    // A low and a high note at the same moment, glide set to a second: both sound at their own
    // pitch straight away (there's no earlier note to glide from)
    double high[2] {}, low[2] {};
    for (int glide = 0; glide < 2; ++glide)
    {
        PluginProcessor plugin;
        cleanTone (plugin, 18000.0f);
        set (plugin, { { Params::ID::glide, glide == 1 ? 0.7937f : 0.0f }, { Params::ID::voiceMode, 0.0f } });
        auto take = renderAt (plugin, 48000.0, 512, 0.6, { { 0.0, 0.6, 36 }, { 0.0, 0.6, 66 } });
        high[glide] = bandDb (take, 0.15, 0.45, noteHz (66));
        low[glide] = bandDb (take, 0.15, 0.45, noteHz (36));
    }
    std::printf ("[quality] chord struck with glide on: high note %+.1f dB, low note %+.1f dB against glide off\n",
                 high[1] - high[0], low[1] - low[0]);
    CHECK (std::abs (high[1] - high[0]) < 3.0);
    CHECK (std::abs (low[1] - low[0]) < 3.0);
}

TEST_CASE ("In Poly, a tune still glides from note to note", "[quality][voices]")
{
    double target[2] {};
    for (int glide = 0; glide < 2; ++glide)
    {
        PluginProcessor plugin;
        cleanTone (plugin, 18000.0f);
        set (plugin, { { Params::ID::glide, glide == 1 ? 0.7937f : 0.0f }, { Params::ID::voiceMode, 0.0f } });
        auto take = renderAt (plugin, 48000.0, 512, 0.8, { { 0.0, 0.4, 48 }, { 0.5, 0.3, 55 } });
        target[glide] = bandDb (take, 0.5, 0.6, noteHz (55), 0.01);
    }
    std::printf ("[quality] a tune with glide on: the second note's own pitch %+.1f dB against glide off (sliding)\n",
                 target[1] - target[0]);
    CHECK (target[1] < target[0] - 6.0);
}

TEST_CASE ("With the arp on, the sustain pedal holds the keys and never makes its notes ring on", "[quality][arp]")
{
    // Pedal down with a 4-note chord, 2 octaves up and down: the arp's notes stay short (no
    // pile of ringing voices). Let go of the keys: the arp carries on while the pedal is down.
    // Pedal up: it stops.
    PluginProcessor plugin;
    cleanTone (plugin, 2000.0f);
    set (plugin, { { Params::ID::arpOn, 1.0f }, { Params::ID::arpRate, 3.0f }, { Params::ID::arpOctaves, 2.0f },
                   { Params::ID::arpMode, 2.0f }, { Params::ID::arpGate, 0.5f }, { Params::ID::aRelease, 0.02f } });
    Messages pedal { { 0.01, juce::MidiMessage::controllerEvent (1, 64, 127) },
                     { 2.0, juce::MidiMessage::controllerEvent (1, 64, 0) } };
    int mostVoices = 0;
    std::set<int> notesAfterLettingGo;
    auto take = renderAt (plugin, 48000.0, 512, 2.6, { { 0.0, 1.0, 48 }, { 0.0, 1.0, 52 }, { 0.0, 1.0, 55 }, { 0.0, 1.0, 59 } },
                          pedal, [&] (double time) {
                              if (time > 0.2 && time < 1.95)
                                  mostVoices = std::max (mostVoices, plugin.getActiveVoices());
                              if (time > 1.2 && time < 1.95 && plugin.getArpNote() >= 0)
                                  notesAfterLettingGo.insert (plugin.getArpNote());
                          });
    std::printf ("[quality] arp with the pedal down: at most %d voices sounding; %d different notes after letting go\n",
                 mostVoices, (int) notesAfterLettingGo.size());
    CHECK (mostVoices <= 3);
    CHECK (notesAfterLettingGo.size() >= 3);
    CHECK (rmsDb (take, 2.3, 2.6) < -90.0);
}

TEST_CASE ("Switching the tape on or off doesn't swish", "[quality]")
{
    // The tape runs a little late (that's what its wobble is). Fading straight from the dry sound
    // to a late copy of it cancels some notes out on the way through (a swish). Here a steady
    // tone goes through the tape as it's switched: its level must hold all the way.
    constexpr float rate = 48000.0f;
    double worst = 0.0;
    for (auto wow : { 0.3f, 1.0f })
        for (auto hz = 110.0; hz < 1800.0; hz *= 1.19)
        {
            dsp::TapeWobble tape;
            tape.prepare (rate);
            std::vector<double> power; // per whole cycle or 4 ms, whichever is longer
            const auto window = (int) std::round (std::max (rate / hz, 0.004 * rate));
            double sum = 0.0;
            int count = 0;
            juce::AudioBuffer<float> b (2, 64);
            double phase = 0.0;
            for (int block = 0; block < 2250; ++block) // 3 s: off, on at 1 s, off at 2 s
            {
                for (int i = 0; i < 64; ++i)
                {
                    const auto x = (float) (0.1 * std::sin (phase));
                    phase += juce::MathConstants<double>::twoPi * hz / rate;
                    b.setSample (0, i, x);
                    b.setSample (1, i, x);
                }
                tape.process (b.getWritePointer (0), b.getWritePointer (1), 64, wow, 0.2f, 0.0f, block >= 750 && block < 1500, 0.0f);
                for (int i = 0; i < 64; ++i)
                {
                    sum += b.getSample (0, i) * b.getSample (0, i);
                    if (++count == window)
                    {
                        power.push_back (10.0 * std::log10 (sum / window / 0.005));
                        sum = 0.0;
                        count = 0;
                    }
                }
            }
            const auto lowest = *std::min_element (power.begin() + 10, power.end());
            worst = std::min (worst, lowest);
        }
    std::printf ("[quality] tape switched on and off: the level dips by %.1f dB at worst\n", -worst);
    CHECK (worst > -1.5);
}

TEST_CASE ("What a note costs", "[quality][cpu]")
{
    // The Init sound (no effects): one note, and a full 8-note chord. Best of 5 runs.
    auto percent = [] (int notes) {
        double best = 1.0e9;
        for (int run = 0; run < 12; ++run)
        {
            PluginProcessor plugin;
            std::vector<render::Note> chord;
            for (int i = 0; i < notes; ++i)
                chord.push_back ({ 0.0, 4.0, 48 + i * 3 });
            const auto start = juce::Time::getMillisecondCounterHiRes();
            renderAt (plugin, 48000.0, 512, 4.0, chord);
            best = std::min (best, (juce::Time::getMillisecondCounterHiRes() - start) / 1000.0 / 4.0 * 100.0);
        }
        return best;
    };
    const auto one = percent (1), eight = percent (8);
    std::printf ("[quality] CPU, plain sound: 1 note %.2f%%, 8 notes %.2f%% of one core (%.2f%% for each extra note)\n", one, eight, (eight - one) / 7.0);
    CHECK (eight < 4.0 * render::cpuAllowance());
}
