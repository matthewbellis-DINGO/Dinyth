#include "PresetManager.h"
#include "Params.h"
#include "dsp/DspHelpers.h"

PresetManager::PresetManager (juce::AudioProcessorValueTreeState& state) : apvts (state)
{
    loadedPositions = positionsNow();
    apvts.processor.addListener (this);
}

PresetManager::~PresetManager() { apvts.processor.removeListener (this); }

//==============================================================================
// Undo, redo and the "edited" mark
std::vector<float> PresetManager::positionsNow() const
{
    std::vector<float> positions;
    positions.reserve ((size_t) apvts.processor.getParameters().size());
    for (auto* param : apvts.processor.getParameters())
    {
        auto* p = dynamic_cast<juce::RangedAudioParameter*> (param);
        // (Volume is left out: it's never part of a sound)
        positions.push_back (p != nullptr && p->getParameterID() != Params::ID::masterVolume ? p->getValue() : 0.0f);
    }
    return positions;
}

bool PresetManager::samePositions (const std::vector<float>& a, const std::vector<float>& b)
{
    if (a.size() != b.size())
        return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (std::abs (a[i] - b[i]) > 1.0e-4f)
            return false;
    return true;
}

bool PresetManager::isEdited() const
{
    const juce::ScopedLock lock (historyLock);
    return editedWhenOpened || ! samePositions (positionsNow(), loadedPositions);
}

void PresetManager::rememberAsLoaded (bool alreadyEdited)
{
    const juce::ScopedLock lock (historyLock);
    loadedPositions = positionsNow();
    editedWhenOpened = alreadyEdited;
}

PresetManager::Snapshot PresetManager::takeSnapshot() const
{
    Snapshot s;
    s.positions = positionsNow();
    s.loaded = loadedPositions;
    s.editedBefore = editedWhenOpened;
    s.levelDb = levelDb.load();
    const juce::SpinLock::ScopedLockType lock (currentLock);
    s.name = currentName;
    s.factoryIndex = currentFactory;
    s.file = currentFile;
    return s;
}

void PresetManager::restore (const Snapshot& s)
{
    changeSequence.fetch_add (1, std::memory_order_acq_rel); // odd: the audio thread waits (see applyAll)
    applying.store (true);
    const auto& params = apvts.processor.getParameters();
    for (int i = 0; i < std::min (params.size(), (int) s.positions.size()); ++i)
        if (auto* p = dynamic_cast<juce::RangedAudioParameter*> (params[i]))
            if (p->getParameterID() != Params::ID::masterVolume && ! juce::approximatelyEqual (p->getValue(), s.positions[(size_t) i]))
                p->setValueNotifyingHost (s.positions[(size_t) i]);
    levelDb.store (safeLevel (s.levelDb));
    applying.store (false);
    changeSequence.fetch_add (1, std::memory_order_acq_rel);
    loadedPositions = s.loaded;
    editedWhenOpened = s.editedBefore;
    setCurrent (s.name, s.factoryIndex, s.file);
}

void PresetManager::pushUndo (Snapshot&& s)
{
    undoSteps.push_back (std::move (s));
    if ((int) undoSteps.size() > maxUndoSteps)
        undoSteps.erase (undoSteps.begin());
    redoSteps.clear();
}

void PresetManager::aboutToReplaceSound()
{
    const juce::ScopedLock lock (historyLock);
    pushUndo (takeSnapshot());
    beforeGesture.reset();
    lastGestureIndex = -1;
}

bool PresetManager::canUndo() const
{
    const juce::ScopedLock lock (historyLock);
    return ! undoSteps.empty();
}

bool PresetManager::canRedo() const
{
    const juce::ScopedLock lock (historyLock);
    return ! redoSteps.empty();
}

void PresetManager::undo()
{
    const juce::ScopedLock lock (historyLock);
    if (undoSteps.empty())
        return;
    redoSteps.push_back (takeSnapshot());
    const auto step = std::move (undoSteps.back());
    undoSteps.pop_back();
    restore (step);
    beforeGesture.reset();
    lastGestureIndex = -1;
}

void PresetManager::redo()
{
    const juce::ScopedLock lock (historyLock);
    if (redoSteps.empty())
        return;
    undoSteps.push_back (takeSnapshot());
    const auto step = std::move (redoSteps.back());
    redoSteps.pop_back();
    restore (step);
    beforeGesture.reset();
    lastGestureIndex = -1;
}

