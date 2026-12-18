#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

// A factory preset: a name, a category and the settings that differ from Init.
// Values are real values (Hz, seconds, percent as 0 to 1, choice indexes), not knob positions.
struct FactoryPreset
{
    juce::String name;
    juce::String category;
    std::vector<std::pair<juce::String, float>> values;
    float levelDb = 0.0f; // the preset's own level, so every preset is equally loud (Volume stays yours)
};

// The built-in sounds (FactoryPresets.cpp)
const std::vector<FactoryPreset>& factoryPresets();

// Loads, saves, steps through and invents presets.
// Every preset is a full set of settings, so loading one never leaves bits of the last one behind.
class PresetManager
{
public:
    explicit PresetManager (juce::AudioProcessorValueTreeState&);

    struct Entry
    {
        juce::String name, category;
        int factoryIndex = -1;  // a factory preset, or -1
        juce::File file;        // a user preset (factoryIndex is -1)
    };

    // Everything you can pick: the factory sounds by category, then your own
    std::vector<Entry> allPresets() const;
    juce::StringArray categories() const;

    void loadInit();
    void loadEntry (const Entry&);
    void loadFactory (int index);
    bool loadUserFile (const juce::File&);
    bool saveUser (const juce::String& name);
    // The file a user preset of this name is saved to (it may not exist yet)
    static juce::File userFileFor (const juce::String& name);
    void next();
    void previous();

    // Makes a brand-new random sound that still makes musical sense
    void randomise();

    juce::String getCurrentName() const { return currentName; }
    void setCurrentName (const juce::String& n) { currentName = n; }

    static juce::File userFolder();
    static void setUserFolderForTests (const juce::File& folder); // empty = the real folder

    // The preset's own level (dB), applied on top of your Volume so every preset is equally loud
    float getLevelDb() const { return levelDb.load(); }
    void setLevelDb (float db) { levelDb.store (db); } // when a project reopens

    // Odd while a preset is being applied. The audio thread reads the settings only when it's even
    // and unchanged across its read, so it hears the old preset or the new one, never a mix.
    std::atomic<unsigned> changeSequence { 0 };

    // Called after each setting a preset load changes (tests use it to interrupt a load)
    std::function<void()> onApplyStepForTests;
    static constexpr const char* userCategory = "User";
    static constexpr const char* fileExtension = ".dinyth";

private:
    void setValue (const juce::String& id, float realValue);
    void resetToDefaults();
    void applyAll (const std::vector<std::pair<juce::String, float>>& values, float newLevelDb);
    void step (int direction);

    juce::AudioProcessorValueTreeState& apvts;
    juce::String currentName { "Init" };
    std::atomic<float> levelDb { initLevelDb() };
    static float initLevelDb();
    std::vector<std::pair<juce::String, float>>* batch = nullptr;
    juce::Random random;
};
