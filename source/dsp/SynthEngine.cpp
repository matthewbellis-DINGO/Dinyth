#include "SynthEngine.h"
#include "../Params.h"

namespace dsp
{
    //==============================================================================
    void Voice::prepare (int index)
    {
        random = Random (0x9e3779b9u * (uint32_t) (index + 1));
        noiseSource = Random (0x85ebca6bu * (uint32_t) (index + 1));
        noiseIndex = (uint32_t) index;
        noiseStarts = 0;
        // Each voice is a little different, like the parts in an old synth
        driftPitch = random.bipolar();
        driftCutoff = random.bipolar();
        for (auto& d : copyDrift)
            d = random.bipolar();
        wanderTarget = random.bipolar();
        wanderTime = (float) (random.next() % 600) / 3000.0f;
    }

    void Voice::start (int newNote, float newVelocity, float glideFrom, bool retrigger, bool resetPhase, int stack, bool poly)
    {
        const auto wasActive = isActive();
        fastFade = false;
        note = newNote;
        velocity = newVelocity;
        velocityCurveTarget = std::pow (newVelocity, 1.3f);
        if (! wasActive)
        {
            velocityNow = newVelocity; // a fresh note starts at its own velocity
            velocityCurve = velocityCurveTarget;
        }
        targetPitch = (float) newNote;
        pitch = glideFrom >= 0.0f ? glideFrom : targetPitch;
        keyDown = true;
        sustained = false;

        if (! wasActive)
        {
            // A free voice starts from nothing: its filter envelope too, even if it was still
            // letting go after the amp had finished (or a used voice would start brighter)
            filterEnv.kill();
            // Each note gets its own stretch of noise, picked by its number: how long the noise ran
            // before (which depends on the host's buffer size) never matters
            noiseSource = Random (0x85ebca6bu * (++noiseStarts * 16u + noiseIndex + 1u));
            noiseTone.reset();
            for (auto& l : ladder)
                l.reset();
            for (auto& s : svf)
                s.reset();
            snapCopyGains = true;
            stereoFilters = false;
            filterMode = -1;
            modeFade = 1.0f;
        }

        if (resetPhase)
        {
            // Mono: one oscillator starts at the same point every time (punchy). Poly: each note
            // starts at a random point, like a Juno's free-running DCOs, so a chord played at
            // once doesn't line its waves up into one big spike. A stack always starts
            // scattered, so its copies don't line up and cancel each other.
            for (int i = 0; i < 4; ++i)
                osc[i].reset (stack == 1 && i == 0 && ! poly ? 0.0f : random.unipolar());
        }

        if (retrigger)
        {
            ampEnv.noteOn();
            filterEnv.noteOn();
            pitchEnv.trigger();
        }
    }

    void Voice::slideTo (int newNote, float)
    {
        note = newNote;
        targetPitch = (float) newNote;
        keyDown = true;
        sustained = false;
    }

    void Voice::steal (int newNote, float newVelocity, float glideFrom, int stack, int fadeSamples)
    {
        if (! isActive())
        {
            start (newNote, newVelocity, glideFrom, true, true, stack, true);
            return;
        }
        if (stealLeft <= 0) // (a second steal during the fade just changes which note comes next)
        {
            stealLength = std::max (1, fadeSamples);
            stealLeft = stealLength;
        }
        pendingNote = newNote;
        pendingVelocity = newVelocity;
        pendingGlide = glideFrom;
        pendingStack = stack;
        // From now on this voice answers to the new note (its key, the pedal)
        note = newNote;
        keyDown = true;
        sustained = false;
    }

    void Voice::fadeOutForSteal (int fadeSamples)
    {
        if (! isActive())
            return;
        if (stealLeft <= 0)
        {
            stealLength = std::max (1, fadeSamples);
            stealLeft = stealLength;
        }
        pendingNote = -1; // nothing comes after the fade
        note = -1;
        keyDown = false;
        sustained = false;
    }

    void Voice::startStolenNote()
    {
        stealLeft = 0;
        if (pendingNote < 0) // it was only fading out
        {
            kill();
            return;
        }
        const auto wasKeyDown = keyDown, wasSustained = sustained;
        kill(); // silent now: the new note starts from nothing, like on a free voice
        start (pendingNote, pendingVelocity, pendingGlide, true, true, pendingStack, true);
        // The key (or the pedal) may have let go during the fade
        if (! wasKeyDown && ! wasSustained)
            release();
        else if (! wasKeyDown)
        {
            keyDown = false;
            sustained = true;
        }
    }

    void Voice::release()
    {
        if (stealLeft > 0) // fading for a steal: the new note will start and then let go
        {
            keyDown = false;
            sustained = false;
            return;
        }
        keyDown = false;
        sustained = false;
        ampEnv.noteOff();
        filterEnv.noteOff();
    }

    void Voice::fadeOut()
    {
        stealLeft = 0; // a steal in progress is called off: everything stops
        release();
        fastFade = true;
        note = -1;
    }

    void Voice::kill()
    {
        stealLeft = 0;
        ampEnv.kill();
        filterEnv.kill();
        keyDown = false;
        sustained = false;
        note = -1;
    }

