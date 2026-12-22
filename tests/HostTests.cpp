#include "helpers/render_helpers.h"
#include <catch2/catch_test_macros.hpp>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <new>
#include <dsp/Arpeggiator.h>
#include <map>
#include <thread>

// The odd things real hosts do, and real-time safety: the audio thread must never allocate.

//==============================================================================
// Every allocation in the test program goes through here, so we can count the ones made while
// the plugin is processing audio (on this thread only). Not in sanitizer builds: those bring
// their own malloc and new, and these hooks would fight them.
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
    #define DINYTH_COUNT_ALLOCATIONS 0
#elif defined(__has_feature)
    #if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
        #define DINYTH_COUNT_ALLOCATIONS 0
    #endif
#endif
#ifndef DINYTH_COUNT_ALLOCATIONS
    #define DINYTH_COUNT_ALLOCATIONS 1
#endif

namespace
{
    thread_local bool countingHere = false;
    std::atomic<long> allocationsWhileProcessing { 0 };

    [[maybe_unused]] void* allocate (std::size_t size)
    {
        if (countingHere)
            allocationsWhileProcessing.fetch_add (1, std::memory_order_relaxed);
        if (auto* p = std::malloc (size == 0 ? 1 : size))
            return p;
        throw std::bad_alloc();
    }
}

#if DINYTH_COUNT_ALLOCATIONS && defined(__GLIBC__)
// On Linux, also catch plain malloc/realloc/calloc: JUCE's own buffers (HeapBlock, behind
// AudioBuffer and MidiBuffer) use those, not operator new
extern "C" void* __libc_malloc (std::size_t);
extern "C" void* __libc_realloc (void*, std::size_t);
extern "C" void* __libc_calloc (std::size_t, std::size_t);
extern "C" void* malloc (std::size_t size)
{
    if (countingHere)
        allocationsWhileProcessing.fetch_add (1, std::memory_order_relaxed);
    return __libc_malloc (size);
}
extern "C" void* realloc (void* p, std::size_t size)
{
    if (countingHere)
        allocationsWhileProcessing.fetch_add (1, std::memory_order_relaxed);
    return __libc_realloc (p, size);
}
extern "C" void* calloc (std::size_t n, std::size_t size)
{
    if (countingHere)
        allocationsWhileProcessing.fetch_add (1, std::memory_order_relaxed);
    return __libc_calloc (n, size);
}
#endif

#if DINYTH_COUNT_ALLOCATIONS
void* operator new (std::size_t size) { return allocate (size); }
void* operator new[] (std::size_t size) { return allocate (size); }
void operator delete (void* p) noexcept { std::free (p); }
void operator delete[] (void* p) noexcept { std::free (p); }
void operator delete (void* p, std::size_t) noexcept { std::free (p); }
void operator delete[] (void* p, std::size_t) noexcept { std::free (p); }
#endif

