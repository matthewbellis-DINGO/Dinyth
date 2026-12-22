#include "Arpeggiator.h"
#include "../Params.h"

namespace dsp
{
    void Arpeggiator::prepare (double newSampleRate)
    {
        sampleRate = newSampleRate;
        physical.reserve (128);
        playing.reserve (128);
        base.reserve (128);
        pattern.reserve (800); // 128 keys x 3 octaves, Up-Down: 766
        output.ensureSize (32768); // room for well over a thousand events a block
        reset();
    }

    void Arpeggiator::reset()
    {
        physical.clear();
        playing.clear();
        pedalDown = false;
        running = false;
        noteOn = -1;
        stepIndex = 0;
        patternIndex = 0;
        internalBeat = 0.0;
        clockEnd = 0.0;
        lastStepClock = -1.0e9;
        currentNote.store (-1);
    }

    double Arpeggiator::stepTime (long index, double stepBeats, float swing) const
    {
        // Every second step is pushed later by the swing amount
        const auto swingOffset = (index % 2 != 0) ? (double) swing * 0.4 * stepBeats : 0.0;
        return origin + (double) index * stepBeats + swingOffset;
    }

    void Arpeggiator::lineUpWithSong (double beat, double stepBeats, double tolerance, float swing)
    {
        // The next step on the song's grid (swung steps where swing puts them); one due up to
        // `tolerance` beats ago still counts. The grid starts at each bar line, so it's right in
        // 7/8 too, and after a bar of a different length.
        barLength = song.beatsPerBar;
        origin = song.barStartOf (beat - tolerance);
        stepIndex = std::max (0L, (long) std::floor ((beat - tolerance - origin) / stepBeats) - 1);
        scheduleNext (stepBeats, swing);
        while (nextStepBeat < beat - tolerance - 1.0e-9)
        {
            ++stepIndex;
            scheduleNext (stepBeats, swing);
        }
    }

    void Arpeggiator::scheduleNext (double stepBeats, float swing)
    {
        nextStepBeat = stepTime (stepIndex, stepBeats, swing);
        if (barLength > 0.0 && nextStepBeat > origin + barLength - 1.0e-6)
        {
            // Into the next bar: the grid starts again there
            origin += barLength;
            stepIndex = 0;
            nextStepBeat = origin;
        }
    }

    void Arpeggiator::buildPattern (const EngineParams& p)
    {
        base.clear();
        pattern.clear();
        for (auto& h : playing)
            base.push_back (h);
        if (base.empty())
            return;

        const auto mode = p.arpMode;
        if (mode != 4) // every mode except "As Played" goes low to high
            std::sort (base.begin(), base.end(), [] (const Held& a, const Held& b) { return a.note < b.note; });

        for (int octave = 0; octave < juce::jlimit (1, 3, p.arpOctaves); ++octave)
            for (auto& h : base)
                if (h.note + 12 * octave <= 127)
                    pattern.push_back ({ h.note + 12 * octave, h.velocity });

        if (mode == 1) // Down
            std::reverse (pattern.begin(), pattern.end());
        else if (mode == 2 && pattern.size() > 2) // Up-Down, without repeating the top and bottom
        {
            for (auto i = (int) pattern.size() - 2; i >= 1; --i)
                pattern.push_back (pattern[(size_t) i]);
        }
    }

