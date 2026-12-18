#include "Effects.h"
#include "../Params.h"

namespace dsp
{
    namespace
    {
        float triangle (float phase) { return phase < 0.5f ? 4.0f * phase - 1.0f : 3.0f - 4.0f * phase; }

        void advance (float& phase, float step)
        {
            phase += step;
            if (phase >= 1.0f)
                phase -= 1.0f;
        }
    }

    //==============================================================================
    void JunoChorus::prepare (float rate)
    {
        sampleRate = rate;
        for (auto& l : line)
            l.setMaxSamples ((int) (0.02f * sampleRate));
        for (auto& channel : tone)
            for (auto& t : channel)
                t.setCutoff (9000.0f, sampleRate);
        wet.setTime (0.03f, sampleRate);
        depthSamples.setTime (0.08f, sampleRate);
        reset();
    }

    void JunoChorus::reset()
    {
        for (auto& l : line)
            l.clear();
        for (auto& channel : tone)
            for (auto& t : channel)
                t.reset();
        wet.reset (0.0f);
        depthSamples.reset (0.0005f * sampleRate);
        started = false;
    }

    void JunoChorus::process (float* left, float* right, int numSamples, int mode)
    {
        if (mode != 0)
            lastMode = mode;
        if (! started) // the first block after prepare starts where the settings are, no fade-in
        {
            wet.reset (mode != 0 ? 1.0f : 0.0f);
            depthSamples.reset ((lastMode == 2 ? 1.1f : lastMode == 3 ? 0.3f : 0.5f) * 0.001f * sampleRate);
            started = true;
        }
        if (mode == 0 && wet.value < 0.0001f)
        {
            // Keep the lines filled, so switching on doesn't start with a gap
            for (int i = 0; i < numSamples; ++i)
            {
                line[0].push (left[i]);
                line[1].push (right[i]);
            }
            return;
        }

        // I: slow and gentle. II: a bit faster and deeper. I + II: a fast, shallow shimmer.
        float rate = 0.513f, depthMs = 0.5f;
        if (lastMode == 2)
        {
            rate = 0.863f;
            depthMs = 1.1f;
        }
        else if (lastMode == 3)
        {
            rate = 6.5f;
            depthMs = 0.3f;
        }

        const auto centre = 0.0035f * sampleRate;
        const auto depth = depthMs * 0.001f * sampleRate;
        const auto step = rate / sampleRate;

        for (int i = 0; i < numSamples; ++i)
        {
            const auto w = wet.process (mode != 0 ? 1.0f : 0.0f);
            const auto lfo = triangle (phase1);
            advance (phase1, step);
            const auto d = depthSamples.process (depth);

            line[0].push (left[i]);
            line[1].push (right[i]);
            const auto wetLeft = tone[0][1].process (tone[0][0].process (line[0].read (centre + d * lfo)));
            const auto wetRight = tone[1][1].process (tone[1][0].process (line[1].read (centre - d * lfo)));

            left[i] = left[i] * (1.0f - 0.52f * w) + wetLeft * 0.72f * w;
            right[i] = right[i] * (1.0f - 0.52f * w) + wetRight * 0.72f * w;
        }
    }

    //==============================================================================
    void Phaser::prepare (float rate)
    {
        sampleRate = rate;
        wet.setTime (0.03f, sampleRate);
        octaves.setTime (0.04f, sampleRate);
        feedbackAmount.setTime (0.04f, sampleRate);
        reset();
    }

    void Phaser::reset()
    {
        for (auto& channel : state)
            for (auto& s : channel)
                s = 0.0f;
        lastOut[0] = lastOut[1] = 0.0f;
        wet.reset (0.0f);
        firstBlock = true;
        fresh = true;
    }

