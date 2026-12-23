#include "helpers/render_helpers.h"
#include <catch2/catch_test_macros.hpp>
#include <juce_dsp/juce_dsp.h>
#include <cstdio>

// Levels and timing the host relies on: preset loudness, headroom for full chords, the Volume
// knob staying yours, reported latency and tail length, and reference numbers for every preset
// so an accidental change in the sound shows up.

namespace
{
    constexpr double targetLoudness = LevelMeter::targetDb; // dB, the loudest 300 ms of the test phrase

    double loudest300ms (const juce::AudioBuffer<float>& audio, double rate) { return LevelMeter::loudestDb (audio, rate); }

    double peakDb (const juce::AudioBuffer<float>& audio)
    {
        return 20.0 * std::log10 (std::max (audio.getMagnitude (0, 0, audio.getNumSamples()), audio.getMagnitude (1, 0, audio.getNumSamples())) + 1.0e-30);
    }

    double centroid (const juce::AudioBuffer<float>& audio, double rate)
    {
        // Brightness from the average spectrum of 4096-sample frames
        constexpr int order = 12, size = 1 << order;
        juce::dsp::FFT fft (order);
        juce::dsp::WindowingFunction<float> window ((size_t) size, juce::dsp::WindowingFunction<float>::hann, false);
        std::vector<float> frame ((size_t) size * 2);
        std::vector<double> power ((size_t) size / 2, 0.0);
        for (int start = 0; start + size <= audio.getNumSamples(); start += size / 2)
        {
            for (int i = 0; i < size; ++i)
                frame[(size_t) i] = 0.5f * (audio.getSample (0, start + i) + audio.getSample (1, start + i));
            std::fill (frame.begin() + size, frame.end(), 0.0f);
            window.multiplyWithWindowingTable (frame.data(), (size_t) size);
            fft.performFrequencyOnlyForwardTransform (frame.data());
            for (int k = 0; k < size / 2; ++k)
                power[(size_t) k] += (double) frame[(size_t) k] * frame[(size_t) k];
        }
        double sum = 0.0, weighted = 0.0;
        for (int k = 1; k < size / 2 && k * rate / size < 16000.0; ++k)
        {
            sum += power[(size_t) k];
            weighted += power[(size_t) k] * k * rate / size;
        }
        return sum > 0.0 ? weighted / sum : 0.0;
    }

    struct Measure
    {
        double loudness, peak, brightness, squash;
    };

    Measure measurePreset (int index)
    {
        PluginProcessor plugin;
        plugin.presets.loadFactory (index);
        plugin.takeLimiterReductionDb();
        auto r = render::play (plugin, render::phrase(), 6.0);
        return { loudest300ms (r.audio, render::sampleRate), peakDb (r.audio), centroid (r.audio, render::sampleRate),
                 plugin.takeLimiterReductionDb() };
    }

    juce::File referenceFile()
    {
        return juce::File (__FILE__).getSiblingFile ("reference").getChildFile ("presets.csv");
    }
}

TEST_CASE ("Every preset sits at the same loudness", "[levels][presets]")
{
    double lowest = 200.0, highest = -200.0;
    juce::String quietest, loudest;
    for (int i = 0; i < (int) factoryPresets().size(); ++i)
    {
        const auto m = measurePreset (i);
        const auto& name = factoryPresets()[(size_t) i].name;
        if (juce::SystemStats::getEnvironmentVariable ("DINYTH_VERBOSE", {}).isNotEmpty())
            std::printf ("    loudness %s|%.3f\n", name.toRawUTF8(), m.loudness);
        INFO (name << ": " << m.loudness << " dB");
        CHECK (std::abs (m.loudness - targetLoudness) <= 1.0);
        CHECK (m.squash < 0.1f);
        if (m.loudness < lowest)
        {
            lowest = m.loudness;
            quietest = name;
        }
        if (m.loudness > highest)
        {
            highest = m.loudness;
            loudest = name;
        }
    }
    std::printf ("[levels] presets from %.1f dB (%s) to %.1f dB (%s), target %.1f\n", lowest, quietest.toRawUTF8(),
                 highest, loudest.toRawUTF8(), targetLoudness);
}