    void Voice::renderSources (int numSamples, const VoiceChunk& c, VoiceWork& w, int from)
    {
        // Take the envelope times from the engine, keeping where each envelope is
        ampEnv.attackCoef = c.ampTemplate.attackCoef;
        ampEnv.decayCoef = c.ampTemplate.decayCoef;
        ampEnv.releaseCoef = c.ampTemplate.releaseCoef;
        ampEnv.sustain = c.ampTemplate.sustain;
        filterEnv.attackCoef = c.filterTemplate.attackCoef;
        filterEnv.decayCoef = c.filterTemplate.decayCoef;
        filterEnv.releaseCoef = c.filterTemplate.releaseCoef;
        filterEnv.sustain = c.filterTemplate.sustain;
        pitchEnv.coef = c.pitchEnvCoef;
        if (fastFade)
            ampEnv.releaseCoef = c.fastReleaseCoef;
        noiseTone.g = c.noiseToneG;

        float copyRatio[4];
        for (int s = 0; s < 4; ++s)
            copyRatio[s] = c.detuneRatio[s] * (1.0f + c.vintageStart * 0.0012f * copyDrift[s]);

        // Stack copies: where each one's level is heading. Copies that were just switched off
        // keep playing until they've faded out.
        float targetLeft[4], targetRight[4];
        for (int s = 0; s < 4; ++s)
        {
            const auto on = s < c.stack;
            targetLeft[s] = on ? c.panLeft[s] * c.stackGain : 0.0f;
            targetRight[s] = on ? c.panRight[s] * c.stackGain : 0.0f;
        }
        if (snapCopyGains)
        {
            std::copy (targetLeft, targetLeft + 4, copyGainLeft);
            std::copy (targetRight, targetRight + 4, copyGainRight);
            snapCopyGains = false;
        }
        int copies = c.stack;
        for (int s = c.stack; s < 4; ++s)
        {
            if (copyGainLeft[s] > 1.0e-5f || copyGainRight[s] > 1.0e-5f)
                copies = s + 1;
            else
                copyGainLeft[s] = copyGainRight[s] = 0.0f;
        }

        // A stack spreads the copies left and right, so each side needs its own filter from now on
        if (c.stack > 1 && ! stereoFilters)
        {
            ladder[1] = ladder[0];
            svf[1] = svf[0];
            stereoFilters = true;
        }

        // The filter type changed: fade from the old type to the new one. Another change during
        // a fade waits until the fade has finished.
        if (filterMode < 0)
        {
            filterMode = c.filterMode;
            modeFade = 1.0f;
        }
        else if (c.filterMode != filterMode && modeFade >= 1.0f)
        {
            if ((filterMode == 0) != (c.filterMode == 0))
            {
                // The other kind of filter starts from rest
                if (c.filterMode == 0)
                    for (auto& f : ladder)
                        f.reset();
                else
                    for (auto& f : svf)
                        f.reset();
            }
            fadeFromMode = filterMode;
            filterMode = c.filterMode;
            modeFade = 0.0f;
        }

        ladderRuns = filterMode == 0 || (modeFade < 1.0f && fadeFromMode == 0);
        svfRuns = filterMode != 0 || (modeFade < 1.0f && fadeFromMode != 0);

        // First everything that has to go one sample at a time: wander, glides and envelopes
        const auto invRate = 1.0f / c.sampleRate;
        ChunkArray wandering, pitches, velocities, curves, pitchEnvs, filterEnvs, amps;
        for (int i = from; i < numSamples; ++i)
        {
            // Slow analogue wander
            wanderTime -= invRate;
            if (wanderTime <= 0.0f)
            {
                wanderTarget = random.bipolar();
                wanderTime = 0.1f + (float) (random.next() % 900) / 3000.0f;
            }
            wander += (wanderTarget - wander) * c.wanderCoef;
            wandering[i] = wander;
        }

        // Glides that have arrived (closer than anyone could hear) stay put
        if (c.glideCoef <= 0.0f || std::abs (pitch - targetPitch) < 1.0e-5f)
        {
            pitch = targetPitch;
            std::fill (pitches + from, pitches + numSamples, pitch);
        }
        else
            for (int i = from; i < numSamples; ++i)
                pitches[i] = pitch = targetPitch + (pitch - targetPitch) * c.glideCoef;

        if (std::abs (velocityNow - velocity) < 1.0e-6f && std::abs (velocityCurve - velocityCurveTarget) < 1.0e-6f)
        {
            velocityNow = velocity;
            velocityCurve = velocityCurveTarget;
            std::fill (velocities + from, velocities + numSamples, velocityNow);
            std::fill (curves + from, curves + numSamples, velocityCurve);
        }
        else
            for (int i = from; i < numSamples; ++i)
            {
                velocities[i] = velocityNow += (velocity - velocityNow) * c.velocityCoef;
                curves[i] = velocityCurve += (velocityCurveTarget - velocityCurve) * c.velocityCoef;
            }

        pitchEnv.render (pitchEnvs, from, numSamples);
        filterEnv.render (filterEnvs, from, numSamples);
        ampEnv.render (amps, from, numSamples);
        if (stealLeft > 0) // fading out for a steal: a quick curve down, no corner at the end
            for (int i = from; i < numSamples && stealLeft > 0; ++i)
            {
                const auto gain = (float) stealLeft / (float) stealLength;
                amps[i] *= gain * gain;
                --stealLeft; // at 0, renderVoices starts the new note right here
            }

        // Then the sums that can go four at a time: the pitch, the cutoff and the level
        const F4 one (1.0f), drift (0.07f * driftPitch);
        const F4 hzToStep (440.0f * invRate), maxCutoff (std::min (20000.0f, 0.42f * c.sampleRate));
        ChunkArray steps;
        for (int i = from; i < numSamples; i += 4)
        {
            const auto vintage = F4::load (c.vintage + i);
            const auto notePitch = F4::load (pitches + i);
            const auto semis = notePitch + F4::load (c.pitch + i) + F4::load (pitchEnvs + i) * c.pitchEnvSemis.four (i)
                               + vintage * (drift + F4 (0.06f) * F4::load (wandering + i));
            (hzToStep * exp2 ((semis - F4 (69.0f)) * F4 (1.0f / 12.0f))).store (steps + i);

            const auto velocityAt = F4::load (velocities + i);
            const auto cutoffOct = F4::load (c.cutoffOct + i)
                                   + F4::load (c.keyTrack + i) * ((notePitch - F4 (60.0f)) * F4 (1.0f / 12.0f)) // follows the glide
                                   + F4::load (c.filterEnvOct + i) * F4::load (filterEnvs + i)
                                   + F4::load (c.filterVelOct + i) * (velocityAt - one)
                                   + vintage * F4 (0.25f * driftCutoff);
            // (in octaves: 16 Hz to about 32 kHz, before the exact limits, so the maths can't overflow)
            const auto hz = min (max (exp2 (min (max (cutoffOct, F4 (3.0f)), F4 (15.0f))), F4 (16.0f)), maxCutoff);
            const auto g = tanUpTo1p5 (hz * F4 (pi * invRate));
            if (ladderRuns)
            {
                const auto G = g / (one + g);
                const auto G2 = G * G;
                G.store (w.ladderG + i);
                (one / (one + F4::load (c.ladderK + i) * (G2 * G2))).store (w.ladderSolve + i);
            }
            if (svfRuns)
            {
                g.store (w.svfG + i);
                (one / (one + g * (g + F4::load (c.svfK + i)))).store (w.svfSolve + i);
            }

            const auto ampVel = F4::load (c.ampVel + i);
            const auto velocityGain = one - ampVel + ampVel * F4::load (curves + i);
            (F4::load (amps + i) * velocityGain * F4::load (c.tremolo + i) * F4::load (c.makeup + i)).store (w.amp + i);
        }

        // The oscillators, each Stack copy fading to its own place in the stereo field
        std::fill (w.left + from, w.left + numSamples + 4, 0.0f);
        auto* right = stereoFilters ? w.right.data : nullptr; // (one copy sits in the middle: both sides are the same)
        if (stereoFilters)
            std::fill (w.right + from, w.right + numSamples + 4, 0.0f);
        ChunkArray lows;
        std::fill (lows + from, lows + numSamples + 4, 0.0f);

        ChunkArray gainLeft, gainRight;
        auto fadeTo = [&] (float& gain, float target, float* out) {
            if (std::abs (gain - target) < 1.0e-6f)
            {
                gain = target;
                std::fill (out + from, out + numSamples, gain);
            }
            else
                for (int i = from; i < numSamples; ++i)
                    out[i] = gain += (target - gain) * c.copyGainCoef;
        };
        for (int s = 0; s < copies; ++s)
        {
            fadeTo (copyGainLeft[s], targetLeft[s], gainLeft);
            fadeTo (copyGainRight[s], targetRight[s], gainRight);
            osc[s].render (from, numSamples, steps, copyRatio[s], c.duty, c.sawOn ? c.sawLevel.data : nullptr,
                           c.pulseOn ? c.pulseLevel.data : nullptr, c.subOn ? c.subLevel.data : nullptr,
                           gainLeft, gainRight, w.left, right, s == 0 ? lows.data : nullptr);
        }

        if (c.noiseOn)
            for (int i = from; i < numSamples; ++i)
                lows[i] += noiseTone.process (noiseSource.bipolar()) * c.noiseLevel[i] * c.noiseScale;

        // The sub and noise go in the middle; then the filter drive
        if (c.subOn || c.noiseOn)
            for (int i = from; i < numSamples; i += 4)
            {
                const auto low = F4::load (lows + i) * F4 (0.7071f);
                (F4::load (w.left + i) + low).store (w.left + i);
                if (stereoFilters)
                    (F4::load (w.right + i) + low).store (w.right + i);
            }
    }

