#include "helpers/render_helpers.h"
#include "dsp/Arpeggiator.h"
#include "dsp/Effects.h"
#include <catch2/catch_test_macros.hpp>
#include <cstdio>

// Everything that follows the song's tempo, checked at many tempos, sample rates and buffer
// sizes, and through the things Waveform does: start mid-song, loop, jump, change tempo, stop.

namespace
{
    const double tempos[] = { 60.0, 75.0, 87.5, 100.0, 120.0, 124.0, 128.0, 140.0, 150.0, 160.0, 174.0, 200.0 };
    const double sampleRates[] = { 44100.0, 48000.0, 88200.0, 96000.0 };
    const int blockSizes[] = { 32, 64, 128, 256, 441, 512, 1024, 2048 };

    // Plays the arpeggiator on its own, like a host would, and records every note it starts.
    // `song` is called before each block and can move the song (loop, jump, change tempo, stop).
    struct ArpHost
    {
        struct Song
        {
            double bpm = 120.0, ppq = 0.0;
            bool playing = true;
        };

        struct NoteOn
        {
            long long sample;
            double beat; // song position when it started (only meaningful while playing)
            bool playing;
            int note;
        };

        double sampleRate = 48000.0;
        EngineParams params;
        Song songState;
        std::vector<NoteOn> ons;
        int mostOnsInOneBlock = 0;
        int onsWhileStopped = 0;

        ArpHost (double rate) : sampleRate (rate)
        {
            params.arpOn = true;
            params.arpGate = 0.5f;
        }

        // Plays `seconds`, holding a C major chord from `holdFrom` seconds on.
        // `move` runs before each block and may change songState.
        void run (double seconds, int blockSize, double holdFrom, const std::function<void (long long sample, Song&)>& move = {},
                  const std::function<int (long long)>& sizeAt = {})
        {
            dsp::Arpeggiator arp;
            arp.prepare (sampleRate);
            const auto total = (long long) (seconds * sampleRate);
            const auto chordAt = (long long) (holdFrom * sampleRate);
            juce::MidiBuffer midi;

            for (long long start = 0; start < total;)
            {
                if (move)
                    move (start, songState);
                auto length = (int) std::min<long long> (sizeAt ? sizeAt (start) : blockSize, total - start);
                length = std::max (1, length);

                midi.clear();
                if (chordAt >= start && chordAt < start + length)
                    for (auto n : { 48, 52, 55 })
                        midi.addEvent (juce::MidiMessage::noteOn (1, n, 0.8f), (int) (chordAt - start));

                TempoInfo tempo;
                tempo.bpm = songState.bpm;
                tempo.ppqAtBlockStart = songState.ppq;
                tempo.isPlaying = songState.playing;
                const auto& out = arp.process (midi, length, params, tempo);

                const auto beatsPerSample = songState.bpm / 60.0 / sampleRate;
                int onsHere = 0;
                for (const auto m : out)
                    if (m.getMessage().isNoteOn())
                    {
                        ons.push_back ({ start + m.samplePosition, songState.ppq + m.samplePosition * beatsPerSample,
                                         songState.playing, m.getMessage().getNoteNumber() });
                        ++onsHere;
                        if (! songState.playing)
                            ++onsWhileStopped;
                    }
                mostOnsInOneBlock = std::max (mostOnsInOneBlock, onsHere);

                if (songState.playing)
                    songState.ppq += length * beatsPerSample;
                start += length;
            }
        }

        // How far (in samples) a note started from the song's grid
        double gridError (const NoteOn& on, double stepBeats) const
        {
            const auto nearest = std::round (on.beat / stepBeats) * stepBeats;
            return std::abs (on.beat - nearest) * 60.0 / songState.bpm * sampleRate;
        }
    };

    struct Worst
    {
        double value = 0.0;
        juce::String where;
        void update (double v, const juce::String& w)
        {
            if (v > value)
            {
                value = v;
                where = w;
            }
        }
    };
}

TEST_CASE ("Arp locks to the song grid at every tempo, sample rate and buffer size", "[tempo]")
{
    Worst timing, spacing;
    int runs = 0;
    long long notes = 0;

    for (auto rate : sampleRates)
        for (auto bpm : tempos)
            for (auto block : blockSizes)
                for (int arpRate = 0; arpRate < 6; ++arpRate)
                {
                    ArpHost host (rate);
                    host.params.arpRate = arpRate;
                    host.songState.bpm = bpm;
                    host.songState.ppq = 13.37; // the song was already playing
                    const auto stepBeats = Params::arpRateBeats (arpRate);
                    host.run (8.0 * 60.0 / bpm, block, 0.0123);

                    const auto where = juce::String (rate) + " Hz, " + juce::String (bpm) + " BPM, block " + juce::String (block)
                                       + ", rate " + Params::arpRateChoices[arpRate];
                    INFO (where);
                    REQUIRE (host.ons.size() > 4);

                    // The first note: on the next grid line, or straight away if the chord came
                    // only a little (30 ms or a quarter of a step) after one
                    const auto pressSample = (long long) (0.0123 * rate);
                    const auto pressBeat = 13.37 + 0.0123 * bpm / 60.0;
                    const auto sinceGrid = pressBeat - std::floor (pressBeat / stepBeats + 1.0e-9) * stepBeats;
                    const auto late = std::min (0.25 * stepBeats, 0.03 * bpm / 60.0);
                    if (sinceGrid <= late)
                        CHECK (std::abs (host.ons[0].sample - pressSample) <= 1);
                    else
                        CHECK (host.gridError (host.ons[0], stepBeats) <= 1.0);

                    for (size_t i = 1; i < host.ons.size(); ++i)
                    {
                        timing.update (host.gridError (host.ons[i], stepBeats), where);
                        if (i > 1)
                        {
                            const auto gapBeats = host.ons[i].beat - host.ons[i - 1].beat;
                            spacing.update (std::abs (gapBeats - stepBeats) * 60.0 / bpm * rate, where);
                        }
                    }
                    // Up through C, E, G in order
                    const int order[3] = { 48, 52, 55 };
                    for (size_t i = 0; i < host.ons.size(); ++i)
                        CHECK (host.ons[i].note == order[i % 3]);
                    ++runs;
                    notes += (long long) host.ons.size();
                }

    std::printf ("[tempo] arp: %d runs, %lld notes, worst grid error %.2f samples, worst spacing error %.2f samples\n",
                 runs, notes, timing.value, spacing.value);
    INFO ("Worst timing: " << timing.where);
    CHECK (timing.value <= 1.0);
    CHECK (spacing.value <= 1.0);
}