    void Phaser::process (float* left, float* right, int numSamples, float rate, float depth, float feedback, float mix, bool on)
    {
        if (fresh) // the first block after prepare starts where the settings are; later switches fade
        {
            wet.reset (on ? mix : 0.0f);
            fresh = false;
        }
        if (! on && wet.value < 0.0001f)
            return;

        const auto step = rate / sampleRate;
        const auto octavesTarget = 0.5f + depth * 5.0f;
        const auto minHz = 160.0f;
        const auto maxHz = 0.45f * sampleRate;
        if (firstBlock)
        {
            octaves.reset (octavesTarget);
            feedbackAmount.reset (feedback);
            firstBlock = false;
        }

        for (int i = 0; i < numSamples; ++i)
        {
            const auto w = wet.process (on ? mix : 0.0f);
            const auto sweep = octaves.process (octavesTarget);
            const auto fb = feedbackAmount.process (feedback);
            for (int ch = 0; ch < 2; ++ch)
            {
                auto* data = ch == 0 ? left : right;
                // The right side sweeps a quarter-turn behind the left, for width
                const auto lfo = std::sin (twoPi * (phase + (float) ch * 0.25f));
                const auto hz = std::min (maxHz, minHz * std::exp2 (sweep * (0.5f + 0.5f * lfo)));
                const auto t = std::tan (pi * hz / sampleRate);
                const auto a = (t - 1.0f) / (t + 1.0f);

                const auto x = data[i];
                auto y = x + softClip (fb * lastOut[ch]);
                for (auto& s : state[ch])
                {
                    const auto out = a * y + s;
                    s = y - a * out;
                    y = out;
                }
                lastOut[ch] = y;
                data[i] = x * (1.0f - w) + y * w;
            }
            advance (phase, step);
        }
    }

    //==============================================================================
    void TapeWobble::prepare (float rate)
    {
        sampleRate = rate;
        for (auto& l : line)
            l.setMaxSamples ((int) (0.03f * sampleRate));
        wowNoise.setCutoff (1.2f, sampleRate);
        wet.setTime (0.05f, sampleRate);
        depthWow.setTime (0.1f, sampleRate);
        depthFlutter.setTime (0.1f, sampleRate);
        ageAmount.setTime (0.05f, sampleRate);
        reset();
    }

    void TapeWobble::reset()
    {
        for (auto& l : line)
            l.clear();
        for (auto& t : tone)
            t.reset();
        wowNoise.reset();
        wet.reset (0.0f);
        started = false;
    }

    void TapeWobble::process (float* left, float* right, int numSamples, float wow, float flutter, float age, bool on)
    {
        if (! started) // the first block after prepare starts where the settings are, no fade-in
        {
            wet.reset (on ? 1.0f : 0.0f);
            depthWow.reset (3.0f * wow * std::sqrt (wow) * 0.001f * sampleRate);
            depthFlutter.reset (0.3f * flutter * std::sqrt (flutter) * 0.001f * sampleRate);
            ageAmount.reset (age);
            started = true;
        }
        if (! on && wet.value < 0.0001f)
        {
            for (int i = 0; i < numSamples; ++i)
            {
                line[0].push (left[i]);
                line[1].push (right[i]);
            }
            return;
        }

        const auto msToSamples = 0.001f * sampleRate;
        const auto minimumDelay = std::max (3.0f, 0.25f * msToSamples);
        const auto wowTarget = 3.0f * wow * std::sqrt (wow) * msToSamples;
        const auto flutterTarget = 0.3f * flutter * std::sqrt (flutter) * msToSamples;

        for (int i = 0; i < numSamples; ++i)
        {
            const auto w = wet.process (on ? 1.0f : 0.0f);

            if (--randomCountdown <= 0)
            {
                randomTarget = random.bipolar();
                randomCountdown = (int) (sampleRate * (0.4f + 0.6f * random.unipolar()));
            }
            const auto drift = wowNoise.process (randomTarget);
            advance (wowPhase, 0.5f / sampleRate);
            advance (flutterPhase, 6.3f / sampleRate);
            advance (flutterPhase2, 9.7f / sampleRate);

            const auto wowSignal = 0.6f * std::sin (twoPi * wowPhase) + 0.8f * drift;
            const auto flutterSignal = 0.7f * std::sin (twoPi * flutterPhase) + 0.3f * std::sin (twoPi * flutterPhase2);
            // The wobble only ever adds delay on top of a tiny minimum (wowSignal is -1.4 to 1.4,
            // flutterSignal -1 to 1), so the tape makes the sound about 1 ms late, not 6
            const auto delay = minimumDelay + depthWow.process (wowTarget) * (1.4f + wowSignal)
                               + depthFlutter.process (flutterTarget) * (1.0f + flutterSignal);
            // Age glides (switching tape off fades it out with the settings it had)
            const auto a = ageAmount.process (age);
            if ((toneClock++ & 31) == 0)
            {
                const auto toneHz = 20000.0f * std::pow (0.22f, a);
                for (auto& t : tone)
                    t.setCutoff (toneHz, sampleRate);
            }
            const auto grit = 1.0f + a * 1.5f;
            const auto gritMakeup = 1.0f / (1.0f + a * 0.45f);

            for (int ch = 0; ch < 2; ++ch)
            {
                auto* data = ch == 0 ? left : right;
                const auto x = data[i];
                line[ch].push (x);
                const auto y = softClip (tone[ch].process (line[ch].read (delay)) * grit) * gritMakeup;
                data[i] = x + (y - x) * w;
            }
        }
    }