void PresetManager::clearHistory()
{
    const juce::ScopedLock lock (historyLock);
    undoSteps.clear();
    redoSteps.clear();
    beforeGesture.reset();
    lastGestureIndex = -1;
}

// Every control on screen says when you take hold of it and when you let go
void PresetManager::audioProcessorParameterChangeGestureBegin (juce::AudioProcessor*, int)
{
    const juce::ScopedLock lock (historyLock);
    if (gestures++ == 0)
        beforeGesture = std::make_unique<Snapshot> (takeSnapshot());
}

void PresetManager::audioProcessorParameterChangeGestureEnd (juce::AudioProcessor*, int index)
{
    const juce::ScopedLock lock (historyLock);
    gestures = std::max (0, gestures - 1);
    if (gestures > 0 || beforeGesture == nullptr)
        return;
    const auto before = std::move (beforeGesture);
    if (samePositions (before->positions, positionsNow()))
        return; // nothing moved
    // The mouse wheel is a flurry of tiny turns: they're one step
    const auto now = juce::Time::getMillisecondCounter();
    if (index != lastGestureIndex || now - lastGestureTime > 500 || undoSteps.empty())
        pushUndo (std::move (*before));
    lastGestureIndex = index;
    lastGestureTime = now;
}

namespace
{
    juce::File& userFolderOverride()
    {
        static juce::File folder;
        return folder;
    }
}

void PresetManager::setUserFolderForTests (const juce::File& folder) { userFolderOverride() = folder; }

juce::File PresetManager::userFolder()
{
    if (userFolderOverride() != juce::File())
        return userFolderOverride();
    return juce::File::getSpecialLocation (juce::File::userDocumentsDirectory).getChildFile ("Dinyth").getChildFile ("Presets");
}

std::vector<PresetManager::Entry> PresetManager::allPresets() const
{
    std::vector<Entry> list;
    const auto& factory = factoryPresets();
    for (int i = 0; i < (int) factory.size(); ++i)
        list.push_back ({ factory[(size_t) i].name, factory[(size_t) i].category, i, {} });

    auto files = userFolder().findChildFiles (juce::File::findFiles, false, juce::String ("*") + fileExtension);
    files.sort();
    for (auto& f : files)
        list.push_back ({ f.getFileNameWithoutExtension(), userCategory, -1, f });
    return list;
}

juce::StringArray PresetManager::categories() const
{
    juce::StringArray list;
    for (auto& e : allPresets())
        list.addIfNotAlreadyThere (e.category);
    return list;
}

void PresetManager::setValue (const juce::String& id, float realValue)
{
    if (batch != nullptr)
    {
        batch->push_back ({ id, realValue }); // collected, then applied all at once
        return;
    }
    if (auto* param = apvts.getParameter (id))
        param->setValueNotifyingHost (param->convertTo0to1 (realValue));
}

void PresetManager::resetToDefaults()
{
    applyAll ({}, initLevelDb());
}

float PresetManager::initLevelDb()
{
    return factoryPresets().front().levelDb;
}

float PresetManager::safeLevel (float db)
{
    // (checked bit by bit, so a fast-maths build can't optimise the test away)
    return dsp::isFiniteBits (db) ? juce::jlimit (minLevelDb, maxLevelDb, db) : initLevelDb();
}

void PresetManager::applyAll (const std::vector<std::pair<juce::String, float>>& values, float newLevelDb)
{
    // Each setting goes straight from its old value to its new one, once. (Going through the
    // defaults first would let the audio thread hear Init for a moment.) Volume is yours: a
    // preset never touches it; its own level goes in levelDb instead.
    changeSequence.fetch_add (1, std::memory_order_acq_rel); // odd: the audio thread keeps the old settings
    applying.store (true);
    for (auto* param : apvts.processor.getParameters())
        if (auto* p = dynamic_cast<juce::RangedAudioParameter*> (param))
        {
            if (p->getParameterID() == Params::ID::masterVolume)
                continue;
            auto target = p->getDefaultValue();
            for (auto& [id, value] : values)
                if (id == p->getParameterID())
                    target = p->convertTo0to1 (value);
            if (! juce::approximatelyEqual (p->getValue(), target))
                p->setValueNotifyingHost (target);
            if (onApplyStepForTests)
                onApplyStepForTests();
        }
    levelDb.store (safeLevel (newLevelDb));
    applying.store (false);
    changeSequence.fetch_add (1, std::memory_order_acq_rel); // even again: take the new settings
}

