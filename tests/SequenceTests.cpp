#include "helpers/render_helpers.h"
#include "ui/Controls.h"
#include "dsp/Arpeggiator.h"
#include <catch2/catch_test_macros.hpp>
#include <cstdio>
#include <map>
#include <set>
#include <tuple>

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

TEST_CASE ("A held key always sounds, and a key let go of never does", "[sequence][model]")
{
    // A small model of the player: how many places hold each key, and the pedal. Whatever happens
    // (the same key twice, the pedal, Reset All Controllers, bypass, panic, arp and voice modes):
    // - anything held is still sounding 0.2 s later, with as many voices as there are keys
    // - with nothing held, everything ends
    // A failure prints the shortest run of steps that shows it.
    enum What { on, off, pedalDown, pedalUp, resetControllers, bypass, panic, arpOn, arpOff, poly, mono, legato, numWhats };
    static const char* names[] = { "on", "off", "pedal down", "pedal up", "CC121", "bypass", "panic", "arp on", "arp off", "poly", "mono", "legato" };
    struct Step { int what, note; };

    auto check = [] (const std::vector<Step>& steps) -> juce::String {
        Rig rig;
        rig.set (Params::ID::aSustain, 0.9f);
        rig.set (Params::ID::aRelease, 0.02f);
        rig.set (Params::ID::sawLevel, 1.0f);
        rig.set (Params::ID::arpGate, 0.9f);
        rig.set (Params::ID::arpRate, 3.0f);
        std::map<int, int> held;
        std::set<int> kept; // by the pedal
        bool pedal = false, arp = false;
        int mode = 0;
        for (auto s : steps)
        {
            switch (s.what)
            {
                case on: rig.on (s.note); ++held[s.note]; break;
                case off:
                    if (held.empty())
                        break;
                    {
                        const auto it = std::next (held.begin(), s.note % (int) held.size());
                        rig.off (it->first);
                        if (--it->second == 0)
                        {
                            if (pedal)
                                kept.insert (it->first);
                            held.erase (it);
                        }
                    }
                    break;
                case pedalDown: rig.pedal (true); pedal = true; break;
                case pedalUp: rig.pedal (false); pedal = false; kept.clear(); break;
                case resetControllers: rig.midi.addEvent (juce::MidiMessage::controllerEvent (1, 121, 0), 0); pedal = false; kept.clear(); break;
                case bypass:
                    rig.run (0.05, true);
                    for (auto& [n, count] : held) // let go of while nobody listened
                        for (int i = 0; i < count; ++i)
                            rig.off (n);
                    if (pedal)
                        rig.pedal (false);
                    rig.run (0.05, true);
                    held.clear();
                    kept.clear();
                    pedal = false;
                    break;
                case panic: rig.midi.addEvent (juce::MidiMessage::allNotesOff (1), 0); pedal = false; held.clear(); kept.clear(); break;
                case arpOn: rig.set (Params::ID::arpOn, 1.0f); arp = true; break;
                case arpOff: rig.set (Params::ID::arpOn, 0.0f); arp = false; break;
                case poly: rig.set (Params::ID::voiceMode, 0.0f); mode = 0; break;
                case mono: rig.set (Params::ID::voiceMode, 1.0f); mode = 1; break;
                case legato: rig.set (Params::ID::voiceMode, 2.0f); mode = 2; break;
                default: break;
            }
            // (which notes the pedal keeps through an arp or mode switch is a matter of taste)
            if (s.what >= arpOn)
                kept.clear();
            rig.run (0.22);
            const auto voices = rig.plugin.getActiveVoices();
            float loudest = 0.0f; // over the last 0.15 s: more than a step of the arp
            for (size_t i = rig.out.size() - 7200; i < rig.out.size(); ++i)
                loudest = std::max (loudest, std::abs (rig.out[i]));
            const auto wanted = held.empty() ? 0 : (arp || mode != 0) ? 1 : std::min (8, (int) held.size());
            if (voices < wanted || (wanted > 0 && loudest < 0.01f))
                return "a held key is silent (" + juce::String (voices) + " voices, wanted " + juce::String (wanted) + ")";
            if (held.empty() && ! pedal && (voices > 0 || loudest > 1.0e-3f))
                return "a note is stuck (" + juce::String (voices) + " voices)";
        }
        return {};
    };

    // Every sequence that ever went wrong, for good
    const std::vector<std::vector<Step>> known {
        { { on, 50 }, { on, 48 }, { legato, 0 } },                                          // went silent
        { { on, 48 }, { on, 48 }, { arpOn, 0 }, { off, 0 }, { off, 0 } },                   // droned for ever
        { { arpOn, 0 }, { pedalDown, 0 }, { bypass, 0 }, { on, 48 }, { off, 0 } },          // the arp latched
        { { arpOn, 0 }, { pedalDown, 0 }, { resetControllers, 0 }, { on, 48 }, { off, 0 } }, // the arp latched
        { { arpOn, 0 }, { on, 48 }, { on, 52 }, { arpOff, 0 } },                            // went silent
    };
    for (size_t i = 0; i < known.size(); ++i)
    {
        INFO ("known sequence " << i);
        CHECK (check (known[i]).isEmpty());
    }

    juce::Random random (8221);
    for (int run = 0; run < 250; ++run)
    {
        // Few keys, so the same one is often held twice; half the runs start with the arp on
        std::vector<Step> steps;
        const auto keys = random.nextBool() ? 3 : 12;
        steps.push_back ({ random.nextBool() ? (int) arpOn : (int) poly, 0 });
        for (int i = 0; i < 14; ++i)
        {
            const auto r = random.nextInt (100);
            const auto what = r < 35 ? (int) on : r < 65 ? (int) off : r < 75 ? random.nextInt ({ (int) arpOn, (int) arpOff + 1 }) : random.nextInt ({ (int) pedalDown, (int) numWhats });
            steps.push_back ({ what, what == on ? 48 + random.nextInt (keys) * 2 : random.nextInt (100) });
        }
        auto problem = check (steps);
        if (problem.isEmpty())
            continue;
        // Shrink it: leave out any step that isn't needed to show the problem
        for (size_t i = 0; i < steps.size();)
        {
            auto fewer = steps;
            fewer.erase (fewer.begin() + (long) i);
            const auto still = check (fewer);
            if (still.isNotEmpty())
            {
                steps = fewer;
                problem = still;
            }
            else
                ++i;
        }
        juce::String story;
        for (auto s : steps)
            story << names[s.what] << (s.what <= off ? " " + juce::String (s.note) : juce::String()) << ", ";
        FAIL_CHECK (problem << " after: " << story);
        break;
    }
}

