#pragma once

#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>
#include <algorithm>

// Small building blocks shared by the oscillators, filters and effects.
namespace dsp
{
    inline constexpr float pi = 3.14159265358979f;
    inline constexpr float twoPi = 6.28318530717959f;

    // True for an ordinary number (not NaN, not infinity). Checked on the bits themselves, so a
    // fast-maths build (MSVC /fp:fast, GCC -ffast-math) can't decide it's always true.
    inline bool isFiniteBits (float x) noexcept
    {
        std::uint32_t bits;
        std::memcpy (&bits, &x, sizeof (bits));
        return (bits & 0x7f800000u) != 0x7f800000u;
    }
    inline bool isFiniteBits (double x) noexcept
    {
        std::uint64_t bits;
        std::memcpy (&bits, &x, sizeof (bits));
        return (bits & 0x7ff0000000000000ull) != 0x7ff0000000000000ull;
    }

    // PolyBLEP: smooths the two samples around a jump in a waveform, so the jump doesn't alias.
    // t is the phase (0 to 1), dt the phase step per sample.
    // A smoother correction for a jump, spread over 2 samples each side: the integral of a
    // cubic B-spline. Its leftovers above half the sample rate fall away far faster than the
    // simple 2-sample one below (1/f^4 rather than 1/f^2), so high notes alias much less.
    // t: how far through the cycle we are since the jump (0 to 1); dt: phase step per sample.
    // Returns twice the leftover (a jump of 2, as in a saw or square), like polyBlep. Valid for
    // dt up to 0.25 (each jump at least 4 samples apart).
    inline float blepResidual4 (float x) // x: samples from the jump, -2 to 2; for a jump of 1
    {
        // The B-spline's integral, minus the hard step
        if (x <= -2.0f || x >= 2.0f)
            return 0.0f;
        const auto a = std::abs (x);
        float tail; // the integral from -2 to -a
        if (a >= 1.0f)
        {
            const auto u = 2.0f - a;
            tail = u * u * u * u * (1.0f / 24.0f);
        }
        else
        {
            const auto y = -a;
            tail = (1.0f / 24.0f) + (1.0f / 6.0f) * (4.0f * y - 2.0f * y * y * y - 0.75f * y * y * y * y + 2.75f);
        }
        return x < 0.0f ? tail : -tail;
    }

    inline float polyBlep4 (float t, float dt)
    {
        const auto reach = 2.0f * dt;
        if (t >= reach && t <= 1.0f - reach)
            return 0.0f; // nowhere near a jump (most samples)
        const auto perStep = 1.0f / dt;
        // samples since the last jump, and to the next one (negative)
        return 2.0f * (blepResidual4 (t * perStep) + blepResidual4 ((t - 1.0f) * perStep));
    }

    inline float polyBlep (float t, float dt)
    {
        if (t < dt)
        {
            t /= dt;
            return t + t - t * t - 1.0f;
        }
        if (t > 1.0f - dt)
        {
            t = (t - 1.0f) / dt;
            return t * t + t + t + 1.0f;
        }
        return 0.0f;
    }

    // A fast, smooth soft clipper (close to tanh, exact at 0, never above 1)
    inline float softClip (float x)
    {
        if (x > 3.0f)
            return 1.0f;
        if (x < -3.0f)
            return -1.0f;
        const auto x2 = x * x;
        return x * (27.0f + x2) / (27.0f + 9.0f * x2);
    }

    // softClip for one signal, averaged between samples so it hardly aliases (see softClipSmooth
    // in Simd.h, which does the same sums four at a time)
    struct SmoothClipper
    {
        float last = 0.0f, lastTaken = 0.0f;
        void reset() { last = lastTaken = 0.0f; }
        float process (float x)
        {
            const auto middle = (x + last) * 0.5f;
            const auto taken = softClip (x) - x;
            const auto average = (lastTaken + 4.0f * (softClip (middle) - middle) + taken) * (1.0f / 6.0f);
            last = x;
            lastTaken = taken;
            return x + average;
        }
    };

    // A delay's or reverb's Mix, split between what goes into it and what comes out. Turning the mix
    // up only lets more in: the echoes already ringing keep their level (or a new preset with
    // more reverb would make the last one's tail swell). Turning it down quietens everything.
    struct MixSplit
    {
        float out = -1.0f; // below 0: nothing rings, so start from the mix as it is
        void reset() { out = -1.0f; }
        // `mix`: the (gliding) mix now; `target`: where it's going. Returns the gain on the way in
        float process (float mix, float target)
        {
            if (out < 0.0f)
                out = std::max (target, mix);
            if (mix < out && mix >= target)
                out = mix;
            else if (mix > out)
                out = std::max (out, std::min (mix, 0.05f)); // (never so low that the way in gets silly)
            return out > 1.0e-6f ? mix / out : 0.0f;
        }
    };

