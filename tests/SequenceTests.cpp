#include "helpers/render_helpers.h"
#include "ui/Controls.h"
#include <catch2/catch_test_macros.hpp>
#include <cstdio>
#include <set>

// Bugs that only show up in a sequence of things: held until silent and then played again, the
// pedal plus stealing, edits plus presets, bypassing mid-note. And a long random run that checks
// a few simple rules hold whatever happens.

namespace
{
    // A plugin being played live, block by block, with the song stopped
    struct Rig
    {
        PluginProcessor plugin;
        juce::AudioBuffer<float> buffer { 2, 256 };
        juce::MidiBuffer midi;
        std::vector<float> out;

        Rig()
        {
            plugin.setPlayConfigDetails (0, 2, 48000.0, 256);
            plugin.prepareToPlay (48000.0, 256);
        }
        void set (const char* id, float v) { render::setParam (plugin, id, v); }
        void on (int note, float velocity = 0.8f) { midi.addEvent (juce::MidiMessage::noteOn (1, note, velocity), 0); }
        void off (int note) { midi.addEvent (juce::MidiMessage::noteOff (1, note), 0); }
        void pedal (bool down) { midi.addEvent (juce::MidiMessage::controllerEvent (1, 64, down ? 127 : 0), 0); }
        void run (double seconds, bool bypassed = false)
        {
            for (int b = 0; b < std::max (1, (int) std::ceil (seconds * 48000.0 / 256.0)); ++b)
            {
                buffer.clear();
                if (bypassed)
                    plugin.processBlockBypassed (buffer, midi);
                else
                    plugin.processBlock (buffer, midi);
                midi.clear();
                out.insert (out.end(), buffer.getReadPointer (0), buffer.getReadPointer (0) + 256);
            }
        }
        // How loud one frequency is over the last `seconds`, in dB
        double tone (double hz, double seconds) const
        {
            const auto n = (size_t) (seconds * 48000.0);
            const auto w = juce::MathConstants<double>::twoPi * hz / 48000.0;
            double re = 0.0, im = 0.0, total = 0.0;
            for (size_t i = 0; i < n; ++i)
            {
                const auto window = 0.5 - 0.5 * std::cos (juce::MathConstants<double>::twoPi * (double) i / (double) n);
                const auto x = window * out[out.size() - n + i];
                re += x * std::cos (w * (double) i);
                im += x * std::sin (w * (double) i);
                total += window;
            }
            return 20.0 * std::log10 (2.0 * std::sqrt (re * re + im * im) / total + 1.0e-12);
        }
        double steepest (size_t from) const
        {
            double most = 0.0;
            for (auto i = std::max<size_t> (from, 1); i < out.size(); ++i)
                most = std::max (most, (double) std::abs (out[i] - out[i - 1]));
            return most;
        }
    };

    float value (PluginProcessor& p, const char* id) { return p.apvts.getRawParameterValue (id)->load(); }

    // Turning a knob in the window: the drag begins, moves, and ends
    void turnKnob (PluginProcessor& p, const char* id, float real)
    {
        auto* param = p.apvts.getParameter (id);
        param->beginChangeGesture();
        param->setValueNotifyingHost (param->convertTo0to1 (real));
        param->endChangeGesture();
    }
}

TEST_CASE ("A note that dies away while held doesn't spoil the next phrase", "[sequence]")
{
    // Sustain at 0: the sound ends while the keys are still down. Once they're let go, the next
    // key is a new phrase, so the LFO's delay must start again.
    for (auto mode : { 0.0f, 1.0f, 2.0f })
    {
        Rig rig;
        rig.set (Params::ID::voiceMode, mode);
        rig.set (Params::ID::aSustain, 0.0f);
        rig.set (Params::ID::aDecay, 0.05f);
        rig.set (Params::ID::lfoDelay, 2.0f);
        rig.set (Params::ID::lfoPitch, 0.2f);
        for (auto n : { 60, 64, 67 })
            rig.on (n);
        rig.run (3.0); // long dead
        for (auto n : { 60, 64, 67 })
            rig.off (n);
        rig.run (0.2);
        rig.on (62);
        rig.run (0.05);
        CHECK (rig.plugin.getLfoFade() < 0.1f);
    }
}