    //==============================================================================
    void StereoDelay::prepare (float rate)
    {
        sampleRate = rate;
        for (auto& l : line)
            l.setMaxSamples ((int) (8.2f * sampleRate)); // a 1/2 note down to 15 BPM
        for (auto& c : lowCut)
            c.setCutoff (120.0f, sampleRate);
        time.setTime (0.08f, sampleRate);
        wet.setTime (0.03f, sampleRate);
        inputGain.setTime (0.01f, sampleRate);
        feedbackAmount.setTime (0.03f, sampleRate);
        toneKnob.setTime (0.03f, sampleRate);
        pingPongAmount.setTime (0.03f, sampleRate);
        reset();
    }

    void StereoDelay::reset()
    {
        for (auto& l : line)
            l.clear();
        for (auto& d : damp)
            d.reset();
        for (auto& c : lowCut)
            c.reset();
        wet.reset (0.0f);
        inputGain.reset (0.0f);
        firstBlock = true;
        crossfade = 1.0f;
        tunedTone = -1.0f;
        staleAge = -1;
        samplesSinceOff = 1 << 30;
    }

    void StereoDelay::process (float* left, float* right, int numSamples, float delaySeconds, float feedback,
                               float toneAmount, float mix, bool pingPong, bool on)
    {
        const auto targetSamples = juce::jlimit (2.0f, 8.0f * sampleRate, delaySeconds * sampleRate);
        if (firstBlock)
        {
            time.reset (targetSamples);
            headTarget = targetSamples;
            feedbackAmount.reset (feedback);
            toneKnob.reset (toneAmount);
            pingPongAmount.reset (pingPong ? 1.0f : 0.0f);
            wet.reset (on ? mix : 0.0f);
            inputGain.reset (on ? 1.0f : 0.0f);
            firstBlock = false;
        }
        if (crossfade >= 1.0f)
        {
            if (std::abs (targetSamples - headTarget) > 0.03f * headTarget)
            {
                // A new note value: fade from where the echoes are now to the new time
                fadeFromTime = time.value;
                time.reset (targetSamples);
                crossfade = 0.0f;
            }
            headTarget = targetSamples; // small changes (tempo drifting) just glide
        }
        // (a change during a crossfade waits until it has finished, so nothing ever steps)
        const auto crossfadeStep = 1.0f / (0.06f * sampleRate);

        if (! on && wet.value < 0.0001f && inputGain.value < 0.0001f)
        {
            // Switched off. Feed the lines silence until they're empty (a little each block,
            // never a big clear all at once), so switching back on starts clean.
            if (samplesSinceOff < line[0].size())
            {
                for (int i = 0; i < numSamples; ++i)
                {
                    line[0].push (0.0f);
                    line[1].push (0.0f);
                }
                samplesSinceOff += numSamples;
                if (samplesSinceOff >= line[0].size())
                {
                    for (auto& d : damp)
                        d.reset();
                    for (auto& c : lowCut)
                        c.reset();
                }
            }
            return;
        }
        // Switched back on before the lines were empty: what was in them from before is stale
        // (old echoes). Reads that reach that far back give silence until fresh sound gets there.
        if (samplesSinceOff > 0 && samplesSinceOff < line[0].size())
            staleAge = samplesSinceOff;
        samplesSinceOff = 0;
        auto readFresh = [this] (int channel, float delay) {
            return staleAge >= 0 && delay + 2.0f >= (float) staleAge ? 0.0f : line[channel].read (delay);
        };

        for (int i = 0; i < numSamples; ++i)
        {
            const auto w = wet.process (on ? mix : 0.0f);
            const auto in = inputGain.process (on ? 1.0f : 0.0f); // the input fades in and out too
            const auto fb = feedbackAmount.process (feedback);
            const auto pp = pingPongAmount.process (pingPong ? 1.0f : 0.0f);
            const auto tone = toneKnob.process (toneAmount);
            if ((toneClock++ & 15) == 0 && std::abs (tone - tunedTone) > 1.0e-6f)
            {
                tunedTone = tone;
                const auto toneHz = 1500.0f * std::pow (12.0f, tone);
                for (auto& d : damp)
                    d.setCutoff (toneHz, sampleRate);
            }

            const auto d = time.process (headTarget);
            if (staleAge >= 0 && ++staleAge > line[0].size())
                staleAge = -1;
            auto rawLeft = readFresh (0, d);
            auto rawRight = readFresh (1, d);
            if (crossfade < 1.0f)
            {
                // Equal-power: the old and new echoes don't line up, so their powers add
                const auto newGain = std::sin (crossfade * pi * 0.5f);
                const auto oldGain = std::cos (crossfade * pi * 0.5f);
                rawLeft = rawLeft * newGain + readFresh (0, fadeFromTime) * oldGain;
                rawRight = rawRight * newGain + readFresh (1, fadeFromTime) * oldGain;
                crossfade = std::min (1.0f, crossfade + crossfadeStep);
            }
            const auto echoLeft = lowCut[0].process (damp[0].process (rawLeft));
            const auto echoRight = lowCut[1].process (damp[1].process (rawRight));
            const auto inLeft = left[i] * in;
            const auto inRight = right[i] * in;

            // Straight (each side echoes itself) and ping-pong (bouncing across), blended so
            // flipping the switch glides from one to the other
            const auto straightLeft = inLeft + softClip (fb * echoLeft);
            const auto straightRight = inRight + softClip (fb * echoRight);
            const auto bounceLeft = 0.5f * (inLeft + inRight) + softClip (fb * echoRight);
            const auto bounceRight = softClip (fb * echoLeft);
            line[0].push (straightLeft + (bounceLeft - straightLeft) * pp);
            line[1].push (straightRight + (bounceRight - straightRight) * pp);

            left[i] += echoLeft * w;
            right[i] += echoRight * w;
        }
    }

