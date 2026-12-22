#pragma once

#include "DspHelpers.h"
#include "Simd.h"

// The parts a voice is made of: the oscillator, the filters and the envelopes.
namespace dsp
{
    // Everything below works on a short run of samples at a time (a chunk: 64 or fewer), four at
    // once. Buffers are padded to a multiple of four; whatever lands in the padding is ignored.
    inline constexpr int maxChunk = 64;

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

        // The three waves at one point, jumps smoothed. The 4-sample correction while the jumps
        // are far enough apart (always, for notes: it only gives way during a wild pitch sweep);
        // the 2-sample one otherwise.
        static float blep (float t, float dt) { return dt <= 0.25f ? polyBlep4 (t, dt) : polyBlep (t, dt); }
        static float sawAt (float t, float dt) { return 2.0f * t - 1.0f - blep (t, dt); }
        static float pulseAt (float t, float dt, float duty)
        {
            auto fallAt = t - duty;
            if (fallAt < 0.0f)
                fallAt += 1.0f;
            // (the pulse's two jumps can come closer than the saw's: a thin pulse at a high note)
            const auto step = dt / std::max (std::min (duty, 1.0f - duty), 1.0e-3f) * 0.5f;
            const auto edges = step <= 0.25f ? polyBlep4 (t, dt) - polyBlep4 (fallAt, dt) : polyBlep (t, dt) - polyBlep (fallAt, dt);
            return (t < duty ? 1.0f : -1.0f) + edges - (2.0f * duty - 1.0f); // take out the offset a thin pulse has
        }
        static float squareAt (float t, float dt)
        {
            auto fallAt = t - 0.5f;
            if (fallAt < 0.0f)
                fallAt += 1.0f;
            return (t < 0.5f ? 1.0f : -1.0f) + blep (t, dt) - blep (fallAt, dt);
        }

        // Adds samples [from, n). dt: phase step per sample (frequency / sample rate), times
        // `ratio`. duty: the pulse's high part (0.05 to 0.5). Null levels: that wave is turned
        // all the way down, so it isn't worked out. A jump only touches the 2 samples each side
        // of it: most groups of four are straight lines, and only the rest go the careful way.
        void render (int from, int n, const float* dt, float ratio, const float* duty,
                     const float* sawLevel, const float* pulseLevel, const float* subLevel,
                     const float* gainLeft, const float* gainRight, float* left, float* right, float* low)
        {
            for (int i = from; i < n; i += 4)
            {
                const auto d = min (F4::load (dt + i) * F4 (ratio), F4 (0.45f));
                float total;
                const auto steps = runningSum (d, total);
                const auto used = n - i; // the last group can be a short one

                const auto t = wrapped (phase, steps, total, used);
                const auto reach = d + d;
                auto tone = F4 (0.0f);
                const auto nearWrap = lessMask (t, reach) | lessMask (F4 (1.0f) - reach, t);
                if (sawLevel != nullptr)
                {
                    auto saw = t + t - F4 (1.0f);
                    if (nearWrap != 0)
                        saw = fix (saw, nearWrap, t, d, d, [] (float x, float step, float) { return sawAt (x, step); });
                    tone = saw * F4::load (sawLevel + i);
                }
                if (pulseLevel != nullptr)
                {
                    const auto width = F4::load (duty + i);
                    auto pulse = selectLess (t, width, F4 (1.0f), F4 (-1.0f)) - (width + width - F4 (1.0f));
                    const auto toFall = t - width; // (the wrap covers a fall just before or after it)
                    const auto nearFall = lessMask (toFall, reach) & lessMask (F4 (0.0f) - reach, toFall);
                    if ((nearWrap | nearFall) != 0)
                        pulse = fix (pulse, nearWrap | nearFall, t, d, width, [] (float x, float step, float w) { return pulseAt (x, step, w); });
                    tone += pulse * F4::load (pulseLevel + i);
                }
                (F4::load (left + i) + tone * F4::load (gainLeft + i)).store (left + i);
                if (right != nullptr)
                    (F4::load (right + i) + tone * F4::load (gainRight + i)).store (right + i);

                if (low != nullptr) // the first copy carries the sub (its phase moves on even when it's silent)
                {
                    const auto half = F4 (0.5f);
                    const auto st = wrapped (subPhase, steps * half, total * 0.5f, used);
                    if (subLevel != nullptr)
                    {
                        auto square = selectLess (st, half, F4 (1.0f), F4 (-1.0f));
                        const auto toFall = st - half;
                        const auto near = lessMask (st, d) | lessMask (F4 (1.0f) - d, st)
                                          | (lessMask (toFall, d) & lessMask (F4 (0.0f) - d, toFall));
                        if (near != 0)
                            square = fix (square, near, st, d * half, d, [] (float x, float step, float) { return squareAt (x, step); });
                        (F4::load (low + i) + square * F4::load (subLevel + i)).store (low + i);
                    }
                }
            }
        }

