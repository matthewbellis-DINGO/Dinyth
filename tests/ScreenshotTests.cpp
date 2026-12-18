#include "helpers/test_helpers.h"
#include <PluginEditor.h>
#include <catch2/catch_test_macros.hpp>
#include <PresetManager.h>

// Opens the editor and checks every page can be drawn.
// Set DINYTH_SCREENSHOT_DIR to a folder to also save a picture of each page.
TEST_CASE ("Every page draws", "[editor]")
{
    const auto folderPath = juce::SystemStats::getEnvironmentVariable ("DINYTH_SCREENSHOT_DIR", {});
    runWithinPluginEditor ([&] (PluginProcessor& plugin) {
        auto* editor = dynamic_cast<PluginEditor*> (plugin.getActiveEditor());
        REQUIRE (editor != nullptr);
        editor->setSize (1100, 720);
        for (int page = 0; page < 5; ++page)
        {
            editor->showPage (page);
            auto image = editor->createComponentSnapshot (editor->getLocalBounds(), true, 1.0f);
            CHECK (image.isValid());
            if (folderPath.isNotEmpty())
            {
                const juce::File folder (folderPath);
                folder.createDirectory();
                auto file = folder.getChildFile ("page" + juce::String (page) + ".png");
                file.deleteFile();
                juce::FileOutputStream stream (file);
                juce::PNGImageFormat png;
                png.writeImageToStream (image, stream);
            }
        }
    });
}

TEST_CASE ("Pages draw with a preset loaded", "[editor]")
{
    const auto folderPath = juce::SystemStats::getEnvironmentVariable ("DINYTH_SCREENSHOT_DIR", {});
    PluginProcessor plugin;
    const auto& list = factoryPresets();
    for (int i = 0; i < (int) list.size(); ++i)
        if (list[(size_t) i].name == "Icicle Riff")
            plugin.presets.loadFactory (i);

    auto* editor = dynamic_cast<PluginEditor*> (plugin.createEditorAndMakeActive());
    REQUIRE (editor != nullptr);
    editor->setSize (1100, 720);
    for (int page : { 0, 1 })
    {
        editor->showPage (page);
        auto image = editor->createComponentSnapshot (editor->getLocalBounds(), true, 1.0f);
        CHECK (image.isValid());
        if (folderPath.isNotEmpty())
        {
            auto file = juce::File (folderPath).getChildFile ("preset-page" + juce::String (page) + ".png");
            file.deleteFile();
            juce::FileOutputStream stream (file);
            juce::PNGImageFormat().writeImageToStream (image, stream);
        }
    }
    plugin.editorBeingDeleted (editor);
    delete editor;
}

TEST_CASE ("Two Dinyth windows open at once both keep their look", "[editor]")
{
    // Waveform can show two instances; closing one mustn't take the other's look (menus and
    // pop-ups use the default look) with it
    PluginProcessor a, b;
    auto* editorA = a.createEditorAndMakeActive();
    auto* editorB = b.createEditorAndMakeActive();
    a.editorBeingDeleted (editorA);
    delete editorA;
    CHECK (dynamic_cast<DinythLookAndFeel*> (&juce::LookAndFeel::getDefaultLookAndFeel()) != nullptr);
    auto image = editorB->createComponentSnapshot (editorB->getLocalBounds(), true, 1.0f);
    CHECK (image.isValid());
    b.editorBeingDeleted (editorB);
    delete editorB;
}

TEST_CASE ("Closing the window while the Save box is open is safe", "[editor]")
{
    // The Save box tells Dinyth it was closed a moment later, after the window it belonged to
    // may already be gone. That message must not touch the old window. (Sanitizer builds catch
    // it if it does; they run this under a virtual screen.)
    if (juce::Desktop::getInstance().getDisplays().getPrimaryDisplay() == nullptr)
        SKIP ("Needs a screen (CI runs it under Xvfb)");
    PluginProcessor plugin;
    auto* editor = dynamic_cast<PluginEditor*> (plugin.createEditorAndMakeActive());
    REQUIRE (editor != nullptr);
    editor->openSaveBoxForTests();
    plugin.editorBeingDeleted (editor);
    delete editor;
    juce::MessageManager::getInstance()->runDispatchLoopUntil (300); // the "closed" message arrives now
    SUCCEED();
}
