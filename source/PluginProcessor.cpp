#include "PluginProcessor.h"
#include "LevelMeter.h"
#include "PluginEditor.h"
#include <map>

// Fast access to every setting from the audio thread
struct PluginProcessor::RawParams
{
    explicit RawParams (juce::AudioProcessorValueTreeState& s) : state (s) {}

    // (the first read of each one happens in the constructor, so the audio thread never adds to the map)
    float get (const char* id) const
    {
        auto it = cache.find (id);
        if (it == cache.end())
        {
            Entry e;
            e.value = state.getRawParameterValue (id);
            jassert (e.value != nullptr);
            if (auto* param = state.getParameter (id))
                e.fallback = param->convertFrom0to1 (param->getDefaultValue());
            it = cache.emplace (id, e).first;
        }
        if (it->second.value == nullptr)
            return 0.0f;
        // A host could send nonsense (NaN, infinity): use the default instead
        const auto v = it->second.value->load();
        return dsp::isFiniteBits (v) ? v : it->second.fallback;
    }
    int getInt (const char* id) const { return juce::roundToInt (get (id)); }
    bool getBool (const char* id) const { return get (id) > 0.5f; }

    struct Entry
    {
        std::atomic<float>* value = nullptr;
        float fallback = 0.0f;
    };
    juce::AudioProcessorValueTreeState& state;
    mutable std::map<const char*, Entry> cache;
};

//==============================================================================
// Measures Random sounds in the background, so the screen never waits. It plays each one
// through its own private copy of Dinyth; the result is picked up on the screen's thread by its
// timer. (Only Random: a preset's level never changes on its own, whatever you switch.)
struct PluginProcessor::Measurer : juce::Thread, juce::Timer
{
    struct Job
    {
        PresetManager::Values values;
        juce::String name;
        int tries = 0;
        float level = 0.0f, tooQuietBy = 0.0f;
    };

    explicit Measurer (PluginProcessor& o) : juce::Thread ("Dinyth level meter"), owner (o)
    {
        meter.reset (new PluginProcessor (MeterTag {})); // made here, on the screen's thread
        startThread (juce::Thread::Priority::low);
        startTimerHz (20);
    }

    ~Measurer() override
    {
        stopTimer();
        signalThreadShouldExit();
        notify();
        stopThread (10000);
    }

    void request (Job job)
    {
        {
            const juce::ScopedLock sl (lock);
            waiting = std::make_unique<Job> (std::move (job));
        }
        notify();
    }

    // Being measured, or measured but not picked up yet
    bool isBusy() const
    {
        const juce::ScopedLock sl (lock);
        return waiting != nullptr || busy || done != nullptr;
    }

    std::unique_ptr<Job> takeFinished()
    {
        const juce::ScopedLock sl (lock);
        return std::move (done);
    }

    void run() override
    {
        while (! threadShouldExit())
        {
            std::unique_ptr<Job> job;
            {
                const juce::ScopedLock sl (lock);
                job = std::move (waiting);
                busy = job != nullptr;
            }
            if (job == nullptr)
            {
                wait (-1);
                continue;
            }
            job->level = measureWith (*meter, job->values, job->tooQuietBy, [this] { return threadShouldExit(); });
            const juce::ScopedLock sl (lock);
            done = std::move (job);
            busy = false;
        }
    }

    void timerCallback() override { owner.applyMeasurements(); }

    PluginProcessor& owner;
    std::unique_ptr<PluginProcessor> meter;
    juce::CriticalSection lock;
    std::unique_ptr<Job> waiting, done; // one at a time
    bool busy = false;
    std::vector<Job> ready; // measured sounds, waiting for the next press (screen's thread only)
    static constexpr size_t readyWanted = 3;
};

//==============================================================================
PluginProcessor::PluginProcessor() : PluginProcessor (MeterTag {})
{
    // Random sounds get measured (in the background) so they come out as loud as the factory
    // sounds. A few are kept ready, so after the first press they arrive at once.
    presets.requestRandom = [this] {
        if (measurer == nullptr) // (made on the first press: most Dinyths never need one)
            measurer = std::make_unique<Measurer> (*this);
        // A press while one is already on its way waits for that one: it never starts again
        randomWanted = true;
        randomWantedOver = presets.getCurrentVersion();
        applyMeasurements();
    };
}