TEST_CASE ("Arp swing stays on its own grid", "[tempo]")
{
    Worst timing;
    for (auto bpm : tempos)
        for (auto swing : { 0.25f, 0.5f, 1.0f })
            for (auto startBeat : { 0.0, 0.1 }) // 0.1 beats: the first step the arp plays is an odd (swung) one
        {
            ArpHost host (48000.0);
            host.params.arpSwing = swing;
            host.songState.bpm = bpm;
            host.songState.ppq = startBeat;
            host.run (8.0 * 60.0 / bpm, 512, 0.0);
            if (startBeat > 0.0)
            {
                // The first note must already carry the swing
                const auto expected = 0.25 + swing * 0.4 * 0.25;
                CHECK (std::abs (host.ons.front().beat - expected) * 60.0 / bpm * 48000.0 <= 1.0);
            }
            const auto stepBeats = Params::arpRateBeats (host.params.arpRate);
            for (auto& on : host.ons)
            {
                // The nearest step: even steps on the grid, odd ones pushed late by the swing
                double best = 1.0e9;
                const auto k0 = (long) std::floor (on.beat / stepBeats);
                for (auto k = k0 - 1; k <= k0 + 1; ++k)
                {
                    const auto expected = (double) k * stepBeats + (k % 2 != 0 ? swing * 0.4 * stepBeats : 0.0);
                    best = std::min (best, std::abs (on.beat - expected));
                }
                timing.update (best * 60.0 / bpm * 48000.0, juce::String (bpm) + " BPM, swing " + juce::String (swing));
            }
        }
    std::printf ("[tempo] arp swing: worst error %.2f samples\n", timing.value);
    INFO (timing.where);
    CHECK (timing.value <= 1.0);
}