    //==============================================================================
    int PlateReverb::scaled (int samples) const
    {
        return std::max (2, (int) std::round ((float) samples * sampleRate / 29761.0f));
    }

    void PlateReverb::prepare (float rate)
    {
        sampleRate = rate;
        preDelay.setMaxSamples ((int) (0.25f * sampleRate));

        const int inputLengths[4] = { 142, 107, 379, 277 };
        for (int i = 0; i < 4; ++i)
            input[i].prepare (scaled (inputLengths[i]));
        modLeft.prepare (scaled (672));
        delayLeft1.prepare (scaled (4453));
        allpassLeft.prepare (scaled (1800));
        delayLeft2.prepare (scaled (3720));
        modRight.prepare (scaled (908));
        delayRight1.prepare (scaled (4217));
        allpassRight.prepare (scaled (2656));
        delayRight2.prepare (scaled (3163));

        const int tapTable[14] = { 266, 2974, 1913, 1996, 1990, 187, 1066, 353, 3627, 1228, 2673, 2111, 335, 121 };
        for (int i = 0; i < 14; ++i)
            taps[i] = scaled (tapTable[i]);

        wet.setTime (0.03f, sampleRate);
        sizeAmount.setTime (0.05f, sampleRate);
        preDelaySamples.setTime (0.05f, sampleRate);
        inputGain.setTime (0.01f, sampleRate);
        toneKnob.setTime (0.03f, sampleRate);
        reset();
    }

