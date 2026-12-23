#include "helpers/test_helpers.h"
#include "helpers/render_helpers.h"
#include <PluginProcessor.h>
#include <catch2/catch_test_macros.hpp>
#include <map>

// Everything the plugin keeps must survive the DAW saving and reopening the project.
// Add a check here for every new thing that's saved.

namespace
{
    void reopen (PluginProcessor& original, PluginProcessor& reopened)
    {
        juce::MemoryBlock saved;
        original.getStateInformation (saved);
        reopened.setStateInformation (saved.getData(), (int) saved.getSize());
    }
}

TEST_CASE ("The window's size survives saving and reopening", "[state]")
{
    PluginProcessor original;
    original.setEditorSize (1000, 700);

    PluginProcessor reopened;
    reopen (original, reopened);
    CHECK (reopened.getEditorSize() == juce::Point<int> (1000, 700));
}

TEST_CASE ("The sound and the preset name survive saving and reopening", "[state]")
{
    PluginProcessor original;
    original.presets.loadFactory ((int) factoryPresets().size() - 1);
    render::setParam (original, Params::ID::cutoff, 1234.0f);
    render::setParam (original, Params::ID::chorusMode, 2.0f);

    PluginProcessor reopened;
    reopen (original, reopened);
    CHECK (reopened.presets.getCurrentName() == original.presets.getCurrentName());
    CHECK (std::abs (reopened.apvts.getRawParameterValue (Params::ID::cutoff)->load() - 1234.0f) < 1.0f);
    CHECK (juce::roundToInt (reopened.apvts.getRawParameterValue (Params::ID::chorusMode)->load()) == 2);
}

TEST_CASE ("A saved user preset loads back exactly", "[state][presets]")
{
    // Into a scratch folder, never the real Documents\Dinyth\Presets
    const auto scratch = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("DinythTestPresets");
    scratch.deleteRecursively();
    PresetManager::setUserFolderForTests (scratch);
    PluginProcessor plugin;
    plugin.presets.randomise();
    plugin.finishMeasuringForTests();
    std::map<juce::String, float> before;
    for (auto* param : plugin.getParameters())
        if (auto* p = dynamic_cast<juce::RangedAudioParameter*> (param))
            before[p->getParameterID()] = p->getValue();
    const auto levelBefore = plugin.presets.getLevelDb();
    REQUIRE (plugin.presets.saveUser ("Dinyth Test Preset"));

    plugin.presets.loadInit();
    const auto file = PresetManager::userFolder().getChildFile (juce::String ("Dinyth Test Preset") + PresetManager::fileExtension);
    REQUIRE (plugin.presets.loadUserFile (file));
    for (auto* param : plugin.getParameters())
        if (auto* p = dynamic_cast<juce::RangedAudioParameter*> (param))
        {
            INFO ("Setting: " << p->getParameterID());
            CHECK (std::abs (p->getValue() - before[p->getParameterID()]) < 0.0001f);
        }
    CHECK (std::abs (plugin.presets.getLevelDb() - levelBefore) < 0.001f); // the preset's own level comes back too
    scratch.deleteRecursively();
    PresetManager::setUserFolderForTests ({});
}

TEST_CASE ("The preset's level survives saving and reopening the project", "[state][presets]")
{
    PluginProcessor plugin;
    plugin.presets.loadFactory (5);
    const auto level = plugin.presets.getLevelDb();
    juce::MemoryBlock data;
    plugin.getStateInformation (data);
    PluginProcessor reopened;
    reopened.setStateInformation (data.getData(), (int) data.getSize());
    CHECK (std::abs (reopened.presets.getLevelDb() - level) < 0.001f);
}

TEST_CASE ("Bad saved data is ignored", "[state]")
{
    PluginProcessor plugin;
    const char junk[] = "not a saved state";
    plugin.setStateInformation (junk, (int) sizeof (junk));
    CHECK (plugin.getEditorSize() == juce::Point<int> (1100, 720));
}