TEST_CASE ("A full 8-note chord at full velocity never needs the limiter", "[levels][presets]")
{
    // Every preset with the arp off, so the chord really is 8 notes. A Poly preset must fit it
    // without the limiter. A mono preset (a bass or a lead) switched to Poly gets louder with
    // 8 notes, as on any synth (the level is the preset's, nothing re-measures it): there the
    // limiter has to catch it cleanly, never letting anything past its ceiling.
    // (Round 6 asked every preset to fit without the limiter even when switched to Poly. That
    // only passed because switching re-measured the level, which turned out to undo your own
    // edits, by up to 24 dB. Without it one mono bass, Rolling House, which pumps, needs 6.6 dB
    // of limiting as a Poly chord. Mono presets are now checked for a clean catch instead.)
    float worst = 0.0f, worstMono = 0.0f;
    juce::String where, whereMono;
    for (int i = 0; i < (int) factoryPresets().size(); ++i)
    {
        PluginProcessor plugin;
        plugin.presets.loadFactory (i);
        const auto mono = juce::roundToInt (plugin.apvts.getRawParameterValue (Params::ID::voiceMode)->load()) != 0;
        render::setParam (plugin, Params::ID::voiceMode, 0.0f);
        render::setParam (plugin, Params::ID::arpOn, 0.0f);
        plugin.finishMeasuringForTests();
        plugin.takeLimiterReductionDb();
        std::vector<render::Note> chord;
        for (int n = 0; n < 8; ++n)
            chord.push_back ({ 0.0, 2.0, 48 + n * 3, 1.0f });
        auto r = render::play (plugin, chord, 3.5);
        const auto squash = plugin.takeLimiterReductionDb();
        if (juce::SystemStats::getEnvironmentVariable ("DINYTH_VERBOSE", {}).isNotEmpty())
            std::printf ("    chord %s|%.3f%s\n", factoryPresets()[(size_t) i].name.toRawUTF8(), squash, mono ? " (mono preset)" : "");
        INFO (factoryPresets()[(size_t) i].name << (mono ? " (a mono preset, switched to Poly)" : ""));
        CHECK (r.peak <= dsp::Limiter::ceiling + 1.0e-4f);
        if (mono)
        {
            CHECK (squash < 8.0f);
            if (squash > worstMono)
            {
                worstMono = squash;
                whereMono = factoryPresets()[(size_t) i].name;
            }
        }
        else
        {
            CHECK (squash < 0.5f);
            if (squash > worst)
            {
                worst = squash;
                where = factoryPresets()[(size_t) i].name;
            }
        }
    }
    std::printf ("[levels] 8-note full-velocity chords: the limiter worked %.2f dB at most on Poly presets (%s), %.2f dB on mono ones switched to Poly (%s)\n",
                 worst, where.toRawUTF8(), worstMono, whereMono.toRawUTF8());
}

TEST_CASE ("Changing preset never moves your Volume knob", "[levels][presets]")
{
    PluginProcessor plugin;
    render::setParam (plugin, Params::ID::masterVolume, -7.0f);
    for (int i = 0; i < (int) factoryPresets().size(); ++i)
    {
        plugin.presets.loadFactory (i);
        auto* volume = plugin.apvts.getParameter (Params::ID::masterVolume);
        INFO (factoryPresets()[(size_t) i].name);
        CHECK (std::abs (volume->convertFrom0to1 (volume->getValue()) + 7.0f) < 0.01f);
    }
    plugin.presets.randomise();
    plugin.finishMeasuringForTests();
    auto* volume = plugin.apvts.getParameter (Params::ID::masterVolume);
    CHECK (std::abs (volume->convertFrom0to1 (volume->getValue()) + 7.0f) < 0.01f);
}

