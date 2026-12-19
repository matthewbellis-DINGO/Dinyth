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

TEST_CASE ("Reopening a project keeps its level, and switching to Poly re-measures it", "[state][presets]")
{
    // A mono bass at its own level, saved and reopened: the same level (no re-measuring).
    // Then switched to Poly: measured again in the background, so chords don't come out too loud.
    int rolling = -1;
    for (int i = 0; i < (int) factoryPresets().size(); ++i)
        if (factoryPresets()[(size_t) i].name == "Rolling House")
            rolling = i;
    REQUIRE (rolling >= 0);
    PluginProcessor plugin;
    plugin.presets.loadFactory (rolling);
    const auto ownLevel = plugin.presets.getLevelDb();
    juce::MemoryBlock saved;
    plugin.getStateInformation (saved);

    PluginProcessor reopened;
    reopened.setStateInformation (saved.getData(), (int) saved.getSize());
    reopened.finishMeasuringForTests();
    CHECK (std::abs (reopened.presets.getLevelDb() - ownLevel) < 0.001f);

    render::setParam (reopened, Params::ID::voiceMode, 0.0f);
    reopened.finishMeasuringForTests();
    CHECK (reopened.presets.getLevelDb() < ownLevel - 2.0f); // eight notes at once need less level than one
}