TEST_CASE ("Your own sound with a factory sound's name never gets mixed up with it", "[state][presets]")
{
    const auto folder = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("DinythNameClash");
    folder.deleteRecursively();
    PresetManager::setUserFolderForTests (folder);

    PluginProcessor plugin;
    render::setParam (plugin, Params::ID::cutoff, 777.0f);
    REQUIRE (plugin.presets.saveUser ("Init")); // a user sound called "Init"
    const auto all = plugin.presets.allPresets();
    int factoryInit = -1, userInit = -1;
    for (int i = 0; i < (int) all.size(); ++i)
        if (all[(size_t) i].name == "Init")
            (all[(size_t) i].factoryIndex >= 0 ? factoryInit : userInit) = i;
    REQUIRE ((factoryInit >= 0 && userInit >= 0));
    CHECK (plugin.presets.isCurrent (all[(size_t) userInit]));
    CHECK (! plugin.presets.isCurrent (all[(size_t) factoryInit]));

    // Next goes on from your sound, not from the factory one
    plugin.presets.next();
    const auto expected = userInit + 1 < (int) all.size() ? all[(size_t) userInit + 1].name : all[0].name;
    CHECK (plugin.presets.getCurrentName() == expected);

    // Saved and reopened, it's still yours
    plugin.presets.loadEntry (all[(size_t) userInit]);
    juce::MemoryBlock saved;
    plugin.getStateInformation (saved);
    PluginProcessor reopened;
    reopened.setStateInformation (saved.getData(), (int) saved.getSize());
    CHECK (reopened.presets.isCurrent (reopened.presets.allPresets()[(size_t) userInit]));

    PresetManager::setUserFolderForTests ({});
    folder.deleteRecursively();
}

TEST_CASE ("Every setting typed as text in the host reads back as the same setting", "[state][params]")
{
    // Hosts let you type a value ("200 Hz", "35 ms", "Off"): what you type, in the form Dinyth
    // shows it, must give that same setting back
    PluginProcessor plugin;
    int checked = 0;
    for (auto* p : plugin.getParameters())
    {
        if (dynamic_cast<juce::AudioParameterFloat*> (p) == nullptr)
            continue;
        auto* f = static_cast<juce::RangedAudioParameter*> (p); // (getText is public here)
        for (int step = 0; step <= 20; ++step)
        {
            const auto position = (float) step / 20.0f;
            const auto shown = f->getText (position, 100);
            const auto back = f->getValueForText (shown);
            INFO (f->getParameterID() << ": shown as \"" << shown << "\" read back as \"" << f->getText (back, 100) << "\"");
            CHECK (f->getText (back, 100) == shown);
            ++checked;
        }
    }
    CHECK (checked > 500);
}

TEST_CASE ("Settings are only ever added, never changed or removed", "[state][params]")
{
    // Projects and presets store settings by ID, and factory presets store only what differs
    // from the defaults. So an ID, range, default or choice list must never change once it's out:
    // tests/reference/parameters.csv lists them all, and only new lines at the end may be added
    // (DINYTH_UPDATE_PARAMETERS=1 adds them).
    PluginProcessor plugin;
    juce::StringArray now;
    for (auto* p : plugin.getParameters())
    {
        auto* r = dynamic_cast<juce::RangedAudioParameter*> (p);
        REQUIRE (r != nullptr);
        const auto& range = r->getNormalisableRange();
        juce::String line;
        line << r->getParameterID() << "," << r->getName (100) << "," << juce::String (range.start, 4) << ","
             << juce::String (range.end, 4) << "," << juce::String (range.skew, 5) << ","
             << juce::String (r->convertFrom0to1 (r->getDefaultValue()), 4);
        if (auto* c = dynamic_cast<juce::AudioParameterChoice*> (p))
            line << "," << c->choices.joinIntoString ("|");
        now.add (line);
    }
    const auto file = juce::File (__FILE__).getSiblingFile ("reference").getChildFile ("parameters.csv");
    juce::StringArray saved;
    saved.addLines (file.loadFileAsString());
    saved.removeEmptyStrings();
    const auto update = juce::SystemStats::getEnvironmentVariable ("DINYTH_UPDATE_PARAMETERS", {}).isNotEmpty();
    if (saved.isEmpty() && ! update)
        FAIL ("tests/reference/parameters.csv is missing");
    for (int i = 0; i < saved.size(); ++i)
    {
        INFO ("Line " << (i + 1) << " was \"" << saved[i] << "\", now \"" << (i < now.size() ? now[i] : juce::String ("(missing)")) << "\"");
        CHECK ((i < now.size() && now[i] == saved[i]));
    }
    if (now.size() > saved.size())
    {
        if (update)
        {
            for (int i = saved.size(); i < now.size(); ++i)
                saved.add (now[i]);
            file.replaceWithText (saved.joinIntoString ("\n") + "\n");
        }
        else
            FAIL ("New settings aren't in tests/reference/parameters.csv yet: run with DINYTH_UPDATE_PARAMETERS=1");
    }
}