    void PlateReverb::reset()
    {
        preDelay.clear();
        bandwidth.reset();
        for (auto& a : input)
            a.line.clear();
        for (auto* a : { &modLeft, &modRight, &allpassLeft, &allpassRight })
            a->line.clear();
        for (auto* d : { &delayLeft1, &delayLeft2, &delayRight1, &delayRight2 })
            d->line.clear();
        dampLeft = dampRight = feedLeft = feedRight = 0.0f;
        wet.reset (0.0f);
        inputGain.reset (0.0f);
        firstBlock = true;
        everRun = false;
        clearing = -1;
        tunedTone = -1.0f;
    }

    void PlateReverb::clearOneLine (int index)
    {
        DelayLine* lines[lineCount] = { &preDelay, &input[0].line, &input[1].line, &input[2].line, &input[3].line,
                                        &modLeft.line, &modRight.line, &allpassLeft.line, &allpassRight.line,
                                        &delayLeft1.line, &delayLeft2.line, &delayRight1.line, &delayRight2.line, nullptr };
        if (index >= 0 && index < lineCount && lines[index] != nullptr)
            lines[index]->clear();
    }

    void PlateReverb::process (float* left, float* right, int numSamples, float size, float toneAmount,
                               float preDelayMs, float mix, bool on)
    {
        if (! everRun) // the first block after prepare starts where the settings are; later switches fade
        {
            wet.reset (on ? mix : 0.0f);
            inputGain.reset (on ? 1.0f : 0.0f);
            everRun = true;
        }
        if (! on && wet.value < 0.0001f && inputGain.value < 0.0001f)
        {
            // Switched off: empty the lines one per block (never one big clear on the audio
            // thread), so switching back on starts clean
            if (hasTail)
            {
                hasTail = false;
                clearing = 0;
                dampLeft = dampRight = feedLeft = feedRight = 0.0f;
                bandwidth.reset();
            }
            if (clearing >= 0)
            {
                clearOneLine (clearing);
                if (++clearing >= lineCount)
                    clearing = -1;
            }
            return;
        }
        while (clearing >= 0) // switched back on before it was empty: finish now (rare)
        {
            clearOneLine (clearing);
            if (++clearing >= lineCount)
                clearing = -1;
        }
        hasTail = true;

        const auto preTarget = std::max (2.0f, preDelayMs * 0.001f * sampleRate);
        if (firstBlock)
        {
            sizeAmount.reset (size);
            preDelaySamples.reset (preTarget);
            toneKnob.reset (toneAmount);
            tunedTone = -1.0f;
            firstBlock = false;
        }
        const auto excursion = 16.0f * sampleRate / 29761.0f;
        const auto lfoStep = 0.9f / sampleRate;

        for (int i = 0; i < numSamples; ++i)
        {
            const auto w = wet.process (on ? mix : 0.0f);
            // The input fades in and out, so the tank never gets a sudden step
            const auto x = inputGain.process (on ? 1.0f : 0.0f) * 0.5f * (left[i] + right[i]);

            // Tone glides too, retuned every 16 samples. The damping is tuned at 48 kHz and
            // converted, so the tail is equally bright at any sample rate.
            const auto tone = toneKnob.process (toneAmount);
            if ((toneClock++ & 15) == 0 && std::abs (tone - tunedTone) > 1.0e-6f)
            {
                tunedTone = tone;
                damping = std::pow (0.7f * std::pow (1.0f - tone, 1.5f) + 0.005f, 48000.0f / sampleRate);
                bandwidth.setCutoff (4000.0f * std::pow (4.5f, tone), sampleRate);
            }

            // Size and pre-delay glide, so turning them never clicks
            const auto decay = 0.3f + 0.65f * sizeAmount.process (size);
            const auto decayDiffusion2 = juce::jlimit (0.25f, 0.5f, decay + 0.15f);
            preDelay.push (x);
            auto d = bandwidth.process (preDelay.read (preDelaySamples.process (preTarget)));
            d = input[0].process (d, 0.75f);
            d = input[1].process (d, 0.75f);
            d = input[2].process (d, 0.625f);
            d = input[3].process (d, 0.625f);

            advance (lfoPhase, lfoStep);
            const auto offsetLeft = excursion * (0.5f + 0.5f * std::sin (twoPi * lfoPhase));
            const auto offsetRight = excursion * (0.5f + 0.5f * std::cos (twoPi * lfoPhase));

            // The left half of the tank
            const auto mLeft = modLeft.processModulated (d + decay * feedRight, -0.7f, offsetLeft);
            const auto outLeft1 = delayLeft1.output();
            delayLeft1.line.push (mLeft);
            dampLeft = outLeft1 + (dampLeft - outLeft1) * damping;
            const auto aLeft = allpassLeft.process (dampLeft * decay, decayDiffusion2);
            const auto newFeedLeft = delayLeft2.output();
            delayLeft2.line.push (aLeft);

            // The right half
            const auto mRight = modRight.processModulated (d + decay * feedLeft, -0.7f, offsetRight);
            const auto outRight1 = delayRight1.output();
            delayRight1.line.push (mRight);
            dampRight = outRight1 + (dampRight - outRight1) * damping;
            const auto aRight = allpassRight.process (dampRight * decay, decayDiffusion2);
            const auto newFeedRight = delayRight2.output();
            delayRight2.line.push (aRight);

            feedLeft = newFeedLeft;
            feedRight = newFeedRight;

            // Dattorro's output taps: each side mostly hears the other half of the tank
            const auto yLeft = 0.6f * (delayRight1.line.readInt (taps[0]) + delayRight1.line.readInt (taps[1])
                                       - allpassRight.line.readInt (taps[2]) + delayRight2.line.readInt (taps[3])
                                       - delayLeft1.line.readInt (taps[4]) - allpassLeft.line.readInt (taps[5])
                                       - delayLeft2.line.readInt (taps[6]));
            const auto yRight = 0.6f * (delayLeft1.line.readInt (taps[7]) + delayLeft1.line.readInt (taps[8])
                                        - allpassLeft.line.readInt (taps[9]) + delayLeft2.line.readInt (taps[10])
                                        - delayRight1.line.readInt (taps[11]) - allpassRight.line.readInt (taps[12])
                                        - delayRight2.line.readInt (taps[13]));

            left[i] = left[i] * (1.0f - 0.3f * w) + yLeft * w;
            right[i] = right[i] * (1.0f - 0.3f * w) + yRight * w;
        }
    }