    const juce::MidiBuffer& Arpeggiator::process (const juce::MidiBuffer& midi, int numSamples, const EngineParams& p, const TempoInfo& tempo)
    {
        const auto bpm = tempo.bpm > 1.0 ? tempo.bpm : 120.0;
        const auto beatsPerSample = bpm / 60.0 / sampleRate;
        const auto hostPlaying = tempo.isPlaying;
        if (tempo.hasOwnClock && ! hostPlaying)
        {
            // Use the plugin's shared clock. If it moved (it restarts on your first key), keep
            // "how long since the last step" the same on the new clock
            const auto shift = tempo.ppqAtBlockStart - internalBeat;
            if (std::abs (shift) > 1.0e-9)
            {
                lastStepClock += shift;
                internalBeat = tempo.ppqAtBlockStart;
            }
        }
        const auto startBeat = hostPlaying ? tempo.ppqAtBlockStart : internalBeat;
        const auto stepBeats = Params::arpRateBeats (p.arpRate);
        blockInternalBeat = internalBeat;
        song = tempo;
        blockBeatsPerSample = beatsPerSample;
        output.clear();

        // Switched off: stop the arp note and let everything through from now on
        if (! p.arpOn)
        {
            if (wasOn)
            {
                if (noteOn >= 0)
                    output.addEvent (juce::MidiMessage::noteOff (1, noteOn), 0);
                noteOn = -1;
                running = false;
                playing.clear();
                currentNote.store (-1);
                // The pedal is down: from now on the synth holds notes with it again
                if (pedalDown)
                    output.addEvent (juce::MidiMessage::controllerEvent (1, 64, 127), 0);
                // The keys still down carry on as a chord
                for (auto& h : physical)
                    for (int i = 0; i < h.count; ++i)
                        output.addEvent (juce::MidiMessage::noteOn (1, h.note, juce::jlimit (0.05f, 1.0f, h.velocity)), 0);
            }
            wasOn = false;

            for (const auto metadata : midi)
            {
                const auto m = metadata.getMessage();
                if (m.isSustainPedalOn())
                    pedalDown = true;
                else if (m.isSustainPedalOff() || m.isResetAllControllers())
                    pedalDown = false;
                if (m.isNoteOn())
                    addPhysical (m.getNoteNumber(), m.getFloatVelocity());
                else if (m.isAllNotesOff() || m.isAllSoundOff())
                {
                    physical.clear();
                    pedalDown = false;
                }
                else if (m.isNoteOff())
                    releasePhysical (m.getNoteNumber());
                output.addEvent (m, juce::jlimit (0, std::max (0, numSamples - 1), metadata.samplePosition));
            }
            internalBeat += numSamples * beatsPerSample;
            clockEnd = startBeat + numSamples * beatsPerSample;
            return output;
        }

        // A note that starts this late after a grid line (or less) still counts as on it:
        // the host may round a note on the beat to a sample just after it, and players are human
        const auto lateBeats = std::min (0.25 * stepBeats, 0.03 * bpm / 60.0);

        // Switched on: the synth may be holding keys that were let through; stop them, and
        // arpeggiate them straight away (if keys are down)
        if (! wasOn)
        {
            // The pedal is the arp's now: the synth lets go of what it was holding with it
            if (pedalDown)
                output.addEvent (juce::MidiMessage::controllerEvent (1, 64, 0), 0);
            // (once for every place a key is held from: that's how the synth counts them)
            for (auto& h : physical)
                for (int i = 0; i < h.count; ++i)
                    output.addEvent (juce::MidiMessage::noteOff (1, h.note), 0);
            playing = physical;
            running = false;
            wasOn = true;
            if (! playing.empty())
                startRunning (hostPlaying, startBeat, stepBeats, lateBeats, p.arpSwing);
        }

        // Hold was switched off (and no pedal keeping the notes): only the keys still down go on
        if (wasHold && ! p.arpHold && ! pedalDown && ! physical.empty())
            playing = physical;
        wasHold = p.arpHold;

        // Hold was switched off with no keys down (and no pedal keeping them): stop the held chord
        if (! p.arpHold && ! pedalDown && physical.empty() && ! playing.empty())
        {
            playing.clear();
            if (noteOn >= 0)
                output.addEvent (juce::MidiMessage::noteOff (1, noteOn), 0);
            noteOn = -1;
            running = false;
            currentNote.store (-1);
        }

        // The song started, stopped, or jumped (a loop, or a click on the timeline):
        // line the grid up with the new clock
        const auto jumped = hostPlaying && wasHostPlaying && std::abs (startBeat - clockEnd) > 0.01;
        // Or the bars moved under the grid (a time signature change)
        const auto barsAhead = hostPlaying ? (origin - tempo.barStartPpq) / std::max (0.125, tempo.beatsPerBar) : 0.0;
        const auto barsMoved = hostPlaying && wasHostPlaying && std::abs (barsAhead - std::round (barsAhead)) > 1.0e-4;
        barLength = hostPlaying ? tempo.beatsPerBar : 0.0;
        if (running && (hostPlaying != wasHostPlaying || jumped || barsMoved))
        {
            // The note that's sounding keeps the rest of its length, on the new clock
            if (noteOn >= 0)
                noteOffBeat = startBeat + std::max (0.0, noteOffBeat - clockEnd);

            if (hostPlaying)
            {
                lineUpWithSong (startBeat, stepBeats, beatsPerSample, p.arpSwing);

                // If a note started a moment ago (on our own clock, or before a jump), let it be
                // this first step rather than playing a second note right on top of it
                const auto gapBeats = (blockInternalBeat - lastStepClock) + (nextStepBeat - startBeat);
                if (gapBeats * 60.0 / bpm < 0.03 && gapBeats < 0.5 * stepBeats)
                {
                    ++stepIndex;
                    scheduleNext (stepBeats, p.arpSwing);
                }
            }
            else
            {
                // Stopped: carry on with our own clock, one step after the last note
                origin = std::max (startBeat, lastStepClock + stepBeats);
                stepIndex = 0;
                nextStepBeat = stepTime (stepIndex, stepBeats, p.arpSwing);
            }
        }
        wasHostPlaying = hostPlaying;

        // The rate changed: carry on from here at the new speed
        if (running && std::abs (stepBeats - lastStepBeats) > 1.0e-9)
        {
            if (hostPlaying)
                lineUpWithSong (startBeat, stepBeats, 0.0, p.arpSwing);
            else
            {
                origin = startBeat;
                stepIndex = 0;
                nextStepBeat = stepTime (stepIndex, stepBeats, p.arpSwing);
            }
        }
        lastStepBeats = stepBeats;

        int position = 0;
        for (const auto metadata : midi)
        {
            const auto m = metadata.getMessage();
            const auto sample = juce::jlimit (0, numSamples - 1, metadata.samplePosition);
            advanceTo (sample, startBeat, beatsPerSample, p);
            position = sample;

            const auto beat = startBeat + position * beatsPerSample;
            if (m.isNoteOn())
                handleNoteOn (m.getNoteNumber(), m.getFloatVelocity(), p.arpHold, hostPlaying, beat, stepBeats, lateBeats, p.arpSwing);
            if (m.isNoteOn())
                fixFirstNote (sample, beat, bpm, p);
            else if (m.isNoteOff())
                handleNoteOff (m.getNoteNumber(), sample, p.arpHold);
            else if (m.isAllNotesOff() || m.isAllSoundOff())
            {
                // The DAW stopped (or someone hit panic): stop everything, held chord included
                stopAll (sample);
                output.addEvent (m, sample);
            }
            else if (m.isSustainPedalOn())
                pedalDown = true; // keys let go of from now on stay in the pattern
            else if (m.isSustainPedalOff())
            {
                pedalDown = false;
                pedalUp (sample, p.arpHold);
            }
            else if (m.isResetAllControllers())
            {
                pedalDown = false;
                pedalUp (sample, p.arpHold);
                output.addEvent (m, sample); // (the synth's bend and mod wheel go back too)
            }
            else
                output.addEvent (m, sample);
        }
        juce::ignoreUnused (position);
        advanceTo (numSamples, startBeat, beatsPerSample, p);

        internalBeat += numSamples * beatsPerSample;
        clockEnd = startBeat + numSamples * beatsPerSample;
        return output;
    }