namespace
{
    // One block, counting any allocation the plugin makes while it runs
    void processCounting (PluginProcessor& plugin, juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
    {
        countingHere = true;
        plugin.processBlock (buffer, midi);
        countingHere = false;
    }

    float level (const juce::AudioBuffer<float>& b)
    {
        return b.getNumSamples() > 0 ? b.getRMSLevel (0, 0, b.getNumSamples()) : 0.0f;
    }

    struct NoPositionPlayHead : juce::AudioPlayHead
    {
        juce::Optional<PositionInfo> getPosition() const override
        {
            PositionInfo info; // "playing", with a tempo but no song position
            info.setIsPlaying (true);
            info.setBpm (124.0);
            return info;
        }
    };
}

TEST_CASE ("The audio thread never allocates memory", "[host][realtime]")
{
    if (! DINYTH_COUNT_ALLOCATIONS)
        SKIP ("Allocation counting is off in sanitizer builds (the normal build checks it)");
    // Every factory preset, the arp with the song playing, knobs and presets changing between
    // blocks, odd block sizes, panic messages: none of it may allocate while processing
    long total = 0;
    juce::String where;
    juce::Random random (7);
    for (int i = 0; i < (int) factoryPresets().size(); ++i)
    {
        PluginProcessor plugin;
        plugin.presets.loadFactory (i);
        render::SongPlayHead song;
        plugin.setPlayHead (&song);
        plugin.setPlayConfigDetails (0, 2, 48000.0, 512);
        plugin.prepareToPlay (48000.0, 512);
        juce::AudioBuffer<float> buffer (2, 512);
        juce::MidiBuffer midi; // a small host buffer, as a host might hand over

        const auto before = allocationsWhileProcessing.load();
        for (int block = 0; block < 400; ++block)
        {
            const auto length = block % 7 == 0 ? 1 + random.nextInt (512) : 512;
            buffer.setSize (2, length, false, false, true);
            buffer.clear();
            midi.clear();
            if (block % 40 == 1)
                for (auto n : { 48, 52, 55, 59 })
                    midi.addEvent (juce::MidiMessage::noteOn (1, n, 0.8f), 0);
            if (block % 40 == 30)
                for (auto n : { 48, 52, 55, 59 })
                    midi.addEvent (juce::MidiMessage::noteOff (1, n), length - 1);
            if (block == 200)
                midi.addEvent (juce::MidiMessage::allNotesOff (1), 0);
            if (block == 250)
                midi.addEvent (juce::MidiMessage::pitchWheel (1, 12000), 0);
            if (block % 30 == 7) // a long SysEx message (a host or controller can send them any time)
            {
                const juce::uint8 sysex[30] = { 0xf0, 0x41, 0x10, 0x42, 0x12, 0x40, 0x00, 0x7f, 0x00, 0x41, 0x01, 0x02, 0x03, 0x04, 0x05,
                                                0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f, 0x10, 0x11, 0x12, 0x13, 0xf7 };
                midi.addEvent (sysex, 30, 3);
            }
            if (block % 50 == 25) // a knob moves (on the "message thread", between blocks)
                render::setParam (plugin, Params::ID::cutoff, 300.0f + 50.0f * (float) (block % 100));
            if (block == 300)
                plugin.presets.loadFactory ((i + 1) % (int) factoryPresets().size());
            song.playing = block < 330;
            song.ppq = block * 512.0 / 48000.0 * song.bpm / 60.0;

            if (block == 340 || block == 341) // the host bypasses Dinyth for a moment
            {
                countingHere = true;
                plugin.processBlockBypassed (buffer, midi);
                countingHere = false;
                continue;
            }
            processCounting (plugin, buffer, midi); // from the very first block (and back from the bypass)
        }
        const auto made = allocationsWhileProcessing.load() - before;
        if (made > 0 && where.isEmpty())
            where = factoryPresets()[(size_t) i].name;
        total += made;
    }
    // The arp's biggest pattern: every key down, 3 octaves, Up-Down
    {
        PluginProcessor plugin;
        render::setParam (plugin, Params::ID::arpOn, 1.0f);
        render::setParam (plugin, Params::ID::arpOctaves, 2.0f);
        render::setParam (plugin, Params::ID::arpMode, 2.0f);
        plugin.setPlayConfigDetails (0, 2, 48000.0, 512);
        plugin.prepareToPlay (48000.0, 512);
        juce::AudioBuffer<float> buffer (2, 512);
        juce::MidiBuffer midi;
        for (int n = 0; n < 128; ++n)
            midi.addEvent (juce::MidiMessage::noteOn (1, n, 0.5f), 0);
        const auto before = allocationsWhileProcessing.load();
        for (int block = 0; block < 50; ++block)
        {
            processCounting (plugin, buffer, midi);
            midi.clear();
        }
        const auto made = allocationsWhileProcessing.load() - before;
        if (made > 0 && where.isEmpty())
            where = "every key held, arp 3 octaves Up-Down";
        total += made;
    }
    std::printf ("[host] allocations on the audio thread: %ld%s%s\n", total, where.isEmpty() ? "" : ", first in ", where.toRawUTF8());
    CHECK (total == 0);
}

TEST_CASE ("Odd host behaviour doesn't break it", "[host]")
{
    SECTION ("Blocks bigger than the host promised")
    {
        PluginProcessor plugin;
        plugin.setPlayConfigDetails (0, 2, 48000.0, 256);
        plugin.prepareToPlay (48000.0, 256);
        juce::AudioBuffer<float> buffer (2, 4096);
        juce::MidiBuffer midi;
        midi.addEvent (juce::MidiMessage::noteOn (1, 60, 0.8f), 100);
        const auto before = allocationsWhileProcessing.load();
        for (int b = 0; b < 4; ++b)
        {
            buffer.clear();
            processCounting (plugin, buffer, midi);
            midi.clear();
        }
        const auto made = allocationsWhileProcessing.load() - before;
        CHECK (level (buffer) > 0.01f);
        CHECK (made == 0);
    }

    SECTION ("Huge blocks: no allocation, and the same sound as small ones")
    {
        // 30000 samples in one go is far more than the plugin keeps room for. It must split the
        // work up: with the song playing, so the arp, pump and synced LFO show any slip in time.
        long made = 0;
        auto take = [&] (int size) {
            PluginProcessor plugin;
            for (auto& [id, v] : std::initializer_list<std::pair<const char*, float>> {
                     { Params::ID::arpOn, 1.0f }, { Params::ID::pumpOn, 1.0f }, { Params::ID::lfoSync, 1.0f }, { Params::ID::lfoFilter, 0.6f }, { Params::ID::lfoDivision, 1.0f } })
                render::setParam (plugin, id, v);
            render::SongPlayHead song;
            plugin.setPlayHead (&song);
            plugin.setPlayConfigDetails (0, 2, 48000.0, 256);
            plugin.prepareToPlay (48000.0, 256);
            juce::AudioBuffer<float> all (2, 240000);
            all.clear();
            for (int start = 0; start < all.getNumSamples(); start += size)
            {
                const auto length = std::min (size, all.getNumSamples() - start);
                juce::AudioBuffer<float> part (all.getArrayOfWritePointers(), 2, start, length);
                juce::MidiBuffer midi;
                for (auto [note, on, off] : { std::tuple { 48, 100, 200000 }, { 55, 100, 170000 }, { 60, 25000, 230000 } })
                {
                    if (on >= start && on < start + length)
                        midi.addEvent (juce::MidiMessage::noteOn (1, note, 0.8f), on - start);
                    if (off >= start && off < start + length)
                        midi.addEvent (juce::MidiMessage::noteOff (1, note), off - start);
                }
                song.ppq = 3.0 + start / 48000.0 * song.bpm / 60.0;
                const auto before = allocationsWhileProcessing.load();
                processCounting (plugin, part, midi);
                made += allocationsWhileProcessing.load() - before;
            }
            return all;
        };
        const auto small = take (500), huge = take (30000);
        CHECK (made == 0);
        double difference = 0.0, sound = 0.0;
        for (int i = 0; i < small.getNumSamples(); ++i)
        {
            const auto a = (double) small.getSample (0, i), b = (double) huge.getSample (0, i);
            difference += (a - b) * (a - b);
            sound += a * a;
        }
        REQUIRE (sound > 1.0);
        CHECK (difference < sound * 1.0e-4); // -40 dB
    }

    SECTION ("A flood of MIDI: no allocation, and nothing left hanging")
    {
        for (auto arpOn : { 0.0f, 1.0f })
        {
            PluginProcessor plugin;
            render::setParam (plugin, Params::ID::arpOn, arpOn);
            plugin.setPlayConfigDetails (0, 2, 48000.0, 512);
            plugin.prepareToPlay (48000.0, 512);
            juce::AudioBuffer<float> buffer (2, 512), empty (2, 0);
            juce::MidiBuffer flood, none;
            for (int i = 0; i < 20000; ++i) // a stuck controller, or a loop in the MIDI cables
                flood.addEvent (i % 3 == 0 ? juce::MidiMessage::noteOn (1, i % 128, 0.7f)
                                : i % 3 == 1 ? juce::MidiMessage::controllerEvent (1, 1, i % 128)
                                             : juce::MidiMessage::noteOff (1, (i - 2) % 128),
                                i * 512 / 20000);
            auto offs = none;
            for (int n = 0; n < 128; ++n)
                for (int times = 0; times < 60; ++times)
                    offs.addEvent (juce::MidiMessage::noteOff (1, n), 10);
            const auto before = allocationsWhileProcessing.load();
            for (int b = 0; b < 4; ++b)
            {
                auto copy = flood;
                processCounting (plugin, buffer, copy);
                copy = flood;
                processCounting (plugin, empty, copy);
            }
            processCounting (plugin, buffer, offs); // more note-offs than there's room for: still all heard
            CHECK (allocationsWhileProcessing.load() == before);
            float last = 0.0f;
            for (int b = 0; b < 400; ++b)
            {
                plugin.processBlock (buffer, none);
                last = level (buffer);
            }
            CHECK (last < 1.0e-5f);
        }
    }

    SECTION ("Mono output")
    {
        PluginProcessor plugin;
        plugin.setPlayConfigDetails (0, 1, 48000.0, 512);
        plugin.prepareToPlay (48000.0, 512);
        juce::AudioBuffer<float> buffer (1, 512);
        juce::MidiBuffer midi;
        midi.addEvent (juce::MidiMessage::noteOn (1, 60, 0.8f), 0);
        float most = 0.0f;
        for (int b = 0; b < 20; ++b)
        {
            buffer.clear();
            plugin.processBlock (buffer, midi);
            midi.clear();
            most = std::max (most, level (buffer));
        }
        CHECK (most > 0.01f);
    }

    SECTION ("Notes in blocks with no samples still play and still stop")
    {
        PluginProcessor plugin;
        plugin.setPlayConfigDetails (0, 2, 48000.0, 512);
        plugin.prepareToPlay (48000.0, 512);
        juce::AudioBuffer<float> empty (2, 0), buffer (2, 512);
        juce::MidiBuffer midi;
        midi.addEvent (juce::MidiMessage::noteOn (1, 60, 0.8f), 0);
        plugin.processBlock (empty, midi);
        midi.clear();
        float heard = 0.0f;
        for (int b = 0; b < 20; ++b)
        {
            buffer.clear();
            plugin.processBlock (buffer, midi);
            heard = std::max (heard, level (buffer));
        }
        CHECK (heard > 0.01f);
        midi.addEvent (juce::MidiMessage::noteOff (1, 60), 0);
        plugin.processBlock (empty, midi);
        midi.clear();
        for (int b = 0; b < 200; ++b)
        {
            buffer.clear();
            plugin.processBlock (buffer, midi);
        }
        CHECK (plugin.getActiveVoices() == 0);
    }

    SECTION ("MIDI stamped past the end of the block (a host bug) isn't lost")
    {
        PluginProcessor plugin;
        plugin.setPlayConfigDetails (0, 2, 48000.0, 512);
        plugin.prepareToPlay (48000.0, 512);
        juce::AudioBuffer<float> buffer (2, 512);
        juce::MidiBuffer midi;
        midi.addEvent (juce::MidiMessage::noteOn (1, 60, 0.8f), 700);
        buffer.clear();
        plugin.processBlock (buffer, midi);
        midi.clear();
        CHECK (plugin.getActiveVoices() == 1);
        midi.addEvent (juce::MidiMessage::noteOff (1, 60), 9000);
        plugin.processBlock (buffer, midi);
        midi.clear();
        for (int b = 0; b < 200; ++b)
        {
            buffer.clear();
            plugin.processBlock (buffer, midi);
        }
        CHECK (plugin.getActiveVoices() == 0);
    }

    SECTION ("Preparing again in the middle of a note")
    {
        PluginProcessor plugin;
        plugin.setPlayConfigDetails (0, 2, 48000.0, 512);
        plugin.prepareToPlay (48000.0, 512);
        juce::AudioBuffer<float> buffer (2, 512);
        juce::MidiBuffer midi;
        midi.addEvent (juce::MidiMessage::noteOn (1, 60, 0.8f), 0);
        plugin.processBlock (buffer, midi);
        midi.clear();
        plugin.prepareToPlay (44100.0, 128); // the user changed the sample rate in Waveform
        bool finite = true;
        for (int b = 0; b < 100; ++b)
        {
            buffer.setSize (2, 128, false, false, true);
            buffer.clear();
            plugin.processBlock (buffer, midi);
            for (int i = 0; i < 128; ++i)
                finite = finite && std::isfinite (buffer.getSample (0, i));
        }
        CHECK (finite);
        CHECK (plugin.getActiveVoices() == 0); // the old note doesn't hang on
    }

    SECTION ("Playing, but the host gives no song position")
    {
        PluginProcessor plugin;
        render::setParam (plugin, Params::ID::arpOn, 1.0f);
        NoPositionPlayHead head;
        plugin.setPlayHead (&head);
        plugin.setPlayConfigDetails (0, 2, 48000.0, 512);
        plugin.prepareToPlay (48000.0, 512);
        juce::AudioBuffer<float> buffer (2, 512);
        juce::MidiBuffer midi;
        midi.addEvent (juce::MidiMessage::noteOn (1, 48, 0.8f), 0);
        midi.addEvent (juce::MidiMessage::noteOn (1, 55, 0.8f), 0);
        int changes = 0, last = -1;
        for (int b = 0; b < 200; ++b)
        {
            buffer.clear();
            plugin.processBlock (buffer, midi);
            midi.clear();
            const auto n = plugin.getArpNote();
            if (n >= 0 && n != last)
                ++changes;
            last = n;
        }
        // About 2.1 s of 1/16ths at 124 BPM is about 17 notes; a block-by-block reset would be 200
        CHECK (changes > 10);
        CHECK (changes < 25);
    }
}

TEST_CASE ("The arp behaves when you switch it on, tie notes, or use the LFO delay", "[host][sound]")
{
    SECTION ("Switching the arp on while holding a chord starts it straight away")
    {
        PluginProcessor plugin;
        int heard = 0;
        render::play (plugin, { { 0.0, 2.0, 48 }, { 0.0, 2.0, 52 }, { 0.0, 2.0, 55 } }, 2.0, [&] (int block) {
            if (block == 50)
                render::setParam (plugin, Params::ID::arpOn, 1.0f);
            if (block > 50 && plugin.getArpNote() >= 0)
                ++heard;
        });
        CHECK (heard > 20);
    }

    SECTION ("A 100% gate with Legato slides from note to note without restarting")
    {
        auto steadiness = [] (float gate, float swing = 0.0f) {
            PluginProcessor plugin;
            render::setParam (plugin, Params::ID::arpOn, 1.0f);
            render::setParam (plugin, Params::ID::arpGate, gate);
            render::setParam (plugin, Params::ID::arpSwing, swing);
            render::setParam (plugin, Params::ID::arpRate, 1.0f); // 1/8
            render::setParam (plugin, Params::ID::voiceMode, 2.0f); // Legato
            render::setParam (plugin, Params::ID::aRelease, 0.02f);
            auto r = render::play (plugin, { { 0.0, 3.0, 48 }, { 0.0, 3.0, 55 }, { 0.0, 3.0, 60 } }, 3.0);
            // The quietest 10 ms during the pattern, compared with the loudest
            float lo = 1.0f, hi = 0.0f;
            const auto window = 480;
            for (int start = 24000; start + window < 132000; start += window)
            {
                const auto rms = r.audio.getRMSLevel (0, start, window);
                lo = std::min (lo, rms);
                hi = std::max (hi, rms);
            }
            return lo / hi;
        };
        CHECK (steadiness (1.0f) > 0.5f);  // tied: never dips
        CHECK (steadiness (1.0f, 0.6f) > 0.5f); // still tied with swing
        CHECK (steadiness (0.6f) < 0.2f);  // a normal gate does leave gaps (so the test can tell)
    }

    SECTION ("A key held from two places (keyboard and a clip) keeps playing until both let go")
    {
        for (auto mode : { 0.0f, 1.0f, 2.0f })
            for (auto arp : { 0.0f, 1.0f })
            {
                PluginProcessor plugin;
                render::setParam (plugin, Params::ID::voiceMode, mode);
                render::setParam (plugin, Params::ID::arpOn, arp);
                render::setParam (plugin, Params::ID::aRelease, 0.02f);
                // Held 0-2.5 s from one place, 0.5-1.0 s from another
                auto r = render::play (plugin, { { 0.0, 2.5, 57 }, { 0.5, 0.5, 57 } }, 3.0);
                INFO ("Voice mode " << mode << ", arp " << arp);
                CHECK (r.audio.getRMSLevel (0, (int) (1.5 * 48000), 24000) > 0.01f); // still sounding after the first let go
                CHECK (r.audio.getRMSLevel (0, (int) (2.8 * 48000), 9600) < 0.0001f); // and stops after the second
            }
    }

    SECTION ("The LFO delay keeps fading in while the arp plays")
    {
        PluginProcessor plugin;
        render::setParam (plugin, Params::ID::arpOn, 1.0f);
        render::setParam (plugin, Params::ID::lfoDelay, 1.0f);
        render::setParam (plugin, Params::ID::lfoPitch, 0.3f);
        float fadeAtEnd = 0.0f;
        render::play (plugin, { { 0.0, 2.0, 48 }, { 0.0, 2.0, 55 } }, 1.8, [&] (int) { fadeAtEnd = plugin.getLfoFade(); });
        CHECK (fadeAtEnd > 0.9f);
    }
}

TEST_CASE ("Slow LFOs and long envelopes keep their timing at every internal rate", "[host][sound]")
{
    // The voices run at 176.4 or 192 kHz, where a slow change is tiny per sample
    for (auto rate : { 88200.0f, 96000.0f, 176400.0f, 192000.0f })
    {
        dsp::Lfo lfo;
        const auto hz = 0.05;
        int wraps = 0;
        double last = 0.0;
        const auto total = (long long) (60.0 * rate); // a minute: three cycles
        for (long long i = 0; i < total; ++i)
        {
            lfo.process (dsp::Lfo::sawUp, hz / rate);
            if (lfo.phase < last)
                ++wraps;
            last = lfo.phase;
        }
        const auto measured = (wraps + lfo.phase) / 60.0;
        INFO (rate << " Hz");
        CHECK (std::abs (measured / hz - 1.0) < 0.001);

        dsp::Envelope env;
        env.setTimes (10.0f, 1.0f, 1.0f, 1.0f, rate);
        env.noteOn();
        long long samples = 0;
        while (env.stage == dsp::Envelope::Stage::attack && samples < (long long) (30.0 * rate))
        {
            env.process();
            ++samples;
        }
        CHECK (std::abs ((double) samples / rate / 10.0 - 1.0) < 0.002);
    }
}

TEST_CASE ("Bar-long LFO cycles follow the time signature", "[host][tempo]")
{
    // 3/4 at 120 BPM: a "1 bar" square LFO on the volume switches on at every bar (3 beats)
    struct WaltzPlayHead : juce::AudioPlayHead
    {
        double ppq = 0.0;
        juce::Optional<PositionInfo> getPosition() const override
        {
            PositionInfo info;
            info.setIsPlaying (true);
            info.setBpm (120.0);
            info.setPpqPosition (ppq);
            info.setTimeSignature (juce::AudioPlayHead::TimeSignature { 3, 4 });
            info.setPpqPositionOfLastBarStart (std::floor (ppq / 3.0) * 3.0);
            info.setBarCount ((int64_t) std::floor (ppq / 3.0));
            return info;
        }
    };
    PluginProcessor plugin;
    for (auto [id, v] : std::vector<std::pair<const char*, float>> {
             { Params::ID::lfoSync, 1.0f }, { Params::ID::lfoShape, 4.0f }, { Params::ID::lfoDivision, 2.0f },
             { Params::ID::lfoAmp, 1.0f }, { Params::ID::cutoff, 18000.0f }, { Params::ID::filterEnv, 0.0f },
             { Params::ID::vintage, 0.0f }, { Params::ID::aAttack, 0.001f } })
        render::setParam (plugin, id, v);
    WaltzPlayHead head;
    plugin.setPlayHead (&head);
    plugin.setPlayConfigDetails (0, 2, 48000.0, 480);
    plugin.prepareToPlay (48000.0, 480);
    const auto total = 48000 * 8; // 16 beats
    std::vector<float> level ((size_t) total);
    juce::AudioBuffer<float> buffer (2, 480);
    for (int start = 0; start < total; start += 480)
    {
        buffer.clear();
        juce::MidiBuffer midi;
        if (start == 0)
            midi.addEvent (juce::MidiMessage::noteOn (1, 96, 0.9f), 0);
        head.ppq = start / 48000.0 * 2.0;
        plugin.processBlock (buffer, midi);
        for (int i = 0; i < 480; ++i)
            level[(size_t) (start + i)] = std::abs (buffer.getSample (0, i));
    }
    // A bar is 3 beats = 72000 samples; the sound is on for the first half of each bar
    auto loudness = [&] (int from, int to) {
        float most = 0.0f;
        for (int i = from; i < to; ++i)
            most = std::max (most, level[(size_t) i]);
        return most;
    };
    for (int bar = 1; bar < 5; ++bar)
    {
        const auto start = bar * 72000;
        INFO ("Bar " << bar);
        CHECK (loudness (start + 2000, start + 30000) > 0.05f);        // on in its first half
        CHECK (loudness (start + 40000, start + 70000) < 0.01f);       // off in its second half
    }
}

TEST_CASE ("A preset loads all at once, never half old and half new", "[host][presets]")
{
    // Stop the preset load half-way (as the audio thread can while the screen loads a preset)
    // and run a block there: it must use the old sound or the new one, never a mix
    PluginProcessor plugin;
    plugin.setPlayConfigDetails (0, 2, 48000.0, 512);
    plugin.prepareToPlay (48000.0, 512);
    juce::AudioBuffer<float> buffer (2, 512);
    juce::MidiBuffer midi;
    int from = -1, to = -1;
    for (int i = 0; i < (int) factoryPresets().size(); ++i)
    {
        if (factoryPresets()[(size_t) i].name == "Acid Line")
            from = i;
        if (factoryPresets()[(size_t) i].name == "Sunset Strings")
            to = i;
    }
    REQUIRE ((from >= 0 && to >= 0));
    plugin.presets.loadFactory (from);
    plugin.processBlock (buffer, midi);
    const auto before = plugin.getLastParamsForTests();
    int steps = 0;
    plugin.presets.onApplyStepForTests = [&] {
        if (++steps == 20)
            plugin.processBlock (buffer, midi); // the audio thread runs in the middle of the load
    };
    plugin.presets.loadFactory (to);
    plugin.presets.onApplyStepForTests = nullptr;
    const auto during = plugin.getLastParamsForTests();
    plugin.processBlock (buffer, midi);
    const auto after = plugin.getLastParamsForTests();
    REQUIRE (steps > 20);
    const auto same = [] (const EngineParams& a, const EngineParams& b) {
        return juce::approximatelyEqual (a.cutoff, b.cutoff) && a.octave == b.octave && a.voiceMode == b.voiceMode
               && juce::approximatelyEqual (a.aAttack, b.aAttack) && juce::approximatelyEqual (a.presetLevelDb, b.presetLevelDb)
               && a.chorusMode == b.chorusMode && juce::approximatelyEqual (a.resonance, b.resonance);
    };
    CHECK ((same (during, before) || same (during, after)));
    CHECK (! same (before, after));
}

TEST_CASE ("Notes that have faded to silence free their voice", "[host][sound]")
{
    // A pluck (sustain 0) held down, and with the pedal: once silent, the voice is let go
    for (auto pedal : { false, true })
    {
        PluginProcessor plugin;
        render::setParam (plugin, Params::ID::aSustain, 0.0f);
        render::setParam (plugin, Params::ID::aDecay, 0.3f);
        render::Note held { 0.0, 9.0, 60 };
        auto r = render::play (plugin, { held, { 0.0, 9.0, 64 }, { 0.0, pedal ? 0.2 : 9.0, 67 } }, 6.0, [&] (int block) {
            juce::ignoreUnused (block);
        });
        INFO ("Pedal " << pedal);
        CHECK (plugin.getActiveVoices() == 0);
    }
}

TEST_CASE ("Doing nothing costs next to nothing", "[host][cpu]")
{
    // Effects on, a note played and finished; after the tails die away, Dinyth should idle
    PluginProcessor plugin;
    for (auto [id, v] : std::vector<std::pair<const char*, float>> {
             { Params::ID::reverbOn, 1.0f }, { Params::ID::delayOn, 1.0f }, { Params::ID::chorusMode, 1.0f },
             { Params::ID::phaserOn, 1.0f }, { Params::ID::tapeOn, 1.0f } })
        render::setParam (plugin, id, v);
    render::play (plugin, { { 0.0, 0.3, 60 } }, 20.0); // let everything ring out
    plugin.setPlayConfigDetails (0, 2, 48000.0, 512);
    juce::AudioBuffer<float> buffer (2, 512);
    juce::MidiBuffer midi;
    const auto start = juce::Time::getMillisecondCounterHiRes();
    for (int b = 0; b < 48000 * 20 / 512; ++b) // 20 s of silence
    {
        buffer.clear();
        plugin.processBlock (buffer, midi);
    }
    const auto share = (juce::Time::getMillisecondCounterHiRes() - start) / 1000.0 / 20.0 * 100.0;
    std::printf ("[host] idle with every effect on: %.3f%% of one core\n", share);
    CHECK (share < 0.1 * render::cpuAllowance());

    // And it wakes up straight away for the next note
    midi.addEvent (juce::MidiMessage::noteOn (1, 60, 0.8f), 0);
    buffer.clear();
    plugin.processBlock (buffer, midi);
    CHECK (buffer.getMagnitude (0, 0, 512) > 0.001f);
}

TEST_CASE ("Switching the delay back on doesn't bring back old echoes", "[host][sound]")
{
    PluginProcessor plugin;
    render::setParam (plugin, Params::ID::delayOn, 1.0f);
    render::setParam (plugin, Params::ID::delayFeedback, 0.8f);
    render::setParam (plugin, Params::ID::delayTime, 7.0f); // 1/2 note: 1 s at 120 BPM
    render::setParam (plugin, Params::ID::aRelease, 0.02f);
    // A short note, delay off at 0.4 s, back on at 0.7 s; old echoes would come back after that
    auto r = render::play (plugin, { { 0.0, 0.1, 60, 1.0f } }, 3.0, [&] (int block) {
        if (block == (int) (0.4 * 48000 / 512))
            render::setParam (plugin, Params::ID::delayOn, 0.0f);
        if (block == (int) (0.7 * 48000 / 512))
            render::setParam (plugin, Params::ID::delayOn, 1.0f);
    });
    CHECK (r.audio.getMagnitude (0, (int) (0.9 * 48000), (int) (2.0 * 48000)) < 0.0005f);
}

TEST_CASE ("Chaos: random playing, knobs and host behaviour never break it", "[host][chaos]")
{
    // Random velocities, overlaps, the same note from two places, pedal, bend, mod wheel, panic
    // messages; random knob moves and presets; random block sizes; the song playing, stopping,
    // looping, jumping and starting before bar 1. Judged on: finite, no allocation, no runaway
    // level, and silence (no stuck notes) at the end.
    juce::Random random (20261218);
    for (int run = 0; run < 6; ++run)
    {
        PluginProcessor plugin;
        render::SongPlayHead song;
        plugin.setPlayHead (&song);
        plugin.setPlayConfigDetails (0, 2, run % 2 == 0 ? 48000.0 : 44100.0, 1024);
        plugin.prepareToPlay (run % 2 == 0 ? 48000.0 : 44100.0, 1024);
        const auto rate = run % 2 == 0 ? 48000.0 : 44100.0;
        juce::AudioBuffer<float> buffer (2, 1024);
        juce::MidiBuffer midi;
        midi.ensureSize (8192);
        std::vector<juce::RangedAudioParameter*> knobs;
        for (auto* p : plugin.getParameters())
            if (auto* ranged = dynamic_cast<juce::RangedAudioParameter*> (p))
                if (ranged->getParameterID() != Params::ID::masterVolume)
                    knobs.push_back (ranged);

        bool finite = true;
        long allocations = 0;
        float squash = 0.0f;
        double ppq = -4.0;
        for (int block = 0; block < 1500; ++block)
        {
            const auto length = 1 + random.nextInt (1024);
            buffer.setSize (2, length, false, false, true);
            buffer.clear();
            midi.clear();
            for (int e = 0; e < random.nextInt (4); ++e)
            {
                const auto at = random.nextInt (length);
                const auto note = 40 + random.nextInt (30);
                switch (random.nextInt (10))
                {
                    case 0: case 1: case 2: midi.addEvent (juce::MidiMessage::noteOn (1 + random.nextInt (2), note, (juce::uint8) (1 + random.nextInt (127))), at); break;
                    case 3: case 4: midi.addEvent (juce::MidiMessage::noteOff (1, note), at); break;
                    case 5: midi.addEvent (juce::MidiMessage::controllerEvent (1, 64, random.nextBool() ? 127 : 0), at); break;
                    case 6: midi.addEvent (juce::MidiMessage::pitchWheel (1, random.nextInt (16384)), at); break;
                    case 7: midi.addEvent (juce::MidiMessage::controllerEvent (1, 1, random.nextInt (128)), at); break;
                    case 8: if (random.nextInt (20) == 0) midi.addEvent (juce::MidiMessage::allNotesOff (1), at); break;
                    default: break;
                }
            }
            if (random.nextInt (8) == 0) // a knob moves (on the "message thread", between blocks)
                knobs[(size_t) random.nextInt ((int) knobs.size())]->setValueNotifyingHost (random.nextFloat());
            if (random.nextInt (300) == 0)
                plugin.presets.loadFactory (random.nextInt ((int) factoryPresets().size()));
            if (random.nextInt (200) == 0)
                song.playing = ! song.playing;
            if (random.nextInt (150) == 0)
                ppq = random.nextInt (3) == 0 ? -2.0 : random.nextFloat() * 64.0; // a jump or loop
            if (random.nextInt (100) == 0)
                song.bpm = 60.0 + random.nextFloat() * 140.0;
            song.ppq = ppq;

            const auto before = allocationsWhileProcessing.load();
            processCounting (plugin, buffer, midi);
            allocations += allocationsWhileProcessing.load() - before;
            if (song.playing)
                ppq += length / rate * song.bpm / 60.0;
            for (int i = 0; i < length; ++i)
                finite = finite && std::isfinite (buffer.getSample (0, i)) && std::isfinite (buffer.getSample (1, i));
            squash = std::max (squash, plugin.takeLimiterReductionDb());
        }

        // Panic, wait, and everything must be silent
        midi.clear();
        midi.addEvent (juce::MidiMessage::allNotesOff (1), 0);
        midi.addEvent (juce::MidiMessage::controllerEvent (1, 64, 0), 0);
        render::setParam (plugin, Params::ID::arpHold, 0.0f);
        float tail = 0.0f;
        for (int block = 0; block < (int) (60.0 * rate / 1024); ++block)
        {
            buffer.setSize (2, 1024, false, false, true);
            buffer.clear();
            plugin.processBlock (buffer, midi);
            midi.clear();
            if (block > (int) (55.0 * rate / 1024))
                tail = std::max (tail, buffer.getMagnitude (0, 0, 1024));
        }
        INFO ("Run " << run);
        CHECK (finite);
        CHECK (allocations == 0);
        CHECK (squash < 12.0f); // random settings can be loud, but never a runaway (that's 30 dB+)
        CHECK (plugin.getActiveVoices() == 0);
        CHECK (tail < 0.0001f);
    }
}

TEST_CASE ("Sleeping when idle never changes what you hear", "[host][sound]")
{
    // Each case is played twice: as normal, and with the idle sleep switched off. The two must
    // match exactly. Slow echoes are the hard part: the gap between them can be longer than the
    // second of silence that lets Dinyth sleep. (Vintage drift is off: it wanders with time, and
    // stands still while asleep, which you can't hear but would spoil the comparison.)
    struct Case
    {
        const char* name;
        std::vector<std::pair<const char*, float>> settings;
        std::vector<render::Note> notes;
        double seconds, bpm;
    };
    const Case cases[] = {
        { "1/2 delay at 60 BPM, short notes",
          { { Params::ID::delayOn, 1.0f }, { Params::ID::delayTime, 7.0f }, { Params::ID::delayFeedback, 0.6f },
            { Params::ID::delayMix, 0.6f }, { Params::ID::aRelease, 0.01f } },
          { { 0.0, 0.08, 60 }, { 7.0, 0.08, 72 } }, 12.0, 60.0 },
        { "1/4 delay at 30 BPM, long feedback",
          { { Params::ID::delayOn, 1.0f }, { Params::ID::delayTime, 5.0f }, { Params::ID::delayFeedback, 0.85f },
            { Params::ID::aRelease, 0.01f } },
          { { 0.0, 0.05, 64 }, { 9.0, 0.05, 67 } }, 14.0, 30.0 },
        { "Biggest reverb",
          { { Params::ID::reverbOn, 1.0f }, { Params::ID::reverbSize, 1.0f }, { Params::ID::reverbMix, 0.7f },
            { Params::ID::reverbPreDelay, 200.0f }, { Params::ID::aRelease, 0.01f } },
          { { 0.0, 0.05, 60 }, { 6.0, 0.05, 62 } }, 10.0, 120.0 },
        { "Short delay, asleep before the next note",
          { { Params::ID::delayOn, 1.0f }, { Params::ID::delayTime, 0.0f }, { Params::ID::delayFeedback, 0.3f },
            { Params::ID::reverbOn, 1.0f }, { Params::ID::reverbSize, 0.2f }, { Params::ID::aRelease, 0.01f } },
          { { 0.0, 0.1, 60 }, { 15.0, 0.3, 64 } }, 17.0, 120.0 },
        { "Pump and arp with the song stopped",
          { { Params::ID::pumpOn, 1.0f }, { Params::ID::arpOn, 1.0f }, { Params::ID::aRelease, 0.01f } },
          { { 0.0, 1.0, 60 }, { 4.0, 1.0, 64 } }, 7.0, 120.0 },
    };
    int sleptCases = 0;
    for (auto& c : cases)
    {
        juce::AudioBuffer<float> takes[2];
        bool slept = false;
        for (int run = 0; run < 2; ++run)
        {
            PluginProcessor plugin;
            render::setParam (plugin, Params::ID::vintage, 0.0f);
            for (auto [id, v] : c.settings)
                render::setParam (plugin, id, v);
            plugin.setSleepAllowedForTests (run == 0);
            render::SongPlayHead song;
            song.bpm = c.bpm;
            song.playing = false;
            auto r = render::play (plugin, c.notes, c.seconds, [&] (int) { slept = slept || plugin.isSleepingForTests(); }, &song);
            takes[run] = r.audio;
        }
        float worst = 0.0f;
        double worstAt = 0.0;
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < takes[0].getNumSamples(); ++i)
            {
                const auto d = std::abs (takes[0].getSample (ch, i) - takes[1].getSample (ch, i));
                if (d > worst)
                {
                    worst = d;
                    worstAt = i / render::sampleRate;
                }
            }
        std::printf ("[host] sleep vs no sleep, %-36s biggest difference %.1f dB (at %.2f s)%s\n", c.name,
                     20.0 * std::log10 (worst + 1.0e-12), worstAt, slept ? "" : " (never slept)");
        INFO (c.name << ": differs by " << worst << " at " << worstAt << " s");
        CHECK (worst < 1.0e-5f);
        sleptCases += slept ? 1 : 0;
    }
    CHECK (sleptCases >= 2); // the comparison means something only if it really slept and woke
}

