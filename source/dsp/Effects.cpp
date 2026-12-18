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
    }

    void JunoChorus::process (float* left, float* right, int numSamples, int mode)
    {
        if (mode != 0)
            lastMode = mode;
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
        reset();
    }

    void Phaser::reset()
    {
        for (auto& channel : state)
            for (auto& s : channel)
                s = 0.0f;
        lastOut[0] = lastOut[1] = 0.0f;
        wet.reset (0.0f);
    }

    void Phaser::process (float* left, float* right, int numSamples, float rate, float depth, float feedback, float mix, bool on)
    {
        if (! on && wet.value < 0.0001f)
            return;

        const auto step = rate / sampleRate;
        const auto octaves = 0.5f + depth * 5.0f;
        const auto minHz = 160.0f;
        const auto maxHz = 0.45f * sampleRate;

        for (int i = 0; i < numSamples; ++i)
        {
            const auto w = wet.process (on ? mix : 0.0f);
            for (int ch = 0; ch < 2; ++ch)
            {
                auto* data = ch == 0 ? left : right;
                // The right side sweeps a quarter-turn behind the left, for width
                const auto lfo = std::sin (twoPi * (phase + (float) ch * 0.25f));
                const auto hz = std::min (maxHz, minHz * std::exp2 (octaves * (0.5f + 0.5f * lfo)));
                const auto t = std::tan (pi * hz / sampleRate);
                const auto a = (t - 1.0f) / (t + 1.0f);

                const auto x = data[i];
                auto y = x + softClip (feedback * lastOut[ch]);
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
    }

    void TapeWobble::process (float* left, float* right, int numSamples, float wow, float flutter, float age, bool on)
    {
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
        const auto baseDelay = 6.0f * msToSamples;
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
            const auto delay = baseDelay + depthWow.process (wowTarget) * wowSignal + depthFlutter.process (flutterTarget) * flutterSignal;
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
            l.setMaxSamples ((int) (4.2f * sampleRate));
        for (auto& c : lowCut)
            c.setCutoff (120.0f, sampleRate);
        time.setTime (0.08f, sampleRate);
        wet.setTime (0.03f, sampleRate);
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
        firstBlock = true;
    }

    void StereoDelay::process (float* left, float* right, int numSamples, float delaySeconds, float feedback,
                               float toneAmount, float mix, bool pingPong, bool on)
    {
        const auto targetSamples = juce::jlimit (2.0f, 4.0f * sampleRate, delaySeconds * sampleRate);
        if (firstBlock)
        {
            time.reset (targetSamples);
            firstBlock = false;
        }
        if (! on && wet.value < 0.0001f)
        {
            // Switched off: empty the echoes once, so switching back on starts clean
            if (hasEchoes)
            {
                for (auto& l : line)
                    l.clear();
                hasEchoes = false;
            }
            return;
        }
        hasEchoes = true;

        const auto toneHz = 1500.0f * std::pow (12.0f, toneAmount);
        for (auto& d : damp)
            d.setCutoff (toneHz, sampleRate);

        for (int i = 0; i < numSamples; ++i)
        {
            const auto w = wet.process (on ? mix : 0.0f);
            const auto d = time.process (targetSamples);
            const auto echoLeft = lowCut[0].process (damp[0].process (line[0].read (d)));
            const auto echoRight = lowCut[1].process (damp[1].process (line[1].read (d)));
            const auto inLeft = on ? left[i] : 0.0f;
            const auto inRight = on ? right[i] : 0.0f;

            if (pingPong)
            {
                line[0].push (0.5f * (inLeft + inRight) + softClip (feedback * echoRight));
                line[1].push (softClip (feedback * echoLeft));
            }
            else
            {
                line[0].push (inLeft + softClip (feedback * echoLeft));
                line[1].push (inRight + softClip (feedback * echoRight));
            }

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
    }

    void PlateReverb::process (float* left, float* right, int numSamples, float size, float toneAmount,
                               float preDelayMs, float mix, bool on)
    {
        if (! on && wet.value < 0.0001f)
        {
            // Switched off: empty the tank, so switching back on starts clean
            if (hasTail)
            {
                reset();
                hasTail = false;
            }
            return;
        }
        hasTail = true;

        const auto decay = 0.3f + 0.65f * size;
        const auto decayDiffusion2 = juce::jlimit (0.25f, 0.5f, decay + 0.15f);
        // The damping is tuned at 48 kHz; converted so the tail is equally bright at any sample rate
        const auto damping = std::pow (0.7f * std::pow (1.0f - toneAmount, 1.5f) + 0.005f, 48000.0f / sampleRate);
        bandwidth.setCutoff (4000.0f * std::pow (4.5f, toneAmount), sampleRate);
        const auto preSamples = std::max (1, (int) (preDelayMs * 0.001f * sampleRate));
        const auto excursion = 16.0f * sampleRate / 29761.0f;
        const auto lfoStep = 0.9f / sampleRate;

        for (int i = 0; i < numSamples; ++i)
        {
            const auto w = wet.process (on ? mix : 0.0f);
            const auto x = on ? 0.5f * (left[i] + right[i]) : 0.0f;

            preDelay.push (x);
            auto d = bandwidth.process (preDelay.readInt (preSamples));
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
        internalBeat = 0.0;
    }

    void Pump::process (float* left, float* right, int numSamples, float amount, double cycleBeats, const TempoInfo& tempo, bool on)
    {
        const auto bpm = tempo.bpm > 1.0 ? tempo.bpm : 120.0;
        const auto beatsPerSample = bpm / 60.0 / sampleRate;
        const auto startBeat = tempo.isPlaying ? tempo.ppqAtBlockStart : internalBeat;
        internalBeat += numSamples * beatsPerSample;

        if (! on && depth.value < 0.0001f)
            return;

        for (int i = 0; i < numSamples; ++i)
        {
            const auto d = depth.process (on ? amount : 0.0f);
            const auto beat = startBeat + i * beatsPerSample;
            const auto phase = (float) std::fmod (beat / cycleBeats, 1.0);
            // A quick dip at the start of each beat, then a smooth swell back up
            const auto duck = phase < 0.015f ? phase / 0.015f : std::exp (-(phase - 0.015f) * 7.0f);
            const auto g = gain.process (1.0f - d * duck);
            left[i] *= g;
            right[i] *= g;
        }
    }

    //==============================================================================
    void Limiter::prepare (float sampleRate)
    {
        releaseCoef = std::exp (-1.0f / (0.12f * sampleRate));
        reset();
    }

    void Limiter::reset() { envelope = 0.0f; }

    void Limiter::process (float* left, float* right, int numSamples)
    {
        for (int i = 0; i < numSamples; ++i)
        {
            const auto peak = std::max (std::abs (left[i]), std::abs (right[i]));
            envelope = peak > envelope ? peak : envelope * releaseCoef + peak * (1.0f - releaseCoef);
            const auto g = envelope > ceiling ? ceiling / envelope : 1.0f;
            left[i] = juce::jlimit (-1.0f, 1.0f, left[i] * g);
            right[i] = juce::jlimit (-1.0f, 1.0f, right[i] * g);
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
        volume.reset (1.0f);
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

        const auto target = dbToGain (p.masterVolumeDb);
        for (int i = 0; i < numSamples; ++i)
        {
            const auto g = volume.process (target);
            left[i] *= g;
            right[i] *= g;
        }

        limiter.process (left, right, numSamples);
    }
}
