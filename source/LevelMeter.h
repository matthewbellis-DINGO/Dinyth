#pragma once

#include <juce_audio_basics/juce_audio_basics.h>
#include <vector>

// How loud a sound is, measured the same way for the factory presets (in the tests) and for
// Random (in the plugin): the loudest 300 ms of a short test phrase played at Volume 0 dB.
namespace LevelMeter
{
    constexpr double targetDb = -21.5; // where every preset sits
    constexpr float chordPeakDb = -1.5f; // the most an 8-note chord at full velocity may peak (the limiter starts at -0.3)

    struct Note
    {
        double start, length; // seconds
        int note;
        float velocity = 0.8f;
    };

    // A chord, a little tune and a low note (over by 3.9 s)
    inline const std::vector<Note>& phrase()
    {
        static const std::vector<Note> notes {
            { 0.0, 1.4, 48 }, { 0.0, 1.4, 52 }, { 0.0, 1.4, 55 }, { 0.0, 1.4, 59 },
            { 1.6, 0.22, 60 }, { 1.85, 0.22, 63 }, { 2.1, 0.22, 67 }, { 2.35, 0.5, 70, 1.0f },
            { 3.0, 0.9, 36, 0.9f },
        };
        return notes;
    }

    // The loudest 300 ms (mean square over both channels), in dB
    inline double loudestDb (const juce::AudioBuffer<float>& audio, double rate)
    {
        const auto window = std::max (1, (int) (0.3 * rate));
        const auto n = audio.getNumSamples();
        const auto* l = audio.getReadPointer (0);
        const auto* r = audio.getReadPointer (audio.getNumChannels() > 1 ? 1 : 0);
        auto power = [&] (int i) { return 0.5 * ((double) l[i] * l[i] + (double) r[i] * r[i]); };
        double sum = 0.0, best = 0.0;
        for (int i = 0; i < n; ++i)
        {
            sum += power (i);
            if (i >= window)
                sum -= power (i - window);
            if (i >= window - 1)
                best = std::max (best, sum / window);
        }
        return 10.0 * std::log10 (best + 1.0e-30);
    }
}