TEST_CASE ("Arp keeps going through loops, jumps, tempo changes and stop/start", "[tempo]")
{
    const double rate = 48000.0;

    SECTION ("A 4-bar loop, with the host splitting the block at the loop point")
    {
        for (auto bpm : { 87.5, 124.0, 174.0 })
            for (auto block : { 64, 512, 1024 })
            {
                ArpHost host (rate);
                host.songState.bpm = bpm;
                const auto loopBeats = 16.0;
                const auto bps = bpm / 60.0 / rate;
                // Next block length: stop at the loop end, like Waveform does
                host.run (3.5 * loopBeats * 60.0 / bpm, block, 0.0, [&] (long long, ArpHost::Song& s) {
                    if (s.ppq >= loopBeats - 1.0e-9)
                        s.ppq -= loopBeats;
                }, [&] (long long) {
                    const auto toEnd = (int) std::ceil ((loopBeats - host.songState.ppq) / bps - 1.0e-9);
                    return std::max (1, std::min (block, toEnd));
                });

                INFO (bpm << " BPM, block " << block);
                const auto stepBeats = 0.25;
                const auto stepSamples = stepBeats / bps;
                REQUIRE (host.ons.size() > 100);
                double worstGap = 0.0, worstGrid = 0.0;
                for (size_t i = 1; i < host.ons.size(); ++i)
                {
                    worstGap = std::max (worstGap, std::abs ((double) (host.ons[i].sample - host.ons[i - 1].sample) - stepSamples));
                    worstGrid = std::max (worstGrid, host.gridError (host.ons[i], stepBeats));
                }
                CHECK (worstGap <= 1.5);
                CHECK (worstGrid <= 1.0);
                CHECK (host.mostOnsInOneBlock <= (int) std::ceil (block / stepSamples) + 1);
            }
    }

    SECTION ("A loop where the host jumps back at the start of a block")
    {
        ArpHost host (rate);
        host.songState.bpm = 124.0;
        host.run (40.0 * 60.0 / 124.0, 512, 0.0, [] (long long, ArpHost::Song& s) {
            if (s.ppq >= 16.0)
                s.ppq -= 16.0;
        });
        const auto stepSamples = 0.25 * 60.0 / 124.0 * rate;
        double worstLate = 0.0;
        for (size_t i = 1; i < host.ons.size(); ++i)
            worstLate = std::max (worstLate, (double) (host.ons[i].sample - host.ons[i - 1].sample) - stepSamples);
        INFO ("Notes: " << host.ons.size());
        CHECK (host.ons.size() > 140);
        CHECK (worstLate < 512.0 + 1.0); // at most one block late
        CHECK (host.mostOnsInOneBlock <= 2);
    }

    SECTION ("Jumping forward and back in the song")
    {
        for (auto target : { 40.0, 2.0, 100.75 })
        {
            ArpHost host (rate);
            host.songState.bpm = 128.0;
            bool jumped = false;
            host.run (12.0 * 60.0 / 128.0, 256, 0.0, [&] (long long, ArpHost::Song& s) {
                if (! jumped && s.ppq >= 4.1)
                {
                    s.ppq = target;
                    jumped = true;
                }
            });
            INFO ("Jump to beat " << target);
            CHECK (host.mostOnsInOneBlock <= 1); // no burst of notes
            const auto stepSamples = 0.25 * 60.0 / 128.0 * rate;
            double worstLate = 0.0, worstGrid = 0.0;
            for (size_t i = 1; i < host.ons.size(); ++i)
            {
                worstLate = std::max (worstLate, (double) (host.ons[i].sample - host.ons[i - 1].sample) - stepSamples);
                worstGrid = std::max (worstGrid, host.gridError (host.ons[i], 0.25));
            }
            CHECK (worstLate < stepSamples + 0.03 * rate + 256.0); // the next note comes within a step (and 30 ms)
            CHECK (worstGrid <= 1.0);
            CHECK (host.ons.size() > 40);
        }
    }

    SECTION ("Tempo changes while playing")
    {
        // A sudden change from 120 to 150, then a ramp from 100 up to 170
        ArpHost host (rate);
        host.songState.bpm = 120.0;
        host.run (14.0, 512, 0.0, [&] (long long sample, ArpHost::Song& s) {
            const auto t = (double) sample / rate;
            s.bpm = t < 4.0 ? 120.0 : t < 7.0 ? 150.0 : 100.0 + 70.0 * std::min (1.0, (t - 7.0) / 6.0);
        });
        double worstGrid = 0.0, worstSpacing = 0.0;
        for (size_t i = 1; i < host.ons.size(); ++i)
        {
            worstGrid = std::max (worstGrid, host.gridError (host.ons[i], 0.25));
            worstSpacing = std::max (worstSpacing, std::abs (host.ons[i].beat - host.ons[i - 1].beat - 0.25));
        }
        CHECK (worstGrid <= 1.0);
        CHECK (worstSpacing < 0.01); // in beats
        CHECK (host.mostOnsInOneBlock <= 1);
    }

    SECTION ("Stop, then play again from the start")
    {
        // Playing for 4 beats, stopped for 4 (the arp carries on by itself), then play from the top
        for (auto block : { 64, 512, 1024 })
        {
            ArpHost host (rate);
            host.songState.bpm = 124.0;
            const auto bps = 124.0 / 60.0 / rate;
            long long restartAt = -1;
            host.run (12.0 * 60.0 / 124.0, block, 0.0, [&] (long long sample, ArpHost::Song& s) {
                const auto beat = (double) sample * bps;
                if (beat >= 4.0 && beat < 8.0)
                    s.playing = false;
                else if (beat >= 8.0 && ! s.playing)
                {
                    s.playing = true;
                    s.ppq = 0.0;
                    restartAt = sample;
                }
            });
            INFO ("Block " << block);
            REQUIRE (restartAt > 0);
            const auto stepSamples = 0.25 / bps;
            CHECK (host.onsWhileStopped > 10); // keeps playing on its own clock while stopped

            // Up to the restart, including the stop, every note comes exactly one step after the last
            double worstGap = 0.0;
            size_t i = 1;
            for (; i < host.ons.size() && host.ons[i].sample < restartAt; ++i)
                worstGap = std::max (worstGap, std::abs ((double) (host.ons[i].sample - host.ons[i - 1].sample) - stepSamples));
            CHECK (worstGap <= 1.5);

            // Play from the top: beat 1 gets a note, unless one started under 30 ms before
            // (then that one counts, rather than a double note); after that the song's grid
            REQUIRE (i < host.ons.size());
            const auto sinceLast = (double) (restartAt - host.ons[i - 1].sample) / rate;
            if (sinceLast < 0.03)
                CHECK (host.ons[i].sample == restartAt + (long long) std::ceil (stepSamples - 1.0e-6));
            else
                CHECK (host.ons[i].sample == restartAt);
            for (; i < host.ons.size(); ++i)
                CHECK (host.gridError (host.ons[i], 0.25) <= 1.0);

            // And never two notes almost on top of each other
            for (size_t k = 1; k < host.ons.size(); ++k)
                CHECK ((double) (host.ons[k].sample - host.ons[k - 1].sample) / rate >= 0.03);
        }
    }

    SECTION ("Silly tempos don't break it")
    {
        for (auto bpm : { 0.0, 5.0, 20.0, 300.0, 999.0 })
            for (auto playing : { true, false })
            {
                ArpHost host (rate);
                host.songState.bpm = bpm;
                host.songState.playing = playing;
                host.run (3.0, 512, 0.0);
                INFO (bpm << " BPM, playing " << playing);
                CHECK (host.ons.size() >= 1);
            }
    }
}

