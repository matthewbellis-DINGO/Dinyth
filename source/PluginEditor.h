#pragma once

#include "PluginProcessor.h"
#include "ui/LookAndFeel.h"
#include "ui/Pages.h"

// Everything on screen, drawn at a fixed design size (1100 x 720) and scaled to the window
class MainView : public juce::Component, private juce::Timer
{
public:
    explicit MainView (PluginProcessor&);
    ~MainView() override;

    void paint (juce::Graphics&) override;
    void resized() override;

    void showPage (int index);
    void openSaveBoxForTests() { savePreset(); }
    bool keyPressed (const juce::KeyPress&) override;
    void focusGained (FocusChangeType) override { keyboard.grabKeyboardFocus(); }

private:
    void timerCallback() override;
    void showPresetMenu();
    void refreshPresetBar();
    void savePreset();
    static juce::String versionText();
    void saveOrSay (const juce::String& name);

    PluginProcessor& processor;
    UiContext context;
    HelpBar helpBar;

    // The preset bar along the top
    juce::TextButton previous { "<" }, next { ">" }, presetName, save { "Save" }, randomise { "Random" }, undo { "Undo" }, redo { "Redo" };
    std::unique_ptr<Knob> volume;

    // The page tabs
    juce::OwnedArray<juce::TextButton> tabs;
    std::unique_ptr<PlayPage> playPage;
    std::unique_ptr<SoundPage> soundPage;
    std::unique_ptr<MovePage> movePage;
    std::unique_ptr<FxPage> fxPage;
    std::unique_ptr<ArpPage> arpPage;
    std::vector<juce::Component*> pages;
    int currentPage = 0;

    juce::MidiKeyboardComponent keyboard;
    std::unique_ptr<juce::AlertWindow> saveWindow;
    std::vector<std::pair<juce::Component*, std::unique_ptr<HelpHover>>> hovers;
};

class PluginEditor : public juce::AudioProcessorEditor
{
public:
    explicit PluginEditor (PluginProcessor&);
    ~PluginEditor() override;

    void paint (juce::Graphics&) override;
    void resized() override;

    // Opens a page (0 Play, 1 Sound, 2 Move, 3 FX, 4 Arp)
    void showPage (int index) { view.showPage (index); }
    void openSaveBoxForTests() { view.openSaveBoxForTests(); }

private:
    PluginProcessor& processorRef;
    // One look shared by every open Dinyth window, so closing one never takes it from another
    juce::SharedResourcePointer<DinythLookAndFeel> lookAndFeel;
    static int& openWindows();
    MainView view;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PluginEditor)
};