PluginProcessor::PluginProcessor (MeterTag)
    : AudioProcessor (BusesProperties().withOutput ("Output", juce::AudioChannelSet::stereo(), true))
{
    raw = std::make_unique<RawParams> (apvts);

    // Look every setting up once now, so the audio thread never has to search
    EngineParams warmUp;
    readParams (warmUp);
    keyboardState.addListener (&keyboardListener);
}

void PluginProcessor::applyMeasurements()
{
    if (measurer == nullptr)
        return;
    auto& ready = measurer->ready;
    int tries = 0;
    if (auto job = measurer->takeFinished())
    {
        // Too quiet (or too loud) to sit next to the others: roll again (a few times at most)
        if (job->tooQuietBy > 4.0f && job->tries < 4)
            tries = job->tries + 1;
        else
            ready.push_back (std::move (*job));
    }

    // A preset (or project) loaded since the press wins
    if (randomWanted && randomWantedOver != presets.getCurrentVersion())
        randomWanted = false;
    if (randomWanted && ! ready.empty())
    {
        const auto job = std::move (ready.front());
        ready.erase (ready.begin());
        randomWanted = false;
        presets.applyMeasured (job.values, job.level, job.name);
    }

    if (ready.size() < Measurer::readyWanted && ! measurer->isBusy())
    {
        Measurer::Job job;
        std::tie (job.values, job.name) = presets.makeRandom();
        job.tries = tries;
        measurer->request (std::move (job));
    }
}

int PluginProcessor::randomSoundsReadyForTests() const { return measurer == nullptr ? 0 : (int) measurer->ready.size(); }

void PluginProcessor::finishMeasuringForTests()
{
    if (measurer == nullptr)
        return;
    // (also when nothing is wanted any more: what was being measured must have its chance to barge in)
    const auto giveUp = juce::Time::getMillisecondCounterHiRes() + 30000.0;
    const auto hadReady = measurer->ready.size();
    while (juce::Time::getMillisecondCounterHiRes() < giveUp)
    {
        applyMeasurements();
        if (! randomWanted && (measurer->ready.size() > hadReady || measurer->ready.size() >= Measurer::readyWanted || hadReady > 0))
            break;
        juce::Thread::sleep (2);
    }
}

