# Dinyth: working notes

Dinyth is Matthew's psychedelic synth (VST3 + standalone): a Juno-style poly synth with a
Tame Impala-flavoured effects rack. Made from his PluginTemplate. Read before working on it.

V1 was built in the cloud in one go (17 Dec 2026) while he was out; he tests it in Waveform and
will come back with changes. He'd rather have fewer features done well; ideas go on the
"Coming soon" list in the user manual and below, not straight into the code.

## How Matthew works

- One step at a time; check with him before moving on. Short messages, short sentences.
- Claude writes the code in `D:\Plugin\Dinyth`, compile-checks what it can, runs what tests
  it can, and writes the commit message to `Builds\commit-msg.txt` (Builds is gitignored).
- The version comes from `VERSION`: raise it with every batch of changes he'll install. The window
  shows it with the commit it was built from (`BUILD_ID`; a + means uncommitted changes).
- `build.cmd` makes a Release build. Never have him play a Debug one: many times the CPU.
- Matthew quits Waveform, runs `.\build.cmd`, tests it in Waveform, then runs
  `git add -A`, `git commit -F Builds\commit-msg.txt`, `git push`.
- Claude checks the GitHub Actions run every 2 minutes after a push (unauthenticated API:
  60 calls an hour). Logs need sign-in; the "Show errors" step puts failures in annotations.
- Steps that are his (GitHub, installs, sign-ins, admin prompts) are flagged clearly.
- Commit messages end with Claude's Co-Authored-By and Claude-Session lines.

## Lessons from Melody Maker

