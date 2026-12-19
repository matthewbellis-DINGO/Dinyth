#include "helpers/render_helpers.h"
#include <catch2/catch_test_macros.hpp>
#include <cstdio>
#include <map>
#include <set>

// These play real notes through Dinyth and check what comes out.
// Set DINYTH_RENDER_DIR to a folder to also save every factory preset as a WAV file.

TEST_CASE ("A note makes a sound", "[sound]")
{
    PluginProcessor plugin;
    auto result = render::play (plugin, { { 0.0, 0.3, 60 } }, 0.3);
    CHECK (result.finite);
    CHECK (result.rms > 0.01f);
}

TEST_CASE ("Voices are freed after the release", "[sound]")
{
    PluginProcessor plugin;
    render::play (plugin, { { 0.0, 0.2, 60 }, { 0.0, 0.2, 64 } }, 2.0);
    CHECK (plugin.getActiveVoices() == 0);
}

TEST_CASE ("Poly plays chords and never uses more than 8 voices", "[sound]")
{
    PluginProcessor plugin;
    std::vector<render::Note> notes;
    for (int i = 0; i < 12; ++i)
        notes.push_back ({ 0.01 * i, 1.0, 48 + i * 2 });
    int most = 0;
    render::play (plugin, notes, 0.8, [&] (int) { most = std::max (most, plugin.getActiveVoices()); });
    CHECK (most == 8);
}

TEST_CASE ("Mono and Legato play one note at a time", "[sound]")
{
    for (auto mode : { 1.0f, 2.0f })
    {
        PluginProcessor plugin;
        render::setParam (plugin, Params::ID::voiceMode, mode);
        int most = 0;
        render::play (plugin, { { 0.0, 1.0, 48 }, { 0.2, 1.0, 52 }, { 0.4, 1.0, 55 } }, 0.8,
                      [&] (int) { most = std::max (most, plugin.getActiveVoices()); });
        // the old voices fade out quickly, so allow a short overlap
        CHECK (most <= 2);
    }
}

TEST_CASE ("The arpeggiator steps through held notes", "[sound]")
{
    PluginProcessor plugin;
    render::setParam (plugin, Params::ID::arpOn, 1.0f);
    std::set<int> heard;
    render::play (plugin, { { 0.0, 2.0, 48 }, { 0.0, 2.0, 52 }, { 0.0, 2.0, 55 } }, 2.0,
                  [&] (int) {
                      if (plugin.getArpNote() >= 0)
                          heard.insert (plugin.getArpNote());
                  });
    CHECK (heard.size() == 3);
}

TEST_CASE ("Every factory preset plays cleanly", "[sound][presets]")
{
    const auto folderPath = juce::SystemStats::getEnvironmentVariable ("DINYTH_RENDER_DIR", {});
    const juce::File folder (folderPath);
    if (folderPath.isNotEmpty())
        folder.createDirectory();

    const auto& list = factoryPresets();
    REQUIRE (list.size() > 0);
    float mostSquash = 0.0f;
    double mostDc = 0.0;
    juce::String squashWhere, dcWhere;

    for (int i = 0; i < (int) list.size(); ++i)
    {
        PluginProcessor plugin;
        plugin.presets.loadFactory (i);
        plugin.takeLimiterReductionDb();
        auto result = render::play (plugin, render::phrase(), 6.0);

        INFO ("Preset: " << list[(size_t) i].name);
        CHECK (result.finite);
        CHECK (result.rms > 0.005f);
        // The safety limiter always keeps the peak under 0 dB, so check how hard it had to work:
        // a well-made preset barely touches it
        const auto squash = plugin.takeLimiterReductionDb();
        CHECK (squash < 1.0f);
        CHECK (std::abs (result.dc) < 0.002);
        if (squash > mostSquash)
        {
            mostSquash = squash;
            squashWhere = list[(size_t) i].name;
        }
        if (std::abs (result.dc) > mostDc)
        {
            mostDc = std::abs (result.dc);
            dcWhere = list[(size_t) i].name;
        }

        if (folderPath.isNotEmpty())
        {
            const auto name = juce::String (i).paddedLeft ('0', 2) + " " + list[(size_t) i].category + " - "
                            + juce::File::createLegalFileName (list[(size_t) i].name) + ".wav";
            render::writeWav (result.audio, folder.getChildFile (name));
        }
    }
    std::printf ("[sound] presets: the limiter turned things down by at most %.2f dB (%s); biggest DC offset %.5f (%s)\n",
                 mostSquash, squashWhere.toRawUTF8(), mostDc, dcWhere.toRawUTF8());
}

TEST_CASE ("Preset names are unique and every value is a real setting", "[presets]")
{
    PluginProcessor plugin;
    std::set<juce::String> names;
    for (auto& p : factoryPresets())
    {
        INFO ("Preset: " << p.name);
        CHECK (names.insert (p.name).second);
        for (auto& [id, value] : p.values)
        {
            INFO ("Setting: " << id);
            auto* param = plugin.apvts.getParameter (id);
            REQUIRE (param != nullptr);
            const auto range = param->getNormalisableRange();
            CHECK (value >= range.start - 0.0001f);
            CHECK (value <= range.end + 0.0001f);
        }
    }
}

