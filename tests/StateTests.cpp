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
