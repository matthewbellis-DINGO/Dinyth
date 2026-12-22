#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

#if defined(__SSE2__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2)
    #include <emmintrin.h>
    #define DINYTH_SSE2 1
#else
    #define DINYTH_SSE2 0
#endif

// Four numbers worked on at once. Every x64 processor can do this (SSE2), so there is only one
// version of the sound to test; anything else falls back to plain code with the same sums.
namespace dsp
{
    struct F4
    {
#if DINYTH_SSE2
        __m128 v;
        F4() = default;
        F4 (__m128 x) : v (x) {}
        F4 (float x) : v (_mm_set1_ps (x)) {}
        F4 (float a, float b, float c, float d) : v (_mm_setr_ps (a, b, c, d)) {}

        static F4 load (const float* p) { return _mm_loadu_ps (p); }
        void store (float* p) const { _mm_storeu_ps (p, v); }

        friend F4 operator+ (F4 a, F4 b) { return _mm_add_ps (a.v, b.v); }
        friend F4 operator- (F4 a, F4 b) { return _mm_sub_ps (a.v, b.v); }
        friend F4 operator* (F4 a, F4 b) { return _mm_mul_ps (a.v, b.v); }
        friend F4 operator/ (F4 a, F4 b) { return _mm_div_ps (a.v, b.v); }
        friend F4 min (F4 a, F4 b) { return _mm_min_ps (a.v, b.v); }
        friend F4 max (F4 a, F4 b) { return _mm_max_ps (a.v, b.v); }
        friend F4 sqrt (F4 a) { return _mm_sqrt_ps (a.v); }

        // Which of the four have a < b (or a > b): one bit each
        friend int lessMask (F4 a, F4 b) { return _mm_movemask_ps (_mm_cmplt_ps (a.v, b.v)); }
        // a < b ? yes : no
        friend F4 selectLess (F4 a, F4 b, F4 yes, F4 no)
        {
            const auto m = _mm_cmplt_ps (a.v, b.v);
            return _mm_or_ps (_mm_and_ps (m, yes.v), _mm_andnot_ps (m, no.v));
        }
        // The whole part, for numbers from 0 up to 2 billion
        friend F4 wholePart (F4 a) { return _mm_cvtepi32_ps (_mm_cvttps_epi32 (a.v)); }
        // 0, a[0], a[0]+a[1], a[0]+a[1]+a[2], and the sum of all four
        friend F4 runningSum (F4 a, float& total)
        {
            const auto bits = _mm_castps_si128 (a.v);
            const auto one = _mm_castsi128_ps (_mm_slli_si128 (bits, 4));   // 0 a b c
            const auto two = _mm_castsi128_ps (_mm_slli_si128 (bits, 8));   // 0 0 a b
            const auto three = _mm_castsi128_ps (_mm_slli_si128 (bits, 12)); // 0 0 0 a
            const auto sums = _mm_add_ps (_mm_add_ps (one, two), three);
            total = _mm_cvtss_f32 (_mm_add_ss (_mm_shuffle_ps (sums, sums, _MM_SHUFFLE (3, 3, 3, 3)),
                                               _mm_shuffle_ps (a.v, a.v, _MM_SHUFFLE (3, 3, 3, 3))));
            return sums;
        }
        // True if any of them is NaN or infinity (looked at as bits, so fast maths can't skip it)
        friend bool anyBad (F4 a)
        {
            const auto exponent = _mm_set1_epi32 (0x7f800000);
            return _mm_movemask_epi8 (_mm_cmpeq_epi32 (_mm_and_si128 (_mm_castps_si128 (a.v), exponent), exponent)) != 0;
        }
#else
        float v[4];
        F4() = default;
        F4 (float x) : v { x, x, x, x } {}
        F4 (float a, float b, float c, float d) : v { a, b, c, d } {}

        static F4 load (const float* p) { return { p[0], p[1], p[2], p[3] }; }
        void store (float* p) const { std::copy (v, v + 4, p); }

        template <typename Op>
        static F4 each (F4 a, F4 b, Op op) { return { op (a.v[0], b.v[0]), op (a.v[1], b.v[1]), op (a.v[2], b.v[2]), op (a.v[3], b.v[3]) }; }
        friend F4 operator+ (F4 a, F4 b) { return each (a, b, [] (float x, float y) { return x + y; }); }
        friend F4 operator- (F4 a, F4 b) { return each (a, b, [] (float x, float y) { return x - y; }); }
        friend F4 operator* (F4 a, F4 b) { return each (a, b, [] (float x, float y) { return x * y; }); }
        friend F4 operator/ (F4 a, F4 b) { return each (a, b, [] (float x, float y) { return x / y; }); }
        friend F4 min (F4 a, F4 b) { return each (a, b, [] (float x, float y) { return x < y ? x : y; }); }
        friend F4 max (F4 a, F4 b) { return each (a, b, [] (float x, float y) { return x > y ? x : y; }); }
        friend F4 sqrt (F4 a) { return each (a, a, [] (float x, float) { return std::sqrt (x); }); }
        friend int lessMask (F4 a, F4 b)
        {
            int m = 0;
            for (int i = 0; i < 4; ++i)
                m |= (a.v[i] < b.v[i] ? 1 : 0) << i;
            return m;
        }
        friend F4 selectLess (F4 a, F4 b, F4 yes, F4 no)
        {
            F4 r;
            for (int i = 0; i < 4; ++i)
                r.v[i] = a.v[i] < b.v[i] ? yes.v[i] : no.v[i];
            return r;
        }
        friend F4 wholePart (F4 a) { return each (a, a, [] (float x, float) { return (float) (int) x; }); }
        friend F4 runningSum (F4 a, float& total)
        {
            const F4 r { 0.0f, a.v[0], a.v[0] + a.v[1], a.v[0] + a.v[1] + a.v[2] };
            total = r.v[3] + a.v[3];
            return r;
        }
        friend bool anyBad (F4 a)
        {
            for (auto x : a.v)
            {
                std::uint32_t bits;
                std::memcpy (&bits, &x, sizeof (bits));
                if ((bits & 0x7f800000u) == 0x7f800000u)
                    return true;
            }
            return false;
        }
#endif
        F4& operator+= (F4 b) { return *this = *this + b; }
        F4& operator*= (F4 b) { return *this = *this * b; }
    };