TEST_CASE ("Bad tempo from the host is ignored", "[sequence]")
{
    struct Head : juce::AudioPlayHead
    {
        double bpm = 120.0, ppq = 0.0, bar = 0.0;
        juce::Optional<PositionInfo> getPosition() const override
        {
            PositionInfo p;
            p.setBpm (bpm);
            p.setPpqPosition (ppq);
            p.setPpqPositionOfLastBarStart (bar);
            p.setIsPlaying (true);
            return p;
        }
    };
    const auto nan = std::numeric_limits<double>::quiet_NaN(), inf = std::numeric_limits<double>::infinity();
    for (auto bad : { nan, inf, -inf, -5.0, 0.0, 1.0e300 })
        for (int which = 0; which < 3; ++which)
        {
            Head head;
            Rig rig;
            rig.plugin.setPlayHead (&head);
            for (auto id : { Params::ID::lfoSync, Params::ID::pumpOn, Params::ID::delayOn })
                rig.set (id, 1.0f);
            rig.set (Params::ID::lfoPitch, 0.3f);
            rig.set (Params::ID::lfoFilter, 0.3f);
            (which == 0 ? head.bpm : which == 1 ? head.ppq : head.bar) = bad;
            rig.on (60);
            rig.run (0.2);
            head = Head();
            rig.off (60);
            rig.run (0.2);
            rig.on (62);
            rig.run (0.3);
            CHECK (rig.plugin.getActiveVoices() >= 1);
            CHECK (rig.buffer.getMagnitude (0, 256) > 0.001f);
            CHECK (rig.buffer.getMagnitude (0, 256) <= 1.0f);
            rig.plugin.setPlayHead (nullptr);
        }
}