    void Voice::addFilterLanes (VoiceWork& w, FilterLane* ladders, int& ladderCount, FilterLane* svfs, int& svfCount)
    {
        for (int side = 0; side < (stereoFilters ? 2 : 1); ++side)
        {
            const float* in = side == 0 ? w.left : w.right;
            if (ladderRuns)
                ladders[ladderCount++] = { in, w.ladderG, w.ladderSolve, ladder[side].s, w.ladderOut[side], nullptr, nullptr };
            if (svfRuns)
                svfs[svfCount++] = { in, w.svfG, w.svfSolve, svf[side].ic, w.low[side], w.band[side], w.high[side] };
        }
    }

    void Voice::finish (float* left, float* right, int numSamples, const VoiceChunk& c, const VoiceWork& w, int from)
    {
        auto pick = [&] (int mode, int side) -> const float* {
            return mode == 0 ? w.ladderOut[side] : mode == 1 ? w.low[side] : mode == 2 ? w.band[side] : w.high[side];
        };
        const auto sides = stereoFilters ? 2 : 1;
        ChunkArray out[2];

        if (modeFade < 1.0f) // switching filter type: crossfade from the old one to the new one
        {
            auto fade = modeFade;
            for (int i = from; i < numSamples; ++i)
            {
                for (int side = 0; side < sides; ++side)
                {
                    const auto before = pick (fadeFromMode, side)[i];
                    out[side][i] = (before + (pick (filterMode, side)[i] - before) * fade) * w.amp[i];
                }
                fade = std::min (1.0f, fade + c.modeFadeStep);
            }
            modeFade = fade;
        }
        else
            for (int side = 0; side < sides; ++side)
            {
                const auto* filtered = pick (filterMode, side);
                for (int i = from; i < numSamples; i += 4)
                    (F4::load (filtered + i) * F4::load (w.amp + i)).store (out[side] + i);
            }

        const float* outLeft = out[0];
        const float* outRight = out[sides - 1];
        // A voice that has gone bad (NaN or infinity) stops now and adds nothing more, rather than
        // poisoning everything after it
        auto bad = false;
        for (int i = from; i < numSamples; i += 4)
            bad = bad || anyBad (F4::load (outLeft + i)) || anyBad (F4::load (outRight + i));
        for (int i = from; bad && i < numSamples; ++i) // (rare: find exactly where)
        {
            if (! (isFiniteBits (outLeft[i]) && isFiniteBits (outRight[i])))
            {
                kill();
                for (auto& f : ladder)
                    f.reset();
                for (auto& f : svf)
                    f.reset();
                noiseTone.reset();
                for (auto& o : osc)
                    o.reset (0.0f);
                pitch = targetPitch;
                velocityNow = velocityCurve = 1.0f;
                numSamples = i;
            }
        }
        for (int i = from; i < numSamples; ++i)
        {
            left[i] += outLeft[i];
            right[i] += outRight[i];
        }
    }

    //==============================================================================
    void SynthEngine::prepare (double newSampleRate, int maxBlockSize)
    {
        sampleRate = newSampleRate;
        osOrder = sampleRate > 120000.0 ? 0 : sampleRate > 60000.0 ? 1 : 2;
        osFactor = 1 << osOrder;
        chunkSize = 16 * osFactor;
        osRate = (float) (sampleRate * osFactor);
        stealFadeSamples = (int) std::lround (0.003 * osRate);
        maxBlock = 512;
        juce::ignoreUnused (maxBlockSize);

        oversampler = std::make_unique<juce::dsp::Oversampling<float>> (
            2, osOrder, juce::dsp::Oversampling<float>::filterHalfBandPolyphaseIIR, true, false);
        oversampler->initProcessing ((size_t) maxBlock);

        mix.setSize (2, maxBlock);
        // The oversampler owns the buffer the voices play into, and it never moves. Ask for it once:
        // turning silence into more silence every block would only cost time.
        mix.clear();
        juce::dsp::AudioBlock<float> whole (mix.getArrayOfWritePointers(), 2, (size_t) maxBlock);
        auto os = oversampler->processSamplesUp (whole);
        osLeft = os.getChannelPointer (0);
        osRight = os.getChannelPointer (1);
        jassert (chunkSize <= maxChunk);

        for (int i = 0; i < voiceSlots; ++i)
            voices[i].prepare (i);
        heldKeys.reserve (128);

        // The knob smoothers: 15 ms, worked out per sample and applied per chunk with ramps
        smoothPerSample = std::exp (-1.0f / (0.015f * osRate));
        smoothChunk = std::pow (smoothPerSample, (float) chunkSize);
        bendPerSample = std::exp (-1.0f / (0.005f * osRate));
        lfoSmooth.setCutoff (300.0f, osRate);
        driveSoundDb.setTime (0.02f, osRate);

        // What only depends on the sample rate
        chunk.sampleRate = osRate;
        chunk.noiseScale = 1.4f * std::sqrt (osRate / 96000.0f);
        OnePoleLowpass noiseTone;
        noiseTone.setCutoff (9000.0f, osRate);
        chunk.noiseToneG = noiseTone.g;
        chunk.copyGainCoef = 1.0f - std::exp (-1.0f / (0.004f * osRate));
        chunk.modeFadeStep = 1.0f / (0.01f * osRate);
        chunk.wanderCoef = 1.0f - std::exp (-12.0f / osRate);
        chunk.velocityCoef = 1.0f - std::exp (-1.0f / (0.003f * osRate));
        chunk.fastReleaseCoef = std::exp (-4.6f / (0.005f * osRate));
        chunkSettingsKnown = false; // everything else is worked out again on the first chunk
        driveAmount.setTime (0.02f, osRate);
        driveMix.setTime (0.02f, osRate);
        hpfKnob.setTime (0.015f, osRate);
        driveToneKnob.setTime (0.015f, osRate);

        reset();
    }