TEST_CASE ("Every setting at its lowest and highest stays safe", "[sound][extremes]")
{
    float worstExtreme = 0.0f;
    juce::String extremeWhere;
    PluginProcessor reference;
    for (auto* param : reference.getParameters())
    {
        auto* ranged = dynamic_cast<juce::RangedAudioParameter*> (param);
        REQUIRE (ranged != nullptr);
        for (auto normalised : { 0.0f, 1.0f })
        {
            PluginProcessor plugin;
            plugin.apvts.getParameter (ranged->getParameterID())->setValueNotifyingHost (normalised);
            plugin.takeLimiterReductionDb();
            auto result = render::play (plugin, { { 0.0, 0.5, 36 }, { 0.0, 0.5, 60 }, { 0.1, 0.4, 96 } }, 1.0);
            INFO ("Setting: " << ranged->getParameterID() << " at " << normalised);
            CHECK (result.finite);
            // The limiter hides a blow-up from the peak, so look at how hard it worked instead
            // (+12 dB of volume legitimately pushes it a few dB; a runaway filter would be 40+)
            const auto squash = plugin.takeLimiterReductionDb();
            CHECK (squash < 12.0f);
            if (squash > worstExtreme)
            {
                worstExtreme = squash;
                extremeWhere = ranged->getParameterID() + " at " + juce::String (normalised);
            }
        }
    }
    std::printf ("[sound] extremes: the limiter turned things down by at most %.1f dB (%s)\n", worstExtreme, extremeWhere.toRawUTF8());
}

TEST_CASE ("Random sounds are always safe", "[sound][presets]")
{
    float worstRandom = 0.0f;
    for (int i = 0; i < 12; ++i)
    {
        PluginProcessor plugin;
        plugin.presets.randomise();
        plugin.finishMeasuringForTests();
        plugin.takeLimiterReductionDb();
        auto result = render::play (plugin, render::phrase(), 4.0);
        INFO ("Random sound " << i << ": " << plugin.presets.getCurrentName());
        CHECK (result.finite);
        CHECK (result.rms > 0.002f);
        const auto squash = plugin.takeLimiterReductionDb();
        CHECK (squash < 0.1f); // measured and levelled like the factory sounds: the limiter has nothing to do
        worstRandom = std::max (worstRandom, squash);
    }
    std::printf ("[sound] random sounds: the limiter turned things down by at most %.2f dB\n", worstRandom);
}

TEST_CASE ("High notes stay clean (for the aliasing check)", "[sound][alias]")
{
    const auto folderPath = juce::SystemStats::getEnvironmentVariable ("DINYTH_RENDER_DIR", {});
    PluginProcessor plugin;
    render::setParam (plugin, Params::ID::cutoff, 20000.0f);
    render::setParam (plugin, Params::ID::vintage, 0.0f);
    render::setParam (plugin, Params::ID::filterEnv, 0.0f);
    render::setParam (plugin, Params::ID::resonance, 0.0f);
    render::setParam (plugin, Params::ID::subLevel, 0.0f);
    auto result = render::play (plugin, { { 0.0, 1.0, 96 } }, 1.0);
    CHECK (result.finite);
    if (folderPath.isNotEmpty())
        render::writeWav (result.audio, juce::File (folderPath).getChildFile ("alias C7 saw.wav"));

    render::setParam (plugin, Params::ID::sawLevel, 0.0f);
    render::setParam (plugin, Params::ID::pulseLevel, 1.0f);
    render::setParam (plugin, Params::ID::pulseWidth, 0.6f);
    result = render::play (plugin, { { 0.0, 1.0, 96 } }, 1.0);
    if (folderPath.isNotEmpty())
        render::writeWav (result.audio, juce::File (folderPath).getChildFile ("alias C7 pulse.wav"));
}

TEST_CASE ("A big patch runs well faster than real time", "[cpu]")
{
    PluginProcessor plugin;
    for (int i = 0; i < (int) factoryPresets().size(); ++i)
        if (factoryPresets()[(size_t) i].name == "Supersaw")
            plugin.presets.loadFactory (i);
    render::setParam (plugin, Params::ID::reverbOn, 1.0f);
    render::setParam (plugin, Params::ID::delayOn, 1.0f);
    render::setParam (plugin, Params::ID::phaserOn, 1.0f);
    render::setParam (plugin, Params::ID::tapeOn, 1.0f);
    render::setParam (plugin, Params::ID::chorusMode, 2.0f);
    std::vector<render::Note> chord;
    for (int i = 0; i < 8; ++i)
        chord.push_back ({ 0.0, 9.0, 48 + i * 3 });
    const auto start = juce::Time::getMillisecondCounterHiRes();
    render::play (plugin, chord, 10.0);
    const auto seconds = (juce::Time::getMillisecondCounterHiRes() - start) / 1000.0;
    INFO ("10 s of 8 notes x 4-voice stack with every effect took " << seconds << " s");
    WARN ("CPU: 10 s of the heaviest patch rendered in " << seconds << " s (" << (seconds * 10.0) << "% of one core)");
    CHECK (seconds < 2.0 * render::cpuAllowance()); // 20% of one core, on a slow machine, for the heaviest patch there is
}

TEST_CASE ("Switching Hold off stops a held arp", "[sound]")
{
    PluginProcessor plugin;
    render::setParam (plugin, Params::ID::arpOn, 1.0f);
    render::setParam (plugin, Params::ID::arpHold, 1.0f);
    int noteAtEnd = 0;
    render::play (plugin, { { 0.0, 0.5, 48 }, { 0.0, 0.5, 55 } }, 2.0, [&] (int block) {
        if (block == 100) // about 1 s in, after the keys were let go
            render::setParam (plugin, Params::ID::arpHold, 0.0f);
        noteAtEnd = plugin.getArpNote();
    });
    CHECK (noteAtEnd == -1);
}