TEST_CASE ("The latency Dinyth reports is the delay you actually get", "[levels][tempo]")
{
    for (auto rate : { 44100.0, 48000.0, 96000.0 })
    {
        PluginProcessor plugin;
        render::setParam (plugin, Params::ID::aAttack, 0.001f);
        render::setParam (plugin, Params::ID::cutoff, 20000.0f);
        plugin.setPlayConfigDetails (0, 2, rate, 512);
        plugin.prepareToPlay (rate, 512);
        juce::AudioBuffer<float> buffer (2, 512);
        int onset = -1;
        for (int b = 0; b < 4 && onset < 0; ++b)
        {
            buffer.clear();
            juce::MidiBuffer midi;
            if (b == 0)
                midi.addEvent (juce::MidiMessage::noteOn (1, 60, 1.0f), 100);
            plugin.processBlock (buffer, midi);
            for (int i = 0; i < 512 && onset < 0; ++i)
                if (std::abs (buffer.getSample (0, i)) > 0.001f)
                    onset = b * 512 + i;
        }
        INFO (rate << " Hz: sound starts at sample " << onset << ", reported latency " << plugin.getLatencySamples());
        REQUIRE (onset > 0);
        // The 1 ms attack takes a few samples to reach the threshold
        CHECK (std::abs (onset - 100 - plugin.getLatencySamples()) <= 4);
    }
}

TEST_CASE ("The reported tail covers what really rings on", "[levels]")
{
    // Long delay and reverb: after the note, the sound must be gone within the tail it reports
    for (auto [feedback, size] : std::vector<std::pair<float, float>> { { 0.3f, 0.3f }, { 0.7f, 0.9f }, { 0.9f, 1.0f } })
    {
        PluginProcessor plugin;
        for (auto [id, v] : std::vector<std::pair<const char*, float>> {
                 { Params::ID::delayOn, 1.0f }, { Params::ID::delayFeedback, feedback }, { Params::ID::delayTime, 7.0f },
                 { Params::ID::reverbOn, 1.0f }, { Params::ID::reverbSize, size }, { Params::ID::aRelease, 0.05f } })
            render::setParam (plugin, id, v);
        const auto tail = plugin.getTailLengthSeconds();
        // At 60 BPM (the slowest echoes the tail allows for), and for the whole tail it reports
        render::SongPlayHead song;
        song.bpm = 60.0;
        song.playing = false;
        auto r = render::play (plugin, { { 0.0, 0.2, 60, 1.0f } }, 0.3 + tail + 1.0, {}, &song);
        // Find the last moment the sound is above -80 dB
        int last = 0;
        for (int i = 0; i < r.audio.getNumSamples(); ++i)
            if (std::abs (r.audio.getSample (0, i)) > 1.0e-4f)
                last = i;
        const auto rings = last / render::sampleRate - 0.2;
        std::printf ("[levels] tail: feedback %.1f, size %.1f rings %.1f s, reports %.1f s\n", feedback, size, rings, tail);
        INFO ("Feedback " << feedback << ", size " << size << ": rings " << rings << " s, reports " << tail << " s");
        CHECK (rings <= tail);
        CHECK (rings >= 0.25 * tail); // and not so long that the host works for nothing
    }
}

