#pragma once
#include <LevelMeter.h>
#include <PluginProcessor.h>
#include <functional>

// Helpers that play notes into Dinyth and collect what comes out, block by block like a DAW.
namespace render
{
    // CPU limits are set for the machine the reviews run on. Shared CI runners are slower and
    // busier: CI sets DINYTH_CPU_ALLOWANCE (e.g. 1.5) to give them more room. Never above 1 here.
    inline double cpuAllowance()
    {
        const auto v = juce::SystemStats::getEnvironmentVariable ("DINYTH_CPU_ALLOWANCE", "1").getDoubleValue();
        return v >= 1.0 ? v : 1.0;
    }

    inline constexpr double sampleRate = 48000.0;
    inline constexpr int blockSize = 512;

    struct Note
    {
        double start, length; // seconds
        int note;
        float velocity = 0.8f;
    };

    // Pretends to be Waveform with the song playing at a set tempo
    struct SongPlayHead : juce::AudioPlayHead
    {
        double bpm = 124.0, ppq = 0.0;
        bool playing = true;
        juce::Optional<PositionInfo> getPosition() const override
        {
            PositionInfo info;
            info.setBpm (bpm);
            info.setPpqPosition (ppq);
            info.setIsPlaying (playing);
            info.setTimeSignature (juce::AudioPlayHead::TimeSignature { 4, 4 });
            return info;
        }
    };

    struct Result
    {
        juce::AudioBuffer<float> audio;
        float peak = 0.0f;
        float rms = 0.0f;
        bool finite = true;
        double dc = 0.0;
    };

    // Plays `notes` for `seconds`. `perBlock` (optional) runs before each block.
    inline Result play (PluginProcessor& plugin, const std::vector<Note>& notes, double seconds,
                        const std::function<void (int block)>& perBlock = {}, SongPlayHead* song = nullptr)
    {
        plugin.setPlayHead (song);
        plugin.setPlayConfigDetails (0, 2, sampleRate, blockSize);
        plugin.prepareToPlay (sampleRate, blockSize);

        const auto total = (int) (seconds * sampleRate);
        Result result;
        result.audio.setSize (2, total);
        result.audio.clear();

        juce::AudioBuffer<float> block (2, blockSize);
        double sumSquares = 0.0, sum = 0.0;
        int blockIndex = 0;

        for (int start = 0; start < total; start += blockSize, ++blockIndex)
        {
            const auto length = std::min (blockSize, total - start);
            if (perBlock)
                perBlock (blockIndex);

            juce::MidiBuffer midi;
            for (auto& n : notes)
            {
                const auto on = (int) (n.start * sampleRate);
                const auto off = (int) ((n.start + n.length) * sampleRate);
                if (on >= start && on < start + length)
                    midi.addEvent (juce::MidiMessage::noteOn (1, n.note, n.velocity), on - start);
                if (off >= start && off < start + length)
                    midi.addEvent (juce::MidiMessage::noteOff (1, n.note), off - start);
            }

            block.setSize (2, length, false, false, true);
            block.clear();
            if (song != nullptr)
                song->ppq = (double) start / sampleRate * song->bpm / 60.0;
            plugin.processBlock (block, midi);

            for (int ch = 0; ch < 2; ++ch)
            {
                result.audio.copyFrom (ch, start, block, ch, 0, length);
                const auto* data = block.getReadPointer (ch);
                for (int i = 0; i < length; ++i)
                {
                    const auto v = data[i];
                    if (! std::isfinite (v))
                        result.finite = false;
                    result.peak = std::max (result.peak, std::abs (v));
                    sumSquares += (double) v * v;
                    sum += v;
                }
            }
        }

        const auto count = (double) total * 2.0;
        result.rms = (float) std::sqrt (sumSquares / count);
        result.dc = sum / count;
        return result;
    }

    // A short phrase that shows off a sound: a chord, a little tune and a low note (the same
    // one the plugin uses to measure Random sounds)
    inline std::vector<Note> phrase()
    {
        std::vector<Note> notes;
        for (auto& n : LevelMeter::phrase())
            notes.push_back ({ n.start, n.length, n.note, n.velocity });
        return notes;
    }

    inline void writeWav (const juce::AudioBuffer<float>& audio, const juce::File& file)
    {
        file.deleteFile();
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::OutputStream> stream (file.createOutputStream().release());
        if (stream == nullptr)
            return;
        auto writer = wav.createWriterFor (stream, juce::AudioFormatWriterOptions()
                                                       .withSampleRate (sampleRate)
                                                       .withNumChannels (2)
                                                       .withBitsPerSample (24));
        if (writer != nullptr)
            writer->writeFromAudioSampleBuffer (audio, 0, audio.getNumSamples());
    }

    inline void setParam (PluginProcessor& plugin, const juce::String& id, float realValue)
    {
        if (auto* p = plugin.apvts.getParameter (id))
            p->setValueNotifyingHost (p->convertTo0to1 (realValue));
    }
}