    //==============================================================================
    void Pump::prepare (float rate)
    {
        sampleRate = rate;
        gain.setTime (0.001f, sampleRate);
        depth.setTime (0.05f, sampleRate);
        reset();
    }

    void Pump::reset()
    {
        gain.reset (1.0f);
        depth.reset (0.0f);
        internalBeat = clockEnd = 0.0;
        wasPlaying = false;
        duckBlend = 1.0f;
        lastDuck = 0.0f;
        started = false;
    }

    void Pump::process (float* left, float* right, int numSamples, float amount, double cycleBeats, const TempoInfo& tempo, bool on)
    {
        const auto bpm = tempo.bpm > 1.0 ? tempo.bpm : 120.0;
        const auto beatsPerSample = bpm / 60.0 / sampleRate;

        // Follow the song while it plays; when it stops, carry on from where it was
        if (wasPlaying && ! tempo.isPlaying)
            internalBeat = clockEnd;
        const auto startBeat = tempo.isPlaying ? tempo.ppqAtBlockStart : internalBeat;
        const auto jumped = std::abs (startBeat - clockEnd) > 0.01 || std::abs (cycleBeats - lastCycle) > 1.0e-9;
        if (jumped)
        {
            duckFrom = lastDuck;
            duckBlend = 0.0f;
        }
        wasPlaying = tempo.isPlaying;
        lastCycle = cycleBeats;
        clockEnd = startBeat + numSamples * beatsPerSample;
        internalBeat = tempo.isPlaying ? clockEnd : internalBeat + numSamples * beatsPerSample;

        if (! started)
        {
            depth.reset (on ? amount : 0.0f);
            started = true;
        }
        if (! on && depth.value < 0.0001f)
            return;

        const auto blendStep = 1.0f / (0.02f * sampleRate);
        for (int i = 0; i < numSamples; ++i)
        {
            const auto d = depth.process (on ? amount : 0.0f);
            const auto beat = startBeat + i * beatsPerSample;
            const auto cycles = beat / cycleBeats;
            const auto phase = (float) (cycles - std::floor (cycles)); // 0 to 1, also before bar 1
            // A quick dip at the start of each beat, then a smooth swell back up
            auto duck = phase < 0.015f ? phase / 0.015f : std::exp (-(phase - 0.015f) * 7.0f);
            if (duckBlend < 1.0f)
            {
                duck = duckFrom + (duck - duckFrom) * duckBlend;
                duckBlend = std::min (1.0f, duckBlend + blendStep);
            }
            lastDuck = duck;
            const auto g = gain.process (1.0f - d * duck);
            left[i] *= g;
            right[i] *= g;
        }
    }

