#include "PluginProcessor.h"
#include "PluginEditor.h"
#include <map>

// Fast access to every setting from the audio thread
struct PluginProcessor::RawParams
{
    explicit RawParams (juce::AudioProcessorValueTreeState& s) : state (s) {}

    float get (const char* id) const
    {
        auto it = cache.find (id);
        if (it == cache.end())
        {
            auto* p = state.getRawParameterValue (id);
            jassert (p != nullptr);
            it = cache.emplace (id, p).first;
        }
        return it->second != nullptr ? it->second->load() : 0.0f;
    }
    int getInt (const char* id) const { return juce::roundToInt (get (id)); }
    bool getBool (const char* id) const { return get (id) > 0.5f; }

    juce::AudioProcessorValueTreeState& state;
    mutable std::map<const char*, std::atomic<float>*> cache;
};

//==============================================================================
PluginProcessor::PluginProcessor()
    : AudioProcessor (BusesProperties().withOutput ("Output", juce::AudioChannelSet::stereo(), true))
{
    raw = std::make_unique<RawParams> (apvts);

    // Look every setting up once now, so the audio thread never has to search
    EngineParams warmUp;
    readParams (warmUp);
}

PluginProcessor::~PluginProcessor() = default;

//==============================================================================
const juce::String PluginProcessor::getName() const { return JucePlugin_Name; }
bool PluginProcessor::acceptsMidi() const { return true; }
bool PluginProcessor::producesMidi() const { return false; }
bool PluginProcessor::isMidiEffect() const { return false; }
double PluginProcessor::getTailLengthSeconds() const
{
    // How long the sound can ring after the last note: the release, plus the echoes and the
    // reverb dying down to -80 dB (worked out from the settings, capped at two minutes)
    auto value = [this] (const char* id) { return (double) apvts.getRawParameterValue (id)->load(); };
    const auto space = value (Params::ID::macroSpace);
    auto tail = value (Params::ID::aRelease) + 0.5;
    if (value (Params::ID::delayOn) > 0.5 || space > 0.001)
    {
        const auto feedback = juce::jlimit (0.01, 0.99, value (Params::ID::delayFeedback));
        const auto bpm = 60.0; // a slow song: the longest the echoes can be
        const auto seconds = Params::delayTimeBeats ((int) value (Params::ID::delayTime)) * 60.0 / bpm;
        tail += seconds * (1.0 + std::log (1.0e-4) / std::log (feedback));
    }
    if (value (Params::ID::reverbOn) > 0.5 || space > 0.001)
    {
        // The plate's loop is about 0.73 s and loses (0.3 + 0.65 size)^2 each time round
        const auto decay = 0.3 + 0.65 * value (Params::ID::reverbSize);
        tail += 0.73 * std::log (1.0e-4) / std::log (decay * decay) + 0.3;
    }
    return std::min (tail, 120.0);
}

int PluginProcessor::getNumPrograms() { return 1; }
int PluginProcessor::getCurrentProgram() { return 0; }
void PluginProcessor::setCurrentProgram (int index) { juce::ignoreUnused (index); }

const juce::String PluginProcessor::getProgramName (int index)
{
    juce::ignoreUnused (index);
    return "Dinyth"; // a fixed name: hosts can ask for it from any thread
}

void PluginProcessor::changeProgramName (int index, const juce::String& newName) { juce::ignoreUnused (index, newName); }

//==============================================================================
void PluginProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    engine.prepare (sampleRate, samplesPerBlock);
    arp.prepare (sampleRate);
    fx.prepare (sampleRate, samplesPerBlock);
    // Room for blocks bigger than promised (some hosts do that), so the audio thread never allocates
    work.setSize (2, std::max (samplesPerBlock, 8192));
    pendingMidi.ensureSize (32768);
    pendingMidi.clear();
    incoming.ensureSize (32768);
    incoming.clear();
    keyboardState.reset();
    quietSamples = 0;
    sleeping = false;

    // What the host should allow for: the oversampling filters and the limiter's look-ahead
    setLatencySamples (engine.latencySamples() + fx.latencySamples());
}

void PluginProcessor::releaseResources() {}

