#include "SynthEngine.h"
#include "../Params.h"

namespace dsp
{
    //==============================================================================
    void Voice::prepare (int index)
    {
        random = Random (0x9e3779b9u * (uint32_t) (index + 1));
        noiseSource = Random (0x85ebca6bu * (uint32_t) (index + 1));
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
        if (! wasActive)
        {
            velocityNow = newVelocity; // a fresh note starts at its own velocity
            velocityCurve = std::pow (newVelocity, 1.3f);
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

    float Voice::fastTan (float x)
    {
        if (x < 0.8f)
        {
            const auto x2 = x * x;
            return x * (1.0f + x2 * (0.333333f + x2 * (0.133333f + x2 * 0.053968f)));
        }
        return std::tan (std::min (x, 1.5f));
    }

    void Voice::render (float* left, float* right, int numSamples, const VoiceChunk& c, int from)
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
        noiseTone.setCutoff (9000.0f, c.sampleRate);

        float copyRatio[4];
        for (int s = 0; s < 4; ++s)
            copyRatio[s] = c.detuneRatio[s] * (1.0f + c.vintage.start * 0.0012f * copyDrift[s]);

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

        const auto curveTarget = std::pow (velocity, 1.3f);
        const auto noiseOn = c.noiseLevel.start > 0.0f || c.noiseLevel.end (numSamples) > 0.0f;
        const auto pulseOn = c.pulseLevel.start > 0.0f || c.pulseLevel.end (numSamples) > 0.0f;
        const auto subOn = c.subLevel.start > 0.0f || c.subLevel.end (numSamples) > 0.0f;
        const auto maxCutoff = std::min (20000.0f, 0.42f * c.sampleRate);
        const auto invRate = 1.0f / c.sampleRate;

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
            const auto vintage = c.vintage.at (i);
            const auto driftSemis = vintage * (0.07f * driftPitch + 0.06f * wander);

            if (c.glideCoef > 0.0f)
                pitch = targetPitch + (pitch - targetPitch) * c.glideCoef;
            else
                pitch = targetPitch;

            velocityNow += (velocity - velocityNow) * c.velocityCoef;
            velocityCurve += (curveTarget - velocityCurve) * c.velocityCoef;
            const auto keyOctaves = (pitch - 60.0f) * (1.0f / 12.0f); // follows the glide

            const auto lfoValue = c.lfo[i];
            const auto semis = pitch + c.pitchOffset + c.pitchMod[i] + pitchEnv.process() * c.pitchEnvSemis + driftSemis;
            const auto dt = 440.0f * std::exp2 ((semis - 69.0f) * (1.0f / 12.0f)) * invRate;

            const auto width = juce::jlimit (0.0f, 0.95f, c.pulseWidth.at (i) + c.pwmDepth.at (i) * 0.9f * (0.5f + 0.5f * lfoValue));
            const auto duty = Params::pulseDuty (width);
            const auto sawLevel = c.sawLevel.at (i), pulseLevel = c.pulseLevel.at (i);

            float l = 0.0f, r = 0.0f, low = 0.0f;
            for (int s = 0; s < copies; ++s)
            {
                float saw, pulse, sub;
                osc[s].process (dt * copyRatio[s], duty, saw, pulse, sub, pulseOn, subOn && s == 0);
                copyGainLeft[s] += (targetLeft[s] - copyGainLeft[s]) * c.copyGainCoef;
                copyGainRight[s] += (targetRight[s] - copyGainRight[s]) * c.copyGainCoef;
                const auto tone = saw * sawLevel + pulse * pulseLevel;
                l += tone * copyGainLeft[s];
                r += tone * copyGainRight[s];
                if (s == 0)
                    low = sub * c.subLevel.at (i);
            }

            if (noiseOn)
                low += noiseTone.process (noiseSource.bipolar()) * c.noiseLevel.at (i) * c.noiseScale;
            l += low * 0.7071f;
            r += low * 0.7071f;

            const auto env = filterEnv.process();
            const auto cutoffOct = c.cutoffOct.at (i) + c.keyTrack.at (i) * keyOctaves + c.filterEnvOct.at (i) * env
                                   + c.lfoFilterOct.at (i) * lfoValue + c.filterVelOct.at (i) * (velocityNow - 1.0f)
                                   + vintage * 0.25f * driftCutoff;
            const auto ladderK = c.ladderK.at (i), svfK = c.svfK.at (i), drive = c.drive.at (i);
            const auto hz = juce::jlimit (16.0f, maxCutoff, std::exp2 (cutoffOct));
            const auto g = fastTan (pi * hz * invRate);
            const auto makeup = 1.0f / std::sqrt (drive); // the drive's level back down, for both sides

            // One filter step for one side; while switching type, both types run and crossfade
            auto filterSide = [&] (int side, float x) {
                const auto fading = modeFade < 1.0f;
                float ladderOut = 0.0f, lowOut = 0.0f, bandOut = 0.0f, highOut = 0.0f;
                if (filterMode == 0 || (fading && fadeFromMode == 0))
                    ladderOut = ladder[side].process (x, g, ladderK, drive, makeup);
                if (filterMode != 0 || (fading && fadeFromMode != 0))
                    svf[side].processAll (x, g, svfK, drive, makeup, lowOut, bandOut, highOut);
                auto pick = [&] (int mode) { return mode == 0 ? ladderOut : mode == 1 ? lowOut : mode == 2 ? bandOut : highOut; };
                const auto now = pick (filterMode);
                if (! fading)
                    return now;
                const auto before = pick (fadeFromMode);
                return before + (now - before) * modeFade;
            };

            const auto yl = filterSide (0, l);
            const auto yr = stereoFilters ? filterSide (1, r) : yl;
            if (modeFade < 1.0f)
                modeFade = std::min (1.0f, modeFade + c.modeFadeStep);

            const auto ampVel = c.ampVel.at (i);
            const auto velocityGain = 1.0f - ampVel + ampVel * velocityCurve;
            const auto amp = ampEnv.process() * velocityGain * (1.0f - c.lfoAmp.at (i) * 0.5f * (1.0f - lfoValue));
            auto stealGain = 1.0f;
            if (stealLeft > 0) // fading out for a steal
            {
                stealGain = (float) stealLeft / (float) stealLength;
                stealGain *= stealGain; // a quick curve down, no corner at the end
                --stealLeft; // at 0, renderVoices starts the new note right here
            }
            const auto outLeft = yl * amp * stealGain, outRight = yr * amp * stealGain;
            // A voice that has gone bad (NaN or infinity) stops now and adds nothing, rather than
            // poisoning everything after it
            if (! (isFiniteBits (outLeft) && isFiniteBits (outRight)))
            {
                kill();
                for (auto& f : ladder)
                    f.reset();
                for (auto& f : svf)
                    f.reset();
                noiseTone.reset();
                velocityNow = velocityCurve = 1.0f;
                return;
            }
            left[i] += outLeft;
            right[i] += outRight;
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
        lfoBuffer.assign ((size_t) chunkSize, 0.0f);
        pitchModBuffer.assign ((size_t) chunkSize, 0.0f);

        for (int i = 0; i < voiceSlots; ++i)
            voices[i].prepare (i);
        heldNotes.reserve (128);
        heldVelocities.reserve (128);
        heldCounts.reserve (128);

        // The knob smoothers: 15 ms, worked out per sample and applied per chunk with ramps
        smoothPerSample = std::exp (-1.0f / (0.015f * osRate));
        smoothChunk = std::pow (smoothPerSample, (float) chunkSize);
        bendPerSample = std::exp (-1.0f / (0.005f * osRate));
        lfoSmooth.setCutoff (300.0f, osRate);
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
        heldNotes.clear();
        heldVelocities.clear();
        heldCounts.clear();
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
            allNotesOff (false);
            lastVoiceMode = params.voiceMode;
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
        block.clear();
        auto os = oversampler->processSamplesUp (block);
        os.clear();
        osLeft = os.getChannelPointer (0);
        osRight = os.getChannelPointer (1);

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
        }
        renderVoices (cursor * osFactor, numSamples * osFactor, params);

        // The high-pass filter and the drive run at the high rate too, so the drive stays clean
        const auto osLength = numSamples * osFactor;
        const auto character = params.macroCharacter;
        const auto driveWanted = params.driveOn || character > 0.001f;
        const auto amountTarget = juce::jlimit (0.0f, 1.0f, (params.driveOn ? params.driveAmount : 0.0f) + 0.5f * character);
        if (firstSlice)
        {
            hpfKnob.reset (params.hpf);
            driveToneKnob.reset (params.driveTone);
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
                const auto hpfHz = Params::hpfHz (tunedHpf);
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
            for (int i = 0; i < osLength; ++i)
            {
                hpfKnob.process (params.hpf);
                driveToneKnob.process (params.driveTone);
                retune (i);
                const auto mixAmount = driveMix.process (driveWanted ? 1.0f : 0.0f);
                const auto amount = driveAmount.process (amountTarget);
                const auto gain = 1.0f + 12.0f * std::pow (amount, 1.3f);
                const auto bias = 0.15f * amount;
                const auto makeup = 1.0f / (0.6f + 0.4f * std::sqrt (gain));
                const auto offset = softClip (bias);

                for (int ch = 0; ch < 2; ++ch)
                {
                    auto* data = ch == 0 ? osLeft : osRight;
                    const auto x = hpf[ch].process (data[i]);
                    const auto driven = driveTone[ch].process ((softClip (x * gain + bias) - offset) * makeup);
                    data[i] = x + (driven - x) * mixAmount;
                }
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
    }

    void SynthEngine::renderVoices (int osStart, int osEnd, const EngineParams& params)
    {
        for (int pos = osStart; pos < osEnd; pos += chunkSize)
        {
            const auto length = std::min (chunkSize, osEnd - pos);
            prepareChunk (params, pos, length);

            for (auto& voice : voices)
            {
                if (! voice.isActive())
                    continue;
                int from = 0;
                if (voice.isStealing() && voice.stealSamplesLeft() <= length)
                {
                    // The stolen note fades out, then the new one (if it waited) starts at that very sample
                    from = voice.stealSamplesLeft();
                    voice.render (osLeft + pos, osRight + pos, from, chunk);
                    voice.startStolenNote();
                    if (! voice.isActive())
                        continue;
                }
                if (from < length)
                    voice.render (osLeft + pos, osRight + pos, length, chunk, from);
            }
        }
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
            sAmpVel.reset (p.ampVel);
            sKeyTrack.reset (p.keyTrack);
            sFilterVel.reset (p.filterVel);
            sVintage.reset (targetVintage);
            firstChunk = false;
        }

        chunk.sampleRate = osRate;
        chunk.cutoffOct = smoothed (sCutoff, targetCutoff, length);
        const auto resoRamp = smoothed (sReso, p.resonance, length);
        chunk.ladderK = { 4.15f * resoRamp.start, 4.15f * resoRamp.step };
        chunk.svfK = { 2.0f * (1.0f - 0.985f * resoRamp.start), -2.0f * 0.985f * resoRamp.step };
        chunk.sawLevel = smoothed (sSaw, p.sawLevel, length);
        chunk.pulseLevel = smoothed (sPulse, p.pulseLevel, length);
        chunk.subLevel = smoothed (sSub, p.subLevel, length);
        chunk.noiseLevel = smoothed (sNoise, p.noiseLevel, length);
        chunk.pulseWidth = smoothed (sWidth, p.pulseWidth, length);
        chunk.pwmDepth = smoothed (sPwm, targetPwm, length);
        chunk.drive = smoothed (sDrive, targetDrive, length);
        const auto envAmt = smoothed (sEnvAmt, p.filterEnv, length);
        chunk.filterEnvOct = { envAmt.start * 7.0f, envAmt.step * 7.0f };
        // The LFO's filter depth is curved (x^1.5); a ramp between the curved ends is close enough
        const auto lfoFilterStart = std::pow (sLfoFilter.value, 1.5f) * 4.0f;
        smoothed (sLfoFilter, targetLfoFilter, length);
        const auto lfoFilterEnd = std::pow (sLfoFilter.value, 1.5f) * 4.0f;
        chunk.lfoFilterOct = { lfoFilterStart, (lfoFilterEnd - lfoFilterStart) / (float) length };
        chunk.keyTrack = smoothed (sKeyTrack, p.keyTrack, length);
        const auto filterVel = smoothed (sFilterVel, p.filterVel, length);
        chunk.filterVelOct = { filterVel.start * 3.0f, filterVel.step * 3.0f };
        chunk.lfoAmp = smoothed (sLfoAmp, p.lfoAmp, length);
        chunk.ampVel = smoothed (sAmpVel, p.ampVel, length);
        chunk.vintage = smoothed (sVintage, targetVintage, length);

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

        chunk.pitchOffset = (float) (p.octave * 12 + p.tune);
        chunk.filterMode = p.filterMode;
        chunk.noiseScale = 1.4f * std::sqrt (osRate / 96000.0f);
        chunk.copyGainCoef = 1.0f - std::exp (-1.0f / (0.004f * osRate));
        chunk.modeFadeStep = 1.0f / (0.01f * osRate);
        chunk.wanderCoef = 1.0f - std::exp (-12.0f / osRate);
        chunk.velocityCoef = 1.0f - std::exp (-1.0f / (0.003f * osRate));
        chunk.pitchEnvSemis = p.pEnvAmount;
        chunk.fastReleaseCoef = std::exp (-4.6f / (0.005f * osRate));

        const auto glideTime = Params::glideSeconds (p.glide);
        chunk.glideCoef = glideTime < 0.0005f ? 0.0f : std::exp (-3.0f / (glideTime * osRate));

        chunk.ampTemplate.setTimes (p.aAttack, p.aDecay, p.aSustain, p.aRelease, osRate);
        chunk.filterTemplate.setTimes (p.fAttack, p.fDecay, p.fSustain, p.fRelease, osRate);
        chunk.pitchEnvCoef = std::exp (-4.6f / (std::max (p.pEnvDecay, 0.001f) * osRate));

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
                // (our own clock's bars simply start at beat 0)
                const auto position = bars > 0 && tempo.isPlaying ? (double) (tempo.barCount % bars) * tempo.beatsPerBar + (ppq - tempo.barStartPpq) : ppq;
                if (lfo.setPhase (std::fmod (position / cycleBeats, 1.0)))
                    startBlend (divisionChanged ? 0.08f : 0.008f); // the song looped, jumped or started, or a new division
            }
        }
        else
        {
            step = (double) p.lfoRate / osRate;
        }