TEST_CASE ("Stealing takes let-go notes first, then pedal-held ones, and the bass last", "[sequence][voices]")
{
    Rig rig;
    rig.set (Params::ID::sawLevel, 1.0f);
    rig.set (Params::ID::cutoff, 3000.0f);
    rig.set (Params::ID::aSustain, 1.0f);
    rig.set (Params::ID::vintage, 0.0f);
    SECTION ("A finger on the bass, the pedal down, eight more notes tapped")
    {
        rig.on (36);
        rig.run (0.2);
        rig.pedal (true);
        rig.run (0.05);
        const auto before = rig.tone (65.406, 0.2);
        for (int i = 0; i < 10; ++i)
        {
            rig.on (60 + i * 2);
            rig.run (0.05);
            rig.off (60 + i * 2);
            rig.run (0.05);
        }
        rig.run (0.5);
        CHECK (rig.tone (65.406, 0.4) > before - 6.0);
    }
    SECTION ("Nine keys held: the lowest one keeps going")
    {
        rig.on (36);
        rig.run (0.3);
        const auto before = rig.tone (65.406, 0.2);
        for (int i = 0; i < 8; ++i)
        {
            rig.on (61 + i * 2);
            rig.run (0.05);
        }
        rig.run (0.5);
        CHECK (rig.tone (65.406, 0.4) > before - 6.0);
        CHECK (rig.plugin.getActiveVoices() == 8);
    }
}

TEST_CASE ("Keys held while the sound changes between Poly and Mono keep playing", "[sequence]")
{
    Rig rig;
    rig.set (Params::ID::aSustain, 1.0f);
    for (auto n : { 48, 55, 60 })
        rig.on (n);
    rig.run (0.3);
    REQUIRE (rig.plugin.getActiveVoices() == 3);
    rig.set (Params::ID::voiceMode, 1.0f);
    rig.run (3.0);
    CHECK (rig.plugin.getActiveVoices() == 1); // mono: the last key
    rig.set (Params::ID::voiceMode, 0.0f);
    rig.run (3.0);
    CHECK (rig.plugin.getActiveVoices() == 3); // poly: all of them
    for (auto n : { 48, 55, 60 })
        rig.off (n);
    rig.run (5.0);
    CHECK (rig.plugin.getActiveVoices() == 0);
}

TEST_CASE ("Bypassing in the middle of a note fades out, never cuts", "[sequence]")
{
    Rig rig;
    rig.set (Params::ID::sawLevel, 1.0f);
    rig.set (Params::ID::cutoff, 250.0f);
    rig.set (Params::ID::aSustain, 1.0f);
    rig.on (45);
    rig.on (52);
    rig.run (0.5);
    const auto normal = rig.steepest (rig.out.size() - 9600);
    const auto at = rig.out.size();
    rig.run (0.1, true);
    CHECK (rig.steepest (at) < normal * 1.5);
    float after = 0.0f; // silent from 10 ms on
    for (auto i = at + 480; i < rig.out.size(); ++i)
        after = std::max (after, std::abs (rig.out[i]));
    CHECK (after == 0.0f);
    rig.run (1.0);
    CHECK (rig.plugin.getActiveVoices() == 0);
}

TEST_CASE ("The first note after pressing play is as loud as any other, Drive included", "[sequence]")
{
    auto start = [] (double wait) {
        Rig rig;
        rig.set (Params::ID::driveOn, 1.0f);
        rig.set (Params::ID::driveAmount, 0.8f);
        rig.set (Params::ID::voiceMode, 1.0f); // (mono always starts its wave at the same point)
        rig.set (Params::ID::aAttack, 0.001f);
        rig.set (Params::ID::vintage, 0.0f);
        if (wait > 0.0)
            rig.run (wait);
        const auto at = rig.out.size();
        rig.on (48);
        rig.run (0.05);
        double sum = 0.0;
        for (size_t i = 0; i < 528; ++i) // the first 11 ms
            sum += (double) rig.out[at + i] * rig.out[at + i];
        return 10.0 * std::log10 (sum);
    };
    CHECK (std::abs (start (0.0) - start (0.2)) < 0.2);
}