TEST_CASE ("Bypassing Dinyth never leaves a note stuck", "[host]")
{
    auto start = [] (PluginProcessor& plugin) {
        plugin.setPlayConfigDetails (0, 2, 48000.0, 512);
        plugin.prepareToPlay (48000.0, 512);
    };
    juce::AudioBuffer<float> buffer (2, 512);
    juce::MidiBuffer midi;

    SECTION ("A key let go while bypassed")
    {
        PluginProcessor plugin;
        render::setParam (plugin, Params::ID::delayOn, 1.0f);
        start (plugin);
        midi.addEvent (juce::MidiMessage::noteOn (1, 60, 0.8f), 0);
        plugin.processBlock (buffer, midi);
        midi.clear();
        midi.addEvent (juce::MidiMessage::noteOff (1, 60), 0);
        buffer.clear();
        plugin.processBlockBypassed (buffer, midi); // the host bypasses Dinyth just as the key is let go
        // Bypassed: silent (it's an instrument), after a 5 ms fade so it doesn't click
        CHECK (buffer.getMagnitude (240, 512 - 240) < 1.0e-9f);
        midi.clear();
        plugin.processBlockBypassed (buffer, midi);
        CHECK (buffer.getMagnitude (0, 512) < 1.0e-9f);
        midi.clear();
        for (int b = 0; b < 400; ++b) // 4 s after switching back on
        {
            buffer.clear();
            plugin.processBlock (buffer, midi);
        }
        CHECK (plugin.getActiveVoices() == 0);
        CHECK (buffer.getMagnitude (0, 512) < 1.0e-5f);
    }

    SECTION ("The sustain pedal let go while bypassed")
    {
        PluginProcessor plugin;
        start (plugin);
        midi.addEvent (juce::MidiMessage::controllerEvent (1, 64, 127), 0);
        midi.addEvent (juce::MidiMessage::noteOn (1, 60, 0.8f), 0);
        midi.addEvent (juce::MidiMessage::noteOff (1, 60), 100);
        plugin.processBlock (buffer, midi);
        midi.clear();
        midi.addEvent (juce::MidiMessage::controllerEvent (1, 64, 0), 0);
        plugin.processBlockBypassed (buffer, midi);
        midi.clear();
        for (int b = 0; b < 400; ++b)
        {
            buffer.clear();
            plugin.processBlock (buffer, midi);
        }
        CHECK (plugin.getActiveVoices() == 0);
    }

    SECTION ("No old echoes come back after the bypass")
    {
        PluginProcessor plugin;
        render::setParam (plugin, Params::ID::delayOn, 1.0f);
        render::setParam (plugin, Params::ID::delayFeedback, 0.8f);
        render::setParam (plugin, Params::ID::aRelease, 0.01f);
        start (plugin);
        midi.addEvent (juce::MidiMessage::noteOn (1, 60, 0.8f), 0);
        midi.addEvent (juce::MidiMessage::noteOff (1, 60), 400);
        plugin.processBlock (buffer, midi);
        midi.clear();
        for (int b = 0; b < 10; ++b)
            plugin.processBlockBypassed (buffer, midi);
        float loudest = 0.0f;
        for (int b = 0; b < 200; ++b) // 2 s back on, no notes: nothing from before may play
        {
            buffer.clear();
            plugin.processBlock (buffer, midi);
            loudest = std::max (loudest, buffer.getMagnitude (0, 512));
        }
        CHECK (loudest < 1.0e-4f);
    }
}