TEST_CASE ("Synced LFO lands on the beat at every tempo and sample rate", "[tempo]")
{
    // Square LFO on the volume: the sound switches on at the start of every beat (1/4)
    Worst worst;
    int edges = 0;
    for (auto rate : { 44100.0, 48000.0, 96000.0 })
        for (auto bpm : { 60.0, 87.5, 124.0, 140.0, 174.0, 200.0 })
            for (auto block : { 64, 441, 1024 })
            {
                PluginProcessor plugin;
                for (auto [id, v] : std::vector<std::pair<const char*, float>> {
                         { Params::ID::lfoSync, 1.0f }, { Params::ID::lfoShape, 4.0f }, { Params::ID::lfoDivision, 5.0f },
                         { Params::ID::lfoAmp, 1.0f }, { Params::ID::cutoff, 18000.0f }, { Params::ID::filterEnv, 0.0f },
                         { Params::ID::vintage, 0.0f }, { Params::ID::aAttack, 0.001f } })
                    render::setParam (plugin, id, v);

                render::SongPlayHead song;
                song.bpm = bpm;
                song.ppq = 0.0;
                plugin.setPlayHead (&song);
                plugin.setPlayConfigDetails (0, 2, rate, block);
                plugin.prepareToPlay (rate, block);

                const auto total = (int) (6.0 * 60.0 / bpm * rate);
                std::vector<float> out ((size_t) total);
                juce::AudioBuffer<float> buffer (2, block);
                for (int start = 0; start < total; start += block)
                {
                    const auto length = std::min (block, total - start);
                    buffer.setSize (2, length, false, false, true);
                    buffer.clear();
                    juce::MidiBuffer midi;
                    if (start == 0)
                        midi.addEvent (juce::MidiMessage::noteOn (1, 96, 0.9f), 0);
                    song.ppq = (double) start / rate * bpm / 60.0;
                    plugin.processBlock (buffer, midi);
                    for (int i = 0; i < length; ++i)
                        out[(size_t) (start + i)] = std::abs (buffer.getSample (0, i));
                }

                // A loudness curve (peak over one cycle of the note), then find where it switches on
                const auto window = (int) std::ceil (rate / 2093.0) + 1;
                std::vector<float> env ((size_t) total, 0.0f);
                for (int i = window; i < total; ++i)
                {
                    float m = 0.0f;
                    for (int k = 0; k < window; ++k)
                        m = std::max (m, out[(size_t) (i - k)]);
                    env[(size_t) i] = m;
                }
                const auto top = *std::max_element (env.begin(), env.end());
                const auto beatSamples = 60.0 / bpm * rate;
                // The host shifts the output back by the latency Dinyth reports (the limiter's look-ahead)
                const auto latency = plugin.getLatencySamples();
                const auto where = juce::String (rate) + " Hz, " + juce::String (bpm) + " BPM, block " + juce::String (block);
                int found = 0;
                for (int b = 1; b < 6; ++b)
                {
                    const auto expected = b * beatSamples + latency;
                    // The first time it rises past half way near this beat
                    for (auto i = (int) (expected - beatSamples * 0.25); i < (int) (expected + beatSamples * 0.25); ++i)
                        if (env[(size_t) i - 1] < top * 0.5f && env[(size_t) i] >= top * 0.5f)
                        {
                            // The peak-hold window adds up to one note cycle of lateness; take half of it off
                            const auto errorMs = std::abs ((double) i - window * 0.5 - expected) / rate * 1000.0;
                            if (juce::SystemStats::getEnvironmentVariable ("DINYTH_VERBOSE", {}).isNotEmpty() && errorMs > 0.5)
                                std::printf ("    LFO beat %d: %.2f ms (%s)\n", b, ((double) i - window * 0.5 - expected) / rate * 1000.0, where.toRawUTF8());
                            worst.update (errorMs, where);
                            ++found;
                            ++edges;
                            break;
                        }
                }
                INFO (where);
                CHECK (found == 5);
            }
    std::printf ("[tempo] synced LFO: %d beats checked, worst %.2f ms from the beat\n", edges, worst.value);
    INFO (worst.where);
    // Always a little late, never early: the 300 Hz smoothing that stops the LFO clicking softens
    // its edge, and the oversampling filters add a few samples
    CHECK (worst.value < 1.0);
}

TEST_CASE ("Delay echoes land on the note value at every tempo", "[tempo]")
{
    Worst worst;
    int checks = 0;
    for (auto rate : { 44100.0, 48000.0, 96000.0 })
        for (auto bpm : { 15.0, 20.0, 30.0, 60.0, 87.5, 124.0, 140.0, 174.0, 200.0 })
            for (int division = 0; division < 8; ++division)
            {
                dsp::FxChain fx;
                fx.prepare (rate, 512);
                EngineParams p;
                p.delayOn = true;
                p.delayMix = 1.0f;
                p.delayFeedback = 0.0f;
                p.delayTone = 1.0f;
                p.delayPingPong = false;
                p.delayTime = division;
                TempoInfo tempo;
                tempo.bpm = bpm;
                tempo.isPlaying = true;

                const auto delaySamples = Params::delayTimeBeats (division) * 60.0 / bpm * rate;
                const auto total = (int) (delaySamples + rate * 0.25);
                std::vector<float> l ((size_t) total, 0.0f), r ((size_t) total, 0.0f);
                l[100] = r[100] = 0.5f;
                for (int start = 0; start < total; start += 512)
                    fx.process (l.data() + start, r.data() + start, std::min (512, total - start), p, tempo);

                // The echo is the biggest thing after the original click (both come out later by the
                // limiter's look-ahead, which the host makes up for)
                const auto clickAt = 100 + fx.latencySamples();
                int peakAt = 0;
                float peak = 0.0f;
                for (int i = clickAt + 100; i < total; ++i)
                    if (std::abs (l[(size_t) i]) > peak)
                    {
                        peak = std::abs (l[(size_t) i]);
                        peakAt = i;
                    }
                const auto error = std::abs ((double) (peakAt - clickAt) - delaySamples);
                worst.update (error, juce::String (rate) + " Hz, " + juce::String (bpm) + " BPM, " + Params::delayTimeChoices[division]);
                ++checks;
            }
    std::printf ("[tempo] delay: %d echoes checked, worst %.2f samples off\n", checks, worst.value);
    INFO (worst.where);
    CHECK (worst.value <= 2.0);
}

