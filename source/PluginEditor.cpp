#include "PluginEditor.h"
#include "ui/PresetBrowser.h"

namespace
{
    constexpr int headerHeight = 84;
    constexpr int tabTop = 88, tabHeight = 30;
    constexpr int pageTop = 126, pageHeight = 474;
    constexpr int keyboardTop = 606, keyboardHeight = 80;
    constexpr int helpTop = 692;
    const juce::StringArray pageNames { "PLAY", "SOUND", "MOVE", "FX", "ARP" };
}

// The version and the commit it was built from, so you can tell which build you're playing
juce::String MainView::versionText()
{
    const juce::String build (BUILD_ID);
    return juce::String ("psychedelic synth  v") + VERSION + (build.isEmpty() ? juce::String() : "  " + build);
}

//==============================================================================
MainView::MainView (PluginProcessor& p)
    : processor (p),
      context { p, p.apvts, [this] (const juce::String& text) { helpBar.setText (text); } },
      keyboard (p.keyboardState, juce::MidiKeyboardComponent::horizontalKeyboard)
{
    addAndMakeVisible (helpBar);

    for (auto* b : { &previous, &next, &presetName, &save, &randomise, &undo, &redo })
        addAndMakeVisible (*b);
    previous.onClick = [this] { processor.presets.previous(); };
    next.onClick = [this] { processor.presets.next(); };
    presetName.onClick = [this] { showPresetMenu(); };
    save.onClick = [this] { savePreset(); };
    randomise.onClick = [this] { processor.presets.randomise(); refreshPresetBar(); };

    undo.onClick = [this] { processor.presets.undo(); refreshPresetBar(); };
    redo.onClick = [this] { processor.presets.redo(); refreshPresetBar(); };
    // Clicking a knob or the background leaves the computer keys playing notes (and Ctrl+Z working)
    setWantsKeyboardFocus (true);

    // Help for the preset bar
    auto hover = [this] (juce::Component& c, juce::String text) {
        auto h = std::make_unique<HelpHover> (context, std::move (text));
        c.addMouseListener (h.get(), true);
        hovers.emplace_back (&c, std::move (h));
    };
    hover (previous, "Previous sound.");
    hover (next, "Next sound.");
    hover (presetName, "The sound that's loaded. Click for a menu of every sound. A * means you've changed it since.");
    hover (save, "Save the sound as your own preset (it goes in the User category).");
    hover (randomise, "Make a brand-new random sound. Keep pressing until you find one you like, then Save it!");

    hover (undo, "Undo the last change: a knob, a preset or Random (Ctrl+Z).");
    hover (redo, "Put back what you just undid (Ctrl+Y).");

    volume = std::make_unique<Knob> (context, Params::ID::masterVolume, Knob::Size::small);
    addAndMakeVisible (*volume);

    for (int i = 0; i < pageNames.size(); ++i)
    {
        auto* tab = tabs.add (new juce::TextButton (pageNames[i]));
        tab->setClickingTogglesState (false);
        tab->onClick = [this, i] { showPage (i); };
        addAndMakeVisible (tab);
    }

    playPage = std::make_unique<PlayPage> (context);
    soundPage = std::make_unique<SoundPage> (context);
    movePage = std::make_unique<MovePage> (context);
    fxPage = std::make_unique<FxPage> (context);
    arpPage = std::make_unique<ArpPage> (context);
    pages = { playPage.get(), soundPage.get(), movePage.get(), fxPage.get(), arpPage.get() };
    for (auto* page : pages)
        addChildComponent (page);

    // The on-screen keyboard: shows what you play, and can be clicked (or played on the computer keys)
    keyboard.setAvailableRange (24, 108);
    keyboard.setOctaveForMiddleC (4);
    keyboard.setScrollButtonsVisible (true);
    keyboard.setColour (juce::MidiKeyboardComponent::whiteNoteColourId, Theme::text);
    keyboard.setColour (juce::MidiKeyboardComponent::blackNoteColourId, Theme::knobBodyDark);
    keyboard.setColour (juce::MidiKeyboardComponent::keySeparatorLineColourId, Theme::panelEdge);
    keyboard.setColour (juce::MidiKeyboardComponent::keyDownOverlayColourId, Theme::orange);
    keyboard.setColour (juce::MidiKeyboardComponent::mouseOverKeyOverlayColourId, Theme::pink.withAlpha (0.35f));
    keyboard.setColour (juce::MidiKeyboardComponent::shadowColourId, Theme::violet.withAlpha (0.4f));
    keyboard.setColour (juce::MidiKeyboardComponent::upDownButtonBackgroundColourId, Theme::knobBody);
    keyboard.setColour (juce::MidiKeyboardComponent::upDownButtonArrowColourId, Theme::orange);
    addAndMakeVisible (keyboard);
    hover (keyboard, "The keyboard lights up with what you play. You can click it, or play it on your computer keys (A, W, S, E, D...).");

    refreshPresetBar();
    showPage (0);
    startTimerHz (30); // the keys light up with the host's notes
}