    //==============================================================================
    void Limiter::prepare (float sampleRate)
    {
        length = std::max (2, (int) std::lround (0.0015 * sampleRate));
        delayLeft.assign ((size_t) length - 1, 0.0f);
        delayRight.assign ((size_t) length - 1, 0.0f);
        box.assign ((size_t) length, 1.0f);
        minIndex.assign ((size_t) length + 1, 0);
        minValue.assign ((size_t) length + 1, 1.0f);
        releaseCoef = 1.0f - std::exp (-1.0f / (0.12f * sampleRate));
        reset();
    }

    void Limiter::reset()
    {
        std::fill (delayLeft.begin(), delayLeft.end(), 0.0f);
        std::fill (delayRight.begin(), delayRight.end(), 0.0f);
        std::fill (box.begin(), box.end(), 1.0f);
        boxSum = (double) length;
        minHead = minTail = 0;
        counter = 0;
        pos = delayPos = 0;
        gain = 1.0f;
    }

    void Limiter::process (float* left, float* right, int numSamples)
    {
        // For each sample: the gain it needs; the lowest of those over the look-ahead; that,
        // averaged over the look-ahead (a smooth ramp down that is never too late); a slow
        // release back up. The sound is delayed by length - 1 samples to line up with its gain.
        const auto slots = length + 1;
        for (int i = 0; i < numSamples; ++i)
        {
            const auto peak = std::max (std::abs (left[i]), std::abs (right[i]));
            const auto need = peak > ceiling ? ceiling / peak : 1.0f;

            // Running minimum (a queue of falling values, oldest first)
            while (minTail != minHead && minValue[(size_t) ((minTail - 1 + slots) % slots)] >= need)
                minTail = (minTail - 1 + slots) % slots;
            minValue[(size_t) minTail] = need;
            minIndex[(size_t) minTail] = counter;
            minTail = (minTail + 1) % slots;
            while (counter - minIndex[(size_t) minHead] >= length)
                minHead = (minHead + 1) % slots;
            const auto lowest = minValue[(size_t) minHead];

            boxSum += (double) lowest - box[(size_t) pos];
            box[(size_t) pos] = lowest;
            const auto smooth = (float) (boxSum / length);
            gain = smooth < gain ? smooth : gain + (smooth - gain) * releaseCoef;
            lowestGain = std::min (lowestGain, gain);

            pos = (pos + 1) % length;
            const auto outLeft = delayLeft[(size_t) delayPos], outRight = delayRight[(size_t) delayPos];
            delayLeft[(size_t) delayPos] = left[i];
            delayRight[(size_t) delayPos] = right[i];
            delayPos = (delayPos + 1) % (length - 1);
            ++counter;

            left[i] = juce::jlimit (-1.0f, 1.0f, outLeft * gain);
            right[i] = juce::jlimit (-1.0f, 1.0f, outRight * gain);
        }
    }