    void SynthEngine::reset()
    {
        for (auto& v : voices)
            v.kill();
        heldKeys.clear();
        sustainPedal = false;
        modWheel = 0.0f;
        bendTarget = 0.0f;
        bend.reset (0.0f);
        lastPitch = -1.0f;
        previousChord.count = currentChord.count = 0;
        lastNoteOnTime = -1000000;
        if (oversampler)
            oversampler->reset();
        for (auto& h : hpf)
            h.reset();
        for (auto& t : driveTone)
            t.reset();
        for (auto& c : driveClip)
            c.reset();
        quiet = false;
        firstChunk = true;
        firstSlice = true;
        lfoBlend = 1.0f;
        lastLfoShape = -1;
        lastLfoCycle = -1.0;
        tunedHpf = tunedDriveTone = -1.0f;
    }

    int SynthEngine::activeVoiceCount() const
    {
        int count = 0;
        for (auto& v : voices)
            if (v.isSounding())
                ++count;
        return count;
    }

    void SynthEngine::process (juce::AudioBuffer<float>& buffer, const juce::MidiBuffer& midi,
                               const EngineParams& params, const TempoInfo& tempo)
    {
        const auto numSamples = buffer.getNumSamples();
        const auto numChannels = buffer.getNumChannels();
        blockTempo = tempo;

        // A block with no samples can still carry notes; never lose them
        if (numSamples == 0)
        {
            eventTime = sampleClock;
            for (const auto metadata : midi)
                handleMidi (metadata.getMessage(), params);
            return;
        }

        if (params.voiceMode != lastVoiceMode)
        {
            changeVoiceMode (params);
        }

        for (int start = 0; start < numSamples; start += maxBlock)
        {
            const auto length = std::min (maxBlock, numSamples - start);
            blockStartSample = start;
            processSlice (start, length, midi, params, start + length >= numSamples);
            sampleClock += length;

            // Leave plenty of headroom: 8 voices of stacked saws add up fast
            mix.applyGain (0, length, outputGain);
            if (numChannels >= 2)
            {
                buffer.copyFrom (0, start, mix, 0, 0, length);
                buffer.copyFrom (1, start, mix, 1, 0, length);
                for (int ch = 2; ch < numChannels; ++ch)
                    buffer.clear (ch, start, length);
            }
            else if (numChannels == 1)
            {
                buffer.copyFrom (0, start, mix.getReadPointer (0), length, 0.5f);
                buffer.addFrom (0, start, mix, 1, 0, length, 0.5f);
            }
        }
    }

    void SynthEngine::processSlice (int start, int numSamples, const juce::MidiBuffer& midi, const EngineParams& params, bool lastSlice)
    {
        juce::dsp::AudioBlock<float> block (mix.getArrayOfWritePointers(), 2, (size_t) numSamples);
        const auto osLength = numSamples * osFactor;
        std::fill (osLeft, osLeft + osLength, 0.0f);
        std::fill (osRight, osRight + osLength, 0.0f);
        auto playing = std::any_of (std::begin (voices), std::end (voices), [] (const Voice& v) { return v.isActive(); });

        int cursor = 0;
        for (const auto metadata : midi)
        {
            auto position = metadata.samplePosition - start;
            if (position < 0)
                continue;
            if (position >= numSamples)
            {
                if (! lastSlice)
                    break;
                position = numSamples - 1; // past the end of the block: play it at the end, never drop it
            }
            position = std::max (position, cursor);
            renderVoices (cursor * osFactor, position * osFactor, params);
            cursor = position;
            eventTime = sampleClock + position;
            handleMidi (metadata.getMessage(), params);
            playing = playing || std::any_of (std::begin (voices), std::end (voices), [] (const Voice& v) { return v.isActive(); });
        }
        renderVoices (cursor * osFactor, numSamples * osFactor, params);

        // Nothing playing, and the filters below have gone quiet too (only the effects are still
        // ringing): there's nothing to filter
        if (! playing && quiet)
        {
            block.clear();
            firstSlice = true; // the knobs below jump to where they are when a note comes
            return;
        }

        // The high-pass filter and the drive run at the high rate too, so the drive stays clean
        const auto character = params.macroCharacter;
        const auto driveWanted = params.driveOn || character > 0.001f;
        const auto amountTarget = juce::jlimit (0.0f, 1.0f, (params.driveOn ? params.driveAmount : 0.0f) + 0.5f * character);
        if (firstSlice)
        {
            hpfKnob.reset (params.hpf);
            driveToneKnob.reset (params.driveTone);
            driveMix.reset (driveWanted ? 1.0f : 0.0f);
            driveSoundDb.reset (params.presetLevelDb);
            driveAmount.reset (amountTarget);
            firstSlice = false;
        }

        // Retune the two filters every 16 samples from knobs that glide every sample (only when
        // they've actually moved, so a still knob costs nothing)
        auto retune = [&] (int) {
            if ((filterClock++ & 15) != 0)
                return;
            if (std::abs (hpfKnob.value - tunedHpf) > 1.0e-6f)
            {
                tunedHpf = hpfKnob.value;
                // Off is 5 Hz, far below any note, and glides to and from the 20 Hz where the knob starts
                const auto hpfHz = Params::hpfIsOff (tunedHpf) ? 5.0f + 3000.0f * tunedHpf : Params::hpfHz (tunedHpf);
                for (auto& h : hpf)
                    h.setCutoff (hpfHz, osRate);
            }
            if (std::abs (driveToneKnob.value - tunedDriveTone) > 1.0e-6f)
            {
                tunedDriveTone = driveToneKnob.value;
                const auto toneHz = 1500.0f * std::pow (13.3f, tunedDriveTone);
                for (auto& t : driveTone)
                    t.setCutoff (toneHz, osRate);
            }
        };

        if (driveWanted || driveMix.value > 0.0001f)
        {
            float shapedFor = -1.0f, matchedFor = -1000.0f, gain = 1.0f, bias = 0.0f, makeup = 1.0f, offset = 0.0f;
            for (int i = 0; i < osLength; ++i)
            {
                hpfKnob.process (params.hpf);
                driveToneKnob.process (params.driveTone);
                retune (i);
                const auto mixAmount = driveMix.process (driveWanted ? 1.0f : 0.0f);
                const auto amount = driveAmount.process (amountTarget);
                if (amount != shapedFor) // (a still knob costs nothing)
                {
                    shapedFor = amount;
                    gain = 1.0f + 12.0f * std::pow (amount, 1.3f);
                    bias = 0.15f * amount;
                    offset = softClip (bias);
                    matchedFor = -1000.0f;
                }
                const auto soundDb = driveSoundDb.process (params.presetLevelDb);
                if (std::abs (soundDb - matchedFor) > 0.001f)
                {
                    matchedFor = soundDb;
                    makeup = driveMakeup (gain, soundRms (soundDb) * 3.0f); // (before the x0.33 headroom)
                }

                float x[2], driven[2];
                for (int ch = 0; ch < 2; ++ch)
                {
                    x[ch] = hpf[ch].process ((ch == 0 ? osLeft : osRight)[i]);
                    driven[ch] = driveTone[ch].process (driveClip[ch].process (x[ch] * gain + bias) - offset);
                }
                osLeft[i] = x[0] + (driven[0] * makeup - x[0]) * mixAmount;
                osRight[i] = x[1] + (driven[1] * makeup - x[1]) * mixAmount;
            }
        }
        else
        {
            for (int i = 0; i < osLength; ++i)
            {
                hpfKnob.process (params.hpf);
                driveToneKnob.process (params.driveTone);
                retune (i);
                osLeft[i] = hpf[0].process (osLeft[i]);
                osRight[i] = hpf[1].process (osRight[i]);
            }
        }

        oversampler->processSamplesDown (block);
        quiet = ! playing && mix.getMagnitude (0, numSamples) < 1.0e-8f;
    }

