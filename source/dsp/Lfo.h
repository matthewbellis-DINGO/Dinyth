#pragma once

#include "DspHelpers.h"

namespace dsp
{
    // The LFO: one slow wave shared by all the voices (as on a Juno), so chords wobble together.
    // It can run free in Hz or lock to the song's tempo, and can fade in after a delay.
    struct Lfo
    {
        enum Shape { triangle, sine, sawDown, sawUp, square, randomSteps, randomSmooth };

        double phase = 0.0;         // double: a slow LFO at 192 kHz moves too little per sample for a float
        float fade = 1.0f;          // 0 to 1: the delayed fade-in
        float fadeStep = 1.0f;      // per sample
        float fadeOutStep = 0.0f;   // > 0 while fading down quickly before a new fade-in
        float lastRandom = 0.0f, nextRandom = 0.0f;
        Random random { 0x5eed1234u };
        long long cycle = -1;       // which cycle of the song this is (-1: running free)

        void restart()
        {
            phase = 0.0;
        }

        // Starts the fade-in again (called when a new phrase starts). If the LFO is already
        // moving, it first fades down over 8 ms instead of jumping to nothing.
        void triggerFade (float delaySeconds, float sampleRate)
        {
            if (delaySeconds < 0.01f)
            {
                fadeOutStep = 0.0f;
                fade = 1.0f;
                fadeStep = 1.0f;
                return;
            }
            fadeStep = 1.0f / (delaySeconds * sampleRate);
            fadeOutStep = fade > 0.0f ? 1.0f / (0.008f * sampleRate) : 0.0f;
        }

        // Advances by phaseStep and returns -1 to 1. Multiply by `fade` for the delayed fade-in
        float process (int shape, double phaseStep)
        {
            phase += phaseStep;
            if (phase >= 1.0)
            {
                phase -= std::floor (phase);
                nextCycle();
            }
            if (fadeOutStep > 0.0f)
            {
                fade -= fadeOutStep;
                if (fade <= 0.0f)
                {
                    fade = 0.0f;
                    fadeOutStep = 0.0f;
                }
            }
            else
                fade = std::min (1.0f, fade + fadeStep);
            return valueAt (shape);
        }

        // The random shapes' next value. Following the song (cycle >= 0), it belongs to that cycle of
        // the song: the same bars always get the same pattern, so an export matches what you heard.
        void nextCycle()
        {
            lastRandom = nextRandom;
            nextRandom = cycle >= 0 ? randomFor (++cycle) : random.bipolar();
        }
        static float randomFor (long long cycleNumber)
        {
            Random r (0x9e3779b9u * (uint32_t) (cycleNumber + 77) ^ 0x5eed1234u);
            for (int i = 0; i < 4; ++i)
                r.next();
            return r.bipolar();
        }

        // Puts the phase at a set place (used to lock to the song position). Returns true if
        // that was a jump rather than a small correction (the song looped, jumped or started).
        bool setPhase (double newPhase, long long cycleNow = -1)
        {
            newPhase -= std::floor (newPhase);
            auto difference = newPhase - phase;
            difference -= std::round (difference);
            const auto jump = std::abs (difference) > 0.01;
            // A tiny correction back across the start of the cycle (we've just wrapped, the clock
            // says not quite yet): leave it. Going back would wrap a second time and pick a second
            // random step, so the random shape would depend on the host's buffer size.
            if (! jump && newPhase > phase + 0.5)
                return false;
            if (newPhase < phase - 0.5) // wrapped round
            {
                nextCycle();
            }
            phase = newPhase;
            if (cycleNow >= 0 && cycleNow != cycle)
            {
                cycle = cycleNow;
                lastRandom = randomFor (cycle - 1);
                nextRandom = randomFor (cycle);
            }
            else if (cycleNow < 0)
                cycle = -1;
            return jump;
        }

        float valueAt (int shape) const
        {
            const auto ph = (float) phase;
            switch (shape)
            {
                case triangle: return ph < 0.5f ? 4.0f * ph - 1.0f : 3.0f - 4.0f * ph;
                case sine: return std::sin (twoPi * ph);
                case sawDown: return 1.0f - 2.0f * ph;
                case sawUp: return 2.0f * ph - 1.0f;
                case square: return ph < 0.5f ? 1.0f : -1.0f;
                case randomSteps: return nextRandom;
                case randomSmooth:
                {
                    const auto t = 0.5f - 0.5f * std::cos (pi * ph);
                    return lastRandom + (nextRandom - lastRandom) * t;
                }
                default: return 0.0f;
            }
        }
    };
}