TEST_CASE ("Pump ducks on the beat at every tempo", "[tempo]")
{
    Worst worst;
    int checks = 0;
    for (auto rate : { 44100.0, 48000.0, 96000.0 })
        for (auto bpm : { 60.0, 87.5, 124.0, 140.0, 174.0, 200.0 })
            for (int pumpRate = 0; pumpRate < 3; ++pumpRate)
            {
                // The pump on its own (the full rack would block a steady test signal)
                dsp::Pump pump;
                pump.prepare ((float) rate);
                const auto cycleBeats = Params::pumpRateBeats (pumpRate);
                TempoInfo tempo;
                tempo.bpm = bpm;
                tempo.isPlaying = true;
                const auto cycleSamples = cycleBeats * 60.0 / bpm * rate;
                const auto total = (int) (cycleSamples * 6.0);
                std::vector<float> l ((size_t) total, 0.5f), r ((size_t) total, 0.5f);
                for (int start = 0; start < total; start += 441)
                {
                    tempo.ppqAtBlockStart = (double) start / rate * bpm / 60.0;
                    pump.process (l.data() + start, r.data() + start, std::min (441, total - start), 1.0f, cycleBeats, tempo, true);
                }
                // The duck starts on each beat: find where the level first starts to drop
                for (int c = 2; c < 6; ++c)
                {
                    const auto expected = c * cycleSamples;
                    for (auto i = (int) (expected - cycleSamples * 0.2); i < (int) (expected + cycleSamples * 0.2); ++i)
                        if (l[(size_t) i - 1] > 0.4985f && l[(size_t) i] <= 0.4985f)
                        {
                            worst.update (std::abs (i - expected) / rate * 1000.0,
                                          juce::String (rate) + " Hz, " + juce::String (bpm) + " BPM, " + Params::pumpRateChoices[pumpRate]);
                            ++checks;
                            break;
                        }
                }
            }
    std::printf ("[tempo] pump: %d ducks checked, worst %.2f ms from the beat\n", checks, worst.value);
    INFO (worst.where);
    CHECK (checks == 3 * 6 * 3 * 4);
    CHECK (worst.value < 0.6);
}

TEST_CASE ("The whole synth stays in time with the arp at different tempos", "[tempo]")
{
    // End to end: the arp playing a short pluck, heard in the audio
    Worst worst;
    int onsets = 0;
    for (auto bpm : { 87.5, 124.0, 174.0 })
        for (auto rate : { 44100.0, 48000.0 })
        {
            PluginProcessor plugin;
            for (auto [id, v] : std::vector<std::pair<const char*, float>> {
                     { Params::ID::arpOn, 1.0f }, { Params::ID::arpGate, 0.3f }, { Params::ID::aAttack, 0.001f },
                     { Params::ID::aDecay, 0.05f }, { Params::ID::aSustain, 0.0f }, { Params::ID::aRelease, 0.01f },
                     { Params::ID::cutoff, 18000.0f }, { Params::ID::vintage, 0.0f },
                     // A square: it's full size wherever a note's wave starts (Poly notes start anywhere)
                     { Params::ID::sawLevel, 0.0f }, { Params::ID::pulseLevel, 1.0f }, { Params::ID::pulseWidth, 0.0f } })
                render::setParam (plugin, id, v);
            render::SongPlayHead song;
            song.bpm = bpm;
            plugin.setPlayHead (&song);
            plugin.setPlayConfigDetails (0, 2, rate, 512);
            plugin.prepareToPlay (rate, 512);

            const auto total = (int) (8.0 * 60.0 / bpm * rate);
            std::vector<float> out ((size_t) total);
            juce::AudioBuffer<float> buffer (2, 512);
            for (int start = 0; start < total; start += 512)
            {
                const auto length = std::min (512, total - start);
                buffer.setSize (2, length, false, false, true);
                buffer.clear();
                juce::MidiBuffer midi;
                if (start == 0)
                    for (auto n : { 60, 64, 67 })
                        midi.addEvent (juce::MidiMessage::noteOn (1, n, 0.9f), 10);
                song.ppq = (double) start / rate * bpm / 60.0;
                plugin.processBlock (buffer, midi);
                for (int i = 0; i < length; ++i)
                    out[(size_t) (start + i)] = std::abs (buffer.getSample (0, i));
            }

            const auto stepSamples = 0.25 * 60.0 / bpm * rate;
            for (int s = 0; s < 30; ++s)
            {
                // The chord came 10 samples after beat 1, close enough to play straight away
                const auto expected = (s == 0 ? 10.0 : s * stepSamples) + plugin.getLatencySamples();
                for (auto i = std::max (0, (int) (expected - stepSamples * 0.3)); i < (int) (expected + stepSamples * 0.3); ++i)
                    if (out[(size_t) i] > 0.02f)
                    {
                        worst.update (std::abs (i - expected) / rate * 1000.0, juce::String (bpm) + " BPM, " + juce::String (rate) + " Hz");
                        ++onsets;
                        break;
                    }
            }
        }
    std::printf ("[tempo] end to end: %d arp notes heard, worst %.2f ms from the grid\n", onsets, worst.value);
    INFO (worst.where);
    CHECK (onsets == 3 * 2 * 30);
    CHECK (worst.value < 0.3);
}