TEST_CASE ("A bad number (NaN or infinity) never gets stuck in the sound", "[host]")
{
    const auto nan = std::numeric_limits<float>::quiet_NaN();

    SECTION ("A host that sends a setting as NaN")
    {
        PluginProcessor plugin;
        plugin.apvts.getRawParameterValue (Params::ID::cutoff)->store (nan);
        plugin.apvts.getRawParameterValue (Params::ID::delayFeedback)->store (std::numeric_limits<float>::infinity());
        auto r = render::play (plugin, { { 0.0, 0.5, 60 } }, 1.0);
        CHECK (r.finite);
        CHECK (r.peak > 0.01f);
    }

    SECTION ("A NaN that gets into the effects is cleared at once")
    {
        dsp::FxChain fx;
        fx.prepare (48000.0, 512);
        EngineParams p;
        p.delayOn = p.reverbOn = p.phaserOn = p.tapeOn = true;
        p.chorusMode = 1;
        TempoInfo tempo;
        std::vector<float> l (512, 0.1f), r (512, 0.1f);
        l[100] = nan;
        fx.process (l.data(), r.data(), 512, p, tempo);
        bool finite = true;
        float loudest = 0.0f;
        for (int b = 0; b < 400; ++b) // 4 s of silence after it
        {
            std::fill (l.begin(), l.end(), 0.0f);
            std::fill (r.begin(), r.end(), 0.0f);
            fx.process (l.data(), r.data(), 512, p, tempo);
            for (int i = 0; i < 512; ++i)
            {
                finite = finite && std::isfinite (l[(size_t) i]) && std::isfinite (r[(size_t) i]);
                if (b > 0)
                    loudest = std::max (loudest, std::abs (l[(size_t) i]));
            }
        }
        CHECK (finite);
        CHECK (loudest < 1.0e-3f);
    }

    SECTION ("A voice that goes bad stops, and the next note plays")
    {
        dsp::SynthEngine engine;
        engine.prepare (48000.0, 512);
        EngineParams p;
        TempoInfo tempo;
        juce::AudioBuffer<float> buffer (2, 512);
        juce::MidiBuffer midi;
        midi.addEvent (juce::MidiMessage::noteOn (1, 60, 0.8f), 0);
        p.cutoff = nan;
        bool badStayedOut = true;
        for (int b = 0; b < 10; ++b)
        {
            buffer.clear();
            engine.process (buffer, midi, p, tempo);
            midi.clear();
            badStayedOut = badStayedOut && std::isfinite (buffer.getRMSLevel (0, 0, 512)) && std::isfinite (buffer.getRMSLevel (1, 0, 512));
        }
        // (With GCC the NaN reaches the voice, which stops. MSVC's fast maths clamps it to a
        // legal cutoff first, so the voice plays on. Either way nothing bad comes out.)
        CHECK (badStayedOut);

        p.cutoff = 2000.0f;
        midi.clear();
        midi.addEvent (juce::MidiMessage::noteOn (1, 64, 0.8f), 0);
        float loudest = 0.0f;
        bool finite = true;
        for (int b = 0; b < 20; ++b)
        {
            buffer.clear();
            engine.process (buffer, midi, p, tempo);
            midi.clear();
            loudest = std::max (loudest, buffer.getMagnitude (0, 0, 512));
            finite = finite && std::isfinite (buffer.getRMSLevel (0, 0, 512));
        }
        CHECK (finite);
        CHECK (loudest > 0.01f);
    }
}