MainView::~MainView()
{
    for (auto& [component, h] : hovers)
        component->removeMouseListener (h.get());
}

void MainView::showPage (int index)
{
    currentPage = juce::jlimit (0, (int) pages.size() - 1, index);
    for (int i = 0; i < (int) pages.size(); ++i)
    {
        pages[(size_t) i]->setVisible (i == currentPage);
        tabs[i]->setToggleState (i == currentPage, juce::dontSendNotification);
    }
}

void MainView::timerCallback()
{
    processor.updateKeyboardDisplay(); // light up the keys the host is playing
    refreshPresetBar();
}

void MainView::refreshPresetBar()
{
    const auto name = processor.presets.getCurrentName() + (processor.presets.isEdited() ? " *" : "");
    if (presetName.getButtonText() != name)
        presetName.setButtonText (name);
    const juce::String randomText = processor.isMakingRandom() ? "Making..." : "Random";
    if (randomise.getButtonText() != randomText)
        randomise.setButtonText (randomText);
    undo.setEnabled (processor.presets.canUndo());
    redo.setEnabled (processor.presets.canRedo());
    for (auto* b : { &undo, &redo })
        b->setAlpha (b->isEnabled() ? 1.0f : 0.4f);
}

bool MainView::keyPressed (const juce::KeyPress& key)
{
    const auto ctrl = juce::ModifierKeys::commandModifier;
    if (key == juce::KeyPress ('z', ctrl, 0))
        processor.presets.undo();
    else if (key == juce::KeyPress ('y', ctrl, 0) || key == juce::KeyPress ('z', ctrl | juce::ModifierKeys::shiftModifier, 0))
        processor.presets.redo();
    else
        return false;
    refreshPresetBar();
    return true;
}

void MainView::showPresetMenu()
{
    juce::PopupMenu menu;
    const auto all = processor.presets.allPresets();
    const auto categories = processor.presets.categories();

    menu.addItem (1, "Init (start from scratch)");
    menu.addSeparator();
    for (auto& category : categories)
    {
        juce::PopupMenu sub;
        for (int i = 0; i < (int) all.size(); ++i)
            if (all[(size_t) i].category == category)
                sub.addItem (100 + i, all[(size_t) i].name, true, processor.presets.isCurrent (all[(size_t) i]));
        menu.addSubMenu (category, sub);
    }
    menu.addSeparator();
    menu.addItem (2, "Open the presets folder");

    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (presetName), [this, all] (int result) {
        if (result == 1)
            processor.presets.loadInit();
        else if (result == 2)
        {
            PresetManager::userFolder().createDirectory();
            PresetManager::userFolder().startAsProcess();
        }
        else if (result >= 100 && result - 100 < (int) all.size())
            PresetBrowser::loadOrSay (processor.presets, all[(size_t) (result - 100)], this);
    });
}

