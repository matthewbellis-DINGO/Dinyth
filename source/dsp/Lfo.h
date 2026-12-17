#pragma once

#include "DspHelpers.h"

namespace dsp
{
    // The LFO: one slow wave shared by all the voices (as on a Juno), so chords wobble together.
    // It can run free in Hz or lock to the song's tempo, and can fade in after a delay.
    struct Lfo
    {
        enum Shape { triangle, sine, sawDown, sawUp, square, randomSteps, randomSmooth };

        float phase = 0.0f;
        float fade = 1.0f;          // 0 to 1: the delayed fade-in
        float fadeStep = 1.0f;      // per sample
        float lastRandom = 0.0f, nextRandom = 0.0f;
        Random random { 0x5eed1234u };

        void restart()
        {
            phase = 0.0f;
        }

        // Starts the fade-in again (called when a new phrase starts)
        void triggerFade (float delaySeconds, float sampleRate)
        {
            if (delaySeconds < 0.01f)
            {
                fade = 1.0f;
                fadeStep = 1.0f;
                return;
            }
            fade = 0.0f;
            fadeStep = 1.0f / (delaySeconds * sampleRate);
        }

        // Advances by phaseStep and returns -1 to 1 (already scaled by the fade-in)
        float process (int shape, float phaseStep)
        {
            phase += phaseStep;
            if (phase >= 1.0f)
            {
                phase -= std::floor (phase);
                lastRandom = nextRandom;
                nextRandom = random.bipolar();
            }
            fade = std::min (1.0f, fade + fadeStep);
            return valueAt (shape) * fade;
        }

        // Puts the phase at a set place (used to lock to the song position)
        void setPhase (float newPhase)
        {
            newPhase -= std::floor (newPhase);
            if (newPhase < phase - 0.5f) // wrapped round
            {
                lastRandom = nextRandom;
                nextRandom = random.bipolar();
            }
            phase = newPhase;
        }

        float valueAt (int shape) const
        {
            switch (shape)
            {
                case triangle: return phase < 0.5f ? 4.0f * phase - 1.0f : 3.0f - 4.0f * phase;
                case sine: return std::sin (twoPi * phase);
                case sawDown: return 1.0f - 2.0f * phase;
                case sawUp: return 2.0f * phase - 1.0f;
                case square: return phase < 0.5f ? 1.0f : -1.0f;
                case randomSteps: return nextRandom;
                case randomSmooth:
                {
                    const auto t = 0.5f - 0.5f * std::cos (pi * phase);
                    return lastRandom + (nextRandom - lastRandom) * t;
                }
                default: return 0.0f;
            }
        }
    };
}
