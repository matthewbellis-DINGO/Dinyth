#pragma once

#include "Controls.h"
#include "../PresetManager.h"

// The list of sounds on the Play page: categories on the left, the sounds in them on the right.
// Click a sound to load it.
class PresetBrowser : public juce::Component, private juce::Timer
{
public:
    explicit PresetBrowser (UiContext&);
    ~PresetBrowser() override;
    void resized() override;
    void paint (juce::Graphics&) override;

    // Loads a sound, or says why it can't (a damaged file)
    static bool loadOrSay (PresetManager& presets, const PresetManager::Entry& entry, juce::Component* near);

private:
    struct CategoryModel : juce::ListBoxModel
    {
        explicit CategoryModel (PresetBrowser& b) : owner (b) {}
        int getNumRows() override { return owner.categoryNames.size(); }
        void paintListBoxItem (int row, juce::Graphics&, int width, int height, bool selected) override;
        void selectedRowsChanged (int row) override;
        PresetBrowser& owner;
    };

    struct PresetModel : juce::ListBoxModel
    {
        explicit PresetModel (PresetBrowser& b) : owner (b) {}
        int getNumRows() override { return (int) owner.shown.size(); }
        void paintListBoxItem (int row, juce::Graphics&, int width, int height, bool selected) override;
        void listBoxItemClicked (int row, const juce::MouseEvent&) override;
        PresetBrowser& owner;
    };

    void timerCallback() override;
    void refresh();
    void showCategory (const juce::String&);

    UiContext& context;
    PresetManager& presets;
    std::vector<PresetManager::Entry> all, shown;
    juce::StringArray categoryNames;
    juce::String category;
    int lastVersion = -1;
    int ticks = 0;
    juce::Time folderChanged;
    bool folderExisted = false;
    CategoryModel categoryModel { *this };
    PresetModel presetModel { *this };
    juce::ListBox categories { "Categories", &categoryModel };
    juce::ListBox list { "Presets", &presetModel };
};