TEST_CASE ("A chord on the beat starts on the beat, even if the host rounds it a sample late", "[tempo]")
{
    // 124 BPM, 1/16: a step is 121 ms. Press at a grid line moved by each offset.
    const double rate = 48000.0, bpm = 124.0;
    const auto stepSamples = 0.25 * 60.0 / bpm * rate;
    struct Case
    {
        double offsetSamples;
        double expectedFromGrid; // where the first note should be, in samples from the grid line
    };
    const Case cases[] = {
        { -1.0, 0.0 },                       // a sample early: on the grid line
        { 0.0, 0.0 }, { 1.0, 1.0 }, { 5.0, 5.0 }, // on it or just after: straight away
        { 0.02 * rate, 0.02 * rate },        // 20 ms late (a human): straight away
        { 0.04 * rate, stepSamples },        // 40 ms late: wait for the next step
    };
    for (auto& c : cases)
    {
        ArpHost host (rate);
        host.songState.bpm = bpm;
        const auto gridSample = 8.0 * stepSamples; // beat 2
        const auto press = (long long) std::llround (gridSample + c.offsetSamples);
        host.run (2.0, 512, ((double) press + 0.25) / rate);
        INFO ("Offset " << c.offsetSamples << " samples");
        REQUIRE (! host.ons.empty());
        CHECK (std::abs ((double) host.ons[0].sample - (gridSample + c.expectedFromGrid)) <= 1.0);
        for (size_t i = 1; i < host.ons.size(); ++i)
            CHECK (host.gridError (host.ons[i], 0.25) <= 1.0);
    }
}

TEST_CASE ("The whole synth carries on cleanly through loops", "[tempo]")
{
    // Arp, synced LFO on the volume and the pump, all at once, with Waveform looping
    for (auto loopBeats : { 16.0, 6.5 }) // a 4-bar loop, and an odd one that cuts every rhythm short
    {
        PluginProcessor plugin;
        for (auto [id, v] : std::vector<std::pair<const char*, float>> {
                 { Params::ID::arpOn, 1.0f }, { Params::ID::lfoSync, 1.0f }, { Params::ID::lfoShape, 1.0f },
                 { Params::ID::lfoDivision, 5.0f }, { Params::ID::lfoAmp, 0.6f }, { Params::ID::pumpOn, 1.0f },
                 { Params::ID::cutoff, 1200.0f }, { Params::ID::vintage, 0.0f } })
            render::setParam (plugin, id, v);
        const double rate = 48000.0, bpm = 124.0;
        render::SongPlayHead song;
        song.bpm = bpm;
        plugin.setPlayHead (&song);
        plugin.setPlayConfigDetails (0, 2, rate, 512);
        plugin.prepareToPlay (rate, 512);

        const auto loopSamples = loopBeats * 60.0 / bpm * rate;
        const auto total = (int) (loopSamples * 3.0);
        std::vector<float> out ((size_t) total);
        std::vector<int> notesPerPass (3, 0);
        juce::AudioBuffer<float> buffer (2, 512);
        double ppq = 0.0;
        int last = -1;
        for (int start = 0; start < total; start += 512)
        {
            const auto length = std::min (512, total - start);
            buffer.setSize (2, length, false, false, true);
            buffer.clear();
            juce::MidiBuffer midi;
            if (start == 0)
                for (auto n : { 48, 55, 60 })
                    midi.addEvent (juce::MidiMessage::noteOn (1, n, 0.9f), 0);
            if (ppq >= loopBeats)
                ppq -= loopBeats; // Waveform jumps back to the loop start
            song.ppq = ppq;
            plugin.processBlock (buffer, midi);
            ppq += length * bpm / 60.0 / rate;
            for (int i = 0; i < length; ++i)
                out[(size_t) (start + i)] = buffer.getSample (0, i);
            const auto n = plugin.getArpNote();
            if (n >= 0 && n != last)
                ++notesPerPass[(size_t) std::min (2, (int) (start / loopSamples))];
            last = n;
        }
        INFO ("Loop of " << loopBeats << " beats");
        // The arp plays just as much on the second and third time round
        CHECK (notesPerPass[1] >= notesPerPass[0] - 2);
        CHECK (notesPerPass[2] >= notesPerPass[0] - 2);

        // No click where it loops: the steepest step there is no worse than anywhere else
        auto steepest = [&] (double from, double to) {
            float most = 0.0f;
            for (auto i = std::max (1, (int) from); i < std::min (total, (int) to); ++i)
                most = std::max (most, std::abs (out[(size_t) i] - out[(size_t) i - 1]));
            return most;
        };
        const auto everywhere = steepest (0.3 * loopSamples, 0.9 * loopSamples);
        for (int pass = 1; pass < 3; ++pass)
        {
            const auto at = pass * loopSamples;
            CHECK (steepest (at - 0.01 * rate, at + 0.05 * rate) <= everywhere * 1.5f);
        }
    }
}