    //==============================================================================
    void FxChain::prepare (double newSampleRate, int)
    {
        sampleRate = (float) newSampleRate;
        chorus.prepare (sampleRate);
        phaser.prepare (sampleRate);
        tape.prepare (sampleRate);
        delay.prepare (sampleRate);
        reverb.prepare (sampleRate);
        pump.prepare (sampleRate);
        limiter.prepare (sampleRate);
        for (auto& d : dcBlock)
            d.setCutoff (5.0f, sampleRate);
        volume.setTime (0.02f, sampleRate);
        reset();
    }

    void FxChain::reset()
    {
        chorus.reset();
        phaser.reset();
        tape.reset();
        delay.reset();
        reverb.reset();
        pump.reset();
        limiter.reset();
        for (auto& d : dcBlock)
            d.reset();
        volume.reset (1.0f);
        firstBlock = true;
    }

    void FxChain::process (float* left, float* right, int numSamples, const EngineParams& p, const TempoInfo& tempo)
    {
        const auto space = p.macroSpace;
        const auto character = p.macroCharacter;
        const auto bpm = tempo.bpm > 1.0 ? tempo.bpm : 120.0;

        phaser.process (left, right, numSamples, p.phaserRate, p.phaserDepth, p.phaserFeedback, p.phaserMix, p.phaserOn);
        chorus.process (left, right, numSamples, p.chorusMode);

        const auto tapeActive = p.tapeOn || character > 0.001f;
        const auto wow = juce::jlimit (0.0f, 1.0f, (p.tapeOn ? p.tapeWow : 0.0f) + 0.5f * character);
        const auto flutter = juce::jlimit (0.0f, 1.0f, (p.tapeOn ? p.tapeFlutter : 0.0f) + 0.3f * character);
        const auto age = juce::jlimit (0.0f, 1.0f, (p.tapeOn ? p.tapeAge : 0.0f) + 0.4f * character);
        tape.process (left, right, numSamples, wow, flutter, age, tapeActive);

        const auto delayActive = p.delayOn || space > 0.001f;
        const auto delayMix = juce::jlimit (0.0f, 1.0f, (p.delayOn ? p.delayMix : 0.0f) + 0.3f * space);
        const auto delaySeconds = (float) (Params::delayTimeBeats (p.delayTime) * 60.0 / bpm);
        delay.process (left, right, numSamples, delaySeconds, p.delayFeedback, p.delayTone, delayMix, p.delayPingPong, delayActive);

        const auto reverbActive = p.reverbOn || space > 0.001f;
        const auto reverbMix = juce::jlimit (0.0f, 1.0f, (p.reverbOn ? p.reverbMix : 0.0f) + 0.45f * space);
        reverb.process (left, right, numSamples, p.reverbSize, p.reverbTone, p.reverbPreDelay, reverbMix, reverbActive);

        pump.process (left, right, numSamples, p.pumpAmount, Params::pumpRateBeats (p.pumpRate), tempo, p.pumpOn);

        const auto target = dbToGain (p.masterVolumeDb + p.presetLevelDb);
        if (firstBlock)
        {
            volume.reset (target); // start at the right level, not glide to it from 0 dB
            firstBlock = false;
        }
        for (int i = 0; i < numSamples; ++i)
        {
            const auto g = volume.process (target);
            left[i] = dcBlock[0].process (left[i]) * g;
            right[i] = dcBlock[1].process (right[i]) * g;
        }

        limiter.process (left, right, numSamples);
    }
}