    void SynthEngine::renderVoices (int osStart, int osEnd, const EngineParams& params)
    {
        for (int pos = osStart; pos < osEnd; pos += chunkSize)
        {
            const auto length = std::min (chunkSize, osEnd - pos);
            prepareChunk (params, pos, length);

            Voice* together[voiceSlots];
            int count = 0;
            for (auto& voice : voices)
            {
                if (! voice.isActive())
                    continue;
                if (voice.isStealing() && voice.stealSamplesLeft() <= length)
                {
                    // The stolen note fades out, then the new one (if it waited) starts at that
                    // very sample: this voice's chunk is in two parts
                    auto* alone = &voice;
                    const auto from = voice.stealSamplesLeft();
                    renderTogether (&alone, 1, osLeft + pos, osRight + pos, from, 0);
                    voice.startStolenNote();
                    if (voice.isActive() && from < length)
                        renderTogether (&alone, 1, osLeft + pos, osRight + pos, length, from);
                    continue;
                }
                together[count++] = &voice;
            }
            renderTogether (together, count, osLeft + pos, osRight + pos, length, 0);
        }
    }

    void SynthEngine::renderTogether (Voice* const* list, int count, float* left, float* right, int length, int from)
    {
        if (length <= from)
            return;
        FilterLane ladders[voiceSlots * 2], svfs[voiceSlots * 2];
        int ladderCount = 0, svfCount = 0;
        for (int i = 0; i < count; ++i)
        {
            list[i]->renderSources (length, chunk, voiceWork[i], from);
            list[i]->addFilterLanes (voiceWork[i], ladders, ladderCount, svfs, svfCount);
        }
        LadderFilter::process (ladders, ladderCount, chunk.ladderK, chunk.ladderIn, from, length);
        SvfFilter::process (svfs, svfCount, chunk.svfK, chunk.svfIn, from, length);
        for (int i = 0; i < count; ++i)
            list[i]->finish (left, right, length, chunk, voiceWork[i], from);
    }