TEST_CASE ("The pump stays sane before bar 1 (a count-in)", "[tempo]")
{
    // Waveform can play from before the song's start, where the song position is negative
    PluginProcessor plugin;
    render::setParam (plugin, Params::ID::pumpOn, 1.0f);
    render::setParam (plugin, Params::ID::pumpAmount, 1.0f);
    render::SongPlayHead song;
    plugin.takeLimiterReductionDb();
    plugin.setPlayHead (&song);
    plugin.setPlayConfigDetails (0, 2, 48000.0, 512);
    plugin.prepareToPlay (48000.0, 512);
    juce::AudioBuffer<float> buffer (2, 512);
    float most = 0.0f;
    for (int b = 0; b < 400; ++b)
    {
        buffer.clear();
        juce::MidiBuffer midi;
        if (b == 0)
            midi.addEvent (juce::MidiMessage::noteOn (1, 60, 0.8f), 0);
        song.ppq = -8.0 + b * 512.0 / 48000.0 * song.bpm / 60.0; // two bars of count-in
        plugin.processBlock (buffer, midi);
        most = std::max (most, buffer.getMagnitude (0, 0, 512));
    }
    // The pump only ever turns the sound down
    CHECK (plugin.takeLimiterReductionDb() < 0.1f);
    CHECK (most < 0.5f);
}

TEST_CASE ("With the song stopped, the pump, synced LFO and arp follow your first key", "[tempo]")
{
    // Jamming with Waveform stopped there's no song to follow, so Dinyth's own clock starts on
    // the key you press: the pump ducks and a synced LFO cycles in time with that key (and with
    // the arp, which starts on it). The key comes at an odd time, well away from any old grid.
    const double rate = 48000.0, bpm = 120.0, beat = 60.0 / bpm;
    const double keyAt = 1.2345;

    // Renders a high square note (its loudness doesn't depend on where its wave is), and
    // returns its loudness curve: peak over one cycle of the note
    auto render = [&] (const std::vector<std::pair<const char*, float>>& settings, const std::vector<render::Note>& notes,
                       double seconds) {
        PluginProcessor plugin;
        for (auto [id, v] : std::vector<std::pair<const char*, float>> {
                 { Params::ID::sawLevel, 0.0f }, { Params::ID::pulseLevel, 1.0f }, { Params::ID::pulseWidth, 0.0f },
                 { Params::ID::cutoff, 18000.0f }, { Params::ID::filterEnv, 0.0f }, { Params::ID::vintage, 0.0f },
                 { Params::ID::aAttack, 0.001f }, { Params::ID::aSustain, 1.0f } })
            render::setParam (plugin, id, v);
        for (auto [id, v] : settings)
            render::setParam (plugin, id, v);
        render::SongPlayHead song;
        song.bpm = bpm;
        song.playing = false;
        auto r = render::play (plugin, notes, seconds, {}, &song);
        const auto latency = plugin.getLatencySamples();
        const auto window = (int) std::ceil (rate / 1046.5) + 1; // one cycle of C6
        std::vector<float> env ((size_t) r.audio.getNumSamples(), 0.0f);
        for (int i = window; i < r.audio.getNumSamples(); ++i)
        {
            float m = 0.0f;
            for (int k = 0; k < window; ++k)
                m = std::max (m, std::abs (r.audio.getSample (0, i - k)));
            env[(size_t) i] = m;
        }
        return std::make_pair (env, (double) latency + window * 0.5);
    };

    // Where the loudness first falls through half way after each beat (from the key)
    auto fallsAfterKey = [&] (const std::vector<float>& env, double lateness, int beats) {
        const auto top = *std::max_element (env.begin(), env.end());
        std::vector<double> offsets;
        for (int b = 1; b <= beats; ++b)
        {
            const auto expected = keyAt + b * beat;
            for (auto i = (int) ((expected - 0.3 * beat) * rate); i < (int) ((expected + 0.3 * beat) * rate); ++i)
                if (env[(size_t) i - 1] >= 0.5f * top && env[(size_t) i] < 0.5f * top)
                {
                    offsets.push_back ((i - lateness) / rate - expected);
                    break;
                }
        }
        return offsets;
    };

    SECTION ("The pump, from silence")
    {
        auto [env, lateness] = render ({ { Params::ID::pumpOn, 1.0f }, { Params::ID::pumpAmount, 1.0f }, { Params::ID::pumpRate, 1.0f } },
                                       { { keyAt, 3.0, 84 } }, 4.5);
        const auto offsets = fallsAfterKey (env, lateness, 4);
        REQUIRE (offsets.size() == 4);
        // The duck's dip takes 1.5% of a beat to reach the bottom: half way is at about 0.75%
        for (auto o : offsets)
        {
            INFO ("duck falls " << o * 1000.0 << " ms after the beat");
            CHECK (o > -0.001);
            CHECK (o < 0.015 * beat + 0.001);
        }
    }

    SECTION ("The pump, when the arp starts while an old note still rings")
    {
        auto [env, lateness] = render ({ { Params::ID::pumpOn, 1.0f }, { Params::ID::pumpAmount, 1.0f }, { Params::ID::pumpRate, 1.0f },
                                         { Params::ID::arpOn, 1.0f }, { Params::ID::arpRate, 3.0f }, { Params::ID::arpGate, 1.0f },
                                         { Params::ID::aRelease, 3.0f } },
                                       { { 0.3, 0.2, 72 }, { keyAt, 3.0, 84 } }, 4.5);
        const auto offsets = fallsAfterKey (env, lateness, 4);
        REQUIRE (offsets.size() == 4);
        for (auto o : offsets)
        {
            INFO ("duck falls " << o * 1000.0 << " ms after the beat");
            CHECK (o > -0.001);
            CHECK (o < 0.015 * beat + 0.001);
        }
    }

    SECTION ("A synced LFO")
    {
        // Square LFO on the volume, 1/4: it switches the sound off half way through each beat
        // and back on at the start of the next one
        auto [env, lateness] = render ({ { Params::ID::lfoSync, 1.0f }, { Params::ID::lfoShape, 4.0f }, { Params::ID::lfoDivision, 5.0f },
                                         { Params::ID::lfoAmp, 1.0f } },
                                       { { keyAt, 3.0, 84 } }, 4.5);
        const auto top = *std::max_element (env.begin(), env.end());
        int found = 0;
        for (int b = 1; b <= 4; ++b)
        {
            const auto expected = keyAt + b * beat;
            for (auto i = (int) ((expected - 0.25 * beat) * rate); i < (int) ((expected + 0.25 * beat) * rate); ++i)
                if (env[(size_t) i - 1] < 0.5f * top && env[(size_t) i] >= 0.5f * top)
                {
                    const auto o = (i - lateness) / rate - expected;
                    INFO ("LFO switches on " << o * 1000.0 << " ms after the beat");
                    CHECK (std::abs (o) < 0.001);
                    ++found;
                    break;
                }
        }
        CHECK (found == 4);
    }
}