PresetManager::Values PresetManager::currentValues() const
{
    Values values;
    for (auto* param : apvts.processor.getParameters())
        if (auto* p = dynamic_cast<juce::RangedAudioParameter*> (param))
            if (p->getParameterID() != Params::ID::masterVolume)
                values.push_back ({ p->getParameterID(), p->convertFrom0to1 (p->getValue()) });
    return values;
}

void PresetManager::applyMeasured (const Values& values, float newLevelDb, const juce::String& name)
{
    aboutToReplaceSound();
    applyAll (values, newLevelDb);
    rememberAsLoaded (false);
    setCurrent (name, notInList, {});
}

void PresetManager::setCurrent (const juce::String& name, int factoryIndex, const juce::File& file)
{
    {
        const juce::SpinLock::ScopedLockType lock (currentLock);
        currentName = name;
        currentFactory = factoryIndex;
        currentFile = file;
    }
    currentVersion.fetch_add (1);
}

juce::String PresetManager::getCurrentName() const
{
    const juce::SpinLock::ScopedLockType lock (currentLock);
    return currentName;
}

bool PresetManager::isCurrent (const Entry& e) const
{
    const juce::SpinLock::ScopedLockType lock (currentLock);
    if (e.factoryIndex >= 0)
        return e.factoryIndex == currentFactory;
    return currentFactory == -1 && e.file == currentFile;
}

bool PresetManager::currentIsUser() const
{
    const juce::SpinLock::ScopedLockType lock (currentLock);
    return currentFactory == -1;
}

void PresetManager::setCurrentFromProject (const juce::String& name, bool isUser)
{
    if (! isUser)
        for (int i = 0; i < (int) factoryPresets().size(); ++i)
            if (factoryPresets()[(size_t) i].name == name)
            {
                setCurrent (name, i, {});
                return;
            }
    const auto file = userFileFor (name);
    setCurrent (name, file.existsAsFile() ? -1 : notInList, file.existsAsFile() ? file : juce::File());
}

void PresetManager::loadInit()
{
    aboutToReplaceSound();
    resetToDefaults();
    rememberAsLoaded (false);
    setCurrent ("Init", 0, {});
}

void PresetManager::loadFactory (int index)
{
    const auto& factory = factoryPresets();
    if (index < 0 || index >= (int) factory.size())
        return;

    aboutToReplaceSound();
    applyAll (factory[(size_t) index].values, factory[(size_t) index].levelDb);
    rememberAsLoaded (false);
    setCurrent (factory[(size_t) index].name, index, {});
}

bool PresetManager::loadUserFile (const juce::File& file)
{
    auto xml = juce::XmlDocument::parse (file);
    if (xml == nullptr || ! xml->hasTagName ("DinythPreset"))
        return false;

    std::vector<std::pair<juce::String, float>> values;
    float oldStyleVolume = 0.0f;
    for (auto* child : xml->getChildWithTagNameIterator ("Param"))
    {
        values.push_back ({ child->getStringAttribute ("id"), (float) child->getDoubleAttribute ("value") });
        if (values.back().first == Params::ID::masterVolume)
            oldStyleVolume = values.back().second;
    }
    aboutToReplaceSound();
    // Presets saved before levels existed kept their level in Volume
    applyAll (values, xml->hasAttribute ("level") ? (float) xml->getDoubleAttribute ("level") : oldStyleVolume);
    rememberAsLoaded (false);
    setCurrent (file.getFileNameWithoutExtension(), -1, file);
    return true;
}

juce::File PresetManager::userFileFor (const juce::String& rawName)
{
    const auto name = juce::File::createLegalFileName (rawName.trim());
    return name.isEmpty() ? juce::File() : userFolder().getChildFile (name + fileExtension);
}