    void SynthEngine::prepareChunk (const EngineParams& p, int osPosition, int length)
    {
        const auto motion = p.macroMotion;

        const auto targetCutoff = std::log2 (p.cutoff) + p.macroTone * 3.0f;
        const auto targetPwm = juce::jlimit (0.0f, 1.0f, p.pwmDepth + 0.5f * motion);
        const auto targetLfoFilter = juce::jlimit (0.0f, 1.0f, p.lfoFilter + 0.5f * motion);
        const auto targetDrive = 1.0f + 5.0f * p.filterDrive * p.filterDrive;

        const auto targetVintage = juce::jlimit (0.0f, 1.0f, p.vintage + 0.5f * p.macroCharacter);
        if (firstChunk)
        {
            sCutoff.reset (targetCutoff);
            sReso.reset (p.resonance);
            sSaw.reset (p.sawLevel);
            sPulse.reset (p.pulseLevel);
            sSub.reset (p.subLevel);
            sNoise.reset (p.noiseLevel);
            sWidth.reset (p.pulseWidth);
            sPwm.reset (targetPwm);
            sDrive.reset (targetDrive);
            sEnvAmt.reset (p.filterEnv);
            sLfoFilter.reset (targetLfoFilter);
            sLfoAmp.reset (p.lfoAmp);
            sPitchEnv.reset (p.pEnvAmount);
            const auto [knobVibrato, wheelVibrato] = vibratoDepths (p, motion);
            sVibrato.reset (knobVibrato);
            sWheelVibrato.reset (wheelVibrato);
            sAmpVel.reset (p.ampVel);
            sKeyTrack.reset (p.keyTrack);
            sFilterVel.reset (p.filterVel);
            sVintage.reset (targetVintage);
            firstChunk = false;
        }

        auto fill = [length] (float* out, auto valueAt) {
            for (int i = 0; i < length; i += 4)
                valueAt (i).store (out + i);
        };
        auto fillRamp = [&] (float* out, const Ramp& ramp) { fill (out, [&] (int i) { return ramp.four (i); }); };

        const auto cutoffOct = smoothed (sCutoff, targetCutoff, length);
        const auto resoRamp = smoothed (sReso, p.resonance, length);
        fillRamp (chunk.ladderK, { 4.15f * resoRamp.start, 4.15f * resoRamp.step });
        fillRamp (chunk.svfK, { 2.0f * (1.0f - 0.985f * resoRamp.start), -2.0f * 0.985f * resoRamp.step });
        const auto saw = smoothed (sSaw, p.sawLevel, length), pulse = smoothed (sPulse, p.pulseLevel, length);
        const auto sub = smoothed (sSub, p.subLevel, length), noise = smoothed (sNoise, p.noiseLevel, length);
        chunk.sawOn = ! saw.isSilent (length);
        chunk.pulseOn = ! pulse.isSilent (length);
        chunk.subOn = ! sub.isSilent (length);
        chunk.noiseOn = ! noise.isSilent (length);
        fillRamp (chunk.sawLevel, saw);
        fillRamp (chunk.pulseLevel, pulse);
        fillRamp (chunk.subLevel, sub);
        fillRamp (chunk.noiseLevel, noise);
        const auto width = smoothed (sWidth, p.pulseWidth, length), pwm = smoothed (sPwm, targetPwm, length);
        const auto drive = smoothed (sDrive, targetDrive, length);
        fill (chunk.svfIn, [&] (int i) { return drive.four (i) * F4 (0.7f); });
        // Lost bass at high resonance is partly given back, so the ladder doesn't thin out
        fill (chunk.ladderIn, [&] (int i) { return drive.four (i) * (F4 (1.0f) + F4 (0.45f) * F4::load (chunk.ladderK + i)); });
        fill (chunk.makeup, [&] (int i) { return F4 (1.0f) / sqrt (drive.four (i)); });
        const auto envAmt = smoothed (sEnvAmt, p.filterEnv, length);
        fillRamp (chunk.filterEnvOct, { envAmt.start * 7.0f, envAmt.step * 7.0f });
        // The LFO's filter depth is curved (x^1.5); a ramp between the curved ends is close enough
        const auto lfoFilterStart = sLfoFilter.value * std::sqrt (std::max (0.0f, sLfoFilter.value)) * 4.0f;
        smoothed (sLfoFilter, targetLfoFilter, length);
        const auto lfoFilterEnd = sLfoFilter.value * std::sqrt (std::max (0.0f, sLfoFilter.value)) * 4.0f;
        const Ramp lfoFilterOct { lfoFilterStart, (lfoFilterEnd - lfoFilterStart) / (float) length };
        fillRamp (chunk.keyTrack, smoothed (sKeyTrack, p.keyTrack, length));
        const auto filterVel = smoothed (sFilterVel, p.filterVel, length);
        fillRamp (chunk.filterVelOct, { filterVel.start * 3.0f, filterVel.step * 3.0f });
        const auto lfoAmp = smoothed (sLfoAmp, p.lfoAmp, length);
        fillRamp (chunk.ampVel, smoothed (sAmpVel, p.ampVel, length));
        const auto vintage = smoothed (sVintage, targetVintage, length);
        chunk.vintageStart = vintage.start;
        fillRamp (chunk.vintage, vintage);

        // These only change when a knob does: the same settings as last time cost nothing
        const std::array<float, 13> settings { (float) p.stackVoices, p.detune, p.spread, p.glide, p.aAttack, p.aDecay, p.aSustain,
                                               p.aRelease, p.fAttack, p.fDecay, p.fSustain, p.fRelease, p.pEnvDecay };
        if (! chunkSettingsKnown || settings != chunkSettings)
        {
            chunkSettings = settings;
            chunkSettingsKnown = true;

            // The stack: copies spread evenly across the detune and the stereo field
            static const float positions[4][4] = {
                { 0.0f, 0.0f, 0.0f, 0.0f },
                { -0.5f, 0.5f, 0.0f, 0.0f },
                { -1.0f, 0.0f, 1.0f, 0.0f },
                { -1.0f, -1.0f / 3.0f, 1.0f / 3.0f, 1.0f },
            };
            chunk.stack = juce::jlimit (1, 4, p.stackVoices);
            const auto spreadCents = 40.0f * p.detune * std::sqrt (p.detune);
            for (int s = 0; s < 4; ++s)
            {
                const auto position = positions[chunk.stack - 1][s];
                chunk.detuneRatio[s] = std::exp2 (spreadCents * position / 1200.0f);
                const auto angle = (position * (chunk.stack > 1 ? p.spread : 0.0f) + 1.0f) * pi * 0.25f;
                chunk.panLeft[s] = std::cos (angle);
                chunk.panRight[s] = std::sin (angle);
            }
            chunk.stackGain = 1.0f / std::sqrt ((float) chunk.stack);

            const auto glideTime = Params::glideSeconds (p.glide);
            chunk.glideCoef = glideTime < 0.0005f ? 0.0f : std::exp (-3.0f / (glideTime * osRate));

            chunk.ampTemplate.setTimes (p.aAttack, p.aDecay, p.aSustain, p.aRelease, osRate);
            chunk.filterTemplate.setTimes (p.fAttack, p.fDecay, p.fSustain, p.fRelease, osRate);
            chunk.pitchEnvCoef = std::exp (-4.6f / (std::max (p.pEnvDecay, 0.001f) * osRate));
        }

        const auto pitchOffset = (float) (p.octave * 12 + p.tune);
        chunk.filterMode = p.filterMode;
        chunk.pitchEnvSemis = smoothed (sPitchEnv, p.pEnvAmount, length);

        // The LFO, either free in Hz or locked to the song
        const auto& tempo = blockTempo;
        double step;
        // A jump in the song glides over 8 ms (tight timing); a new shape over 30 ms; a new
        // division over 80 ms (the LFO lands somewhere else in its cycle), so they never click
        auto startBlend = [this] (float seconds) {
            lfoBlendFrom = lfoLast;
            lfoBlend = 0.0f;
            lfoBlendStep = 1.0f / (seconds * osRate);
        };
        if (lastLfoShape >= 0 && p.lfoShape != lastLfoShape)
            startBlend (0.03f);
        lastLfoShape = p.lfoShape;
        if (p.lfoSync)
        {
            // Bar-long divisions follow the time signature (a bar of 3/4 is 3 beats)
            const auto bars = p.lfoDivision == 0 ? 4 : p.lfoDivision == 1 ? 2 : p.lfoDivision == 2 ? 1 : 0;
            const auto cycleBeats = bars > 0 ? bars * tempo.beatsPerBar : Params::lfoDivisionBeats (p.lfoDivision);
            step = tempo.bpm / 60.0 / cycleBeats / osRate;
            const auto divisionChanged = lastLfoCycle > 0.0 && std::abs (cycleBeats - lastLfoCycle) > 1.0e-9;
            lastLfoCycle = cycleBeats;
            if ((tempo.isPlaying || tempo.hasOwnClock) && ! p.lfoRetrig)
            {
                const auto seconds = ((double) blockStartSample * osFactor + osPosition) / osRate;
                const auto ppq = tempo.ppqAt (seconds * sampleRate, tempo.bpm / 60.0 / sampleRate);
                // Bar cycles count from the bar number; note values from the song's start
                // (our own clock's bars simply start at beat 0). The bar number is the one the block
                // started in, so the cycle has to come from the whole position: a bar line can fall
                // anywhere inside the block.
                const auto position = bars > 0 && tempo.isPlaying ? (double) tempo.barCount * tempo.beatsPerBar + (ppq - tempo.barStartPpq) : ppq;
                // (a hair ahead, so a cycle that ends exactly on a sample always turns over at that sample:
                // rounding, and with it the buffer size, never decides)
                const auto cycles = position / cycleBeats + 1.0e-9;
                // (which cycle of the song this is, for the random shapes; before bar 1 they run free)
                const auto wholeCycles = tempo.isPlaying ? (long long) std::floor (cycles) : -1LL;
                if (lfo.setPhase (cycles, wholeCycles))
                    startBlend (divisionChanged ? 0.08f : 0.008f); // the song looped, jumped or started, or a new division
            }
        }
        else
        {
            step = (double) p.lfoRate / osRate;
            lfo.cycle = -1;
        }

        const auto bendStart = bend.value;
        bend.coef = std::pow (bendPerSample, (float) length);
        bend.process (bendTarget * p.bendRange);
        const auto bendStep = (bend.value - bendStart) / (float) length;
        // The knob's vibrato fades in with LFO Delay; what the mod wheel adds is there at once
        const auto [knobVibrato, wheelVibrato] = vibratoDepths (p, motion);
        const auto vibratoDepth = smoothed (sVibrato, knobVibrato, length);
        const auto wheelDepth = smoothed (sWheelVibrato, wheelVibrato, length);
        const auto blendStep = lfoBlendStep;

        for (int i = 0; i < length; ++i)
        {
            auto value = lfoSmooth.process (lfo.process (p.lfoShape, step));
            if (lfoBlend < 1.0f)
            {
                value = lfoBlendFrom + (value - lfoBlendFrom) * lfoBlend;
                lfoBlend = std::min (1.0f, lfoBlend + blendStep);
            }
            lfoLast = value;
            lfoWhole[i] = value;
            lfoBuffer[i] = value * lfo.fade;
        }

        // What the LFO moves, together with the knobs it moves around
        const Ramp bent { bendStart, bendStep };
        const F4 one (1.0f), half (0.5f), offset (pitchOffset);
        for (int i = 0; i < length; i += 4)
        {
            const auto lfoNow = F4::load (lfoBuffer + i);
            (offset + bent.four (i) + vibratoDepth.four (i) * lfoNow + wheelDepth.four (i) * F4::load (lfoWhole + i)).store (chunk.pitch + i);
            (cutoffOct.four (i) + lfoFilterOct.four (i) * lfoNow).store (chunk.cutoffOct + i);
            (one - lfoAmp.four (i) * half * (one - lfoNow)).store (chunk.tremolo + i);
            const auto widthNow = min (max (width.four (i) + pwm.four (i) * F4 (0.9f) * (half + half * lfoNow), F4 (0.0f)), F4 (0.95f));
            (half - F4 (0.45f) * widthNow).store (chunk.duty + i); // Params::pulseDuty
        }
    }