TEST_CASE ("The arp and pump start from the bar line in every time signature", "[tempo]")
{
    // 7/8 at 1/4, 5/8 at 1/4, 3/4 with a half-note pump...: the steps don't fit the bar, so the
    // grid starts again at each bar line. Then a song whose time signature changes half way.
    struct Signature { double beats; const char* name; };
    int checked = 0;
    for (auto sig : { Signature { 4.0, "4/4" }, { 3.0, "3/4" }, { 3.5, "7/8" }, { 2.5, "5/8" }, { 5.0, "5/4" }, { 1.75, "7/16" } })
        for (auto block : { 64, 441, 2048 })
            for (int rate = 0; rate < 6; ++rate)
                for (auto change : { false, true })
                {
                    INFO (sig.name << ", block " << block << ", rate " << Params::arpRateChoices[rate] << (change ? ", after a 4/4 bar and a 5/8 bar" : ""));
                    // The bar lines
                    std::vector<double> bars { 0.0 };
                    if (change)
                        bars = { 0.0, 4.0, 6.5 };
                    while (bars.back() < 24.0)
                        bars.push_back (bars.back() + sig.beats);
                    auto barAt = [&] (double beat) {
                        size_t b = 0;
                        while (b + 1 < bars.size() && bars[b + 1] <= beat + 1.0e-9)
                            ++b;
                        return b;
                    };
                    const auto stepBeats = Params::arpRateBeats (rate);
                    const auto perSample = 124.0 / 60.0 / 48000.0;
                    dsp::Arpeggiator arp;
                    arp.prepare (48000.0);
                    dsp::Pump pump;
                    pump.prepare (48000.0f);
                    EngineParams p;
                    p.arpOn = true;
                    p.arpGate = 0.5f;
                    p.arpRate = rate;
                    std::vector<double> ons;
                    std::vector<float> l, r, level;
                    for (long long start = 0; (double) start * perSample < 20.0; start += block)
                    {
                        TempoInfo t;
                        t.bpm = 124.0;
                        t.isPlaying = true;
                        t.ppqAtBlockStart = (double) start * perSample;
                        const auto b = barAt (t.ppqAtBlockStart);
                        t.barStartPpq = bars[b];
                        t.beatsPerBar = bars[b + 1] - bars[b];
                        juce::MidiBuffer midi;
                        if (start == 0)
                            for (auto n : { 48, 52, 55 })
                                midi.addEvent (juce::MidiMessage::noteOn (1, n, 0.8f), 0);
                        for (const auto m : arp.process (midi, block, p, t))
                            if (m.getMessage().isNoteOn())
                                ons.push_back (t.ppqAtBlockStart + m.samplePosition * perSample);
                        l.assign ((size_t) block, 1.0f);
                        r = l;
                        pump.process (l.data(), r.data(), block, 1.0f, Params::pumpRateBeats (rate % 3), t, true);
                        level.insert (level.end(), l.begin(), l.end());
                    }
                    // Exactly the notes that fit, bar by bar, each on time (a bar of a new length
                    // inside a block is only known from the next block: allow for it there)
                    std::vector<double> expected;
                    for (size_t b = 0; b + 1 < bars.size(); ++b)
                        for (int i = 0; bars[b] + i * stepBeats < bars[b + 1] - 1.0e-6; ++i)
                            if (bars[b] + i * stepBeats < 19.5)
                                expected.push_back (bars[b] + i * stepBeats);
                    REQUIRE (ons.size() >= expected.size());
                    double worst = 0.0;
                    for (size_t i = 0; i < expected.size(); ++i)
                        worst = std::max (worst, std::abs (ons[i] - expected[i]) / perSample);
                    CHECK (worst <= 1.0);
                    // Every bar starts with a pump: down hard within 25 ms of the bar line, and no jumps
                    for (size_t b = 1; b + 1 < bars.size() && bars[b] < 19.0; ++b)
                    {
                        const auto at = level.begin() + (long) (bars[b] / perSample);
                        CHECK (*std::min_element (at, at + 1200) < 0.45f);
                    }
                    float jump = 0.0f;
                    for (size_t i = 1; i < level.size(); ++i)
                        jump = std::max (jump, std::abs (level[i] - level[i - 1]));
                    CHECK (jump < 0.03f);
                    ++checked;
                }
    std::printf ("[tempo] bar lines: %d combinations checked\n", checked);
}