float PluginProcessor::measureWith (PluginProcessor& meter, const PresetManager::Values& values, float& tooQuietBy,
                                    const std::function<bool()>& giveUp)
{
    tooQuietBy = 0.0f;
    // Plays the test phrase through the private copy and works out the level that puts it at
    // the factory sounds' loudness, at 48 kHz like the factory sounds were (a lower rate would
    // miss the top octave, and with it some of a bright sound's peaks)
    constexpr double rate = 48000.0;
    constexpr int block = 512;
    auto startLevel = PresetManager::defaultLevelDb();
    meter.presets.applyForMeasuring (values, startLevel);
    auto play = [&] (const std::vector<LevelMeter::Note>& notes, double seconds, const std::vector<double>& silenceAt = {}) {
        meter.setPlayConfigDetails (0, 2, rate, block);
        meter.prepareToPlay (rate, block);
        const auto total = (int) (seconds * rate);
        juce::AudioBuffer<float> audio (2, total), buffer (2, block);
        audio.clear();
        for (int start = 0; start < total && ! giveUp(); start += block) // (Dinyth may be closing)
        {
            const auto length = std::min (block, total - start);
            juce::MidiBuffer midi;
            for (auto when : silenceAt)
            {
                const auto at = (int) (when * rate);
                if (at >= start && at < start + length)
                    midi.addEvent (juce::MidiMessage::allSoundOff (1), at - start);
            }
            for (auto& n : notes)
            {
                const auto on = (int) (n.start * rate), off = (int) ((n.start + n.length) * rate);
                if (on >= start && on < start + length)
                    midi.addEvent (juce::MidiMessage::noteOn (1, n.note, n.velocity), on - start);
                if (off >= start && off < start + length)
                    midi.addEvent (juce::MidiMessage::noteOff (1, n.note), off - start);
            }
            buffer.setSize (2, length, false, false, true);
            buffer.clear();
            meter.processBlock (buffer, midi);
            audio.copyFrom (0, start, buffer, 0, 0, length);
            audio.copyFrom (1, start, buffer, 1, 0, length);
        }
        return audio;
    };

    // As loud as the factory sounds...
    const auto loudness = LevelMeter::loudestDb (play (LevelMeter::phrase(), 4.0), rate);
    if (loudness < -90.0)
        return startLevel; // silent (shouldn't happen): leave it alone
    auto level = startLevel + (float) (LevelMeter::targetDb - loudness);
    // Drive and the tape use the level too (it tells them how loud the sound is), so with them on,
    // a dB of level isn't quite a dB of loudness: look again, and learn how much it is
    auto lastLevel = startLevel;
    auto lastLoudness = (float) loudness;
    auto best = level, bestMiss = 100.0f;
    for (int again = 0; again < 5 && ! giveUp(); ++again)
    {
        startLevel = PresetManager::safeLevel (level);
        meter.presets.applyForMeasuring (values, startLevel);
        const auto now = (float) LevelMeter::loudestDb (play (LevelMeter::phrase(), 4.0), rate);
        const auto miss = (float) LevelMeter::targetDb - now;
        if (std::abs (miss) < std::abs (bestMiss))
        {
            best = startLevel;
            bestMiss = miss;
        }
        if (std::abs (miss) < 0.25f)
            break;
        const auto moved = startLevel - lastLevel;
        const auto slope = std::abs (moved) > 0.05f ? juce::jlimit (0.25f, 1.0f, (now - lastLoudness) / moved) : 1.0f;
        lastLevel = startLevel;
        lastLoudness = now;
        level = startLevel + miss / slope;
    }
    level = best;

    // The same sound comes out a little different each time (its waves start at random points),
    // by over 2 dB for some. So play the settled sound a few more times, aim their average at the
    // target, and keep the loudest of them close to it as well.
    startLevel = PresetManager::safeLevel (level);
    meter.presets.applyForMeasuring (values, startLevel);
    float average = 0.0f, loudestPlay = -200.0f, quietestPlay = 200.0f;
    constexpr int plays = 6;
    for (int i = 0; i < plays && ! giveUp(); ++i)
    {
        const auto now = (float) LevelMeter::loudestDb (play (LevelMeter::phrase(), 4.0), rate);
        average += now / (float) plays;
        loudestPlay = std::max (loudestPlay, now);
        quietestPlay = std::min (quietestPlay, now);
    }
    const auto target = (float) LevelMeter::targetDb;
    level = startLevel - std::max (average - target, loudestPlay - (target + 1.2f));
    const auto uneven = loudestPlay - quietestPlay > 2.5f;

    // ...but never so loud that a full 8-note chord at full velocity needs the limiter. Each
    // note starts somewhere new in its wave, and how they line up changes the chord's peak, so
    // the chord is played three times (each time starting differently) and the loudest counts.
    std::vector<LevelMeter::Note> chord;
    for (int take = 0; take < 3; ++take)
        for (int n = 0; n < 8; ++n)
            chord.push_back ({ take * 2.1, 2.0, 48 + n * 3, 1.0f });
    const auto wanted = level;
    for (int again = 0; again < 4 && ! giveUp(); ++again)
    {
        startLevel = PresetManager::safeLevel (level);
        meter.presets.applyForMeasuring (values, startLevel);
        const auto loudestChord = play (chord, 6.3, { 2.0, 4.1 });
        const auto peak = std::max (loudestChord.getMagnitude (0, 0, loudestChord.getNumSamples()),
                                    loudestChord.getMagnitude (1, 0, loudestChord.getNumSamples()));
        const auto over = juce::Decibels::gainToDecibels (peak) - LevelMeter::chordPeakDb;
        // (the meter's own limiter may be holding the peak down: then it's over by more than it looks)
        const auto held = meter.takeLimiterReductionDb();
        if (over <= 0.05f && held <= 0.0f)
            break;
        // Lowering the level changes Drive a little, so look again
        level = startLevel - std::max (over, 0.0f) - held;
    }
    level = juce::jlimit (-30.0f, 24.0f, level);
    tooQuietBy = wanted - level;
    if (uneven || std::abs (bestMiss) > 1.0f) // (it won't settle: driven so hard that the level hardly matters; or it's a
                                             // different loudness every time)
        tooQuietBy = std::max (tooQuietBy, 10.0f);
    return level;
}