TEST_CASE ("Undo brings back what a preset, Random or a knob replaced", "[sequence][state]")
{
    PluginProcessor plugin;
    auto& presets = plugin.presets;
    render::setParam (plugin, Params::ID::masterVolume, -7.0f);
    presets.loadFactory (3);
    CHECK_FALSE (presets.isEdited());
    const auto name = presets.getCurrentName();
    const auto level = presets.getLevelDb();

    // Twenty minutes of work, then one stray click on Next
    turnKnob (plugin, Params::ID::cutoff, 777.0f);
    turnKnob (plugin, Params::ID::resonance, 0.33f);
    CHECK (presets.isEdited());
    const auto mine = presets.currentValues();
    presets.next();
    CHECK_FALSE (presets.isEdited());
    REQUIRE (presets.canUndo());
    presets.undo();
    CHECK (presets.currentValues() == mine);
    CHECK (presets.getCurrentName() == name);
    CHECK (presets.getLevelDb() == level);
    CHECK (presets.isEdited());

    // Redo goes forward again; then all the way back through both knobs
    REQUIRE (presets.canRedo());
    presets.redo();
    CHECK (presets.getCurrentName() != name);
    presets.undo();
    presets.undo();
    CHECK (std::abs (value (plugin, Params::ID::cutoff) - 777.0f) < 1.0f);
    CHECK (std::abs (value (plugin, Params::ID::resonance) - 0.33f) > 0.01f);
    presets.undo();
    CHECK (std::abs (value (plugin, Params::ID::cutoff) - 777.0f) > 1.0f);
    CHECK_FALSE (presets.isEdited());

    // Random too, and a knob turned after an undo starts a new history
    presets.randomise();
    plugin.finishMeasuringForTests();
    CHECK (presets.getCurrentName().startsWith ("Random"));
    presets.undo();
    CHECK (presets.getCurrentName() == name);
    turnKnob (plugin, Params::ID::cutoff, 1234.0f);
    CHECK_FALSE (presets.canRedo());

    // Volume is yours: undo never moves it
    CHECK (std::abs (value (plugin, Params::ID::masterVolume) + 7.0f) < 0.01f);

    // An edited sound is still marked after the project is saved and reopened
    juce::MemoryBlock saved;
    plugin.getStateInformation (saved);
    PluginProcessor reopened;
    reopened.setStateInformation (saved.getData(), (int) saved.getSize());
    CHECK (reopened.presets.isEdited());
    CHECK_FALSE (reopened.presets.canUndo());
}

TEST_CASE ("No key stays lit after a long time with the window closed", "[sequence][editor]")
{
    Rig rig;
    for (int i = 0; i < 300; ++i)
    {
        for (auto n : { 48, 52, 55, 60 })
            rig.on (n);
        rig.run (0.005);
        for (auto n : { 48, 52, 55, 60 })
            rig.off (n);
        rig.run (0.005);
    }
    rig.plugin.updateKeyboardDisplay(); // the window opens
    for (int n = 0; n < 128; ++n)
        CHECK_FALSE (rig.plugin.keyboardState.isNoteOn (1, n));
}