TEST_CASE ("No key stays lit after a bypass", "[sequence][editor]")
{
    Rig rig;
    rig.on (60);
    rig.run (0.05);
    rig.plugin.updateKeyboardDisplay();
    REQUIRE (rig.plugin.keyboardState.isNoteOn (1, 60));
    rig.run (0.05, true);
    rig.off (60);
    rig.run (0.05, true);
    rig.run (0.05);
    rig.plugin.updateKeyboardDisplay();
    CHECK_FALSE (rig.plugin.keyboardState.isNoteOn (1, 60));
}

TEST_CASE ("A long echo at an in-between delay time is as clean as a short one", "[sequence]")
{
    auto noise = [] (float samples) { // a 1 kHz sine through the line: what isn't that sine, in dB
        dsp::DelayLine line;
        line.setMaxSamples (400000);
        std::vector<double> out;
        const auto w = juce::MathConstants<double>::twoPi * 1000.0 / 48000.0;
        for (int i = 0; i < 700000; ++i)
        {
            line.push ((float) std::sin (w * i));
            if (i >= 500000)
                out.push_back (line.read (samples));
        }
        double re = 0.0, im = 0.0, total = 0.0;
        const auto n = out.size() / 48 * 48;
        for (size_t i = 0; i < n; ++i)
        {
            re += out[i] * std::cos (w * (double) i);
            im += out[i] * std::sin (w * (double) i);
        }
        re *= 2.0 / (double) n;
        im *= 2.0 / (double) n;
        for (size_t i = 0; i < n; ++i)
        {
            const auto rest = out[i] - re * std::cos (w * (double) i) - im * std::sin (w * (double) i);
            total += rest * rest;
        }
        return 10.0 * std::log10 (total / (double) n / 0.5 + 1.0e-20);
    };
    CHECK (noise (48000.3f) < -100.0);
    CHECK (noise (300.3f) < -100.0);
}

TEST_CASE ("Changing preset never makes what is still ringing jump up", "[sequence][presets]")
{
    // Let a chord go, change preset while the echoes and reverb ring: compared with staying on the
    // same preset, the tail may not get louder (whatever the presets' own levels are)
    const auto count = (int) factoryPresets().size();
    double worst = -100.0;
    juce::String where;
    for (int from = 0; from < count; ++from)
    {
        auto tail = [&] (int to) {
            Rig rig;
            rig.plugin.presets.loadFactory (from);
            for (auto n : { 48, 55, 60, 64 })
                rig.on (n);
            rig.run (1.0);
            for (auto n : { 48, 55, 60, 64 })
                rig.off (n);
            rig.run (0.3);
            // (the synth's own release belongs to the new sound from here: stop it, keep the echoes)
            rig.plugin.stopVoicesForTests();
            rig.run (0.02);
            if (to >= 0)
                rig.plugin.presets.loadFactory (to);
            const auto at = rig.out.size();
            rig.run (0.5);
            double sum = 0.0;
            for (auto i = at; i < rig.out.size(); ++i)
                sum += (double) rig.out[i] * rig.out[i];
            return 10.0 * std::log10 (sum / (double) (rig.out.size() - at) + 1.0e-10);
        };
        const auto stay = tail (-1);
        if (stay < -60.0)
            continue; // nothing rings
        for (auto step : { 1, 7, 18, 29 })
        {
            const auto to = (from + step) % count;
            const auto change = std::max (tail (to), -60.0) - stay;
            if (change > worst)
            {
                worst = change;
                where = factoryPresets()[(size_t) from].name + " -> " + factoryPresets()[(size_t) to].name;
            }
        }
    }
    std::printf ("[sequence] preset changes: a ringing tail gets louder by at most %.1f dB (%s)\n", worst, where.toRawUTF8());
    CHECK (worst < 3.5); // (a new preset's longer reverb rings on a little more)
}