bool PluginProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto out = layouts.getMainOutputChannelSet();
    return out == juce::AudioChannelSet::mono() || out == juce::AudioChannelSet::stereo();
}

void PluginProcessor::readParams (EngineParams& p) const
{
    using namespace Params::ID;
    auto& r = *raw;

    p.octave = r.getInt (oscOctave) - 2;
    p.tune = r.getInt (oscTune);
    p.sawLevel = r.get (sawLevel);
    p.pulseLevel = r.get (pulseLevel);
    p.pulseWidth = r.get (pulseWidth);
    p.pwmDepth = r.get (pwmDepth);
    p.subLevel = r.get (subLevel);
    p.noiseLevel = r.get (noiseLevel);

    p.stackVoices = r.getInt (uniVoices) + 1;
    p.detune = r.get (uniDetune);
    p.spread = r.get (uniWidth);
    p.vintage = r.get (vintage);

    p.hpf = r.get (hpfCutoff);
    p.filterMode = r.getInt (filterMode);
    p.cutoff = r.get (cutoff);
    p.resonance = r.get (resonance);
    p.filterEnv = r.get (filterEnv);
    p.keyTrack = r.get (keyTrack);
    p.filterVel = r.get (filterVel);
    p.filterDrive = r.get (filterDrive);

    p.fAttack = r.get (fAttack);
    p.fDecay = r.get (fDecay);
    p.fSustain = r.get (fSustain);
    p.fRelease = r.get (fRelease);
    p.aAttack = r.get (aAttack);
    p.aDecay = r.get (aDecay);
    p.aSustain = r.get (aSustain);
    p.aRelease = r.get (aRelease);
    p.ampVel = r.get (ampVel);
    p.pEnvAmount = r.get (pEnvAmount);
    p.pEnvDecay = r.get (pEnvDecay);

    p.lfoShape = r.getInt (lfoShape);
    p.lfoSync = r.getBool (lfoSync);
    p.lfoRate = r.get (lfoRate);
    p.lfoDivision = r.getInt (lfoDivision);
    p.lfoDelay = r.get (lfoDelay);
    p.lfoRetrig = r.getBool (lfoRetrig);
    p.lfoPitch = r.get (lfoPitch);
    p.lfoFilter = r.get (lfoFilter);
    p.lfoAmp = r.get (lfoAmp);

    p.voiceMode = r.getInt (voiceMode);
    p.glide = r.get (glide);
    static constexpr float bendRanges[] = { 1.0f, 2.0f, 3.0f, 5.0f, 7.0f, 12.0f }; // matches bendRangeChoices
    p.bendRange = bendRanges[juce::jlimit (0, 5, r.getInt (bendRange))];
    p.modWheelVib = r.get (modWheelVib);

    p.arpOn = r.getBool (arpOn);
    p.arpMode = r.getInt (arpMode);
    p.arpRate = r.getInt (arpRate);
    p.arpOctaves = r.getInt (arpOctaves) + 1;
    p.arpGate = r.get (arpGate);
    p.arpSwing = r.get (arpSwing);
    p.arpHold = r.getBool (arpHold);

    p.driveOn = r.getBool (driveOn);
    p.driveAmount = r.get (driveAmount);
    p.driveTone = r.get (driveTone);
    p.chorusMode = r.getInt (chorusMode);
    p.phaserOn = r.getBool (phaserOn);
    p.phaserRate = r.get (phaserRate);
    p.phaserDepth = r.get (phaserDepth);
    p.phaserFeedback = r.get (phaserFeedback);
    p.phaserMix = r.get (phaserMix);
    p.tapeOn = r.getBool (tapeOn);
    p.tapeWow = r.get (tapeWow);
    p.tapeFlutter = r.get (tapeFlutter);
    p.tapeAge = r.get (tapeAge);
    p.delayOn = r.getBool (delayOn);
    p.delayTime = r.getInt (delayTime);
    p.delayFeedback = r.get (delayFeedback);
    p.delayTone = r.get (delayTone);
    p.delayMix = r.get (delayMix);
    p.delayPingPong = r.getBool (delayPingPong);
    p.reverbOn = r.getBool (reverbOn);
    p.reverbSize = r.get (reverbSize);
    p.reverbTone = r.get (reverbTone);
    p.reverbPreDelay = r.get (reverbPreDelay);
    p.reverbMix = r.get (reverbMix);
    p.pumpOn = r.getBool (pumpOn);
    p.pumpAmount = r.get (pumpAmount);
    p.pumpRate = r.getInt (pumpRate);

    p.macroTone = r.get (macroTone);
    p.macroMotion = r.get (macroMotion);
    p.macroSpace = r.get (macroSpace);
    p.macroCharacter = r.get (macroCharacter);
    p.masterVolumeDb = r.get (masterVolume);
}

void PluginProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    juce::ScopedNoDenormals noDenormals;
    const auto numSamples = buffer.getNumSamples();

    // A block with no samples can still carry notes: keep them for the next block
    if (numSamples == 0)
    {
        for (const auto metadata : midi)
            pendingMidi.addEvent (metadata.getMessage(), 0);
        midi.clear();
        return;
    }

    // Gather this block's MIDI into our own buffer (made roomy in prepareToPlay), so nothing is
    // ever swapped with or added to the host's buffer here
    incoming.clear();
    for (const auto metadata : pendingMidi)
        incoming.addEvent (metadata.getMessage(), 0);
    pendingMidi.clear();
    for (const auto metadata : midi)
        incoming.addEvent (metadata.getMessage(), metadata.samplePosition);

    // The on-screen keyboard's notes join in
    keyboardState.processNextMidiBuffer (incoming, 0, numSamples, true);

    // Read the settings all at once. While a preset is being applied (on the screen's thread),
    // keep last block's settings, so a block never hears half the old preset and half the new.
    {
        const auto sequence = presets.changeSequence.load (std::memory_order_acquire);
        if ((sequence & 1u) == 0)
        {
            fresh = params;
            readParams (fresh);
            fresh.presetLevelDb = presets.getLevelDb();
            if (presets.changeSequence.load (std::memory_order_acquire) == sequence)
                params = fresh;
        }
    }

    // Where the song is, for everything that follows the tempo
    TempoInfo tempo;
    if (auto* head = getPlayHead())
        if (auto position = head->getPosition())
        {
            if (auto bpm = position->getBpm())
                tempo.bpm = *bpm;
            // Playing but no song position: there's nothing to lock to, so use our own clock
            if (auto ppq = position->getPpqPosition())
            {
                tempo.ppqAtBlockStart = *ppq;
                tempo.isPlaying = position->getIsPlaying();
                // The bar: its length from the time signature, and where the current one began
                if (auto sig = position->getTimeSignature(); sig && sig->numerator > 0 && sig->denominator > 0)
                    tempo.beatsPerBar = sig->numerator * 4.0 / sig->denominator;
                if (auto barStart = position->getPpqPositionOfLastBarStart())
                    tempo.barStartPpq = *barStart;
                else
                    tempo.barStartPpq = std::floor (tempo.ppqAtBlockStart / tempo.beatsPerBar) * tempo.beatsPerBar;
                if (auto bars = position->getBarCount())
                    tempo.barCount = *bars;
                else
                    tempo.barCount = (long long) std::floor (tempo.barStartPpq / tempo.beatsPerBar + 0.5);
            }
        }
    if (! tempo.isPlaying)
        tempo.ppqAtBlockStart = internalPpq;
    internalPpq += numSamples * tempo.bpm / 60.0 / getSampleRate();

    if (work.getNumSamples() < numSamples)
        work.setSize (2, numSamples, false, false, true);

    params.arpWasRunning = arp.isRunning();
    const auto& notes = arp.process (incoming, numSamples, params, tempo);

    // Nothing playing, nothing coming in, and every tail long gone: skip the work
    if (notes.isEmpty() && engine.activeVoiceCount() == 0 && quietSamples >= (int) getSampleRate())
    {
        buffer.clear();
        activeVoices.store (0);
        sleeping = true;
        midi.clear();
        return;
    }
    if (sleeping)
    {
        engine.wakeUp(); // knobs moved while asleep jump straight to where they are
        sleeping = false;
    }

    juce::AudioBuffer<float> stereo (work.getArrayOfWritePointers(), 2, numSamples);
    engine.process (stereo, notes, params, tempo);
    fx.process (stereo.getWritePointer (0), stereo.getWritePointer (1), numSamples, params, tempo);

    const auto loudest = std::max (stereo.getMagnitude (0, 0, numSamples), stereo.getMagnitude (1, 0, numSamples));
    if (engine.activeVoiceCount() == 0 && loudest < 1.0e-6f)
        quietSamples = std::min (quietSamples + numSamples, 1 << 30);
    else
        quietSamples = 0;

    if (buffer.getNumChannels() >= 2)
    {
        buffer.copyFrom (0, 0, stereo, 0, 0, numSamples);
        buffer.copyFrom (1, 0, stereo, 1, 0, numSamples);
        for (int ch = 2; ch < buffer.getNumChannels(); ++ch)
            buffer.clear (ch, 0, numSamples);
    }
    else if (buffer.getNumChannels() == 1)
    {
        buffer.copyFrom (0, 0, stereo.getReadPointer (0), numSamples, 0.5f);
        buffer.addFrom (0, 0, stereo, 1, 0, numSamples, 0.5f);
    }

    // Keep the last part of the output for the oscilloscope
    auto write = scopeWrite.load();
    const auto* l = stereo.getReadPointer (0);
    const auto* r = stereo.getReadPointer (1);
    for (int i = 0; i < numSamples; ++i)
    {
        scopeBuffer[(size_t) write].store (0.5f * (l[i] + r[i]), std::memory_order_relaxed);
        write = (write + 1) % scopeSize;
    }
    scopeWrite.store (write);
    activeVoices.store (engine.activeVoiceCount());
    lfoFade.store (engine.lfoFade());
    limiterReductionDb.store (std::max (limiterReductionDb.load(), fx.takeLimiterReductionDb()));

    midi.clear();
}