TEST_CASE ("Long random runs of playing never break the rules", "[sequence][model]")
{
    // Notes, pedal, presets, bypass, mode switches and panics in any order. After each step:
    // - the sound is finite and never over full scale
    // - with nothing held and time to ring out, no voice is left playing
    // - the next key after that is a new phrase (the LFO's delay starts again)
    juce::Random random (20261222);
    for (int run = 0; run < 25; ++run)
    {
        Rig rig;
        std::set<int> held;
        rig.plugin.presets.loadFactory (random.nextInt ((int) factoryPresets().size()));
        juce::String story;
        for (int step = 0; step < 60; ++step)
        {
            const auto what = random.nextInt (100);
            if (what < 45)
            {
                const auto n = 36 + random.nextInt (48);
                if (held.insert (n).second)
                    rig.on (n, 0.2f + 0.8f * random.nextFloat());
                story << " on" << n;
            }
            else if (what < 75 && ! held.empty())
            {
                const auto n = *std::next (held.begin(), random.nextInt ((int) held.size()));
                held.erase (n);
                rig.off (n);
                story << " off" << n;
            }
            else if (what < 82) { const auto down = random.nextBool(); rig.pedal (down); story << (down ? " pedal" : " pedalup"); }
            else if (what < 87) { rig.plugin.presets.loadFactory (random.nextInt ((int) factoryPresets().size())); story << " preset"; }
            else if (what < 90) { rig.set (Params::ID::voiceMode, (float) random.nextInt (3)); story << " mode"; }
            else if (what < 92) { rig.set (Params::ID::arpOn, random.nextBool() ? 1.0f : 0.0f); story << " arp"; }
            else if (what < 94) { rig.set (Params::ID::aSustain, random.nextBool() ? 0.0f : 0.8f); story << " sustain"; }
            else if (what < 96) { rig.run (0.05, true); story << " bypass"; }
            else if (what < 97) { rig.midi.addEvent (juce::MidiMessage::allNotesOff (1), 0); held.clear(); story << " panic"; }
            rig.run (0.005 + 0.15 * random.nextFloat());
        }
        for (auto x : rig.out)
            if (! dsp::isFiniteBits (x) || std::abs (x) > 1.0f)
            {
                FAIL ("bad output after:" << story);
            }
        // Let everything go
        rig.set (Params::ID::arpHold, 0.0f);
        rig.set (Params::ID::arpOn, 0.0f);
        rig.set (Params::ID::aRelease, 0.05f);
        rig.set (Params::ID::lfoDelay, 2.0f);
        rig.pedal (false);
        for (auto n : held)
            rig.off (n);
        rig.run (0.6);
        INFO ("after:" << story);
        CHECK (rig.plugin.getActiveVoices() == 0);
        rig.on (60);
        rig.run (0.03);
        CHECK (rig.plugin.getActiveVoices() >= 1);
        CHECK (rig.plugin.getLfoFade() < 0.1f);
    }
}

TEST_CASE ("Click a knob's name and type a value", "[sequence][editor]")
{
    if (juce::Desktop::getInstance().getDisplays().displays.isEmpty())
        SKIP ("needs a screen");
    PluginProcessor plugin;
    UiContext context { plugin, plugin.apvts, [] (const juce::String&) {} };
    Knob knob (context, Params::ID::cutoff);
    auto type = [&] (const char* text, bool keep) {
        knob.startTyping();
        REQUIRE (knob.typingBox() != nullptr);
        knob.typingBox()->setText (text, false);
        knob.finishTyping (keep);
        CHECK (knob.typingBox() == nullptr);
        return value (plugin, Params::ID::cutoff);
    };
    CHECK (std::abs (type ("800", true) - 800.0f) < 2.0f);
    CHECK (std::abs (type ("1.2 kHz", true) - 1200.0f) < 3.0f);
    CHECK (std::abs (type ("5000", false) - 1200.0f) < 3.0f); // Escape
    CHECK (std::abs (type ("loud", true) - 1200.0f) < 3.0f);  // not a value
    CHECK (std::abs (type ("", true) - 1200.0f) < 3.0f);
    juce::Thread::sleep (600); // (quick turns of one knob are one undo step)
    CHECK (type ("99999999", true) <= 20000.1f);              // as far as the knob goes
    plugin.presets.undo();
    CHECK (std::abs (value (plugin, Params::ID::cutoff) - 1200.0f) < 3.0f);
}