        const auto bendStart = bend.value;
        bend.coef = std::pow (bendPerSample, (float) length);
        bend.process (bendTarget * p.bendRange);
        const auto bendStep = (bend.value - bendStart) / (float) length;
        const auto vibratoAmount = juce::jlimit (0.0f, 1.0f, p.lfoPitch + 0.12f * motion + 0.5f * modWheel * p.modWheelVib);
        const auto vibrato = Params::vibratoSemitones (vibratoAmount);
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
            lfoBuffer[(size_t) i] = value;
            pitchModBuffer[(size_t) i] = bendStart + bendStep * (float) (i + 1) + vibrato * value;
        }
        chunk.lfo = lfoBuffer.data();
        chunk.pitchMod = pitchModBuffer.data();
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
        bool anyKeyDown = ! heldNotes.empty();
        for (auto& v : voices)
            anyKeyDown = anyKeyDown || v.keyDown || v.sustained;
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
                    // All 8 busy: take the quietest released note, or else the oldest
                    Voice* victim = nullptr;
                    for (auto& v : voices)
                        if (v.isSounding() && v.isReleasing() && (victim == nullptr || v.level() < victim->level()))
                            victim = &v;
                    if (victim == nullptr)
                        for (auto& v : voices)
                            if (v.isSounding() && (victim == nullptr || v.startedAt < victim->startedAt))
                                victim = &v;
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
            const auto wasHeld = ! heldNotes.empty();
            int holds = 1;
            for (size_t i = 0; i < heldNotes.size(); ++i)
                if (heldNotes[i] == note)
                {
                    holds = heldCounts[i] + 1;
                    heldNotes.erase (heldNotes.begin() + (long) i);
                    heldVelocities.erase (heldVelocities.begin() + (long) i);
                    heldCounts.erase (heldCounts.begin() + (long) i);
                    break;
                }
            heldNotes.push_back (note);
            heldVelocities.push_back (velocity);
            heldCounts.push_back (holds);

            auto& voice = voices[0];
            for (int i = 1; i < voiceSlots; ++i)
                if (voices[i].isActive())
                    voices[i].release();

            if (legato && wasHeld && voice.isActive())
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

        for (size_t i = 0; i < heldNotes.size(); ++i)
            if (heldNotes[i] == note)
            {
                if (--heldCounts[i] > 0)
                    return; // still held from somewhere else
                heldNotes.erase (heldNotes.begin() + (long) i);
                heldVelocities.erase (heldVelocities.begin() + (long) i);
                heldCounts.erase (heldCounts.begin() + (long) i);
                break;
            }

        auto& voice = voices[0];
        if (! voice.isActive() || voice.note != note)
            return;

        if (! heldNotes.empty())
        {
            // Go back to the last key still held
            const auto back = heldNotes.back();
            if (p.voiceMode == 2)
                voice.slideTo (back, heldVelocities.back());
            else
            {
                const auto glideOn = Params::glideSeconds (p.glide) >= 0.0005f;
                voice.start (back, heldVelocities.back(), glideOn ? voice.currentPitch() : -1.0f, true, false,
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
        // "Hard" (All Sound Off) is still a 5 ms fade: a cut to zero would click
        for (auto& v : voices)
            if (v.isActive())
            {
                if (hard)
                    v.fadeOut();
                else
                    v.release();
            }
        heldNotes.clear();
        heldVelocities.clear();
        heldCounts.clear();
    }
}