    void Arpeggiator::addPhysical (int note, float velocity)
    {
        // The same key twice (a host can send that) is one key, held until both let go
        for (auto& h : physical)
            if (h.note == note)
            {
                h.velocity = velocity;
                ++h.count;
                return;
            }
        physical.push_back ({ note, velocity, 1 });
    }

    void Arpeggiator::startRunning (bool hostPlaying, double beat, double stepBeats, double lateBeats, float swing)
    {
        running = true;
        patternIndex = 0;
        stepsPlayed = 0;
        lastRandom = -1;
        if (hostPlaying)
        {
            // Start on the song's grid: the step just gone if we're only a little late (then
            // play it now), otherwise the next one
            lineUpWithSong (beat, stepBeats, lateBeats, swing);
            nextStepBeat = std::max (nextStepBeat, beat);
        }
        else
        {
            // Start straight away
            origin = beat;
            stepIndex = 0;
            nextStepBeat = stepTime (stepIndex, stepBeats, swing);
        }
    }

    void Arpeggiator::handleNoteOn (int note, float velocity, bool hold, bool hostPlaying, double beat, double stepBeats,
                                    double lateBeats, float swing)
    {
        const auto nothingDown = physical.empty();
        addPhysical (note, velocity);

        if (hold)
        {
            // With Hold on, a new chord (after letting go of everything) replaces the old one
            if (nothingDown)
                playing.clear();
            if (std::none_of (playing.begin(), playing.end(), [&] (const Held& h) { return h.note == note; }))
                playing.push_back ({ note, velocity });
        }
        else if (pedalDown)
        {
            // The pedal keeps the keys let go of: this one joins them
            if (std::none_of (playing.begin(), playing.end(), [&] (const Held& h) { return h.note == note; }))
                playing.push_back ({ note, velocity });
            else
                for (auto& h : playing)
                    if (h.note == note)
                        h.velocity = velocity;
        }
        else
            playing = physical;

        if (! running)
            startRunning (hostPlaying, beat, stepBeats, lateBeats, swing);
    }

