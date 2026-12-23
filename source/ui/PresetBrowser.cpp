#include "PresetBrowser.h"
#include "../PluginProcessor.h"

PresetBrowser::PresetBrowser (UiContext& c) : context (c), presets (c.processor.presets)
{
    for (auto* box : { &categories, &list })
    {
        box->setRowHeight (26);
        box->setColour (juce::ListBox::backgroundColourId, juce::Colours::transparentBlack);
        box->setOutlineThickness (0);
        addAndMakeVisible (*box);
    }
    refresh();
    folderChanged = PresetManager::userFolder().getLastModificationTime();
    folderExisted = PresetManager::userFolder().isDirectory();
    startTimerHz (5);
}

PresetBrowser::~PresetBrowser() = default;

void PresetBrowser::resized()
{
    auto area = getLocalBounds();
    categories.setBounds (area.removeFromLeft (120));
    area.removeFromLeft (8);
    list.setBounds (area);
}

void PresetBrowser::paint (juce::Graphics& g)
{
    g.setColour (Theme::knobBodyDark.withAlpha (0.7f));
    g.fillRoundedRectangle (categories.getBounds().toFloat(), 8.0f);
    g.fillRoundedRectangle (list.getBounds().toFloat(), 8.0f);
}

void PresetBrowser::refresh()
{
    all = presets.allPresets();
    categoryNames = presets.categories();

    // Open the category of whatever is loaded
    lastVersion = presets.getCurrentVersion();
    juce::String wanted = category;
    for (auto& e : all)
        if (presets.isCurrent (e))
            wanted = e.category;
    if (wanted.isEmpty() && ! categoryNames.isEmpty())
        wanted = categoryNames[0];
    showCategory (wanted);
}

void PresetBrowser::showCategory (const juce::String& name)
{
    category = name;
    shown.clear();
    for (auto& e : all)
        if (e.category == category)
            shown.push_back (e);
    categories.updateContent();
    list.updateContent();
    categories.selectRow (categoryNames.indexOf (category), true, true);
    repaint();
    list.repaint();
}

void PresetBrowser::timerCallback()
{
    // Pick up a preset loaded somewhere else (the arrows, a saved file) or a new user preset
    if (presets.getCurrentVersion() != lastVersion)
    {
        refresh();
        return;
    }

    // Every couple of seconds, see if the presets folder changed (a file added, removed or
    // renamed changes the folder's date): one cheap look, not a listing of every file
    if (++ticks % 10 != 0)
        return;
    const auto folder = PresetManager::userFolder();
    const auto changed = folder.getLastModificationTime();
    const auto exists = folder.isDirectory();
    if (changed != folderChanged || exists != folderExisted)
    {
        folderChanged = changed;
        folderExisted = exists;
        refresh();
    }
}

void PresetBrowser::CategoryModel::paintListBoxItem (int row, juce::Graphics& g, int width, int height, bool selected)
{
    const auto area = juce::Rectangle<int> (0, 0, width, height).reduced (4, 2).toFloat();
    if (selected)
    {
        g.setGradientFill (Theme::sunset (area.getTopLeft(), area.getBottomRight()));
        g.fillRoundedRectangle (area, 6.0f);
    }
    g.setColour (selected ? Theme::knobBodyDark : Theme::text);
    g.setFont (Theme::font (14.0f, true));
    g.drawText (owner.categoryNames[row], area.reduced (8.0f, 0.0f), juce::Justification::centredLeft, true);
}

void PresetBrowser::CategoryModel::selectedRowsChanged (int row)
{
    if (row >= 0 && owner.categoryNames[row] != owner.category)
        owner.showCategory (owner.categoryNames[row]);
}

void PresetBrowser::PresetModel::paintListBoxItem (int row, juce::Graphics& g, int width, int height, bool)
{
    if (row < 0 || row >= (int) owner.shown.size())
        return;
    const auto& entry = owner.shown[(size_t) row];
    const auto isCurrent = owner.presets.isCurrent (entry);
    const auto area = juce::Rectangle<int> (0, 0, width, height).reduced (4, 2).toFloat();

    if (isCurrent)
    {
        g.setColour (Theme::magenta.withAlpha (0.45f));
        g.fillRoundedRectangle (area, 6.0f);
        g.setColour (Theme::gold);
        g.fillEllipse (area.getX() + 8.0f, area.getCentreY() - 3.0f, 6.0f, 6.0f);
    }
    g.setColour (isCurrent ? Theme::text : Theme::text.withAlpha (0.85f));
    g.setFont (Theme::font (14.0f, isCurrent));
    g.drawText (entry.name, area.withTrimmedLeft (22.0f), juce::Justification::centredLeft, true);
}

void PresetBrowser::PresetModel::listBoxItemClicked (int row, const juce::MouseEvent&)
{
    if (row < 0 || row >= (int) owner.shown.size())
        return;
    loadOrSay (owner.presets, owner.shown[(size_t) row], &owner);
    owner.lastVersion = owner.presets.getCurrentVersion();
    owner.list.repaint();
}

bool PresetBrowser::loadOrSay (PresetManager& presets, const PresetManager::Entry& entry, juce::Component* near)
{
    if (presets.loadEntry (entry))
        return true;
    juce::AlertWindow::showAsync (juce::MessageBoxOptions()
                                      .withIconType (juce::MessageBoxIconType::WarningIcon)
                                      .withTitle ("Can't open that sound")
                                      .withMessage ("The file for \"" + entry.name + "\" is damaged or missing.")
                                      .withButton ("OK", 0)
                                      .withAssociatedComponent (near),
                                  nullptr);
    return false;
}