TEST_CASE ("Drive and Character keep every preset about as loud", "[sequence][levels]")
{
    double worst = 0.0;
    juce::String where;
    for (int i = 0; i < (int) factoryPresets().size(); ++i)
    {
        // (cymbals are nearly all treble, and Character's old tape takes treble away: quieter is right)
        if (factoryPresets()[(size_t) i].name == "Phased Hat" || factoryPresets()[(size_t) i].name == "Phased Crash")
            continue;
        auto loudness = [&] (const char* id, float v) {
            PluginProcessor plugin;
            plugin.presets.loadFactory (i);
            if (id != nullptr)
                render::setParam (plugin, id, v);
            auto r = render::play (plugin, render::phrase(), 6.0);
            return LevelMeter::loudestDb (r.audio, render::sampleRate);
        };
        const auto before = loudness (nullptr, 0.0f);
        const std::pair<const char*, float> changes[] = { { Params::ID::driveOn, 1.0f }, { Params::ID::macroCharacter, 0.5f }, { Params::ID::macroCharacter, 1.0f } };
        for (auto [id, v] : changes)
        {
            const auto change = loudness (id, v) - before;
            INFO (factoryPresets()[(size_t) i].name << ", " << id << " " << v << ": " << change << " dB");
            CHECK (std::abs (change) < 3.5);
            if (std::abs (change) > std::abs (worst))
            {
                worst = change;
                where = factoryPresets()[(size_t) i].name + ", " + id + " " + juce::String (v);
            }
        }
    }
    std::printf ("[sequence] drive and character: loudness moves by at most %.1f dB (%s)\n", worst, where.toRawUTF8());
}

TEST_CASE ("Poly to Mono in the middle of a voice steal keeps the held key", "[sequence][voices]")
{
    for (auto mode : { 1.0f, 2.0f })
        for (int gap = 0; gap < 8; ++gap)
        {
            PluginProcessor plugin;
            plugin.setPlayConfigDetails (0, 2, 48000.0, 32);
            plugin.prepareToPlay (48000.0, 32);
            juce::AudioBuffer<float> buffer (2, 32);
            juce::MidiBuffer midi;
            render::setParam (plugin, Params::ID::aSustain, 1.0f);
            render::setParam (plugin, Params::ID::aRelease, 0.02f);
            auto run = [&] (int blocks) {
                for (int b = 0; b < blocks; ++b)
                {
                    buffer.clear();
                    plugin.processBlock (buffer, midi);
                    midi.clear();
                }
            };
            for (int n = 0; n < 8; ++n)
                midi.addEvent (juce::MidiMessage::noteOn (1, 48 + n * 2, 0.8f), 0);
            run (100);
            for (int n = 0; n < 3; ++n) // (three, so the spare voices are busy fading too)
                midi.addEvent (juce::MidiMessage::noteOn (1, 71 + n, 0.8f), 0);
            run (1 + gap);
            render::setParam (plugin, Params::ID::voiceMode, mode);
            run (600);
            INFO ("mode " << mode << ", " << gap << " blocks after the steal");
            CHECK (plugin.getActiveVoices() == 1);
            CHECK (buffer.getMagnitude (0, 32) > 0.001f);
        }
}

TEST_CASE ("A strummed chord still arpeggiates in the right order", "[sequence]")
{
    // G, then E, then C, 6 to 12 ms apart: Up must be C E G from the first step
    for (auto playing : { false, true })
        for (auto mode : { 0, 1, 2 })
        {
            dsp::Arpeggiator arp;
            arp.prepare (48000.0);
            EngineParams p;
            p.arpOn = true;
            p.arpMode = mode;
            p.arpRate = 3;
            std::vector<int> notes;
            std::vector<int> down;
            for (int block = 0; block < 700; ++block)
            {
                juce::MidiBuffer midi;
                const auto order = mode == 1 ? std::array<int, 3> { 48, 52, 55 } : std::array<int, 3> { 55, 52, 48 };
                for (int k = 0; k < 3; ++k)
                    if (block == k * 5) // 6.7 ms apart
                        midi.addEvent (juce::MidiMessage::noteOn (1, order[(size_t) k], 0.8f), 10);
                TempoInfo t;
                t.isPlaying = playing;
                t.ppqAtBlockStart = block * 64 * 2.0 / 48000.0;
                for (const auto m : arp.process (midi, 64, p, t))
                {
                    const auto message = m.getMessage();
                    if (message.isNoteOn())
                    {
                        notes.push_back (message.getNoteNumber());
                        down.push_back (block);
                    }
                }
            }
            // Swapped starts (under 40 ms apart) count as one step: the last one is what you hear
            std::vector<int> heard;
            for (size_t i = 0; i < notes.size(); ++i)
                if (i + 1 >= notes.size() || (down[i + 1] - down[i]) * 64.0 / 48000.0 > 0.04)
                    heard.push_back (notes[i]);
            const auto expected = mode == 0 ? std::vector<int> { 48, 52, 55, 48, 52 } : mode == 1 ? std::vector<int> { 55, 52, 48, 55, 52 } : std::vector<int> { 48, 52, 55, 52, 48 };
            REQUIRE (heard.size() >= 5);
            heard.resize (5);
            CHECK (heard == expected);
        }
}