    bool Arpeggiator::releasePhysical (int note)
    {
        for (auto& h : physical)
            if (h.note == note && --h.count > 0)
                return false; // still held from somewhere else
        physical.erase (std::remove_if (physical.begin(), physical.end(), [&] (const Held& h) { return h.note == note; }),
                        physical.end());
        return true;
    }

    void Arpeggiator::handleNoteOff (int note, int sample, bool hold)
    {
        if (! releasePhysical (note))
            return;
        if (! hold && ! pedalDown) // (with the pedal down, the key stays in the pattern)
            playing = physical;

        if (playing.empty())
        {
            if (noteOn >= 0)
                output.addEvent (juce::MidiMessage::noteOff (1, noteOn), sample);
            noteOn = -1;
            running = false;
            currentNote.store (-1);
        }
    }

    // Hands never land on a chord all at once. The arp starts on the first key so it feels
    // instant; if the rest of the chord shows that was the wrong note to start on (Up starts on
    // the lowest), it swaps to the right one there and then.
    void Arpeggiator::fixFirstNote (int sample, double beat, double bpm, const EngineParams& p)
    {
        if (stepsPlayed != 1 || noteOn < 0 || p.arpMode > 2 || (beat - firstStepBeat) * 60.0 / bpm > 0.04)
            return;
        buildPattern (p);
        if (pattern.empty() || pattern.front().note == noteOn)
            return;
        output.addEvent (juce::MidiMessage::noteOff (1, noteOn), sample);
        noteOn = pattern.front().note;
        output.addEvent (juce::MidiMessage::noteOn (1, noteOn, juce::jlimit (0.05f, 1.0f, pattern.front().velocity)), sample);
        currentNote.store (noteOn);
    }

    void Arpeggiator::pedalUp (int sample, bool hold)
    {
        // The pedal came up: the keys it was keeping go (Hold keeps its own chord)
        if (hold)
            return;
        playing = physical;
        if (playing.empty())
        {
            if (noteOn >= 0)
                output.addEvent (juce::MidiMessage::noteOff (1, noteOn), sample);
            noteOn = -1;
            running = false;
            currentNote.store (-1);
        }
    }

    void Arpeggiator::stopAll (int sample)
    {
        pedalDown = false; // (its release may never come: the song stopped)
        physical.clear();
        playing.clear();
        if (noteOn >= 0)
            output.addEvent (juce::MidiMessage::noteOff (1, noteOn), sample);
        noteOn = -1;
        running = false;
        currentNote.store (-1);
    }