TEST_CASE ("Reopening a project loads all at once, never half old and half new", "[host][state]")
{
    // The host can restore a project while audio runs. Stop the restore half-way (a setting
    // changing tells us we're in the middle) and run a block there: old sound or new, never a mix.
    PluginProcessor plugin;
    plugin.setPlayConfigDetails (0, 2, 48000.0, 512);
    plugin.prepareToPlay (48000.0, 512);
    juce::AudioBuffer<float> buffer (2, 512);
    juce::MidiBuffer midi;
    int sunset = -1, acid = -1;
    for (int i = 0; i < (int) factoryPresets().size(); ++i)
    {
        if (factoryPresets()[(size_t) i].name == "Sunset Strings")
            sunset = i;
        if (factoryPresets()[(size_t) i].name == "Acid Line")
            acid = i;
    }
    REQUIRE ((sunset >= 0 && acid >= 0));
    plugin.presets.loadFactory (sunset);
    juce::MemoryBlock saved;
    plugin.getStateInformation (saved);

    plugin.presets.loadFactory (acid);
    plugin.processBlock (buffer, midi);
    const auto before = plugin.getLastParamsForTests();

    struct Interrupt : juce::AudioProcessorValueTreeState::Listener
    {
        std::function<void()> f;
        void parameterChanged (const juce::String&, float) override { f(); }
    } interrupt;
    int calls = 0;
    interrupt.f = [&] {
        if (++calls == 1)
            plugin.processBlock (buffer, midi);
    };
    plugin.apvts.addParameterListener (Params::ID::cutoff, &interrupt);
    plugin.setStateInformation (saved.getData(), (int) saved.getSize());
    plugin.apvts.removeParameterListener (Params::ID::cutoff, &interrupt);
    const auto during = plugin.getLastParamsForTests();
    plugin.processBlock (buffer, midi);
    const auto after = plugin.getLastParamsForTests();
    REQUIRE (calls >= 1);
    const auto same = [] (const EngineParams& a, const EngineParams& b) {
        return juce::approximatelyEqual (a.cutoff, b.cutoff) && a.octave == b.octave && a.voiceMode == b.voiceMode
               && juce::approximatelyEqual (a.aAttack, b.aAttack) && juce::approximatelyEqual (a.presetLevelDb, b.presetLevelDb)
               && a.chorusMode == b.chorusMode && juce::approximatelyEqual (a.resonance, b.resonance);
    };
    CHECK ((same (during, before) || same (during, after)));
    CHECK (! same (before, after));
}