TEST_CASE ("Switching Hold off keeps only the keys still down", "[sequence]")
{
    Rig rig;
    rig.set (Params::ID::arpOn, 1.0f);
    rig.set (Params::ID::arpHold, 1.0f);
    for (auto n : { 48, 52, 55 })
        rig.on (n);
    rig.run (0.5);
    rig.off (52);
    rig.off (55);
    rig.run (0.2);
    rig.set (Params::ID::arpHold, 0.0f);
    rig.run (0.3);
    std::set<int> seen;
    for (int i = 0; i < 300; ++i)
    {
        rig.run (0.005);
        seen.insert (rig.plugin.getArpNote());
    }
    seen.erase (-1);
    CHECK (seen == std::set<int> { 48 });
}

TEST_CASE ("The mod wheel's vibrato doesn't wait for LFO Delay", "[sequence]")
{
    auto spread = [] (int wheel) { // how much the pitch moves in the first second, in Hz
        Rig rig;
        rig.set (Params::ID::sawLevel, 0.0f);
        rig.set (Params::ID::pulseLevel, 1.0f);
        rig.set (Params::ID::cutoff, 600.0f);
        rig.set (Params::ID::vintage, 0.0f);
        rig.set (Params::ID::aSustain, 1.0f);
        rig.set (Params::ID::lfoDelay, 3.0f);
        rig.set (Params::ID::lfoRate, 5.0f);
        rig.midi.addEvent (juce::MidiMessage::controllerEvent (1, 1, wheel), 0);
        rig.on (69);
        rig.run (1.0);
        double lowest = 1.0e9, highest = 0.0, last = -1.0;
        for (size_t i = 9600; i < rig.out.size(); ++i)
            if (rig.out[i - 1] < 0.0f && rig.out[i] >= 0.0f)
            {
                const auto t = (double) i - rig.out[i] / (rig.out[i] - rig.out[i - 1]);
                if (last > 0.0)
                {
                    lowest = std::min (lowest, 48000.0 / (t - last));
                    highest = std::max (highest, 48000.0 / (t - last));
                }
                last = t;
            }
        return highest - lowest;
    };
    CHECK (spread (0) < 3.0);
    CHECK (spread (127) > 20.0);
}

TEST_CASE ("The Random arp plays the same notes every time the song does", "[sequence]")
{
    auto notes = [] (dsp::Arpeggiator& arp) {
        EngineParams p;
        p.arpOn = true;
        p.arpMode = 3;
        p.arpRate = 3;
        std::vector<int> list;
        for (int block = 0; block < 400; ++block)
        {
            juce::MidiBuffer midi;
            for (auto n : { 48, 52, 55, 60 })
                if (block == 0)
                    midi.addEvent (juce::MidiMessage::noteOn (1, n, 0.8f), 0);
                else if (block == 399)
                    midi.addEvent (juce::MidiMessage::noteOff (1, n), 0);
            TempoInfo t;
            t.isPlaying = true;
            t.ppqAtBlockStart = 8.0 + block * 512 * 2.0 / 48000.0;
            for (const auto m : arp.process (midi, 512, p, t))
                if (m.getMessage().isNoteOn())
                    list.push_back (m.getMessage().getNoteNumber());
        }
        return list;
    };
    dsp::Arpeggiator arp;
    arp.prepare (48000.0);
    const auto first = notes (arp), second = notes (arp);
    CHECK (first == second);
    CHECK (std::set<int> (first.begin(), first.end()).size() == 4);
}

