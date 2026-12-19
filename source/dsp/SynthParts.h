#pragma once

#include "DspHelpers.h"

// The parts a voice is made of: the oscillator, the filters and the envelopes.
namespace dsp
{
    // One Juno-style oscillator: a sawtooth, a pulse and a square one octave down (the sub),
    // all locked to one phase so they stay in tune with each other.
    struct DcoOscillator
    {
        float phase = 0.0f, subPhase = 0.0f;

        void reset (float startPhase)
        {
            phase = startPhase;
            subPhase = startPhase * 0.5f;
        }

        // dt: phase step per sample (frequency / sample rate). duty: the pulse's high part (0.05 to 0.5).
        // (wantPulse, wantSub: false skips working out a wave that's turned all the way down)
        void process (float dt, float duty, float& saw, float& pulse, float& sub, bool wantPulse = true, bool wantSub = true)
        {
            dt = std::min (dt, 0.45f);
            // The 4-sample correction while the jumps are far enough apart (always, for notes:
            // it only gives way during a wild pitch sweep); the 2-sample one otherwise
            auto blep = [] (float t, float step) { return step <= 0.25f ? polyBlep4 (t, step) : polyBlep (t, step); };
            // (the pulse's two jumps can come closer than the saw's: a thin pulse at a high note)
            const auto pulseStep = dt / std::max (std::min (duty, 1.0f - duty), 1.0e-3f) * 0.5f;

            saw = 2.0f * phase - 1.0f - blep (phase, dt);

            pulse = 0.0f;
            if (wantPulse)
            {
                auto fallAt = phase - duty;
                if (fallAt < 0.0f)
                    fallAt += 1.0f;
                auto p = phase < duty ? 1.0f : -1.0f;
                if (pulseStep <= 0.25f)
                    p += polyBlep4 (phase, dt) - polyBlep4 (fallAt, dt);
                else
                    p += polyBlep (phase, dt) - polyBlep (fallAt, dt);
                pulse = p - (2.0f * duty - 1.0f); // take out the offset a thin pulse has
            }

            const auto halfDt = dt * 0.5f;
            sub = 0.0f;
            if (wantSub)
            {
                auto s = subPhase < 0.5f ? 1.0f : -1.0f;
                auto subFall = subPhase - 0.5f;
                if (subFall < 0.0f)
                    subFall += 1.0f;
                s += blep (subPhase, halfDt) - blep (subFall, halfDt);
                sub = s;
            }

            phase += dt;
            if (phase >= 1.0f)
                phase -= 1.0f;
            subPhase += halfDt;
            if (subPhase >= 1.0f)
                subPhase -= 1.0f;
        }
    };

    // The warm 4-pole (24 dB) ladder filter, the kind in the Juno and the Moog. Built from four
    // zero-delay-feedback one-pole stages, with a soft clipper where the resonance feeds back,
    // so it saturates gently and can whistle (self-oscillate) without blowing up.
    struct LadderFilter
    {
        float s[4] {};

        void reset() { s[0] = s[1] = s[2] = s[3] = 0.0f; }

        // g: tan(pi * cutoff / sampleRate). k: resonance, 0 to 4 (4 = self-oscillation). drive: 1 up.
        // makeup: 1 / sqrt (drive), worked out once for both sides.
        float process (float x, float g, float k, float drive, float makeup)
        {
            const auto b = 1.0f / (1.0f + g);
            const auto G = g * b;
            const auto G2 = G * G;
            const auto S = b * (G2 * G * s[0] + G2 * s[1] + G * s[2] + s[3]);
            const auto G4 = G2 * G2;

            // Lost bass at high resonance is partly given back, so the sound doesn't thin out
            const auto input = x * drive * (1.0f + 0.45f * k);
            auto u = softClip ((input - k * S) / (1.0f + k * G4));

            for (auto& state : s)
            {
                const auto v = (u - state) * G;
                const auto y = v + state;
                state = y + v;
                u = y;
            }
            return u * makeup;
        }
        float process (float x, float g, float k, float drive) { return process (x, g, k, drive, 1.0f / std::sqrt (drive)); }
    };