- CI builds with MSVC, not clang-cl (clang-cl 20 can't compile the VS 2026 STL).
- Waveform locks the plugin file: quit it before building (build.ps1 checks).
- Local builds copy to `D:\Plugin\VST3`; a junction `C:\Program Files\Common Files\VST3\MelodyMaker-dev`
  points there, so Waveform finds every plugin built here.
- Anything saved that isn't a parameter: call `markChanged()` after changing it, and add a
  save-and-reopen test in `tests/StateTests.cpp`. (Melody Maker's melody once vanished on reopen.)
- Parameter IDs and choice lists are saved in projects: only ever append.
- `getProgramName` must not be empty (VST3 validator / pluginval).
- An instrument should be alone on its Waveform track: another instrument after it replaces its sound.
- A plugin that sends MIDI to the next plugin on the track needs `NEEDS_MIDI_OUTPUT TRUE`.
- Files are CRLF. From the Linux VM: edit with read-modify-write that keeps CRLF; never run
  git commands that write (they leave .lock files the VM can't delete); use
  `git --no-optional-locks` for reads.
- The VM can compile-check plugin code with g++ against the JUCE modules (-fsyntax-only), and
  run plain-code tests with g++ and juce_core.

## How Dinyth works (technical map)

Signal flow: MIDI -> `dsp/Arpeggiator` (rewrites MIDI when on) -> `dsp/SynthEngine`
(8 voices oversampled to about 176-192 kHz: 4x at 44.1/48k, 2x at 88.2/96k, none above 120k
(`osOrder`, set in prepare); global HPF and Drive at the same rate, then JUCE's IIR half-band
downsamplers, then x0.33 headroom) -> `dsp/FxChain` (Phaser, Juno Chorus, Tape, the preset's level, Delay, Plate
Reverb, Pump, 5 Hz DC blocker, Volume, look-ahead Limiter: 1.5 ms,
ceiling 0.966). The oversampler and limiter delays are reported to the host as latency
(`setLatencySamples` in prepareToPlay; a test checks it matches what you hear).

- `source/Params.h/.cpp`: every parameter (IDs, ranges, choice lists, the help-bar text and
  the short labels). Shared knob-to-value mappings live in `Params.h` (hpfHz, glideSeconds,
  pulseDuty, vibratoSemitones) so the DSP and the display agree.
- `source/dsp/EngineParams.h`: a plain copy of all settings, read once per block
  (`PluginProcessor::readParams`), plus `TempoInfo` (bpm, ppq, playing).
- `source/dsp/Simd.h`: `F4`, four floats at once (SSE2 on x64, plain code elsewhere), and
  `exp2`, `tanUpTo1p5`, `softClip` for it. One version of the maths on every PC, on purpose.
- A voice plays a chunk (64 samples or fewer) in three steps (`SynthEngine::renderTogether`):
  `Voice::renderSources` (envelopes, glides, then pitch/cutoff/level four samples at a time, then
  the oscillators), the filters for all voices together (`Filters.cpp`: a filter's samples must
  wait for each other, so eight voice-sides share the wait), and `Voice::finish`. What every
  voice shares (knob ramps, LFO, PWM) is worked out once in `prepareChunk`. Buffers are padded
  to fours (`ChunkArray`); padding is never heard. A voice sounds bit-for-bit the same whichever
  voices it shares the filters with.
- `source/dsp/SynthParts.h`: DCO (saw/pulse/sub, one phase; 4-sample B-spline BLEP corrections,
  `polyBlep4`, falling back to the 2-sample PolyBLEP only in wild pitch sweeps; a wave turned
  all the way down isn't worked out), the 4-pole TPT ladder
  with a soft clipper in the feedback (the clippers average what they take off between
  samples, `softClipSmooth`, and with the filter drive up, what's over about 30 kHz is turned down
  first, `soften`: the clipper would fold it back), the Cytomic SVF (12 dB low/band/high), the analogue-style
  ADSR (attack aims for 1.3; restarting never drops to 0), the pitch decay envelope.
- `source/dsp/SynthEngine.cpp`: voices, note handling (Poly steals the quietest released note,
  then the oldest one only the pedal holds, then the oldest key, never the lowest
  (`voiceToSteal`); Mono retriggers; Legato slides; `heldKeys` is every key down, sounding or not:
  phrases (glide, LFO delay) and Poly/Mono switches (`changeVoiceMode`) go by it, not by voices), glide (Poly: notes within 30 ms of each
  other are one chord; each glides from the nearest note of the chord before, never from its
  own chord), sustain pedal (with the arp on, the arp takes it: it keeps the keys let go of),
  bend, mod wheel, the
  global LFO (free or synced; locks to the song position when Waveform plays), Vintage drift,
  the Stack (1-4 copies, detune up to 40 cents, spread). Knob smoothers are per-sample exact
  and reach the voices as `Ramp`s across each 64-sample chunk (`SynthEngine::smoothed`). Macros are added on top of the knobs here and in FxChain (Tone: cutoff
  +-3 oct; Motion: LFO filter/PWM/vibrato; Space: delay+reverb even when off; Character:
  tape + drive + vintage).
- `source/dsp/Effects.cpp`: chorus (Juno-style BBD numbers from KR-106's docs: 3.5 ms centre,
  I 0.513 Hz +-0.5 ms, II 0.863 Hz +-1.1 ms; I+II is our fast shimmer), 6-stage phaser,
  tape wow/flutter, ping-pong delay, Dattorro plate (1997 lengths/taps, scaled from 29761 Hz).
- `source/PresetManager.*`, `source/FactoryPresets.cpp`: factory sounds (only the values that
  differ from Init; the last number of each is its hidden level in dB, for loudness matching),
  user presets as XML in Documents\Dinyth\Presets (*.dinyth, version 2 stores `level`),
  next/previous, Random (picks a kind of sound first). Measuring happens in the background
  (`PluginProcessor::Measurer`: a thread with a private copy of Dinyth, `measureWith` plays
  `LevelMeter::phrase()` at 48 kHz for the loudness, and an 8-note full-velocity chord three
  times (the notes' start points move its peak) for the headroom: the chord may peak at
  `LevelMeter::chordPeakDb` (-1.5 dB) at most; its 20 Hz timer applies the result): Random
  arrives when it's measured (a second or two; the button says "Making..."), a press while one is on
  its way waits for that one, and after the first press 3 are kept ready so the next arrive at once
  (`applyMeasurements`; `makeRandom` only makes one up; the settled sound is played 6 more times, because it
  varies from play to play; one that would be too quiet, too loud or too uneven is rolled
  again, up to 4 times), and is dropped if a preset or project was
  loaded since the press. Only loading a preset or Random sets the level: switching Voice mode
  or the arp never does (round 6 re-measured on those, which undid your own edits by up to
  24 dB; removed in round 7). A level from a file or project is checked
  (`PresetManager::safeLevel`: not a number = Init's, else -30..24 dB). Presets never touch
  the Volume knob: it's yours. The level is saved in projects as `presetLevel`. Loading, and reopening a project, is
  a seqlock (`changeSequence`): the audio thread hears the old sound or the new one, never a mix.
  Presets are told apart by what they are (factory index or file), not by name: a sound of yours
  can be called "Init" (`isCurrent`, `presetIsUser` in projects). Save asks before replacing.
- Undo/redo and the edited mark live in PresetManager: a `Snapshot` (knob positions, level, which
  preset) before every knob turn (gesture begin/end), preset load and Random. Volume is never
  part of it. Edited = the settings differ from `loadedPositions` (saved as `presetEdited`).
  History is per window session: opening a project clears it.
- `source/ui/`: Theme (colours), LookAndFeel, Controls (Knob, Segmented, Power, Choice,
  Panel, HelpHover), Views (Scope, EnvelopeView, LfoView, HelpBar), PresetBrowser, Pages.
  `PluginEditor` draws everything at 1100x720 and scales it to the window. The on-screen
  keyboard talks to the audio thread through lock-free queues (`KeyQueue`), both ways;
  `MainView`'s 30 Hz timer calls `updateKeyboardDisplay`. Callbacks that can arrive after the
  window has closed (the Save box) hold a `SafePointer`.
- `source/LevelMeter.h`: the loudness target (-21.5 dB), the test phrase and the loudest-300 ms
  measure, shared by the tests and Random.
- Tests (`tests/`): sound tests render every factory preset and check finite / peak <= 1 /
  not silent / no DC; every parameter at min and max; random sounds; arp; voices; state
  save/reopen; user preset round trip; every page draws. `DINYTH_RENDER_DIR` writes WAVs,
  `DINYTH_SCREENSHOT_DIR` writes page PNGs.
- `HostTests.cpp` ([host]): counts heap allocations inside processBlock (operator new, and
  malloc/realloc/calloc on Linux; must be 0; off in sanitizer builds), blocks bigger than
  prepared (over 8192 samples they're played in parts: `processPart`), MIDI floods (`MidiStore`),
  a real audio thread against a busy message thread ([threads], under TSan in CI), mono, 0-sample blocks, MIDI past the block end, re-prepare mid-note, playing
  without ppq; arp switched on while holding, 100% gate ties, LFO delay with the arp; the same
  key from two sources; a preset load and a project reopen interrupted half way; silent voices
  freed; idle CPU; the delay switched back on; sleeping never changes the sound (null test, with
  and without the sleep); bypass never leaves notes or echoes; NaN from the host, the effects or
  a voice never sticks; the on-screen keyboard both ways; and a chaos run.
- `LevelTests.cpp` ([levels]): every preset within 1 dB of the loudness target and never
  limited on the test phrase; an 8-note full-velocity chord limited by < 0.5 dB; Volume never
  moved by presets; no two presets near-copies; the four macros turned all the way on every preset; every preset but
  the organs answers to velocity; reported latency = measured; tail length covers the ringing.
  `[reference]` compares every preset with `tests/reference/presets.csv` (loudness, peak,
  brightness, limiting); `DINYTH_UPDATE_REFERENCE=1` rewrites it, only in a commit that says
  REFERENCE CHANGE.
- `TempoTests.cpp` ([tempo]): arp, synced LFO, delay and pump at 12 tempos, 4 sample rates and
  8 buffer sizes, plus loops, jumps, tempo changes and stop/start, and the song stopped (pump,
  LFO and arp follow your first key). `QualityTests.cpp` ([quality]): tuning, a click score for
  ~50 note events and knob/switch moves, the fine click finder (`stepDb`: any step more than
  60 dB under the sound fails; a test proves it catches a -50 dB step), voice steals, stuck
  notes, preset-to-preset clicks (under 1.5; Poly to Mono or back strikes the notes again, so 2.0 or more
  is fine only if old plus new notes explain it), same sound at every sample rate and buffer size, aliasing (a grid of drive, resonance and pitch: about -75 dB plain, -60 at full drive and 70% resonance), CPU (best of 3,
  < 10% of a core here for the heaviest patch; a plain extra note is about 0.25 to 0.35%) and fading tails. `DINYTH_VERBOSE=1` prints per-preset numbers.
- `SequenceTests.cpp` ([sequence]): bugs that need a sequence (held until silent then played again,
  pedal plus stealing, bypass mid-note, undo, typed values), and [model]: random playing against
  a small model of the keys and pedal: a held key always sounds, a key let go of never does. It
  shrinks a failure to the fewest steps; add each one it finds to `known`.
- `ScreenshotTests.cpp` ([editor]): pages draw, two windows, closing the window with the Save
  box open (needs a screen: CI's sanitizer job runs the tests under Xvfb; skipped without one).
- `StateTests.cpp` also checks every setting typed as text reads back the same, and
  `tests/reference/parameters.csv`: IDs, names, ranges, defaults and choices may only be
  added at the end (`DINYTH_UPDATE_PARAMETERS=1` adds new ones).
- CI: `build_and_test.yml` (Windows: build, tests, pluginval 10, installer) and `linux.yml`
  (GCC Release with the malloc counter, and ASan + UBSan; every test but CPU timing, under Xvfb;
  and TSan for the threaded test).

## Rules that keep it clean (learned the hard way, Dec 2026)

- Anything that can change mid-note must glide or crossfade: knobs via the chunk smoothers,
  Stack copies fade in/out (per-copy gains), filter type switches crossfade for 10 ms, chorus
  depth and tape age glide, velocity glides over 3 ms when a voice is retriggered, key
  tracking follows the glided pitch. A new knob that scales the sound needs a smoother too.
- But the first block after prepare starts exactly where the settings are (no fade-in from
  0): Volume, and every effect's wet/depth. Only later changes glide.
- Poly notes start their oscillator at a random point (like a Juno's free-running DCOs), so a
  chord struck at once doesn't stack its waves into one spike. Mono starts at the same point
  every time (punchy). Tests that time onsets use a square wave, which doesn't care.
- Stealing a voice (all 8 busy): the old note fades over 3 ms on its own voice
  (`fadeOutForSteal`) while the new one starts at once on one of 2 spare voices
  (`voiceSlots` = 10, `maxVoices` = 8 sounding). Only if both spares are busy fading does the
  new note wait for the fade (`Voice::steal`, `renderVoices` splits the chunk). The same key
  again just restarts its own voice.
- With the song stopped, Dinyth has its own clock (`TempoInfo::hasOwnClock`), shared by the
  arp, pump and synced LFO. It carries on from where the song stopped, and restarts (beat 1) on
  a key that starts the arp or the first key after silence, at that key's sample
  (`restartSample`), so it doesn't depend on the buffer size. LFO glides: song jumps 8 ms, a
  new shape 30 ms, a new division 80 ms.
- Sleeping (nothing playing for 1 s) only once the delay and reverb are empty (the delay: fed
  silence for as far back as its echoes reach; anything older is then treated as silence too);
  while asleep the effects' sweeps and the pump keep moving (`fx.skip`), so waking sounds
  exactly the same (a test compares with and without sleep).
- MIDI longer than 3 bytes (SysEx) is dropped on the way in: reading it as a MidiMessage
  would allocate.
- The arp and the synth both count how many places hold a key: hand over every count (arp on, arp
  off, Poly/Mono). Turning the arp off leaves the held chord playing.
- All Notes Off lets the sustain pedal go too: its release may never come once the song stops.
- What's random and follows the song (Random arp, synced Random LFO) is worked out from the song
  position, so an export matches what you heard.
- Tempo and song position are checked on the way in, like the settings.
- The block's bar number is where the block *started*: work a cycle out from the whole position
  (`barCount * beatsPerBar + ppq - barStartPpq`), never from the bar number alone. A cycle that ends
  exactly on a sample is nudged by 1e-9 so rounding can't decide.
- HPF Off is a 5 Hz filter (it glides to the 20 Hz where the knob starts), so sub bass is left alone.
- The reported tail uses the last tempo the host gave (60 BPM until then) and each effect's Mix. A
  song that slows down a lot after the host asked could ring past it.
- Bypass: 5 ms fade, then silence; coming back, voices stop at once (the output was silent), the arp lets go and
  the effects forget their tails.
- A free voice starts from nothing, filter envelope included (`filterEnv.kill()` in
  `Voice::start`), so a note sounds the same on a used voice as on a fresh one.
- NaN checks use `dsp::isFiniteBits` (looks at the bits), never `std::isfinite`: fast-maths
  builds (MSVC /fp:fast) may treat `std::isfinite` as always true.
- Bad numbers: settings from the host are checked (NaN becomes the default), a voice that goes
  bad stops and clears, the effects go silent and empty for a block if anything isn't finite,
  and the engine's smoothers drop a bad value.
- Timing tests measure from where the host hears it: after `getLatencySamples()`.
- Nothing may depend on the host's buffer size: per-sample or seconds-based clocks only (the
  Vintage wander counts seconds, not chunks).
- Per-sample coefficients must be converted for the sample rate (the reverb damping is tuned at
  48 kHz and converted). Noise has its own random stream and is scaled by sqrt(rate) so it
  sounds the same at 44.1, 48 and 96 kHz.
- The arp and pump count from the bar line (`TempoInfo::barStartOf`): in 7/8 the grid starts
  again at every bar. In 4/4 that's the same as counting from the start of the song.
- The arp re-lines its grid up when the song loops, jumps, starts or stops, and an all-notes-off
  (what a DAW sends on stop) stops it, held chord included. A note up to min(1/4 step, 30 ms)
  after a grid line starts at once; no two arp notes within 30 ms (a note just played stands in
  for the first step after a clock switch).
- Presets and Random set each parameter once, straight to its final value (`applyAll`): never
  reset to defaults first (the audio thread would hear Init for a block).
- A preset change never makes ringing echoes jump: the preset's level goes on before the delay and
  reverb, and turning their Mix up only lets more in (`MixSplit`). A test tries every preset.
- Each note's noise comes from its own number (`noiseStarts`), never from where the noise had got to:
  that depended on the host's buffer size.
- Drive and the tape's grit have a fixed makeup gain per sound (`driveMakeup`), worked out from the
  preset's hidden level: that says how loud the sound is. Never an automatic one that listens: that
  made held notes sink, depending on what was played before (round 10).
- The arp starts on the first key at once; if the rest of a strummed chord lands within 40 ms and
  shows that was the wrong note to start on, it swaps (`fixFirstNote`).
- The audio thread never allocates (HostTests checks it). The LFO, pump and delay crossfade
  instead of jumping; All Sound Off is a 5 ms fade, not a cut.
- Long times need double precision at 192 kHz: the LFO phase and the envelopes are doubles.
  Bar-long LFO cycles follow the host's time signature and bar count. VST3 hosts give no bar
  count: Dinyth counts bars itself while the song plays (`countedBars`), and only guesses from
  the position after a start or a jump.
- Switching the tape on goes over to it while it's in step with the dry sound, then lets its
  delay grow (`engaged`): fading from dry straight to late sound swishes (it dipped 23 dB).
- Known gaps: automation is read once per host block (JUCE gives one value per block), so a fast
  sweep is a little different at big buffer sizes. All Sound Off stops the voices but lets the
  delay and reverb ring: some DAWs send it on every stop. A key pressed twice counts twice (two
  sources can hold it), so a source that repeats a note-on without a note-off leaves it held.
  The tape's wobble is a moving delay that isn't reported as latency, by choice
  (reporting it would delay everyone): on average about 1 ms at the default Wow, about 5 ms at
  full Wow (peaks near 9 ms), more with the Character macro. Coming back from a bypass empties
  the reverb tank in one go (about 50k samples at 48 kHz, well under a millisecond). While asleep the engine's free LFO and the Vintage wander stand still (nothing is
  playing, so you can't hear it; the sleep null test turns Vintage off for that reason). The
  worst knob move in the fine click finder is the attack time cut short mid-attack (about -61.6 dB,
  limit -60): that one is how envelopes behave.

## Loudness

Factory presets are matched to -21.5 dB (loudest 300 ms of the test phrase, within 1 dB) by
their hidden level, leaving room for 8-note full-velocity chords without the limiter. Random
sounds are measured when made: never louder than the target, a sound with big chord peaks may
sit a little under it. After
changing a preset's sound, run `DINYTH_VERBOSE=1 Builds/Tests "Every preset sits at the same
loudness,A full 8-note chord*"`, move its level by (target - measured), check the chord test,
and regenerate the reference CSV (REFERENCE CHANGE).

## Review rounds

`docs/REVIEW.md`: how Dinyth is reviewed and improved (fresh reviewer each round with
`docs/review-prompt.md`, word for word; findings become failing tests first; pass marks only
get stricter; every score recorded unedited).

## Coming soon (not in V1)

Chord memory, second LFO / mod matrix, MIDI learn, A/B compare, preset search and tags,
more filter types, flanger and bitcrusher, a step sequencer, drag the arp out as MIDI, CLAP.
