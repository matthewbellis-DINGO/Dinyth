#pragma once

#include <cmath>
#include <cstdint>
#include <vector>
#include <algorithm>

// Small building blocks shared by the oscillators, filters and effects.
namespace dsp
{
    inline constexpr float pi = 3.14159265358979f;
    inline constexpr float twoPi = 6.28318530717959f;

    // PolyBLEP: smooths the two samples around a jump in a waveform, so the jump doesn't alias.
    // t is the phase (0 to 1), dt the phase step per sample.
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

    inline float dbToGain (float db) { return std::pow (10.0f, db * 0.05f); }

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
            const auto pos = (float) writePos - delay;
            auto i = (int) std::floor (pos);
            const auto f = pos - (float) i;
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