TEST_CASE ("The reported tail follows the song's tempo", "[levels][tempo]")
{
    // The echoes are note values, so at 160 BPM they die away much sooner than at 60. An export
    // waits for the whole reported tail: too short cuts the sound off, too long is silence.
    for (auto bpm : { 60.0, 120.0, 160.0 })
        for (auto feedback : { 0.4f, 0.8f })
        {
            PluginProcessor plugin;
            for (auto [id, v] : std::vector<std::pair<const char*, float>> {
                     { Params::ID::delayOn, 1.0f }, { Params::ID::delayFeedback, feedback }, { Params::ID::delayTime, 5.0f }, { Params::ID::aRelease, 0.05f } })
                render::setParam (plugin, id, v);
            render::SongPlayHead song;
            song.bpm = bpm;
            song.playing = true;
            render::play (plugin, {}, 0.1, {}, &song); // the host has told us the tempo
            const auto tail = plugin.getTailLengthSeconds();
            // As loud as it gets: a full chord, as hard as you can play it
            std::vector<render::Note> chord;
            for (int n = 0; n < 8; ++n)
                chord.push_back ({ 0.0, 0.2, 48 + n * 3, 1.0f });
            auto r = render::play (plugin, chord, 0.3 + tail + 1.0, {}, &song);
            int last = 0;
            for (int i = 0; i < r.audio.getNumSamples(); ++i)
                if (std::abs (r.audio.getSample (0, i)) > 1.0e-4f)
                    last = i;
            const auto rings = last / render::sampleRate - 0.2;
            std::printf ("[levels] tail at %.0f BPM, feedback %.1f: rings %.1f s, reports %.1f s\n", bpm, feedback, rings, tail);
            INFO (bpm << " BPM, feedback " << feedback << ": rings " << rings << " s, reports " << tail << " s");
            CHECK (rings <= tail);
            CHECK (rings >= 0.5 * tail);
        }
}

TEST_CASE ("Every preset still sounds like its reference", "[levels][presets][reference]")
{
    // The numbers each preset made when it was last checked by ear. An intended change to the
    // sound updates them (DINYTH_UPDATE_REFERENCE=1), in a commit that says REFERENCE CHANGE.
    const auto file = referenceFile();
    const auto update = juce::SystemStats::getEnvironmentVariable ("DINYTH_UPDATE_REFERENCE", {}).isNotEmpty();
    juce::StringArray lines;
    if (! update)
    {
        REQUIRE (file.existsAsFile());
        lines.addLines (file.loadFileAsString());
    }
    juce::String written = "name,loudness_db,peak_db,brightness_hz,limiter_db\n";
    for (int i = 0; i < (int) factoryPresets().size(); ++i)
    {
        const auto& name = factoryPresets()[(size_t) i].name;
        const auto m = measurePreset (i);
        written << name << "," << juce::String (m.loudness, 2) << "," << juce::String (m.peak, 2) << ","
                << juce::String (m.brightness, 0) << "," << juce::String (m.squash, 2) << "\n";
        if (update)
            continue;
        INFO (name);
        bool found = false;
        for (auto& line : lines)
        {
            auto cells = juce::StringArray::fromTokens (line, ",", "");
            if (cells.size() >= 5 && cells[0] == name)
            {
                found = true;
                CHECK (std::abs (m.loudness - cells[1].getDoubleValue()) < 0.3);
                CHECK (std::abs (m.peak - cells[2].getDoubleValue()) < 0.5);
                CHECK (std::abs (m.brightness / cells[3].getDoubleValue() - 1.0) < 0.03);
            }
        }
        CHECK (found);
    }
    if (update)
    {
        file.getParentDirectory().createDirectory();
        REQUIRE (file.replaceWithText (written));
        std::printf ("[levels] reference numbers written to %s\n", file.getFullPathName().toRawUTF8());
    }
}