    Ramp SynthEngine::smoothed (Smoother& smoother, float target, int length)
    {
        // Exactly what a per-sample smoother would do over `length` samples, then a straight line.
        // (A bad number that got in once is dropped, so it can't stay for ever.)
        if (! isFiniteBits (smoother.value))
            smoother.value = isFiniteBits (target) ? target : 0.0f;
        const auto start = smoother.value;
        smoother.coef = length == chunkSize ? smoothChunk : std::pow (smoothPerSample, (float) length);
        smoother.process (target);
        return { start, (smoother.value - start) / (float) length };
    }

    //==============================================================================
    void SynthEngine::handleMidi (const juce::MidiMessage& m, const EngineParams& params)
    {
        if (m.isNoteOn())
            noteOn (m.getNoteNumber(), m.getFloatVelocity(), params);
        else if (m.isNoteOff())
            noteOff (m.getNoteNumber(), params);
        else if (m.isPitchWheel())
            bendTarget = juce::jlimit (-1.0f, 1.0f, (float) (m.getPitchWheelValue() - 8192) / 8191.0f);
        else if (m.isControllerOfType (1))
            modWheel = (float) m.getControllerValue() / 127.0f;
        else if (m.isSustainPedalOn())
            sustainPedal = true;
        else if (m.isSustainPedalOff())
        {
            sustainPedal = false;
            for (auto& v : voices)
                if (v.sustained && ! v.keyDown)
                    v.release();
        }
        else if (m.isAllNotesOff() || m.isAllSoundOff())
            allNotesOff (m.isAllSoundOff());
        else if (m.isResetAllControllers())
            resetControllers();
    }

    // Poly, Mono or Legato was picked (by hand, or by a preset): the keys still held carry on in
    // the new mode. The old voices let go as usual while the new ones start.
    void SynthEngine::changeVoiceMode (const EngineParams& params)
    {
        const auto oneVoiceBoth = lastVoiceMode > 0 && params.voiceMode > 0;
        lastVoiceMode = params.voiceMode;
        if (oneVoiceBoth)
            return; // Mono and Legato only differ in how the next note starts
        for (auto& v : voices)
        {
            v.release();
            v.note = v.isActive() ? -1 : v.note; // (it only rings out now: no key belongs to it)
        }
        if (heldKeys.empty())
            return;
        // (a copy: starting a note adds it to the list again)
        std::copy (heldKeys.begin(), heldKeys.end(), heldBefore.begin());
        const auto count = (int) heldKeys.size();
        heldKeys.clear();
        eventTime = sampleClock;
        const auto first = params.voiceMode == 0 ? std::max (0, count - maxVoices) : 0;
        for (int i = 0; i < count; ++i)
        {
            const auto& key = heldBefore[(size_t) i];
            if (params.voiceMode == 0 ? i >= first : i == count - 1)
                noteOn (key.note, key.velocity, params);
            else
                heldKeys.push_back (key);
            heldKeys.back().count = key.count;
        }
        for (auto& v : voices)
            if (v.keyDown)
                for (auto& key : heldKeys)
                    if (key.note == v.note)
                        v.keyCount = key.count;
    }

    // The key goes to the end of the list (the newest); held from two places, it counts twice
    void SynthEngine::holdKey (int note, float velocity)
    {
        int holds = 1;
        for (size_t i = 0; i < heldKeys.size(); ++i)
            if (heldKeys[i].note == note)
            {
                holds = heldKeys[i].count + 1;
                heldKeys.erase (heldKeys.begin() + (long) i);
                break;
            }
        if (heldKeys.size() < heldKeys.capacity())
            heldKeys.push_back ({ note, velocity, holds });
    }

    // True when nothing holds the key any more
    bool SynthEngine::letGoOfKey (int note)
    {
        for (size_t i = 0; i < heldKeys.size(); ++i)
            if (heldKeys[i].note == note)
            {
                if (--heldKeys[i].count > 0)
                    return false;
                heldKeys.erase (heldKeys.begin() + (long) i);
                break;
            }
        return true;
    }

    // All 8 voices are busy: which one gives way? The quietest that's been let go of; then the
    // oldest that only the pedal holds; then the oldest key, but never the lowest note (losing the
    // bass is what you'd notice most).
    Voice* SynthEngine::voiceToSteal()
    {
        Voice* best = nullptr;
        for (auto& v : voices)
            if (v.isSounding() && v.isReleasing() && (best == nullptr || v.level() < best->level()))
                best = &v;
        if (best != nullptr)
            return best;
        for (auto& v : voices)
            if (v.isSounding() && ! v.keyDown && (best == nullptr || v.startedAt < best->startedAt))
                best = &v;
        if (best != nullptr)
            return best;
        const Voice* lowest = nullptr;
        for (auto& v : voices)
            if (v.isSounding() && (lowest == nullptr || v.note < lowest->note))
                lowest = &v;
        for (auto& v : voices)
            if (v.isSounding() && &v != lowest && (best == nullptr || v.startedAt < best->startedAt))
                best = &v;
        return best;
    }

