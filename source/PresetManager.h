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
class PresetManager : private juce::AudioProcessorListener
{
public:
    explicit PresetManager (juce::AudioProcessorValueTreeState&);
    ~PresetManager() override;

    // Undo and redo, for everything that changes the sound: knobs, presets, Random. (Volume is
    // yours: undo never moves it.) Turning one knob for a while is one step.
    bool canUndo() const;
    bool canRedo() const;
    void undo();
    void redo();
    void clearHistory();
    static constexpr int maxUndoSteps = 50;

    // True when the sound isn't what the loaded preset was any more
    bool isEdited() const;
    // The settings are now exactly the loaded preset (or were edited, says a reopened project)
    void rememberAsLoaded (bool alreadyEdited);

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
    bool loadEntry (const Entry&); // false: the file can't be read (nothing changes)
    void loadFactory (int index);
    bool loadUserFile (const juce::File&);
    bool saveUser (const juce::String& name);
    // The file a user preset of this name is saved to (it may not exist yet)
    static juce::File userFileFor (const juce::String& name);
    void next();
    void previous();

    // Makes a brand-new random sound that still makes musical sense. The plugin measures it in
    // the background (requestRandom, makeRandom) and it arrives through applyMeasured, at the
    // same loudness as the factory sounds. Without requestRandom it arrives at once, unmeasured.
    void randomise();
    using Values = std::vector<std::pair<juce::String, float>>;
    std::function<void()> requestRandom;
    std::pair<Values, juce::String> makeRandom(); // only makes one up: changes nothing
    void applyMeasured (const Values& values, float newLevelDb, const juce::String& name);
    // For measuring: sets a whole sound at once, as a preset load does
    void applyForMeasuring (const Values& values, float newLevelDb) { applyAll (values, newLevelDb); }
    // Every setting as it is now (real values; not Volume, which is yours)
    Values currentValues() const;
    // True while a whole sound is being set (a preset, Random, a project)
    bool isApplying() const { return applying.load(); }
    std::atomic<bool> applying { false };

    // Which preset is loaded. A sound of yours can share a factory sound's name, so presets are
    // told apart by what they are (a factory index or a file), not just by name. (Read from
    // any thread: the host saves projects from wherever it likes.)
    juce::String getCurrentName() const;
    bool isCurrent (const Entry&) const;
    bool currentIsUser() const;
    int getCurrentVersion() const { return currentVersion.load(); } // goes up on every change
    // A project being reopened says which preset it had
    void setCurrentFromProject (const juce::String& name, bool isUser);

    static juce::File userFolder();
    static void setUserFolderForTests (const juce::File& folder); // empty = the real folder

    // The preset's own level (dB), applied on top of your Volume so every preset is equally loud
    float getLevelDb() const { return levelDb.load(); }
    void setLevelDb (float db) { levelDb.store (safeLevel (db)); } // when a project reopens
    // A level from a file or a project that makes no sense (not a number, or far too loud or
    // quiet) can't be trusted: not a number becomes the default, the rest is kept in range
    static float safeLevel (float db);
    static constexpr float minLevelDb = -30.0f, maxLevelDb = 24.0f;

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

    void setCurrent (const juce::String& name, int factoryIndex, const juce::File& file);

    // Every setting as knob positions (0 to 1), in the plugin's order, and which preset it is
    struct Snapshot
    {
        std::vector<float> positions, loaded;
        bool editedBefore = false;
        float levelDb = 0.0f;
        juce::String name;
        int factoryIndex = 0;
        juce::File file;
    };
    std::vector<float> positionsNow() const;
    static bool samePositions (const std::vector<float>& a, const std::vector<float>& b);
    Snapshot takeSnapshot() const;
    void restore (const Snapshot&);
    void aboutToReplaceSound(); // a preset or Random is coming: keep what's here for undo
    void pushUndo (Snapshot&&);

    void audioProcessorParameterChanged (juce::AudioProcessor*, int, float) override {}
    void audioProcessorChanged (juce::AudioProcessor*, const ChangeDetails&) override {}
    void audioProcessorParameterChangeGestureBegin (juce::AudioProcessor*, int index) override;
    void audioProcessorParameterChangeGestureEnd (juce::AudioProcessor*, int index) override;

    mutable juce::CriticalSection historyLock; // (a host may reopen a project on any thread)
    std::vector<Snapshot> undoSteps, redoSteps;
    std::unique_ptr<Snapshot> beforeGesture;
    int gestures = 0, lastGestureIndex = -1;
    juce::uint32 lastGestureTime = 0;
    std::vector<float> loadedPositions; // what the preset was when it was loaded
    bool editedWhenOpened = false;

    juce::AudioProcessorValueTreeState& apvts;
    static constexpr int notInList = -2; // a Random sound
    mutable juce::SpinLock currentLock;
    juce::String currentName { "Init" };
    int currentFactory = 0;
    juce::File currentFile;
    std::atomic<int> currentVersion { 0 };
    std::atomic<float> levelDb { initLevelDb() };
    static float initLevelDb();
public:
    static float defaultLevelDb() { return initLevelDb(); }
private:
    std::vector<std::pair<juce::String, float>>* batch = nullptr;
    juce::Random random;
};