TEST_CASE ("A held note never sinks or swells because of Drive, whatever came before", "[sequence][levels]")
{
    // A loud chord, a rest, then a soft held note: it must sound as it does with nothing before it,
    // and stay level (Drive, the tape's Age, and Character)
    auto holdLevel = [] (const char* id, float amount, bool chordFirst) {
        Rig rig;
        rig.set (Params::ID::aSustain, 1.0f);
        rig.set (Params::ID::ampVel, 1.0f);
        rig.set (Params::ID::vintage, 0.0f);
        rig.set (Params::ID::voiceMode, 1.0f); // (always starts its wave at the same place)
        rig.set (Params::ID::subLevel, 0.0f);
        if (juce::String (id) == Params::ID::driveAmount)
            rig.set (Params::ID::driveOn, 1.0f);
        if (juce::String (id) == Params::ID::tapeAge)
        {
            rig.set (Params::ID::tapeOn, 1.0f);
            rig.set (Params::ID::tapeWow, 0.0f);
            rig.set (Params::ID::tapeFlutter, 0.0f);
        }
        rig.set (id, amount);
        if (chordFirst)
        {
            rig.on (48, 1.0f);
            rig.run (1.0);
            rig.off (48);
        }
        rig.run (1.5);
        rig.on (57, 0.25f);
        rig.run (0.3);
        auto level = [&] {
            double sum = 0.0;
            for (auto i = rig.out.size() - 9600; i < rig.out.size(); ++i)
                sum += (double) rig.out[i] * rig.out[i];
            return 10.0 * std::log10 (sum / 9600.0);
        };
        const auto early = level();
        rig.run (2.5);
        return std::pair (early, level());
    };
    const std::pair<const char*, float> cases[] = { { Params::ID::driveAmount, 0.3f }, { Params::ID::driveAmount, 1.0f }, { Params::ID::tapeAge, 1.0f }, { Params::ID::macroCharacter, 1.0f } };
    for (auto [id, amount] : cases)
    {
        const auto [freshEarly, freshLate] = holdLevel (id, amount, false);
        const auto [early, late] = holdLevel (id, amount, true);
        INFO (id << " " << amount << ": fresh " << freshEarly << " -> " << freshLate << ", after a chord " << early << " -> " << late);
        CHECK (std::abs (early - freshEarly) < 0.5);
        CHECK (std::abs (late - freshLate) < 0.5);
        CHECK (std::abs (early - late) < 1.0);
    }
}

TEST_CASE ("A number typed without a unit means what the knob shows", "[sequence]")
{
    const std::tuple<const char*, const char*, const char*> cases[] = {
        { "400", "300 ms", "400 ms" }, { "20", "3 ms", "20 ms" }, { "3.5", "7.0 kHz", "3.5 kHz" }, { "800", "7.0 kHz", "800 Hz" },
        { "2", "1.20 s", "2 s" }, { "400", "1.20 s", "400 ms" }, { "2 s", "300 ms", "2 s" }, { "50", "30%", "50" }, { "300", "250 Hz", "300" } };
    for (auto [typed, shown, meant] : cases)
        CHECK (Params::withUnit (typed, shown) == meant);
}

TEST_CASE ("A damaged preset file never traps Next and Previous", "[sequence][presets]")
{
    const auto folder = juce::File::getSpecialLocation (juce::File::tempDirectory).getNonexistentChildFile ("dinyth-damaged", {});
    folder.createDirectory();
    PresetManager::setUserFolderForTests (folder);
    {
        PluginProcessor plugin;
        CHECK (plugin.presets.saveUser ("A"));
        folder.getChildFile ("B.dinyth").replaceWithText ("<not a preset");
        CHECK (plugin.presets.saveUser ("C"));
        plugin.presets.loadUserFile (folder.getChildFile ("A.dinyth"));
        plugin.presets.next();
        CHECK (plugin.presets.getCurrentName() == "C");
        plugin.presets.previous();
        CHECK (plugin.presets.getCurrentName() == "A");
    }
    PresetManager::setUserFolderForTests ({});
    folder.deleteRecursively();
}