    std::pair<float, float> SynthEngine::vibratoDepths (const EngineParams& p, float motion) const
    {
        const auto knob = p.lfoPitch + 0.12f * motion;
        const auto fromKnob = Params::vibratoSemitones (juce::jlimit (0.0f, 1.0f, knob));
        const auto both = Params::vibratoSemitones (juce::jlimit (0.0f, 1.0f, knob + 0.5f * modWheel * p.modWheelVib));
        return { fromKnob, both - fromKnob };
    }

    void SynthEngine::resetControllers()
    {
        bendTarget = 0.0f;
        modWheel = 0.0f;
        sustainPedal = false;
        for (auto& v : voices)
            if (v.sustained && ! v.keyDown)
                v.release();
    }

    Voice* SynthEngine::findVoiceFor (int note)
    {
        for (auto& v : voices)
            if (v.isActive() && v.note == note)
                return &v;
        return nullptr;
    }

    void SynthEngine::noteOn (int note, float velocity, const EngineParams& p)
    {
        velocity = juce::jlimit (0.05f, 1.0f, velocity);

        // A new phrase (no keys down, none held by the pedal) restarts the LFO's delay and, with
        // Retrig, its wave. The arp's notes all count as one phrase: only its first note restarts it.
        // (keys really held, not voices: a sound can die away while its key is still down)
        bool anyKeyDown = ! heldKeys.empty();
        for (auto& v : voices)
            anyKeyDown = anyKeyDown || (v.isActive() && v.sustained);
        if (! anyKeyDown && ! (p.arpOn && p.arpWasRunning))
        {
            if (p.lfoRetrig)
            {
                lfoBlendFrom = lfoLast; // crossfade, so notes still ringing don't click
                lfoBlend = 0.0f;
                lfoBlendStep = 1.0f / (0.008f * osRate);
                lfo.restart();
            }
            lfo.triggerFade (p.lfoDelay, osRate);
        }

        const auto glideOn = Params::glideSeconds (p.glide) >= 0.0005f;
        const auto stack = juce::jlimit (1, 4, p.stackVoices);
        const auto wasHeld = ! heldKeys.empty();
        holdKey (note, velocity);

        if (p.voiceMode == 0)
        {
            auto* voice = findVoiceFor (note);
            // The same key again while it's still held (from a second source) counts twice, so
            // the first note-off doesn't cut a note that's still being held
            const auto holds = voice != nullptr && voice->keyDown ? voice->keyCount + 1 : 1;
            if (voice == nullptr)
            {
                int sounding = 0;
                Voice* free = nullptr;
                for (auto& v : voices)
                {
                    sounding += v.isSounding() ? 1 : 0;
                    if (free == nullptr && ! v.isActive())
                        free = &v;
                }
                if (sounding < maxVoices && free != nullptr)
                    voice = free;
                else
                {
                    auto* victim = voiceToSteal();
                    if (free != nullptr && victim != nullptr)
                    {
                        victim->fadeOutForSteal (stealFadeSamples); // it fades on its own voice...
                        voice = free;                               // ...and the new note starts now
                    }
                    else
                        voice = victim != nullptr ? victim : &voices[0]; // (no spare left: it waits for the fade)
                }
            }

            // Glide from the nearest note of the chord (or note) played before this one: notes
            // struck together are one chord, and never glide from each other
            if (eventTime - lastNoteOnTime > (long long) (0.03 * sampleRate))
            {
                previousChord = currentChord;
                currentChord.count = 0;
            }
            lastNoteOnTime = eventTime;
            const auto glideFrom = glideOn ? previousChord.nearestTo ((float) note) : -1.0f;
            currentChord.add ((float) note);
            if (voice->isActive() && voice->note != note)
                voice->steal (note, velocity, glideFrom, stack, stealFadeSamples); // all busy: fade, then start
            else
                voice->start (note, velocity, glideFrom, true, ! voice->isActive(), stack, true);
            voice->keyCount = holds;
            voice->startedAt = ++noteCounter;
        }
        else
        {
            const auto legato = p.voiceMode == 2;
            auto& voice = voices[0];
            for (int i = 1; i < voiceSlots; ++i)
                if (voices[i].isActive())
                    voices[i].release();

            if (voice.isStealing()) // (Poly was stealing it a moment ago: this note comes after the fade)
                voice.steal (note, velocity, -1.0f, stack, stealFadeSamples);
            else if (legato && wasHeld && voice.isActive() && ! voice.isReleasing())
                voice.slideTo (note, velocity);
            else
            {
                float glideFrom = -1.0f;
                if (glideOn && ! legato)
                    glideFrom = voice.isActive() ? voice.currentPitch() : lastPitch;
                voice.start (note, velocity, glideFrom, true, ! voice.isActive(), stack);
            }
            voice.startedAt = ++noteCounter;
        }

        lastPitch = (float) note;
    }

    void SynthEngine::noteOff (int note, const EngineParams& p)
    {
        const auto letGo = letGoOfKey (note);
        if (p.voiceMode == 0)
        {
            for (auto& v : voices)
                if (v.isActive() && v.note == note && v.keyDown)
                {
                    if (--v.keyCount > 0)
                        continue; // still held from somewhere else
                    if (sustainPedal)
                    {
                        v.keyDown = false;
                        v.sustained = true;
                    }
                    else
                        v.release();
                }
            return;
        }
        if (! letGo)
            return; // still held from somewhere else

        auto& voice = voices[0];
        if (! voice.isActive() || voice.note != note)
            return;

        if (! heldKeys.empty())
        {
            // Go back to the last key still held
            const auto back = heldKeys.back().note;
            const auto backVelocity = heldKeys.back().velocity;
            if (p.voiceMode == 2)
                voice.slideTo (back, backVelocity);
            else
            {
                const auto glideOn = Params::glideSeconds (p.glide) >= 0.0005f;
                voice.start (back, backVelocity, glideOn ? voice.currentPitch() : -1.0f, true, false,
                             juce::jlimit (1, 4, p.stackVoices));
            }
            lastPitch = (float) back;
        }
        else if (sustainPedal)
        {
            voice.keyDown = false;
            voice.sustained = true;
        }
        else
            voice.release();
    }

    void SynthEngine::allNotesOff (bool hard)
    {
        sustainPedal = false; // (the pedal's release may never come: the song stopped)
        // "Hard" (All Sound Off) is still a 5 ms fade: a cut to zero would click
        for (auto& v : voices)
        {
            if (v.isActive() && hard)
                v.fadeOut();
            else
                v.release();
        }
        heldKeys.clear();
    }
}