TEST_CASE ("The on-screen keyboard plays without the audio thread waiting on the screen", "[host][realtime]")
{
    // Keys clicked on screen reach the sound through a lock-free queue (the audio thread must
    // never wait for the screen), and notes from the host light up the keys the same way back
    PluginProcessor plugin;
    plugin.setPlayConfigDetails (0, 2, 48000.0, 512);
    plugin.prepareToPlay (48000.0, 512);
    juce::AudioBuffer<float> buffer (2, 512);
    juce::MidiBuffer midi;

    plugin.keyboardState.noteOn (1, 64, 0.8f); // a click on screen (this thread is "the screen")
    plugin.processBlock (buffer, midi);
    CHECK (plugin.getActiveVoices() == 1);
    plugin.keyboardState.noteOff (1, 64, 0.0f);
    for (int b = 0; b < 200; ++b)
        plugin.processBlock (buffer, midi);
    CHECK (plugin.getActiveVoices() == 0);

    // A note from the host shows on the keys once the screen catches up
    midi.addEvent (juce::MidiMessage::noteOn (1, 60, 0.8f), 10);
    plugin.processBlock (buffer, midi);
    midi.clear();
    plugin.updateKeyboardDisplay();
    CHECK (plugin.keyboardState.isNoteOn (1, 60));
    // ...and it doesn't come back round as a second note
    plugin.processBlock (buffer, midi);
    CHECK (plugin.getActiveVoices() == 1);
    midi.addEvent (juce::MidiMessage::noteOff (1, 60), 0);
    plugin.processBlock (buffer, midi);
    plugin.updateKeyboardDisplay();
    CHECK (! plugin.keyboardState.isNoteOn (1, 60));
}