void PluginProcessor::copyScope (std::vector<float>& destination)
{
    destination.resize ((size_t) scopeSize);
    const auto start = scopeWrite.load();
    for (int i = 0; i < scopeSize; ++i)
        destination[(size_t) i] = scopeBuffer[(size_t) ((start + i) % scopeSize)].load (std::memory_order_relaxed);
}

//==============================================================================
bool PluginProcessor::hasEditor() const { return true; }

juce::AudioProcessorEditor* PluginProcessor::createEditor() { return new PluginEditor (*this); }

void PluginProcessor::markChanged()
{
    updateHostDisplay (juce::AudioProcessorListener::ChangeDetails().withNonParameterStateChanged (true));
}

//==============================================================================
// Saved as XML: the settings, plus the window size and the preset name
void PluginProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    auto state = apvts.copyState();
    state.setProperty ("editorWidth", editorWidth.load(), nullptr);
    state.setProperty ("editorHeight", editorHeight.load(), nullptr);
    state.setProperty ("presetName", presets.getCurrentName(), nullptr);
    state.setProperty ("presetLevel", presets.getLevelDb(), nullptr);

    if (auto xml = state.createXml())
        copyXmlToBinary (*xml, destData);
}

void PluginProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    auto xml = getXmlFromBinary (data, sizeInBytes);
    if (xml == nullptr || ! xml->hasTagName (apvts.state.getType()))
        return; // not ours, or damaged: keep what we have

    auto state = juce::ValueTree::fromXml (*xml);
    editorWidth.store ((int) state.getProperty ("editorWidth", 1100));
    editorHeight.store ((int) state.getProperty ("editorHeight", 720));
    presets.setCurrentName (state.getProperty ("presetName", "Init").toString());
    // Projects saved before preset levels existed kept their level in Volume: no extra level
    presets.setLevelDb ((float) (double) state.getProperty ("presetLevel", 0.0));

    for (auto property : { "editorWidth", "editorHeight", "presetName", "presetLevel" })
        state.removeProperty (property, nullptr);
    apvts.replaceState (state);
}

//==============================================================================
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new PluginProcessor();
}