TEST_CASE ("Reopening a project keeps its level, and switching Poly, Mono or the arp never changes it", "[state][presets]")
{
    // The level belongs to the preset: only loading a preset (or Random) sets it. Switching the
    // voice mode or the arp, or reopening the project, leaves it alone, even on a sound you've
    // made darker on purpose (that used to be "measured" back up, by as much as 24 dB).
    int strings = -1;
    for (int i = 0; i < (int) factoryPresets().size(); ++i)
        if (factoryPresets()[(size_t) i].name == "Sunset Strings")
            strings = i;
    REQUIRE (strings >= 0);
    PluginProcessor plugin;
    plugin.presets.loadFactory (strings);
    render::setParam (plugin, Params::ID::cutoff, 150.0f); // darker, on purpose
    const auto ownLevel = plugin.presets.getLevelDb();
    juce::MemoryBlock saved;
    plugin.getStateInformation (saved);

    PluginProcessor reopened;
    reopened.setStateInformation (saved.getData(), (int) saved.getSize());
    reopened.finishMeasuringForTests();
    CHECK (juce::exactlyEqual (reopened.presets.getLevelDb(), ownLevel));

    for (auto [id, value] : std::vector<std::pair<const char*, float>> { { Params::ID::voiceMode, 1.0f }, { Params::ID::voiceMode, 0.0f },
                                                                         { Params::ID::voiceMode, 2.0f }, { Params::ID::arpOn, 1.0f },
                                                                         { Params::ID::arpOn, 0.0f }, { Params::ID::voiceMode, 0.0f } })
    {
        render::setParam (reopened, id, value);
        render::play (reopened, { { 0.0, 0.2, 60 } }, 0.3);
        reopened.finishMeasuringForTests();
        INFO (id << " = " << value);
        CHECK (juce::exactlyEqual (reopened.presets.getLevelDb(), ownLevel));
    }
}

TEST_CASE ("A Random sound never replaces a preset you picked after pressing it", "[state][presets]")
{
    // Random arrives a moment later (it's measured first). Picking a preset in that moment wins.
    PluginProcessor plugin, expected;
    const auto pick = (int) factoryPresets().size() / 2;
    expected.presets.loadFactory (pick);
    plugin.presets.randomise();
    plugin.presets.loadFactory (pick);
    plugin.finishMeasuringForTests();
    CHECK (plugin.presets.getCurrentName() == factoryPresets()[(size_t) pick].name);
    CHECK (juce::exactlyEqual (plugin.presets.getLevelDb(), expected.presets.getLevelDb()));
    for (auto* param : plugin.getParameters())
        if (auto* p = dynamic_cast<juce::RangedAudioParameter*> (param))
        {
            INFO ("Setting: " << p->getParameterID());
            CHECK (juce::exactlyEqual (p->getValue(), expected.apvts.getParameter (p->getParameterID())->getValue()));
        }

    // Pressing Random again after picking still works
    plugin.presets.randomise();
    plugin.finishMeasuringForTests();
    CHECK (plugin.presets.getCurrentName().startsWith ("Random"));
}