TEST_CASE ("The synced Random LFO plays the same pattern every time the song does", "[sequence]")
{
    struct Head : juce::AudioPlayHead
    {
        double ppq = 0.0;
        juce::Optional<PositionInfo> getPosition() const override
        {
            PositionInfo p;
            p.setBpm (120.0);
            p.setPpqPosition (ppq);
            p.setPpqPositionOfLastBarStart (std::floor (ppq / 4.0) * 4.0);
            p.setTimeSignature (juce::AudioPlayHead::TimeSignature { 4, 4 });
            p.setIsPlaying (true);
            return p;
        }
    };
    for (auto division : { 1.0f, 5.0f, 8.0f })
        for (auto shape : { 5.0f, 6.0f })
        {
            Head head;
            Rig rig;
            rig.plugin.setPlayHead (&head);
            rig.set (Params::ID::voiceMode, 1.0f);
            rig.set (Params::ID::vintage, 0.0f);
            rig.set (Params::ID::lfoSync, 1.0f);
            rig.set (Params::ID::lfoDivision, division);
            rig.set (Params::ID::lfoShape, shape);
            rig.set (Params::ID::lfoFilter, 0.6f);
            rig.set (Params::ID::cutoff, 800.0f);
            rig.set (Params::ID::aSustain, 1.0f);
            auto pass = [&] {
                std::vector<double> levels;
                head.ppq = 8.0;
                rig.on (45);
                for (int slice = 0; slice < 80; ++slice)
                {
                    const auto at = rig.out.size();
                    for (int b = 0; b < 10; ++b)
                    {
                        rig.run (0.001);
                        head.ppq += 256.0 / 48000.0 * 2.0;
                    }
                    double sum = 0.0;
                    for (auto i = at; i < rig.out.size(); ++i)
                        sum += (double) rig.out[i] * rig.out[i];
                    levels.push_back (10.0 * std::log10 (sum / 2560.0 + 1.0e-9));
                }
                rig.off (45);
                rig.run (1.0);
                return levels;
            };
            const auto first = pass(), second = pass();
            double most = 0.0, moves = 0.0;
            for (size_t i = 3; i < first.size(); ++i)
            {
                most = std::max (most, std::abs (first[i] - second[i]));
                moves = std::max (moves, std::abs (first[i] - first[3]));
            }
            INFO ("division " << division << ", shape " << shape);
            CHECK (most < 0.5);
            CHECK (moves > 0.3);
            rig.plugin.setPlayHead (nullptr);
        }
}

TEST_CASE ("The pedal doesn't stay down after All Notes Off", "[sequence]")
{
    for (auto arp : { 0.0f, 1.0f })
    {
        Rig rig;
        rig.set (Params::ID::arpOn, arp);
        rig.set (Params::ID::aRelease, 0.05f);
        rig.pedal (true);
        rig.on (60);
        rig.run (0.2);
        rig.off (60);
        rig.midi.addEvent (juce::MidiMessage::allNotesOff (1), 10);
        rig.run (0.5);
        rig.on (64);
        rig.run (0.2);
        rig.off (64);
        rig.run (1.0);
        CHECK (rig.plugin.getActiveVoices() == 0);
    }
}