TEST_CASE ("Random sounds come out about as loud as the factory sounds", "[levels][presets]")
{
    // Random measures each new sound and gives it a level, like the factory sounds have, so
    // pressing it never lands on something far too quiet or too loud
    double lowest = 200.0, highest = -200.0, slowest = 0.0;
    int nearTarget = 0;
    for (int i = 0; i < juce::SystemStats::getEnvironmentVariable ("DINYTH_RANDOMS", "24").getIntValue(); ++i)
    {
        PluginProcessor plugin;
        const auto started = juce::Time::getMillisecondCounterHiRes();
        plugin.presets.randomise(); // returns at once: the sound is measured in the background...
        slowest = std::max (slowest, juce::Time::getMillisecondCounterHiRes() - started);
        plugin.finishMeasuringForTests(); // ...and arrives when it's done
        const auto name = plugin.presets.getCurrentName();
        // Five plays: a sound varies from play to play (its waves start at random points), so one
        // lucky play proves nothing. Every one of them has to be in range.
        double loudness = 0.0, quietest = 200.0, loudest = -200.0;
        for (int play = 0; play < 5; ++play)
        {
            const auto now = loudest300ms (render::play (plugin, render::phrase(), 4.0).audio, render::sampleRate);
            loudness += now / 5.0;
            quietest = std::min (quietest, now);
            loudest = std::max (loudest, now);
        }
        lowest = std::min (lowest, quietest);
        highest = std::max (highest, loudest);
        // An 8-note chord at full velocity: never limited. So a sound with big peaks can sit a
        // little below the target (how much changes from chord to chord: it depends on how the
        // notes' waves line up). Never louder than the target, never far below it.
        std::vector<render::Note> chord;
        for (int n = 0; n < 8; ++n)
            chord.push_back ({ 0.0, 2.0, 48 + n * 3, 1.0f });
        plugin.takeLimiterReductionDb();
        auto c = render::play (plugin, chord, 2.5);
        const auto squash = plugin.takeLimiterReductionDb();
        const auto chordPeak = peakDb (c.audio);
        INFO (name << ": " << loudness << " dB; its 8-note chord peaks at " << chordPeak << " dB, limited by " << squash << " dB");
        CHECK (squash < 0.5f);
        CHECK (loudest < targetLoudness + 2.5);
        CHECK (quietest > targetLoudness - 6.0);
        CHECK (loudness < targetLoudness + 1.0);
        nearTarget += std::abs (loudness - targetLoudness) <= 1.5 ? 1 : 0;
    }
    CHECK (nearTarget >= 18); // most of them right at it
    std::printf ("[levels] 24 Random sounds: from %.1f to %.1f dB (target %.1f); the slowest press held the screen %.1f ms\n",
                 lowest, highest, targetLoudness, slowest);
    CHECK (slowest < 20.0); // the screen (and the host's screen) never waits for the measuring
}

TEST_CASE ("No two presets are near-copies of each other", "[levels][presets]")
{
    // Each preset's fingerprint: how loud 24 bands (30 Hz to 12 kHz) are in three parts of the
    // test phrase. Two presets' distance is the average difference, in dB (each band below
    // -50 dB of the loudest counts as -50). It can't judge taste, only catch filler.
    constexpr int bands = 24, parts = 3;
    std::vector<std::array<float, bands * parts>> prints;
    for (int i = 0; i < (int) factoryPresets().size(); ++i)
    {
        PluginProcessor plugin;
        plugin.presets.loadFactory (i);
        auto r = render::play (plugin, render::phrase(), 4.0);
        std::array<float, bands * parts> print {};
        juce::dsp::FFT fft (13);
        std::vector<float> data (16384);
        juce::dsp::WindowingFunction<float> window (8192, juce::dsp::WindowingFunction<float>::hann);
        for (int part = 0; part < parts; ++part)
        {
            std::array<double, bands> energy {};
            const auto length = r.audio.getNumSamples() / parts;
            for (int start = part * length; start + 8192 <= (part + 1) * length; start += 4096)
            {
                std::fill (data.begin(), data.end(), 0.0f);
                for (int k = 0; k < 8192; ++k)
                    data[(size_t) k] = 0.5f * (r.audio.getSample (0, start + k) + r.audio.getSample (1, start + k));
                window.multiplyWithWindowingTable (data.data(), 8192);
                fft.performFrequencyOnlyForwardTransform (data.data(), true);
                for (int k = 4; k < 4096; ++k)
                {
                    const auto band = (int) (std::log2 (k * 48000.0 / 8192.0 / 30.0) * bands / std::log2 (400.0));
                    if (band >= 0 && band < bands)
                        energy[(size_t) band] += (double) data[(size_t) k] * data[(size_t) k];
                }
            }
            for (int b = 0; b < bands; ++b)
                print[(size_t) (part * bands + b)] = (float) (10.0 * std::log10 (energy[(size_t) b] + 1.0e-12));
        }
        const auto top = *std::max_element (print.begin(), print.end());
        for (auto& v : print)
            v = std::max (-50.0f, v - top);
        prints.push_back (print);
    }
    struct Pair { float distance; juce::String names; };
    std::vector<Pair> pairs;
    for (size_t a = 0; a < prints.size(); ++a)
        for (size_t b = a + 1; b < prints.size(); ++b)
        {
            if (a == 0)
                continue; // Init is a plain starting point: simple sounds are allowed to be near it
            float sum = 0.0f;
            for (size_t k = 0; k < prints[a].size(); ++k)
                sum += std::abs (prints[a][k] - prints[b][k]);
            pairs.push_back ({ sum / (float) prints[a].size(), factoryPresets()[a].name + " / " + factoryPresets()[b].name });
        }
    std::sort (pairs.begin(), pairs.end(), [] (const Pair& a, const Pair& b) { return a.distance < b.distance; });
    for (int i = 0; i < 12; ++i)
        std::printf ("[levels] most alike: %.2f dB apart, %s\n", (double) pairs[(size_t) i].distance, pairs[(size_t) i].names.toRawUTF8());
    INFO (pairs.front().names);
    CHECK (pairs.front().distance > 2.4f);
}