    // Rows become columns: four samples of four sounds <-> four sounds at each of four samples
    inline void transpose (F4& a, F4& b, F4& c, F4& d)
    {
#if DINYTH_SSE2
        _MM_TRANSPOSE4_PS (a.v, b.v, c.v, d.v);
#else
        F4* rows[4] = { &a, &b, &c, &d };
        for (int i = 0; i < 4; ++i)
            for (int j = i + 1; j < 4; ++j)
                std::swap (rows[i]->v[j], rows[j]->v[i]);
#endif
    }

    // 2 to the power x, right to about 1 part in 10 million (as good as a float holds): a
    // 5th-order polynomial fitted for the smallest relative error, for x from -126 to 127
    inline F4 exp2 (F4 x)
    {
#if DINYTH_SSE2
        const auto whole = _mm_cvtps_epi32 (x.v); // to the nearest
        const F4 f = x - F4 (_mm_cvtepi32_ps (whole));
        const F4 scale = _mm_castsi128_ps (_mm_slli_epi32 (_mm_add_epi32 (whole, _mm_set1_epi32 (127)), 23));
#else
        F4 f, scale;
        for (int i = 0; i < 4; ++i)
        {
            const auto whole = (std::int32_t) std::lrint (x.v[i]);
            f.v[i] = x.v[i] - (float) whole;
            const auto bits = (std::uint32_t) (whole + 127) << 23;
            std::memcpy (&scale.v[i], &bits, sizeof (bits));
        }
#endif
        const auto p = F4 (1.00000007f) + f * (F4 (0.69314697f) + f * (F4 (0.2402212f) + f * (F4 (0.05550713f) + f * (F4 (0.00967554f) + f * F4 (0.00132765f)))));
        return p * scale;
    }

    // tan (x) for 0 to 1.5 (Pade [5/4]: exact to a float below 0.6, within 0.03% at 1.4)
    inline F4 tanUpTo1p5 (F4 x)
    {
        const auto x2 = x * x;
        return x * (F4 (945.0f) + x2 * (x2 - F4 (105.0f))) / (F4 (945.0f) + x2 * (F4 (15.0f) * x2 - F4 (420.0f)));
    }

    // The same soft clipper as softClip() in DspHelpers.h
    inline F4 softClip (F4 x)
    {
        const auto c = min (max (x, F4 (-3.0f)), F4 (3.0f)); // at +-3 the curve is exactly +-1
        const auto c2 = c * c;
        return c * (F4 (27.0f) + c2) / (F4 (27.0f) + F4 (9.0f) * c2);
    }

    // Soft clipping makes overtones above half the sample rate, which fold back down as aliasing.
    // The cure is to clip the straight line between this sample and the last one, and take its
    // average. Only what the clipper takes off is averaged (Simpson's rule: both ends and the
    // middle), so a quiet signal goes through untouched, with no delay and no loss of treble.
    // `last` and `lastTaken` remember the sample before.
    inline F4 softClipSmooth (F4 x, F4& last, F4& lastTaken)
    {
        const auto middle = (x + last) * F4 (0.5f);
        const auto taken = softClip (x) - x;
        const auto average = (lastTaken + F4 (4.0f) * (softClip (middle) - middle) + taken) * F4 (1.0f / 6.0f);
        last = x;
        lastTaken = taken;
        return x + average;
    }

    // The same with the line cut in two (five points, not three): for the ladder, whose clipper is
    // driven so hard that one sample can jump right across the curve
    inline F4 softClipSmoother (F4 x, F4& last, F4& lastTaken)
    {
        const auto middle = (x + last) * F4 (0.5f);
        const auto early = (last + middle) * F4 (0.5f), late = (middle + x) * F4 (0.5f);
        const auto taken = softClip (x) - x;
        const auto quarters = (softClip (early) - early) + (softClip (late) - late);
        const auto average = (lastTaken + F4 (4.0f) * quarters + F4 (2.0f) * (softClip (middle) - middle) + taken) * F4 (1.0f / 12.0f);
        last = x;
        lastTaken = taken;
        return x + average;
    }
}