TEST_CASE ("The synced LFO sounds the same at every buffer size, every shape and every length", "[sequence][tempo]")
{
    // A bar line (or the end of a 2 or 4 bar cycle) can fall anywhere inside a block. The LFO must
    // turn over there and nowhere else, whatever the buffer size. Tried in 4/4 and 7/8.
    struct Head : juce::AudioPlayHead
    {
        double ppq = 0.0;
        int numerator = 4, denominator = 4;
        juce::Optional<PositionInfo> getPosition() const override
        {
            const auto bar = numerator * 4.0 / denominator;
            PositionInfo p;
            p.setBpm (240.0);
            p.setPpqPosition (ppq);
            p.setPpqPositionOfLastBarStart (std::floor (ppq / bar) * bar);
            p.setTimeSignature (juce::AudioPlayHead::TimeSignature { numerator, denominator });
            p.setIsPlaying (true);
            return p;
        }
    };
    auto play = [] (int blockSize, int division, int shape, bool sevenEight) {
        PluginProcessor plugin;
        for (auto [id, v] : std::vector<std::pair<const char*, float>> {
                 { Params::ID::voiceMode, 1.0f }, { Params::ID::vintage, 0.0f }, { Params::ID::lfoSync, 1.0f },
                 { Params::ID::lfoDivision, (float) division }, { Params::ID::lfoShape, (float) shape },
                 { Params::ID::lfoFilter, 0.6f }, { Params::ID::cutoff, 800.0f }, { Params::ID::aSustain, 1.0f } })
            render::setParam (plugin, id, v);
        Head head;
        if (sevenEight)
            head.numerator = 7, head.denominator = 8;
        plugin.setPlayHead (&head);
        plugin.setPlayConfigDetails (0, 2, 48000.0, blockSize);
        plugin.prepareToPlay (48000.0, blockSize);
        const auto total = 48000 * 6; // 24 beats, starting part way through a bar
        std::vector<float> out;
        juce::AudioBuffer<float> buffer (2, blockSize);
        for (int start = 0; start < total; start += blockSize)
        {
            const auto length = std::min (blockSize, total - start);
            buffer.setSize (2, length, false, false, true);
            buffer.clear();
            juce::MidiBuffer midi;
            if (start == 0)
                midi.addEvent (juce::MidiMessage::noteOn (1, 45, 0.9f), 0);
            head.ppq = 10.3 + start / 48000.0 * 4.0;
            plugin.processBlock (buffer, midi);
            out.insert (out.end(), buffer.getReadPointer (0), buffer.getReadPointer (0) + length);
        }
        plugin.setPlayHead (nullptr);
        return out;
    };
    double worst = -200.0;
    for (int division = 0; division < 13; ++division)
        for (int shape = 0; shape < 7; ++shape)
        {
            const auto sevenEight = (division + shape) % 2 == 1;
            const auto small = play (64, division, shape, sevenEight), big = play (1500, division, shape, sevenEight);
            // The worst 10 ms, so a short glitch can't hide in the average
            double sound = 0.0, most = 0.0;
            for (size_t at = 0; at + 480 <= small.size(); at += 480)
            {
                double sum = 0.0;
                for (size_t i = at; i < at + 480; ++i)
                {
                    sum += juce::square ((double) small[i] - big[i]);
                    sound += juce::square ((double) small[i]) / (double) small.size();
                }
                most = std::max (most, sum / 480.0);
            }
            const auto nullDb = 10.0 * std::log10 (most / sound + 1.0e-20);
            worst = std::max (worst, nullDb);
            INFO ("Division " << division << ", shape " << shape << (sevenEight ? ", 7/8" : ", 4/4") << ": " << nullDb << " dB");
            CHECK (nullDb < -40.0);
        }
    std::printf ("[sequence] synced LFO, 64 against 1500 samples: the worst 10 ms differs by %.1f dB\n", worst);
}

TEST_CASE ("The HPF at Off leaves the deepest bass alone", "[sequence][sound]")
{
    // B0 (30.9 Hz) as a pure sub: turning the HPF from Off to its lowest real setting may take some
    // away, Off itself may not
    auto level = [] (float hpf) {
        Rig rig;
        for (auto [id, v] : std::vector<std::pair<const char*, float>> {
                 { Params::ID::sawLevel, 0.0f }, { Params::ID::subLevel, 1.0f }, { Params::ID::vintage, 0.0f }, { Params::ID::voiceMode, 1.0f },
                 { Params::ID::cutoff, 20000.0f }, { Params::ID::aSustain, 1.0f }, { Params::ID::hpfCutoff, hpf } })
            rig.set (id, v);
        rig.on (35); // (the sub is an octave below)
        rig.run (3.0);
        const auto sub = rig.tone (440.0 * std::exp2 ((23 - 69) / 12.0), 2.0), third = rig.tone (3.0 * 440.0 * std::exp2 ((23 - 69) / 12.0), 2.0);
        return sub - third; // (a square's third harmonic is 9.54 dB under its fundamental)
    };
    const auto off = level (0.0f), lowest = level (0.01f);
    std::printf ("[sequence] B0 sub against its third harmonic: %.2f dB at Off, %.2f dB at 21 Hz (a perfect square: 9.54)\n", off, lowest);
    CHECK (std::abs (off - 9.54) < 0.3);
    CHECK (lowest < off - 0.8);
}