TEST_CASE ("The four big knobs are safe on every preset", "[levels][presets]")
{
    // Turned all the way, a macro changes the sound but never blasts it, loses it, or leans on
    // the limiter. (How far each may move the loudness, in dB: a cymbal is nearly all treble, so
    // Tone up and Character thin it out more than anything else.)
    struct Turn { const char* id; float value, down, up; };
    const Turn turns[] = { { Params::ID::macroTone, -1.0f, -20.0f, 4.0f }, { Params::ID::macroTone, 1.0f, -11.5f, 7.0f }, { Params::ID::macroMotion, 1.0f, -4.0f, 4.0f },
                           { Params::ID::macroSpace, 1.0f, -3.0f, 6.0f }, { Params::ID::macroCharacter, 1.0f, -8.0f, 3.5f } };
    for (int i = 0; i < (int) factoryPresets().size(); ++i)
    {
        PluginProcessor plain;
        plain.presets.loadFactory (i);
        const auto before = loudest300ms (render::play (plain, render::phrase(), 4.0).audio, render::sampleRate);
        for (auto& turn : turns)
        {
            PluginProcessor plugin;
            plugin.presets.loadFactory (i);
            render::setParam (plugin, turn.id, turn.value);
            const auto after = loudest300ms (render::play (plugin, render::phrase(), 4.0).audio, render::sampleRate);
            const auto change = after - before;
            const auto limited = plugin.takeLimiterReductionDb();
            INFO (factoryPresets()[(size_t) i].name << ", " << turn.id << " " << turn.value << ": " << change << " dB, limited by " << limited << " dB");
            CHECK (change > turn.down);
            CHECK (change < turn.up);
            CHECK (limited < 1.0f);
        }
    }
}

TEST_CASE ("Every preset that isn't an organ answers to how hard you play", "[levels][presets]")
{
    for (int i = 0; i < (int) factoryPresets().size(); ++i)
    {
        const auto& preset = factoryPresets()[(size_t) i];
        if (preset.name.contains ("Organ"))
            continue; // a real one doesn't either
        auto at = [&] (float velocity) {
            PluginProcessor plugin;
            plugin.presets.loadFactory (i);
            return loudest300ms (render::play (plugin, { { 0.0, 1.5, 60, velocity } }, 2.0).audio, render::sampleRate);
        };
        const auto change = at (1.0f) - at (0.25f);
        INFO (preset.name << ": " << change << " dB from soft to hard");
        CHECK (change > 1.8);
    }
}