    // A 2-pole state-variable filter (Andrew Simper / Cytomic's design): low, band or high.
    struct SvfFilter
    {
        float ic1 = 0.0f, ic2 = 0.0f;

        void reset() { ic1 = ic2 = 0.0f; }

        // All three outputs from one step: low, band and high. k = 1 / Q.
        void processAll (float x, float g, float k, float drive, float& low, float& band, float& high)
        {
            processAll (x, g, k, drive, 1.0f / std::sqrt (drive), low, band, high);
        }
        void processAll (float x, float g, float k, float drive, float makeup, float& low, float& band, float& high)
        {
            const auto v0 = softClip (x * drive * 0.7f) / 0.7f;
            const auto a1 = 1.0f / (1.0f + g * (g + k));
            const auto a2 = g * a1;
            const auto a3 = g * a2;
            const auto v3 = v0 - ic2;
            const auto v1 = a1 * ic1 + a2 * v3;
            const auto v2 = ic2 + a2 * ic1 + a3 * v3;
            ic1 = 2.0f * v1 - ic1;
            ic2 = 2.0f * v2 - ic2;

            low = v2 * makeup;
            band = v1 * std::max (k, 0.25f) * 1.5f * makeup; // band: keep the peak level steady as Q changes
            high = (v0 - k * v1 - v2) * makeup;
        }

        // mode: 0 low, 1 band, 2 high
        float process (float x, float g, float k, float drive, int mode)
        {
            float low, band, high;
            processAll (x, g, k, drive, low, band, high);
            return mode == 0 ? low : mode == 1 ? band : high;
        }
    };

    // An analogue-style ADSR: the attack curves like a charging capacitor, decay and release
    // fall away exponentially. Restarting it never jumps back to zero (so no clicks).
    struct Envelope
    {
        enum class Stage { idle, attack, decay, release };
        Stage stage = Stage::idle;
        // double: at 192 kHz a 10 s stage moves less per sample than a float can show
        double level = 0.0;
        double attackCoef = 0.0, decayCoef = 0.0, releaseCoef = 0.0, sustain = 1.0;

        static constexpr double attackTarget = 1.3;

        void setTimes (float attack, float decay, float sustainLevel, float release, float sampleRate)
        {
            // attack: reaches 1.0 in `attack` seconds while heading for 1.3
            attackCoef = std::exp (-1.4663 / (std::max (attack, 0.0005f) * (double) sampleRate));
            // decay and release: 99% of the way there in the given time
            decayCoef = std::exp (-4.6 / (std::max (decay, 0.001f) * (double) sampleRate));
            releaseCoef = std::exp (-4.6 / (std::max (release, 0.001f) * (double) sampleRate));
            sustain = sustainLevel;
        }

        void noteOn() { stage = Stage::attack; }
        void noteOff()
        {
            if (stage != Stage::idle)
                stage = Stage::release;
        }
        void kill()
        {
            stage = Stage::idle;
            level = 0.0;
        }
        bool isActive() const { return stage != Stage::idle; }

        float process()
        {
            switch (stage)
            {
                case Stage::idle: break;
                case Stage::attack:
                    level = attackTarget + (level - attackTarget) * attackCoef;
                    if (level >= 1.0)
                    {
                        level = 1.0;
                        stage = Stage::decay;
                    }
                    break;
                case Stage::decay:
                    level = sustain + (level - sustain) * decayCoef;
                    if (sustain < 0.0001 && level < 0.0001) // faded to nothing while held: done
                    {
                        level = 0.0;
                        stage = Stage::idle;
                    }
                    break;
                case Stage::release:
                    level *= releaseCoef;
                    if (level < 0.0001)
                    {
                        level = 0.0;
                        stage = Stage::idle;
                    }
                    break;
            }
            return (float) level;
        }
    };

    // The pitch envelope: jumps to 1 at the start of a note and falls back to 0
    struct DecayEnvelope
    {
        float level = 0.0f, coef = 0.0f;
        void setTime (float seconds, float sampleRate) { coef = std::exp (-4.6f / (std::max (seconds, 0.001f) * sampleRate)); }
        void trigger() { level = 1.0f; }
        float process()
        {
            level *= coef;
            return level;
        }
    };
}