bool PresetManager::saveUser (const juce::String& rawName)
{
    const auto name = juce::File::createLegalFileName (rawName.trim());
    if (name.isEmpty())
        return false;

    juce::XmlElement xml ("DinythPreset");
    xml.setAttribute ("version", 2);
    xml.setAttribute ("level", (double) levelDb.load());
    for (auto* param : apvts.processor.getParameters())
        if (auto* p = dynamic_cast<juce::RangedAudioParameter*> (param))
        {
            auto* child = xml.createNewChildElement ("Param");
            child->setAttribute ("id", p->getParameterID());
            child->setAttribute ("value", (double) p->convertFrom0to1 (p->getValue()));
        }

    const auto folder = userFolder();
    if (! folder.createDirectory())
        return false;
    if (! xml.writeTo (userFileFor (name)))
        return false;
    rememberAsLoaded (false);
    setCurrent (name, -1, userFileFor (name));
    return true;
}

bool PresetManager::loadEntry (const Entry& e)
{
    if (e.factoryIndex < 0)
        return loadUserFile (e.file);
    loadFactory (e.factoryIndex);
    return true;
}

void PresetManager::step (int direction)
{
    const auto list = allPresets();
    if (list.empty())
        return;

    int index = -1;
    for (int i = 0; i < (int) list.size(); ++i)
        if (isCurrent (list[(size_t) i]))
            index = i;

    const auto count = (int) list.size();
    index = index < 0 ? (direction > 0 ? 0 : count - 1) : (index + direction + count) % count;
    for (int tries = 0; tries < count && ! loadEntry (list[(size_t) index]); ++tries) // (skip damaged files)
        index = (index + direction + count) % count;
}

void PresetManager::next() { step (1); }
void PresetManager::previous() { step (-1); }

void PresetManager::randomise()
{
    if (requestRandom)
    {
        requestRandom(); // measured in the background, then applyMeasured
        return;
    }
    const auto [values, name] = makeRandom();
    applyMeasured (values, initLevelDb(), name);
}