    inline float dbToGain (float db) { return std::pow (10.0f, db * 0.05f); }

    // How loud a sound is before Drive and the tape, as an average (RMS). Every preset has a hidden
    // level that brings it to the same loudness, so the level says how loud it was without it.
    inline float soundRms (float presetLevelDb)
    {
        const auto level = isFiniteBits (presetLevelDb) ? std::min (24.0f, std::max (-30.0f, presetLevelDb)) : 0.0f;
        return dbToGain (-21.5f - level);
    }

    // The gain that brings a sound of this loudness back to where it was after `gain` and the soft
    // clipper. A fixed number for each sound: it never listens and adjusts, so notes don't sink or
    // swell, and what you played before never matters.
    inline float driveMakeup (float gain, float rms)
    {
        const auto x = 1.2f * gain * rms; // (1.2: fits the factory sounds best, real waves being peakier than the sum)
        return std::sqrt (1.0f + x * x) / gain;
    }

    // A tiny, fast random number generator (xorshift32): the same seed always gives the same numbers
    struct Random
    {
        uint32_t state = 0x12345678u;

        explicit Random (uint32_t seed = 0x12345678u) : state (seed ? seed : 1u) {}

        uint32_t next()
        {
            state ^= state << 13;
            state ^= state >> 17;
            state ^= state << 5;
            return state;
        }

        // -1 to 1
        float bipolar() { return (float) (int32_t) next() * (1.0f / 2147483648.0f); }
        // 0 to 1
        float unipolar() { return (float) (next() >> 8) * (1.0f / 16777216.0f); }
    };

    // One-pole smoothing towards a target: stops knob moves from clicking ("zipper" noise)
    struct Smoother
    {
        float value = 0.0f, coef = 0.0f;

        void setTime (float seconds, float sampleRate)
        {
            coef = std::exp (-1.0f / (std::max (seconds, 0.0001f) * sampleRate));
        }
        void reset (float v) { value = v; }
        float process (float target)
        {
            value = target + (value - target) * coef;
            return value;
        }
    };

    // One-pole low-pass (6 dB/oct), topology-preserving so it can be swept without clicks
    struct OnePoleLowpass
    {
        float s = 0.0f, g = 1.0f;

        void setCutoff (float hz, float sampleRate)
        {
            const auto wc = std::tan (pi * std::min (hz, 0.49f * sampleRate) / sampleRate);
            g = wc / (1.0f + wc);
        }
        float process (float x)
        {
            const auto v = (x - s) * g;
            const auto y = v + s;
            s = y + v;
            return y;
        }
        void reset() { s = 0.0f; }
    };

    struct OnePoleHighpass
    {
        OnePoleLowpass lp;
        void setCutoff (float hz, float sampleRate) { lp.setCutoff (hz, sampleRate); }
        float process (float x) { return x - lp.process (x); }
        void reset() { lp.reset(); }
    };

    // A circular delay line read with 4-point Hermite interpolation (smooth for modulated delays)
    struct DelayLine
    {
        std::vector<float> buffer;
        int writePos = 0;
        int mask = 0;

        void setMaxSamples (int maxSamples)
        {
            int size = 1;
            while (size < maxSamples + 4)
                size <<= 1;
            buffer.assign ((size_t) size, 0.0f);
            mask = size - 1;
            writePos = 0;
        }
        void clear() { std::fill (buffer.begin(), buffer.end(), 0.0f); }
        int size() const { return (int) buffer.size(); }

        void push (float x)
        {
            buffer[(size_t) writePos] = x;
            writePos = (writePos + 1) & mask;
        }

        // The sample written `delay` samples ago (delay >= 1)
        float read (float delay) const
        {
            // (whole samples and the part in between kept apart: writePos can be half a million,
            // which leaves a float too few digits for the part in between)
            const auto whole = (int) std::ceil (delay);
            const auto i = writePos - whole;
            const auto f = (float) whole - delay;
            const auto xm1 = buffer[(size_t) ((i - 1) & mask)];
            const auto x0 = buffer[(size_t) (i & mask)];
            const auto x1 = buffer[(size_t) ((i + 1) & mask)];
            const auto x2 = buffer[(size_t) ((i + 2) & mask)];
            const auto c1 = 0.5f * (x1 - xm1);
            const auto c2 = xm1 - 2.5f * x0 + 2.0f * x1 - 0.5f * x2;
            const auto c3 = 0.5f * (x2 - xm1) + 1.5f * (x0 - x1);
            return ((c3 * f + c2) * f + c1) * f + x0;
        }

        float readInt (int delay) const { return buffer[(size_t) ((writePos - delay) & mask)]; }
    };
}
