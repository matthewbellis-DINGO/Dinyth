#include <algorithm>
#include "SynthParts.h"

namespace dsp
{
    namespace
    {
        // Before the clipper: with the drive up, what's far above hearing (over about 30 kHz) is
        // turned down, because the clipper would fold it back into what you do hear. With the
        // drive low it goes through untouched. (Always one sample late, so nothing combs.)
        inline F4 soften (F4 x, F4 amount, F4& last, F4& before)
        {
            const auto y = last + amount * (x - last - last + before);
            before = last;
            last = x;
            return y;
        }

        // Runs `Groups` groups of four lanes side by side. Step: one sample of the filter.
        template <typename Filter, int Groups>
        void runLanes (const FilterLane* lanes, const float* k, const float* drive, int from, int n)
        {
            constexpr auto states = Filter::states;
            constexpr auto outputs = Filter::outputs;
            F4 state[states][Groups];
            for (size_t q = 0; q < (size_t) Groups; ++q)
                for (int s = 0; s < states; ++s)
                    state[s][q] = { lanes[q * 4].state[s], lanes[q * 4 + 1].state[s], lanes[q * 4 + 2].state[s], lanes[q * 4 + 3].state[s] };

            auto across = [&] (int q, int i, const float* FilterLane::* field, F4 (&rows)[4]) {
                for (int l = 0; l < 4; ++l)
                    rows[l] = F4::load (lanes[q * 4 + l].*field + i);
                transpose (rows[0], rows[1], rows[2], rows[3]);
            };

            for (int i = from; i < n; i += 4)
            {
                F4 in[Groups][4], g[Groups][4], solve[Groups][4], out[outputs][Groups][4];
                for (int q = 0; q < Groups; ++q)
                {
                    across (q, i, &FilterLane::in, in[q]);
                    across (q, i, &FilterLane::g, g[q]);
                    across (q, i, &FilterLane::solve, solve[q]);
                }
                const auto steps = std::min (4, n - i);
                for (int t = 0; t < steps; ++t)
                {
                    const F4 kNow (k[i + t]), driveNow (drive[i + t]);
                    // How much softening: from a little drive on, and a second time from a lot
                    const F4 softly (0.25f * std::clamp (drive[i + t] - 1.0f, 0.0f, 1.0f)),
                             harder (0.25f * std::clamp (0.5f * drive[i + t] - 1.0f, 0.0f, 1.0f));
                    for (int q = 0; q < Groups; ++q)
                    {
                        F4* st[states];
                        F4* o[outputs];
                        for (int s = 0; s < states; ++s)
                            st[s] = &state[s][q];
                        for (int x = 0; x < outputs; ++x)
                            o[x] = &out[x][q][t];
                        constexpr auto m = Filter::states - 4; // (the last four states are the softening's)
                        const auto once = soften (in[q][t], softly, *st[m], *st[m + 1]);
                        const auto twice = soften (once, harder, *st[m + 2], *st[m + 3]);
                        Filter::step (twice * driveNow, g[q][t], solve[q][t], kNow, st, o);
                    }
                }
                for (int t = steps; t < 4; ++t)
                    for (int x = 0; x < outputs; ++x)
                        for (int q = 0; q < Groups; ++q)
                            out[x][q][t] = F4 (0.0f);

                float* FilterLane::* const fields[] = { &FilterLane::out, &FilterLane::band, &FilterLane::high };
                for (int x = 0; x < outputs; ++x)
                    for (int q = 0; q < Groups; ++q)
                    {
                        auto& rows = out[x][q];
                        transpose (rows[0], rows[1], rows[2], rows[3]);
                        for (int l = 0; l < 4; ++l)
                            rows[l].store (lanes[q * 4 + l].*fields[x] + i);
                    }
            }

            for (int q = 0; q < Groups; ++q)
                for (int s = 0; s < states; ++s)
                {
                    float each[4];
                    state[s][q].store (each);
                    for (int l = 0; l < 4; ++l)
                        lanes[q * 4 + l].state[s] = each[l];
                }
        }

        template <typename Filter>
        void runAll (const FilterLane* lanes, int count, const float* k, const float* drive, int from, int n)
        {
            // Lanes nobody needs run on silence into the bin
            alignas (16) static constexpr float nothing[maxChunk + 4] {};
            float bin[3][maxChunk + 4];
            float binState[10] {};
            for (int first = 0; first < count; first += 8)
            {
                FilterLane group[8];
                const auto used = std::min (8, count - first);
                for (int l = 0; l < 8; ++l)
                    group[l] = l < used ? lanes[first + l] : FilterLane { nothing, nothing, nothing, binState, bin[0], bin[1], bin[2] };
                if (used > 4)
                    runLanes<Filter, 2> (group, k, drive, from, n);
                else
                    runLanes<Filter, 1> (group, k, drive, from, n);
            }
        }

        struct LadderStep
        {
            static constexpr int states = 10, outputs = 1;
            static void step (F4 x, F4 G, F4 solve, F4 k, F4* const (&s)[10], F4* const (&out)[1])
            {
                // Where the four stages would end up with nothing coming in, then what goes in
                // (solved exactly: no delay in the feedback)
                const auto b = F4 (1.0f) - G;
                const auto G2 = G * G;
                const auto r1 = G * *s[0] + *s[1];
                const auto r2 = G2 * *s[0] + (G * *s[1] + *s[2]);
                const auto r3 = G2 * r1 + (G * *s[2] + *s[3]);
                const auto u = softClipSmoother ((x - k * (b * r3)) * solve, *s[4], *s[5]);

                // Each stage's output, written out in full so no stage waits for the one before
                const auto y1 = G * u + b * *s[0];
                const auto y2 = G2 * u + b * r1;
                const auto y3 = G2 * (G * u) + b * r2;
                const auto v1 = (u - *s[0]) * G;
                const auto v2 = (y1 - *s[1]) * G;
                const auto v3 = (y2 - *s[2]) * G;
                const auto v4 = (y3 - *s[3]) * G;
                *out[0] = *s[3] + v4;
                *s[0] += v1 + v1;
                *s[1] += v2 + v2;
                *s[2] += v3 + v3;
                *s[3] += v4 + v4;
            }
        };

        struct SvfStep
        {
            static constexpr int states = 8, outputs = 3;
            static void step (F4 driven, F4 g, F4 a1, F4 k, F4* const (&ic)[8], F4* const (&out)[3])
            {
                const auto x = softClipSmooth (driven, *ic[2], *ic[3]) * F4 (1.0f / 0.7f);
                const auto a2 = g * a1;
                const auto a3 = g * a2;
                const auto v3 = x - *ic[1];
                const auto v1 = a1 * *ic[0] + a2 * v3;
                const auto v2 = *ic[1] + (a2 * *ic[0] + a3 * v3);
                *ic[0] = v1 + v1 - *ic[0];
                *ic[1] = v2 + v2 - *ic[1];
                *out[0] = v2;
                *out[1] = v1 * max (k, F4 (0.25f)) * F4 (1.5f); // band: keep the peak level steady as Q changes
                *out[2] = x - k * v1 - v2;
            }
        };
    }

    void LadderFilter::process (const FilterLane* lanes, int count, const float* k, const float* drive, int from, int n)
    {
        runAll<LadderStep> (lanes, count, k, drive, from, n);
    }

    void SvfFilter::process (const FilterLane* lanes, int count, const float* k, const float* drive, int from, int n)
    {
        runAll<SvfStep> (lanes, count, k, drive, from, n);
    }
}