    private:
        // The next four phases, and `phase` moved on by however many of them are used
        static F4 wrapped (float& phase, F4 steps, float total, int used)
        {
            const auto raw = F4 (phase) + steps;
            if (used >= 4)
                phase += total;
            else
            {
                float each[4];
                raw.store (each);
                phase = each[used];
            }
            phase -= (float) (int) phase;
            return raw - wholePart (raw);
        }

        // Works the marked samples out again, one at a time
        template <typename Wave>
        static F4 fix (F4 wave, int which, F4 t, F4 dt, F4 extra, Wave exact)
        {
            float w[4], ts[4], dts[4], extras[4];
            wave.store (w);
            t.store (ts);
            dt.store (dts);
            extra.store (extras);
            for (int j = 0; j < 4; ++j)
                if ((which >> j & 1) != 0)
                    w[j] = exact (ts[j], dts[j], extras[j]);
            return F4::load (w);
        }
    };

    // The filters run last, on every voice at once: each step of a filter has to wait for the one
    // before it, so one voice can't go any faster, but eight can share the same wait. A lane is one
    // side (left or right) of one voice.
    struct FilterLane
    {
        const float* in = nullptr;
        const float* g = nullptr;     // Ladder: g / (1 + g). SVF: g. (g: tan (pi * cutoff / sampleRate))
        const float* solve = nullptr; // Ladder: 1 / (1 + k * G^4). SVF: 1 / (1 + g * (g + k)).
        float* state = nullptr;
        float* out = nullptr;         // Ladder and SVF low
        float* band = nullptr;        // SVF only
        float* high = nullptr;
    };

    // The warm 4-pole (24 dB) ladder filter, the kind in the Juno and the Moog. Built from four
    // zero-delay-feedback one-pole stages, with a soft clipper where the resonance feeds back,
    // so it saturates gently and can whistle (self-oscillate) without blowing up.
    struct LadderFilter
    {
        float s[10] {}; // the four stages, what the clipper remembers, and the last samples in
        void reset() { std::fill (std::begin (s), std::end (s), 0.0f); }

        // Per sample: k: resonance, 0 to 4 (4 = self-oscillation). drive: gain on the way in.
        static void process (const FilterLane* lanes, int count, const float* k, const float* drive, int from, int n);
    };

    // A 2-pole state-variable filter (Andrew Simper / Cytomic's design): low, band and high.
    struct SvfFilter
    {
        float ic[8] {}; // the two stages, what the clipper remembers, and the last samples in
        void reset() { std::fill (std::begin (ic), std::end (ic), 0.0f); }

        // Per sample: k: 1 / Q. drive: gain on the way in, before its own soft clipper.
        static void process (const FilterLane* lanes, int count, const float* k, const float* drive, int from, int n);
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

        // Samples [from, n) at once. A held note that has settled costs nothing to work out.
        void render (float* out, int from, int n)
        {
            if (stage == Stage::decay && sustain >= 0.0001 && std::abs (level - sustain) < 1.0e-9)
                level = sustain;
            if (stage == Stage::idle || (stage == Stage::decay && level == sustain))
            {
                std::fill (out + from, out + n, (float) level);
                return;
            }
            for (int i = from; i < n; ++i)
                out[i] = process();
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
        void render (float* out, int from, int n)
        {
            if (level < 1.0e-7f) // long finished
            {
                level = 0.0f;
                std::fill (out + from, out + n, 0.0f);
                return;
            }
            for (int i = from; i < n; ++i)
                out[i] = process();
        }
    };
}