PluginProcessor::~PluginProcessor()
{
    measurer.reset(); // first: its thread and timer use the rest
    keyboardState.removeListener (&keyboardListener);
}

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
    const auto louder = std::max (1.0, juce::Decibels::decibelsToGain (value (Params::ID::masterVolume))); // Volume turned up
    auto tail = value (Params::ID::aRelease) + 0.5;
    if (value (Params::ID::delayOn) > 0.5 || space > 0.001)
    {
        const auto feedback = juce::jlimit (0.01, 0.99, value (Params::ID::delayFeedback));
        // (at the song's tempo; until the host has told us one, a slow song's. The delay itself stops at 8 s)
        const auto seconds = std::min (8.0, Params::delayTimeBeats ((int) value (Params::ID::delayTime)) * 60.0 / songBpm.load());
        // The first echo is as loud as Mix lets it be, and each one after is quieter by the feedback
        const auto mix = juce::jlimit (0.001, 1.0, (value (Params::ID::delayOn) > 0.5 ? value (Params::ID::delayMix) : 0.0) + 0.3 * space) * louder;
        tail += seconds * (1.0 + std::max (0.0, std::log (1.0e-4 / mix) / std::log (feedback)));
    }
    if (value (Params::ID::reverbOn) > 0.5 || space > 0.001)
    {
        // The plate's loop is about 0.73 s and loses (0.3 + 0.65 size)^2 each time round
        const auto decay = 0.3 + 0.65 * value (Params::ID::reverbSize);
        const auto mix = juce::jlimit (0.001, 1.0, (value (Params::ID::reverbOn) > 0.5 ? value (Params::ID::reverbMix) : 0.0) + 0.45 * space) * louder;
        tail += 0.73 * std::max (0.0, std::log (1.0e-4 / mix) / std::log (decay * decay)) + 0.3;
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
    bypassGain = 1.0f;
    engine.prepare (sampleRate, samplesPerBlock);
    arp.prepare (sampleRate);
    fx.prepare (sampleRate, samplesPerBlock);
    // Room for blocks bigger than promised (some hosts do that): even bigger ones are split up,
    // so the audio thread never allocates
    work.setSize (2, biggestPart);
    pendingMidi.prepare();
    incoming.prepare();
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

void PluginProcessor::MidiStore::add (const juce::uint8* data, int numBytes, int position)
{
    // (SysEx and other long messages are skipped everywhere: Dinyth doesn't use them, and
    // reading one as a MidiMessage would allocate memory on the audio thread)
    if (numBytes > 3 || numBytes < 1)
        return;
    const auto kind = data[0] & 0xf0;
    const auto letsGo = kind == 0x80 || (numBytes == 3 && ((kind == 0x90 && data[2] == 0) || (kind == 0xb0 && data[1] >= 64 && data[2] < 64)
                                                          || (kind == 0xb0 && data[1] >= 120)));
    if (count >= capacity - (letsGo ? 0 : keptForNoteOffs))
    {
        overflowed = overflowed || letsGo;
        return;
    }
    buffer.addEvent (data, numBytes, position);
    ++count;
}

void PluginProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    if (resumingFromBypass)
        bypassGain = 1.0f; // everything from before is let go below: nothing to fade
    playParts (buffer, midi);
    if (bypassGain < 1.0f) // bypassed for less than the fade: back up from where it got to
        fadeForBypass (buffer, 1.0f);
}