TEST_CASE ("Dinyth goes to sleep soon after the last echo dies away", "[host][sleep]")
{
    // A short echo and no feedback: once it's gone (and a second of quiet has passed), there's
    // nothing left to do. It must not keep working for the length of the longest possible delay.
    struct Case
    {
        const char* name;
        std::vector<std::pair<const char*, float>> settings;
        double within;
    };
    const Case cases[] = {
        { "dry", {}, 2.5 },
        { "1/16 delay, no feedback", { { Params::ID::delayOn, 1.0f }, { Params::ID::delayTime, 0.0f }, { Params::ID::delayFeedback, 0.0f } }, 2.5 },
        { "1/2 delay, some feedback", { { Params::ID::delayOn, 1.0f }, { Params::ID::delayTime, 7.0f }, { Params::ID::delayFeedback, 0.3f } }, 14.0 },
    };
    for (auto& c : cases)
    {
        PluginProcessor plugin;
        render::setParam (plugin, Params::ID::aRelease, 0.05f);
        for (auto [id, v] : c.settings)
            render::setParam (plugin, id, v);
        double asleepAt = -1.0;
        render::play (plugin, { { 0.0, 0.1, 60 } }, 20.0, [&] (int block) {
            if (asleepAt < 0.0 && plugin.isSleepingForTests())
                asleepAt = block * render::blockSize / render::sampleRate;
        });
        std::printf ("[host] asleep after: %-26s %.1f s\n", c.name, asleepAt);
        INFO (c.name << ": asleep at " << asleepAt << " s");
        CHECK (asleepAt > 0.0);
        CHECK (asleepAt < c.within);
    }
}

TEST_CASE ("Bar-long LFO cycles stay right when the host gives no bar number (VST3)", "[host][tempo]")
{
    // JUCE's VST3 wrapper reports the time signature and where the bar started, but never which
    // bar it is. 4 bars of 4/4, then 3/4: a "2 bars" square LFO must still be on in the even
    // bars and off in the odd ones after the change.
    struct Vst3PlayHead : juce::AudioPlayHead
    {
        double ppq = 0.0;
        static double barStart (double beat) { return beat < 16.0 ? std::floor (beat / 4.0) * 4.0 : 16.0 + std::floor ((beat - 16.0) / 3.0) * 3.0; }
        juce::Optional<PositionInfo> getPosition() const override
        {
            PositionInfo info;
            info.setIsPlaying (true);
            info.setBpm (120.0);
            info.setPpqPosition (ppq);
            info.setTimeSignature (juce::AudioPlayHead::TimeSignature { ppq < 16.0 ? 4 : 3, 4 });
            info.setPpqPositionOfLastBarStart (barStart (ppq));
            return info; // (no bar count)
        }
    };
    PluginProcessor plugin;
    for (auto [id, v] : std::vector<std::pair<const char*, float>> {
             { Params::ID::lfoSync, 1.0f }, { Params::ID::lfoShape, 4.0f }, { Params::ID::lfoDivision, 1.0f },
             { Params::ID::lfoAmp, 1.0f }, { Params::ID::cutoff, 18000.0f }, { Params::ID::filterEnv, 0.0f },
             { Params::ID::vintage, 0.0f }, { Params::ID::aAttack, 0.001f } })
        render::setParam (plugin, id, v);
    Vst3PlayHead head;
    plugin.setPlayHead (&head);
    plugin.setPlayConfigDetails (0, 2, 48000.0, 480);
    plugin.prepareToPlay (48000.0, 480);
    const auto total = 48000 * 14; // 28 beats
    std::vector<float> level ((size_t) total);
    juce::AudioBuffer<float> buffer (2, 480);
    for (int start = 0; start < total; start += 480)
    {
        buffer.clear();
        juce::MidiBuffer midi;
        if (start == 0)
            midi.addEvent (juce::MidiMessage::noteOn (1, 96, 0.9f), 0);
        head.ppq = start / 48000.0 * 2.0;
        plugin.processBlock (buffer, midi);
        for (int i = 0; i < 480; ++i)
            level[(size_t) (start + i)] = std::abs (buffer.getSample (0, i));
    }
    auto loudness = [&] (double fromBeat, double toBeat) {
        float most = 0.0f;
        for (auto i = (int) (fromBeat * 24000.0); i < (int) (toBeat * 24000.0); ++i)
            most = std::max (most, level[(size_t) i]);
        return most;
    };
    for (int bar = 1; bar < 8; ++bar)
    {
        const auto start = bar < 4 ? bar * 4.0 : 16.0 + (bar - 4) * 3.0;
        const auto length = bar < 4 ? 4.0 : 3.0;
        INFO ("Bar " << bar);
        if (bar % 2 == 0)
            CHECK (loudness (start + 0.2, start + length - 0.2) > 0.05f);
        else
            CHECK (loudness (start + 0.2, start + length - 0.2) < 0.01f);
    }
}