    void Arpeggiator::advanceTo (int target, double startBeat, double beatsPerSample, const EngineParams& p)
    {
        const auto stepBeats = Params::arpRateBeats (p.arpRate);

        for (int guard = 0; guard < 256; ++guard)
        {
            const auto offPending = noteOn >= 0;
            const auto stepPending = running && ! playing.empty();
            if (! offPending && ! stepPending)
                return;

            const auto offBeat = offPending ? noteOffBeat : 1.0e18;
            const auto stepBeat = stepPending ? nextStepBeat : 1.0e18;
            const auto eventBeat = std::min (offBeat, stepBeat);
            const auto sample = std::max (0, (int) std::ceil ((eventBeat - startBeat) / beatsPerSample - 1.0e-6));
            if (sample >= target)
                return;

            if (offPending && offBeat <= stepBeat)
            {
                output.addEvent (juce::MidiMessage::noteOff (1, noteOn), sample);
                noteOn = -1;
                currentNote.store (-1);
            }
            else
                playStep (sample, stepBeat, p, stepBeats);
        }
    }

    void Arpeggiator::playStep (int sample, double stepBeat, const EngineParams& p, double stepBeats)
    {
        const auto previous = noteOn;
        const auto tie = p.arpGate >= 0.999f;
        noteOn = -1;

        buildPattern (p);
        int note = -1;
        float velocity = 0.8f;
        if (! pattern.empty())
        {
            size_t index;
            if (p.arpMode == 3) // Random, without the same note twice in a row
            {
                // (while the song plays, the same place always picks the same: an export matches
                // what you heard)
                if (song.isPlaying)
                    random.state = 0x9e3779b9u * ((uint32_t) (long long) std::llround (stepBeat * 96.0) + 0x5bd1e995u) | 1u;
                for (int i = 0; i < 3; ++i)
                    random.next();
                auto pick = (int) (random.next() % (uint32_t) pattern.size());
                if (pattern.size() > 1 && pick == lastRandom)
                    pick = (pick + 1) % (int) pattern.size();
                lastRandom = pick;
                index = (size_t) pick;
            }
            else
                index = (size_t) (patternIndex % (long) pattern.size());
            note = pattern[index].note;
            velocity = pattern[index].velocity; // the velocity of the key this step came from
            ++patternIndex;
        }

        // A gate of 100% ties: the new note starts before the old one ends, so Legato slides.
        // (The same note again has to end first, or the new one would be cut off.)
        const auto overlap = tie && previous >= 0 && note >= 0 && note != previous;
        if (previous >= 0 && ! overlap)
            output.addEvent (juce::MidiMessage::noteOff (1, previous), sample);

        if (note >= 0)
        {
            output.addEvent (juce::MidiMessage::noteOn (1, note, juce::jlimit (0.05f, 1.0f, velocity)), sample);
            noteOn = note;
            if (stepsPlayed++ == 0)
                firstStepBeat = song.isPlaying ? song.ppqAtBlockStart + sample * blockBeatsPerSample : blockInternalBeat + sample * blockBeatsPerSample;
            lastStepClock = blockInternalBeat + sample * blockBeatsPerSample;
            currentNote.store (note);
        }
        if (overlap)
            output.addEvent (juce::MidiMessage::noteOff (1, previous), sample);

        ++stepIndex;
        scheduleNext (stepBeats, p.arpSwing);
        if (nextStepBeat <= stepBeat)
            nextStepBeat = stepBeat + stepBeats;

        // A gate of 100% ties: the note lasts until just after the next step, wherever swing
        // puts it. Otherwise the gate is a share of a plain step, leaving a short gap.
        const auto gate = juce::jlimit (0.05, 1.0, (double) p.arpGate);
        if (noteOn >= 0)
            noteOffBeat = tie ? nextStepBeat + 0.02 * stepBeats : stepBeat + stepBeats * gate;
    }
}