std::pair<PresetManager::Values, juce::String> PresetManager::makeRandom()
{
    using namespace Params::ID;
    auto r = [this] (float lo, float hi) { return lo + (hi - lo) * random.nextFloat(); };
    auto chance = [this] (float p) { return random.nextFloat() < p; };

    // Collect the whole sound first, then set every knob once (see applyAll)
    std::vector<std::pair<juce::String, float>> values;
    batch = &values;

    // First pick what kind of sound it is, then shape the details to suit it
    enum Kind { pad, pluck, bass, lead, keys };
    const auto kind = (Kind) random.nextInt (5);

    // The tone
    // Always at least one of the two main waves, so it's never silent
    const auto useSaw = chance (0.8f);
    setValue (sawLevel, useSaw ? r (0.5f, 1.0f) : 0.0f);
    setValue (pulseLevel, (! useSaw || chance (0.4f)) ? r (0.4f, 1.0f) : 0.0f);
    setValue (pulseWidth, r (0.0f, 0.6f));
    setValue (pwmDepth, chance (0.4f) ? r (0.1f, 0.6f) : 0.0f);
    setValue (subLevel, chance (0.6f) ? r (0.2f, 0.8f) : 0.0f);
    setValue (noiseLevel, chance (0.2f) ? r (0.02f, 0.15f) : 0.0f);
    setValue (vintage, r (0.1f, 0.6f));
    setValue (filterMode, chance (0.75f) ? 0.0f : (float) random.nextInt (2) + 1.0f);
    setValue (resonance, r (0.0f, kind == bass ? 0.7f : 0.45f));
    setValue (filterDrive, r (0.0f, 0.6f));
    setValue (keyTrack, r (0.3f, 0.8f));

    switch (kind)
    {
        case pad:
            setValue (uniVoices, (float) random.nextInt (3) + 1.0f);
            setValue (uniDetune, r (0.15f, 0.5f));
            setValue (cutoff, r (600.0f, 4000.0f));
            setValue (filterEnv, r (-0.1f, 0.3f));
            setValue (aAttack, r (0.2f, 2.5f));
            setValue (aRelease, r (0.8f, 4.0f));
            setValue (fAttack, r (0.3f, 3.0f));
            setValue (fDecay, r (1.0f, 5.0f));
            setValue (fSustain, r (0.3f, 0.8f));
            setValue (fRelease, r (1.0f, 4.0f));
            setValue (chorusMode, (float) random.nextInt (3) + 1.0f);
            setValue (reverbOn, 1.0f);
            setValue (reverbSize, r (0.5f, 0.9f));
            setValue (reverbMix, r (0.25f, 0.5f));
            setValue (lfoFilter, chance (0.5f) ? r (0.05f, 0.3f) : 0.0f);
            setValue (lfoRate, r (0.1f, 1.0f));
            break;
        case pluck:
            setValue (cutoff, r (200.0f, 1500.0f));
            setValue (filterEnv, r (0.35f, 0.7f));
            setValue (fAttack, 0.001f);
            setValue (fDecay, r (0.12f, 0.6f));
            setValue (fSustain, r (0.0f, 0.15f));
            setValue (aDecay, r (0.3f, 1.2f));
            setValue (aSustain, r (0.0f, 0.2f));
            setValue (aRelease, r (0.2f, 0.8f));
            setValue (chorusMode, chance (0.6f) ? 1.0f : 0.0f);
            setValue (delayOn, 1.0f);
            setValue (delayMix, r (0.15f, 0.35f));
            setValue (reverbOn, chance (0.6f) ? 1.0f : 0.0f);
            setValue (reverbMix, r (0.1f, 0.3f));
            break;
        case bass:
            setValue (oscOctave, chance (0.7f) ? 1.0f : 0.0f);
            setValue (subLevel, r (0.4f, 1.0f));
            setValue (cutoff, r (150.0f, 900.0f));
            setValue (filterEnv, r (0.2f, 0.6f));
            setValue (fDecay, r (0.1f, 0.5f));
            setValue (fSustain, r (0.0f, 0.3f));
            setValue (aRelease, r (0.05f, 0.25f));
            setValue (voiceMode, chance (0.6f) ? 2.0f : 1.0f);
            setValue (glide, chance (0.5f) ? r (0.15f, 0.35f) : 0.0f);
            setValue (filterDrive, r (0.2f, 0.7f));
            break;
        case lead:
            setValue (voiceMode, (float) random.nextInt (3));
            setValue (glide, chance (0.6f) ? r (0.15f, 0.4f) : 0.0f);
            setValue (cutoff, r (1000.0f, 6000.0f));
            setValue (filterEnv, r (0.0f, 0.4f));
            setValue (uniVoices, chance (0.4f) ? 1.0f : 0.0f);
            setValue (lfoPitch, r (0.03f, 0.12f));
            setValue (lfoDelay, r (0.2f, 0.8f));
            setValue (lfoShape, 1.0f);
            setValue (lfoRate, r (4.0f, 6.0f));
            setValue (delayOn, 1.0f);
            setValue (delayMix, r (0.1f, 0.3f));
            setValue (reverbOn, 1.0f);
            setValue (reverbMix, r (0.1f, 0.25f));
            break;
        case keys:
            setValue (cutoff, r (800.0f, 3500.0f));
            setValue (filterEnv, r (0.15f, 0.45f));
            setValue (fDecay, r (0.4f, 1.5f));
            setValue (fSustain, r (0.1f, 0.4f));
            setValue (aDecay, r (1.0f, 3.0f));
            setValue (aSustain, r (0.2f, 0.6f));
            setValue (aRelease, r (0.3f, 1.0f));
            setValue (chorusMode, (float) random.nextInt (3) + 1.0f);
            setValue (reverbOn, chance (0.7f) ? 1.0f : 0.0f);
            setValue (reverbMix, r (0.1f, 0.3f));
            break;
    }

    // Sometimes add some colour
    if (chance (0.3f))
    {
        setValue (phaserOn, 1.0f);
        setValue (phaserRate, r (0.1f, 0.8f));
        setValue (phaserMix, r (0.3f, 0.6f));
    }
    if (chance (0.3f))
    {
        setValue (tapeOn, 1.0f);
        setValue (tapeWow, r (0.1f, 0.5f));
        setValue (tapeFlutter, r (0.05f, 0.3f));
    }
    if (chance (0.25f))
    {
        setValue (driveOn, 1.0f);
        setValue (driveAmount, r (0.1f, 0.5f));
    }

    batch = nullptr;
    return { std::move (values), "Random " + juce::String (random.nextInt ({ 100, 1000 })) };
}