TEST_CASE ("The arp plays each key at its own velocity, even the same note an octave apart", "[host][arp]")
{
    // C3 soft and C4 hard: the C3 steps are soft and the C4 steps hard (they're the same note
    // name, but different keys)
    dsp::Arpeggiator arp;
    arp.prepare (48000.0);
    EngineParams p;
    p.arpOn = true;
    p.arpRate = 3; // 1/16
    p.arpOctaves = 1;
    p.arpMode = 0; // Up
    p.arpGate = 0.5f;
    TempoInfo tempo;
    tempo.bpm = 120.0;
    std::map<int, std::vector<float>> velocities;
    for (int block = 0; block < 100; ++block)
    {
        juce::MidiBuffer in;
        if (block == 0)
        {
            in.addEvent (juce::MidiMessage::noteOn (1, 48, 0.2f), 0);
            in.addEvent (juce::MidiMessage::noteOn (1, 60, 1.0f), 0);
        }
        for (const auto m : arp.process (in, 512, p, tempo))
            if (m.getMessage().isNoteOn())
                velocities[m.getMessage().getNoteNumber()].push_back (m.getMessage().getFloatVelocity());
    }
    REQUIRE (velocities[48].size() >= 4);
    REQUIRE (velocities[60].size() >= 4);
    for (auto v : velocities[48])
        CHECK (std::abs (v - 0.2f) < 0.02f);
    for (auto v : velocities[60])
        CHECK (std::abs (v - 1.0f) < 0.02f);
}

TEST_CASE ("The sound never depends on what the screen's thread is doing", "[host][realtime]")
{
    // The same session twice: once with the screen's thread doing everything it can between
    // blocks (finishing any background work), once with it doing nothing at all (as in an
    // offline export, where it can be stalled). Every switch, a preset change and knob moves
    // are automated. The two must match sample for sample.
    std::vector<float> takes[2];
    for (int run = 0; run < 2; ++run)
    {
        PluginProcessor plugin;
        plugin.presets.loadFactory (3);
        plugin.setPlayConfigDetails (0, 2, 48000.0, 512);
        plugin.prepareToPlay (48000.0, 512);
        juce::AudioBuffer<float> buffer (2, 512);
        const auto notes = render::phrase();
        for (int block = 0; block < 1100; ++block)
        {
            const auto start = block * 512;
            juce::MidiBuffer midi;
            for (int rep = 0; rep < 3; ++rep)
                for (auto& n : notes)
                {
                    const auto on = (int) ((n.start + 4.0 * rep) * 48000.0), off = (int) ((n.start + n.length + 4.0 * rep) * 48000.0);
                    if (on >= start && on < start + 512)
                        midi.addEvent (juce::MidiMessage::noteOn (1, n.note, n.velocity), on - start);
                    if (off >= start && off < start + 512)
                        midi.addEvent (juce::MidiMessage::noteOff (1, n.note), off - start);
                }
            switch (block)
            {
                case 100: render::setParam (plugin, Params::ID::voiceMode, 1.0f); break;
                case 200: render::setParam (plugin, Params::ID::voiceMode, 0.0f); break;
                case 300: render::setParam (plugin, Params::ID::arpOn, 1.0f); break;
                case 420: render::setParam (plugin, Params::ID::arpOn, 0.0f); break;
                case 500: render::setParam (plugin, Params::ID::cutoff, 400.0f); break;
                case 560: render::setParam (plugin, Params::ID::voiceMode, 2.0f); break;
                case 640: plugin.presets.loadFactory (7); break;
                case 700: render::setParam (plugin, Params::ID::voiceMode, 0.0f); break;
                case 800: render::setParam (plugin, Params::ID::arpOn, 1.0f); break;
                case 950: render::setParam (plugin, Params::ID::arpOn, 0.0f); break;
                default: break;
            }
            buffer.clear();
            plugin.processBlock (buffer, midi);
            takes[run].insert (takes[run].end(), buffer.getReadPointer (0), buffer.getReadPointer (0) + 512);
            takes[run].insert (takes[run].end(), buffer.getReadPointer (1), buffer.getReadPointer (1) + 512);
            if (run == 0)
                plugin.finishMeasuringForTests();
        }
    }
    REQUIRE (takes[0].size() == takes[1].size());
    size_t firstDifference = takes[0].size();
    for (size_t i = 0; i < takes[0].size(); ++i)
        if (! juce::exactlyEqual (takes[0][i], takes[1][i]))
        {
            firstDifference = i;
            break;
        }
    INFO ("first difference " << (double) (firstDifference / 1024) * 512.0 / 48000.0 << " s in");
    CHECK (firstDifference == takes[0].size());
}

TEST_CASE ("Playing on one thread while the screen does everything on another", "[host][threads]")
{
    // A real audio thread, as in a DAW, plays without stopping while the message thread loads
    // presets, turns knobs, presses Random, clicks keys, reads the scope, and saves and reopens
    // the project. CI also runs this under ThreadSanitizer, which reports any memory the two
    // touch at once without a lock or an atomic, even when nothing audible goes wrong.
    PluginProcessor plugin;
    plugin.setPlayConfigDetails (0, 2, 48000.0, 256);
    plugin.prepareToPlay (48000.0, 256);

    std::atomic<bool> stop { false }, allFinite { true };
    std::atomic<int> blocks { 0 };
    std::atomic<float> loudest { 0.0f };
    std::thread audio ([&] {
        juce::AudioBuffer<float> buffer (2, 256);
        juce::MidiBuffer midi;
        for (int b = 0; ! stop.load(); ++b)
        {
            midi.clear();
            if (b % 50 == 0)
                midi.addEvent (juce::MidiMessage::noteOn (1, 40 + b / 50 % 30, 0.8f), b % 256);
            if (b % 50 == 45)
                midi.addEvent (juce::MidiMessage::noteOff (1, 40 + b / 50 % 30), 3);
            buffer.clear();
            plugin.processBlock (buffer, midi);
            const auto peak = buffer.getMagnitude (0, 256);
            if (! dsp::isFiniteBits (peak))
                allFinite.store (false);
            loudest.store (std::max (loudest.load(), peak));
            ++blocks;
        }
    });

    juce::Random random (99);
    std::vector<float> scope;
    const auto& parameters = plugin.getParameters();
    for (int turn = 0; turn < 300; ++turn)
    {
        switch (turn % 6)
        {
            case 0: plugin.presets.loadFactory (random.nextInt ((int) factoryPresets().size())); break;
            case 1: parameters[random.nextInt (parameters.size())]->setValueNotifyingHost (random.nextFloat()); break;
            case 2: plugin.keyboardState.noteOn (1, 60, 0.7f); plugin.keyboardState.noteOff (1, 60, 0.0f); break;
            case 3: plugin.updateKeyboardDisplay(); plugin.copyScope (scope); break;
            case 4:
            {
                juce::MemoryBlock saved;
                plugin.getStateInformation (saved);
                plugin.setStateInformation (saved.getData(), (int) saved.getSize());
                break;
            }
            default:
                if (turn % 60 == 5)
                {
                    plugin.presets.randomise();
                    plugin.finishMeasuringForTests();
                }
                juce::ignoreUnused (plugin.getTailLengthSeconds(), plugin.getActiveVoices(), plugin.getArpNote(), plugin.takeLimiterReductionDb());
        }
        std::this_thread::sleep_for (std::chrono::microseconds (random.nextInt (1500)));
    }
    stop.store (true);
    audio.join();
    CHECK (blocks.load() > 50);
    CHECK (allFinite.load());
    CHECK (loudest.load() > 0.01f);
    CHECK (loudest.load() <= 1.0f);
}