void PluginProcessor::playParts (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    const auto total = buffer.getNumSamples();
    if (total <= biggestPart)
        processPart (buffer, midi, 0, true);
    else
        for (int start = 0; start < total; start += biggestPart)
        {
            const auto length = std::min (biggestPart, total - start);
            float* channels[2] = { buffer.getWritePointer (0, start), buffer.getNumChannels() > 1 ? buffer.getWritePointer (1, start) : nullptr };
            juce::AudioBuffer<float> part (channels, std::min (2, buffer.getNumChannels()), length);
            processPart (part, midi, start, start + length >= total);
        }
    midi.clear();
}

// `offset`: where this part starts in the host's block (its MIDI and song position are for the
// whole block)
void PluginProcessor::processPart (juce::AudioBuffer<float>& buffer, const juce::MidiBuffer& midi, int offset, bool lastPart)
{
    juce::ScopedNoDenormals noDenormals;
    const auto numSamples = buffer.getNumSamples();

    // A block with no samples can still carry notes: keep them for the next block
    if (numSamples == 0)
    {
        for (const auto metadata : midi)
            pendingMidi.add (metadata.data, metadata.numBytes, 0);
        return;
    }

    // Gather this block's MIDI into our own buffer (made roomy in prepareToPlay), so nothing is
    // ever swapped with or added to the host's buffer here
    incoming.clear();
    // Back from a bypass: let go of everything (we didn't hear the keys or pedal being let go)
    if (resumingFromBypass)
    {
        resumingFromBypass = false;
        incoming.add (juce::MidiMessage::allSoundOff (1), 0); // for the arp's held keys...
        incoming.add (juce::MidiMessage::controllerEvent (1, 121, 0), 0); // ...and its pedal
        if (! audioToScreen.push ({ -1, 0.0f })) // and the lit keys
            displayMissedNotes.store (true);
        engine.reset(); // the output was silent, so stopping at once can't click
        fx.forgetTails();
    }
    for (const auto metadata : pendingMidi.buffer)
        incoming.add (metadata.data, metadata.numBytes, 0);
    incoming.overflowed = incoming.overflowed || pendingMidi.overflowed;
    pendingMidi.clear();

    // The on-screen keyboard's notes join in (from a lock-free queue: never wait for the
    // screen), and the host's notes go the other way to light up the keys
    screenToAudio.popAll ([this] (const KeyEvent& e) {
        incoming.add (e.velocity > 0.0f ? juce::MidiMessage::noteOn (1, e.note, e.velocity) : juce::MidiMessage::noteOff (1, e.note), 0);
    });
    for (const auto metadata : midi)
    {
        const auto position = metadata.samplePosition - offset;
        if (metadata.numBytes > 3 || (position < 0 && offset > 0) || (position >= numSamples && ! lastPart))
            continue;
        incoming.add (metadata.data, metadata.numBytes, position);
        const auto m = metadata.getMessage();
        if (m.isNoteOnOrOff() && ! audioToScreen.push ({ m.getNoteNumber(), m.isNoteOn() ? m.getFloatVelocity() : 0.0f }))
            displayMissedNotes.store (true);
        else if ((m.isAllNotesOff() || m.isAllSoundOff()) && ! audioToScreen.push ({ -1, 0.0f }))
            displayMissedNotes.store (true);
    }
    incoming.finish (numSamples);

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
    bool hostGaveTempo = false;
    if (auto* head = getPlayHead())
        if (auto position = head->getPosition())
        {
            if (auto bpm = position->getBpm())
            {
                hostGaveTempo = true;
                tempo.bpm = *bpm > 0.0 && dsp::isFiniteBits ((float) *bpm) ? juce::jlimit (1.0, 2000.0, *bpm) : 120.0;
            }
            // Playing but no song position: there's nothing to lock to, so use our own clock
            // (or a position that isn't a number, or is further than any song goes)
            const auto sane = [] (double beat) { return dsp::isFiniteBits ((float) beat) && std::abs (beat) < 1.0e9; };
            if (auto ppq = position->getPpqPosition(); ppq && sane (*ppq))
            {
                tempo.ppqAtBlockStart = *ppq + offset * tempo.bpm / 60.0 / getSampleRate();
                tempo.isPlaying = position->getIsPlaying();
                // The bar: its length from the time signature, and where the current one began
                if (auto sig = position->getTimeSignature(); sig && sig->numerator > 0 && sig->denominator > 0)
                    tempo.beatsPerBar = sig->numerator * 4.0 / sig->denominator;
                if (auto barStart = position->getPpqPositionOfLastBarStart(); barStart && sane (*barStart))
                    tempo.barStartPpq = *barStart;
                else
                    tempo.barStartPpq = std::floor (tempo.ppqAtBlockStart / tempo.beatsPerBar) * tempo.beatsPerBar;
                // (further into a very big block, a new bar may have begun since)
                const auto barsSince = offset > 0 ? std::max (0.0, std::floor ((tempo.ppqAtBlockStart - tempo.barStartPpq) / tempo.beatsPerBar + 1.0e-9)) : 0.0;
                tempo.barStartPpq += barsSince * tempo.beatsPerBar;
                if (auto bars = position->getBarCount())
                    tempo.barCount = *bars + (long long) barsSince;
                else
                {
                    // No bar number (VST3 never gives one): count the bars ourselves as they go
                    // by. Only after a start or a jump do we have to guess from the position,
                    // and the guess assumes the time signature never changed.
                    const auto continuous = hostWasPlaying && tempo.isPlaying
                                            && std::abs (tempo.ppqAtBlockStart - hostPpqEnd) < 0.01;
                    if (! continuous)
                        countedBars = (long long) std::floor (tempo.barStartPpq / tempo.beatsPerBar + 0.5);
                    else if (tempo.barStartPpq > lastBarStartPpq + 1.0e-6)
                        ++countedBars; // a new bar began
                    lastBarStartPpq = tempo.barStartPpq;
                    tempo.barCount = countedBars;
                }
            }
        }
    if (hostGaveTempo)
        songBpm.store (tempo.bpm);
    // Dinyth's own clock, for when the song isn't playing. The arp, pump and synced LFO all
    // follow it, so they stay in time with each other. It carries on from where the song
    // stopped, and restarts on a key that starts a new phrase: one that starts the arp, or the
    // first one after silence. That key is beat 1.
    const auto beatsPerSample = tempo.bpm / 60.0 / getSampleRate();
    if (! tempo.isPlaying)
    {
        if (hostWasPlaying)
            internalPpq = hostPpqEnd;
        for (const auto metadata : incoming.buffer)
            if (metadata.getMessage().isNoteOn())
            {
                const auto nothingHeld = ! arp.anyKeyDown() && ! arp.isRunning();
                if (nothingHeld && (params.arpOn || engine.activeVoiceCount() == 0))
                {
                    tempo.restartSample = metadata.samplePosition;
                    tempo.ppqBeforeRestart = internalPpq;
                    internalPpq = -metadata.samplePosition * beatsPerSample;
                }
                break; // only the first key in a block can find nothing held
            }
        tempo.ppqAtBlockStart = internalPpq;
        tempo.barStartPpq = std::floor (internalPpq / tempo.beatsPerBar) * tempo.beatsPerBar;
        tempo.barCount = (long long) std::floor (internalPpq / tempo.beatsPerBar);
    }
    else
        hostPpqEnd = tempo.ppqAtBlockStart + numSamples * beatsPerSample;
    hostWasPlaying = tempo.isPlaying;
    tempo.hasOwnClock = true;
    internalPpq += numSamples * beatsPerSample;

    params.arpWasRunning = arp.isRunning();
    const auto& notes = arp.process (incoming.buffer, numSamples, params, tempo);

    // Nothing playing, nothing coming in, and every tail long gone: skip the work
    // (the delay and reverb must be empty too: slow echoes can be seconds apart)
    if (sleepAllowed && notes.isEmpty() && engine.activeVoiceCount() == 0 && quietSamples >= (int) getSampleRate()
        && fx.isEmpty())
    {
        buffer.clear();
        if (! sleeping)
            fx.prepareForSleep();
        if (buffer.getNumChannels() >= 2)
            fx.skip (buffer.getWritePointer (0), buffer.getWritePointer (1), numSamples, params, tempo);
        else
        {
            juce::AudioBuffer<float> silent (work.getArrayOfWritePointers(), 2, numSamples);
            silent.clear();
            fx.skip (silent.getWritePointer (0), silent.getWritePointer (1), numSamples, params, tempo);
        }
        activeVoices.store (0);
        sleeping = true;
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
}

void PluginProcessor::KeyboardListener::handleNoteOn (juce::MidiKeyboardState*, int, int note, float velocity)
{
    if (! owner.showingHostNotes)
        owner.screenToAudio.push ({ note, std::max (velocity, 0.01f) });
}

void PluginProcessor::KeyboardListener::handleNoteOff (juce::MidiKeyboardState*, int, int note, float)
{
    if (! owner.showingHostNotes)
        owner.screenToAudio.push ({ note, 0.0f });
}

void PluginProcessor::updateKeyboardDisplay()
{
    showingHostNotes = true;
    audioToScreen.popAll ([this] (const KeyEvent& e) {
        if (e.note < 0)
            keyboardState.allNotesOff (0);
        else if (e.velocity > 0.0f)
            keyboardState.noteOn (1, e.note, e.velocity);
        else
            keyboardState.noteOff (1, e.note, 0.0f);
    });
    // The queue overflowed (the window was closed for a while), so some of the key-ups never made
    // it: what's lit can't be trusted. (Last, or a note still in the queue would stay lit.)
    if (displayMissedNotes.exchange (false))
        keyboardState.allNotesOff (0);
    showingHostNotes = false;
}

void PluginProcessor::processBlockBypassed (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
{
    // Going into bypass: play on for 5 ms while fading out, so it never clicks
    if (! resumingFromBypass && buffer.getNumSamples() > 0)
    {
        playParts (buffer, midi);
        fadeForBypass (buffer, 0.0f);
        resumingFromBypass = bypassGain <= 0.0f;
        return;
    }
    buffer.clear();
}

void PluginProcessor::fadeForBypass (juce::AudioBuffer<float>& buffer, float target)
{
    const auto step = (float) (1.0 / (0.005 * getSampleRate()));
    for (int i = 0; i < buffer.getNumSamples(); ++i)
    {
        bypassGain = target > bypassGain ? std::min (target, bypassGain + step) : std::max (target, bypassGain - step);
        for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
            buffer.getWritePointer (ch)[i] *= bypassGain;
    }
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
    state.setProperty ("presetIsUser", presets.currentIsUser(), nullptr);
    state.setProperty ("presetLevel", presets.getLevelDb(), nullptr);
    state.setProperty ("presetEdited", presets.isEdited(), nullptr);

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
    presets.setCurrentFromProject (state.getProperty ("presetName", "Init").toString(),
                                   (bool) state.getProperty ("presetIsUser", false));
    const auto level = (float) (double) state.getProperty ("presetLevel", 0.0);
    const auto edited = (bool) state.getProperty ("presetEdited", false);

    for (auto property : { "editorWidth", "editorHeight", "presetName", "presetIsUser", "presetLevel", "presetEdited" })
        state.removeProperty (property, nullptr);

    // All at once, like a preset load: the audio thread keeps the old settings until it's done
    presets.changeSequence.fetch_add (1, std::memory_order_acq_rel); // odd: being changed
    // (projects saved before preset levels existed kept their level in Volume: no extra level)
    presets.setLevelDb (level);
    presets.applying.store (true); // the project's own level stands: no re-measuring
    apvts.replaceState (state);
    presets.applying.store (false);
    presets.changeSequence.fetch_add (1, std::memory_order_acq_rel); // even again
    presets.rememberAsLoaded (edited);
    presets.clearHistory(); // undo never goes back past opening a project
}

//==============================================================================
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new PluginProcessor();
}