TEST_CASE ("Pressing Random over and over always brings new sounds", "[state][presets]")
{
    // Ten impatient presses a second for 6 seconds. Sounds must keep coming: a press may never
    // throw away the one that's on its way.
    PluginProcessor plugin;
    juce::StringArray arrived;
    const auto started = juce::Time::getMillisecondCounterHiRes();
    double first = 0.0;
    for (int press = 0; press < 60; ++press)
    {
        plugin.presets.randomise();
        for (int tick = 0; tick < 2; ++tick) // (the screen's 20 Hz timer)
        {
            juce::Thread::sleep (50);
            plugin.collectRandomForTests();
        }
        const auto name = plugin.presets.getCurrentName();
        if (name.startsWith ("Random") && ! arrived.contains (name))
        {
            arrived.add (name);
            if (arrived.size() == 1)
                first = juce::Time::getMillisecondCounterHiRes() - started;
        }
    }
    std::printf ("[state] Random pressed 60 times in 6 s: %d new sounds, the first after %.0f ms\n", arrived.size(), first);
    CHECK (arrived.size() >= 2);

    // Left alone for a while it has some ready, and the next press brings one at once
    const auto giveUp = juce::Time::getMillisecondCounterHiRes() + 60000.0;
    while (plugin.randomSoundsReadyForTests() < 2 && juce::Time::getMillisecondCounterHiRes() < giveUp)
    {
        juce::Thread::sleep (20);
        plugin.collectRandomForTests();
    }
    const auto before = plugin.presets.getCurrentName();
    plugin.presets.randomise();
    CHECK (plugin.presets.getCurrentName() != before);
    CHECK_FALSE (plugin.isMakingRandom());
    CHECK (plugin.presets.getCurrentName().startsWith ("Random"));
}

TEST_CASE ("A broken level in a preset file or a project never silences Dinyth", "[state][presets]")
{
    const auto scratch = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("DinythBadLevels");
    scratch.deleteRecursively();
    PresetManager::setUserFolderForTests (scratch);
    PluginProcessor maker;
    REQUIRE (maker.presets.saveUser ("Broken"));
    const auto file = PresetManager::userFileFor ("Broken");
    auto xml = juce::parseXML (file);
    REQUIRE (xml != nullptr);

    auto check = [] (PluginProcessor& plugin) {
        const auto level = plugin.presets.getLevelDb();
        CHECK (std::isfinite (level));
        CHECK (level >= -30.0f);
        CHECK (level <= 24.0f);
        auto r = render::play (plugin, render::phrase(), 4.0);
        CHECK (r.finite);
        CHECK (r.rms > 1.0e-4f); // not silent
        CHECK (r.peak <= 1.0f);
    };

    for (auto* bad : { "inf", "-inf", "nan", "1e30", "-1e30", "banana" })
    {
        INFO ("level=\"" << bad << "\"");
        xml->setAttribute ("level", bad);
        REQUIRE (xml->writeTo (file));
        PluginProcessor plugin;
        plugin.presets.loadUserFile (file);
        check (plugin);

        // The same in a project
        juce::MemoryBlock data;
        maker.getStateInformation (data);
        auto state = PluginProcessor::getXmlFromBinary (data.getData(), (int) data.getSize());
        REQUIRE (state != nullptr);
        state->setAttribute ("presetLevel", bad);
        juce::MemoryBlock broken;
        PluginProcessor::copyXmlToBinary (*state, broken);
        PluginProcessor reopened;
        reopened.setStateInformation (broken.getData(), (int) broken.getSize());
        check (reopened);
    }
    PresetManager::setUserFolderForTests ({});
    scratch.deleteRecursively();
}