void MainView::savePreset()
{
    saveWindow = std::make_unique<juce::AlertWindow> ("Save your sound", "Give it a name:", juce::MessageBoxIconType::NoIcon);
    saveWindow->addTextEditor ("name", processor.presets.getCurrentName());
    saveWindow->addButton ("Save", 1, juce::KeyPress (juce::KeyPress::returnKey));
    saveWindow->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
    // The box reports back a moment after it closes, and the window may be gone by then
    // (closed while the box was open): only touch it if it's still here
    juce::Component::SafePointer<MainView> safe (this);
    saveWindow->enterModalState (true, juce::ModalCallbackFunction::create ([safe] (int result) {
        if (safe == nullptr)
            return;
        auto& self = *safe;
        if (result != 1 || self.saveWindow == nullptr)
        {
            self.saveWindow.reset();
            return;
        }
        const auto name = self.saveWindow->getTextEditorContents ("name").trim();
        self.saveWindow.reset();
        if (! PresetManager::userFileFor (name).existsAsFile())
        {
            self.saveOrSay (name);
            return;
        }

        // Never write over one of your sounds without asking
        juce::AlertWindow::showAsync (juce::MessageBoxOptions()
                                          .withIconType (juce::MessageBoxIconType::QuestionIcon)
                                          .withTitle ("Replace your sound?")
                                          .withMessage ("You already have a sound called \"" + name + "\". Replace it with this one?")
                                          .withButton ("Replace", 1)
                                          .withButton ("Cancel", 0)
                                          .withAssociatedComponent (&self),
                                      [safe, name] (int answer) {
                                          if (answer == 1 && safe != nullptr)
                                              safe->saveOrSay (name);
                                      });
    }));
}

void MainView::saveOrSay (const juce::String& name)
{
    if (processor.presets.saveUser (name))
        return;
    juce::AlertWindow::showAsync (juce::MessageBoxOptions()
                                      .withIconType (juce::MessageBoxIconType::WarningIcon)
                                      .withTitle ("Your sound wasn't saved")
                                      .withMessage (name.isEmpty() ? juce::String ("It needs a name.")
                                                                   : "Dinyth couldn't write to " + PresetManager::userFolder().getFullPathName()
                                                                         + ". Is the disk full, or the folder read-only?")
                                      .withButton ("OK", 0)
                                      .withAssociatedComponent (this),
                                  nullptr);
}

void MainView::paint (juce::Graphics& g)
{
    const auto bounds = getLocalBounds().toFloat();

    // The night sky
    g.setGradientFill (juce::ColourGradient (Theme::nightTop, 0.0f, 0.0f, Theme::nightBottom, 0.0f, bounds.getHeight(), false));
    g.fillAll();

    // The sunset strip behind the header, with retro stripes cut through it
    const auto header = juce::Rectangle<float> (0.0f, 0.0f, bounds.getWidth(), (float) headerHeight);
    juce::ColourGradient glow (Theme::magenta.withAlpha (0.55f), 0.0f, header.getBottom(), Theme::nightTop.withAlpha (0.0f), 0.0f, 0.0f, false);
    g.setGradientFill (glow);
    g.fillRect (header);

    // The sun: a striped circle sinking behind the logo
    const auto sun = juce::Rectangle<float> (22.0f, 10.0f, 64.0f, 64.0f);
    g.saveState();
    juce::Path sunShape;
    sunShape.addEllipse (sun);
    g.reduceClipRegion (sunShape);
    g.setGradientFill (juce::ColourGradient (Theme::gold, sun.getCentreX(), sun.getY(), Theme::pink, sun.getCentreX(), sun.getBottom(), false));
    g.fillRect (sun);
    g.setColour (Theme::nightTop);
    for (int i = 0; i < 5; ++i)
    {
        const auto y = sun.getCentreY() + 4.0f + (float) i * 6.0f;
        g.fillRect (sun.getX(), y, sun.getWidth(), 1.5f + (float) i * 0.8f);
    }
    g.restoreState();

    // The name
    g.setFont (Theme::font (40.0f, true));
    g.setGradientFill (Theme::sunset ({ 100.0f, 18.0f }, { 280.0f, 70.0f }));
    g.drawText ("DINYTH", juce::Rectangle<float> (100.0f, 12.0f, 220.0f, 46.0f), juce::Justification::centredLeft);
    g.setColour (Theme::dimText);
    g.setFont (Theme::font (12.0f, true));
    g.drawText (versionText(), juce::Rectangle<float> (102.0f, 54.0f, 220.0f, 16.0f),
                juce::Justification::centredLeft);

    // Thin sunset line under the tabs
    g.setGradientFill (Theme::sunset ({ 20.0f, 0.0f }, { bounds.getWidth() - 20.0f, 0.0f }));
    g.fillRect (20.0f, (float) tabTop + (float) tabHeight + 3.0f, bounds.getWidth() - 40.0f, 1.0f);
}

