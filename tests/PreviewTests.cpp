#include "helpers/render_helpers.h"
#include <catch2/catch_test_macros.hpp>
#include <set>

// Tempo sync with the song playing (like Waveform pressing play), and the audio previews.
// Set DINYTH_PREVIEW_DIR to a folder to render the previews.

namespace
{
    constexpr double bpm = 124.0;
    constexpr double beat = 60.0 / bpm;
    constexpr double bar = beat * 4.0;

    // C#m - A - E - B, the progression of Matthew's remix key
    const int chords[4][3] = { { 61, 64, 68 }, { 61, 64, 69 }, { 59, 64, 68 }, { 59, 63, 66 } };
    const int roots[4] = { 37, 33, 40, 35 };

    std::vector<render::Note> heldChords (double start, int transpose = 0)
    {
        std::vector<render::Note> n;
        for (int c = 0; c < 4; ++c)
            for (int i = 0; i < 3; ++i)
                n.push_back ({ start + c * bar, bar - 0.05, chords[c][i] + transpose, 0.75f });
        return n;
    }

    std::vector<render::Note> offbeatChords (double start)
    {
        std::vector<render::Note> n;
        for (int c = 0; c < 4; ++c)
            for (int b = 0; b < 4; ++b)
                for (int i = 0; i < 3; ++i)
                    n.push_back ({ start + c * bar + b * beat + beat * 0.5, beat * 0.4, chords[c][i], 0.8f });
        return n;
    }

    // An eighth-note riff that follows the chords
    std::vector<render::Note> riff (double start, int transpose = 0)
    {
        std::vector<render::Note> n;
        const int shape[8] = { 0, 1, 2, 1, 0, 2, 1, 2 };
        for (int c = 0; c < 4; ++c)
            for (int s = 0; s < 8; ++s)
            {
                const auto note = chords[c][shape[s]] + transpose;
                n.push_back ({ start + c * bar + s * beat * 0.5, beat * 0.45, note, s % 2 == 0 ? 0.9f : 0.7f });
            }
        return n;
    }

    // A melody with long notes (for leads)
    std::vector<render::Note> melody (double start)
    {
        const int notes[8] = { 68, 66, 64, 61, 64, 66, 68, 71 };
        const double lengths[8] = { 1.5, 0.5, 1.0, 1.0, 1.5, 0.5, 1.5, 2.5 };
        std::vector<render::Note> n;
        double t = start;
        for (int i = 0; i < 8; ++i)
        {
            n.push_back ({ t, lengths[i] * beat * 1.02, notes[i], 0.85f }); // slight overlap, for legato
            t += lengths[i] * beat;
        }
        return n;
    }

    // A bassline in eighths on the roots
    std::vector<render::Note> bassline (double start)
    {
        std::vector<render::Note> n;
        const int pattern[8] = { 0, 0, 12, 0, 0, 12, 0, 7 };
        for (int c = 0; c < 4; ++c)
            for (int s = 0; s < 8; ++s)
                n.push_back ({ start + c * bar + s * beat * 0.5, beat * 0.4, roots[c] + 12 + pattern[s], s % 2 == 0 ? 0.95f : 0.7f });
        return n;
    }

    int presetIndex (const juce::String& name)
    {
        const auto& list = factoryPresets();
        for (int i = 0; i < (int) list.size(); ++i)
            if (list[(size_t) i].name == name)
                return i;
        return -1;
    }
}

TEST_CASE ("Tempo sync works with the song playing", "[sound][sync]")
{
    // The arp follows the song's grid: at 124 BPM in 1/16ths, notes change every ~121 ms
    PluginProcessor plugin;
    render::setParam (plugin, Params::ID::arpOn, 1.0f);
    render::SongPlayHead song;
    std::set<int> heard;
    int changes = 0, last = -1;
    auto result = render::play (plugin, { { 0.0, 2.0, 48 }, { 0.0, 2.0, 52 }, { 0.0, 2.0, 55 } }, 2.0, [&] (int) {
        const auto n = plugin.getArpNote();
        if (n >= 0)
            heard.insert (n);
        if (n >= 0 && n != last)
            ++changes;
        last = n;
    }, &song);
    CHECK (result.finite);
    CHECK (heard.size() == 3);
    CHECK (changes > 8);

    // Synced LFO, delay and pump all run with the song playing
    PluginProcessor synced;
    for (auto [id, v] : std::vector<std::pair<const char*, float>> {
             { Params::ID::lfoSync, 1.0f }, { Params::ID::lfoFilter, 0.6f }, { Params::ID::delayOn, 1.0f },
             { Params::ID::pumpOn, 1.0f }, { Params::ID::reverbOn, 1.0f } })
        render::setParam (synced, id, v);
    render::SongPlayHead song2;
    auto r2 = render::play (synced, { { 0.0, 3.0, 48 } }, 4.0, {}, &song2);
    CHECK (r2.finite);
    CHECK (r2.peak <= 1.0f);
    CHECK (r2.rms > 0.005f);
}

TEST_CASE ("Audio previews", "[preview]")
{
    const auto folderPath = juce::SystemStats::getEnvironmentVariable ("DINYTH_PREVIEW_DIR", {});
    if (folderPath.isEmpty())
        return; // only when asked for
    const juce::File folder (folderPath);
    folder.createDirectory();

    enum Kind { chordsHeld, chordsOffbeat, riffHigh, lead, bass, arp };
    struct Item { const char* name; Kind kind; };
    const std::vector<Item> items {
        // Blossoms
        { "Icicle Riff", riffHigh }, { "Synth Harpsichord", riffHigh }, { "Combo Organ", chordsHeld },
        { "OB Brass", chordsHeld }, { "Indie Disco Keys", chordsOffbeat },
        // A tour of the rest
        { "Currents Wobble", chordsHeld }, { "Fremantle Brass", chordsHeld }, { "Sunset Strings", chordsHeld },
        { "Juno Pluck", riffHigh }, { "Glide Lead", lead }, { "Acid Line", bass }, { "Rolling House", bass },
        { "Arp Sparkle", arp }, { "Supersaw", chordsHeld }, { "Dream Wash", chordsHeld }, { "Laser Zap", riffHigh },
    };

    for (size_t i = 0; i < items.size(); ++i)
    {
        const auto index = presetIndex (items[i].name);
        INFO ("Preset: " << items[i].name);
        REQUIRE (index >= 0);

        PluginProcessor plugin;
        plugin.presets.loadFactory (index);
        std::vector<render::Note> notes;
        switch (items[i].kind)
        {
            case chordsHeld: notes = heldChords (0.0); break;
            case chordsOffbeat: notes = offbeatChords (0.0); break;
            case riffHigh: notes = riff (0.0); break;
            case lead: notes = melody (0.0); break;
            case bass: notes = bassline (0.0); break;
            case arp: notes = heldChords (0.0, -12); break;
        }
        render::SongPlayHead song;
        auto result = render::play (plugin, notes, bar * 4.0 + 2.5, {}, &song);
        CHECK (result.finite);
        CHECK (result.peak <= 1.0f);
        render::writeWav (result.audio, folder.getChildFile (juce::String (i).paddedLeft ('0', 2) + " " + items[i].name + ".wav"));
    }
}