void MainView::resized()
{
    // Preset bar
    previous.setBounds (340, 26, 34, 32);
    presetName.setBounds (378, 26, 300, 32);
    next.setBounds (682, 26, 34, 32);
    save.setBounds (730, 26, 80, 32);
    randomise.setBounds (816, 26, 92, 32);
    undo.setBounds (914, 26, 50, 32);
    redo.setBounds (968, 26, 50, 32);
    volume->setTopLeftPosition (1020, 6);

    // Tabs
    const int tabWidth = 110;
    for (int i = 0; i < tabs.size(); ++i)
        tabs[i]->setBounds (20 + i * (tabWidth + 8), tabTop, tabWidth, tabHeight);

    for (auto* page : pages)
        page->setBounds (20, pageTop, 1060, pageHeight);

    keyboard.setBounds (20, keyboardTop, 1060, keyboardHeight);
    keyboard.setKeyWidth (1060.0f / 35.0f - 0.5f); // five octaves, C2 to C7
    keyboard.setLowestVisibleKey (36);
    helpBar.setBounds (0, helpTop, getWidth(), getHeight() - helpTop);
}

//==============================================================================
int& PluginEditor::openWindows()
{
    static int count = 0; // message thread only
    return count;
}

PluginEditor::PluginEditor (PluginProcessor& p) : AudioProcessorEditor (&p), processorRef (p), view (p)
{
    ++openWindows();
    setLookAndFeel (&lookAndFeel.get());
    juce::LookAndFeel::setDefaultLookAndFeel (&lookAndFeel.get()); // pop-up menus and alerts use the default
    addAndMakeVisible (view);
    view.setSize (Theme::designWidth, Theme::designHeight);

    // Resizable, keeping its shape, at the size it had last time
    setResizable (true, true);
    const auto ratio = (double) Theme::designWidth / Theme::designHeight;
    getConstrainer()->setFixedAspectRatio (ratio);
    setResizeLimits (770, 504, 2200, 1440);
    const auto size = processorRef.getEditorSize();
    const auto width = juce::jlimit (770, 2200, size.x);
    setSize (width, juce::roundToInt (width / ratio));
}

PluginEditor::~PluginEditor()
{
    // Only the last Dinyth window to close hands the default look back
    if (--openWindows() == 0)
        juce::LookAndFeel::setDefaultLookAndFeel (nullptr);
    setLookAndFeel (nullptr);
}

void PluginEditor::paint (juce::Graphics& g)
{
    g.fillAll (Theme::nightTop);
}

void PluginEditor::resized()
{
    const auto scale = juce::jmin ((float) getWidth() / (float) Theme::designWidth,
                                   (float) getHeight() / (float) Theme::designHeight);
    const auto offsetX = ((float) getWidth() - Theme::designWidth * scale) * 0.5f;
    const auto offsetY = ((float) getHeight() - Theme::designHeight * scale) * 0.5f;
    view.setTransform (juce::AffineTransform::scale (scale).translated (offsetX, offsetY));
    processorRef.setEditorSize (getWidth(), getHeight());
}
