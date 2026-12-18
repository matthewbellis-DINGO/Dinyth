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
(8 voices oversampled to about 176-192 kHz: 4x at 44.1/48k, 2x at 88.2/96k (`osOrder`, set in
prepare); global HPF and Drive at the same rate, then JUCE's IIR half-band downsamplers, then
x0.33 headroom) -> `dsp/FxChain` (Phaser, Juno Chorus, Tape, Delay, Plate
Reverb, Pump, 5 Hz DC blocker, Volume, Limiter at -0.3 dB).

- `source/Params.h/.cpp`: every parameter (IDs, ranges, choice lists, the help-bar text and
  the short labels). Shared knob-to-value mappings live in `Params.h` (hpfHz, glideSeconds,
  pulseDuty, vibratoSemitones) so the DSP and the display agree.
- `source/dsp/EngineParams.h`: a plain copy of all settings, read once per block
  (`PluginProcessor::readParams`), plus `TempoInfo` (bpm, ppq, playing).
- `source/dsp/SynthParts.h`: DCO (saw/pulse/sub, one phase, PolyBLEP), the 4-pole TPT ladder
  with a soft clipper in the feedback, the Cytomic SVF (12 dB low/band/high), the analogue-style
  ADSR (attack aims for 1.3; restarting never drops to 0), the pitch decay envelope.
- `source/dsp/SynthEngine.cpp`: voices, note handling (Poly steals the quietest released note,
  then the oldest; Mono retriggers; Legato slides), glide, sustain pedal, bend, mod wheel, the
  global LFO (free or synced; locks to the song position when Waveform plays), Vintage drift,
  the Stack (1-4 copies, detune up to 40 cents, spread). Knob smoothers are per-sample exact
  and reach the voices as `Ramp`s across each 64-sample chunk (`SynthEngine::smoothed`). Macros are added on top of the knobs here and in FxChain (Tone: cutoff
  +-3 oct; Motion: LFO filter/PWM/vibrato; Space: delay+reverb even when off; Character:
  tape + drive + vintage).
- `source/dsp/Effects.cpp`: chorus (Juno-style BBD numbers from KR-106's docs: 3.5 ms centre,
  I 0.513 Hz +-0.5 ms, II 0.863 Hz +-1.1 ms; I+II is our fast shimmer), 6-stage phaser,
  tape wow/flutter, ping-pong delay, Dattorro plate (1997 lengths/taps, scaled from 29761 Hz).
- `source/PresetManager.*`, `source/FactoryPresets.cpp`: factory sounds (only the values that
  differ from Init; each sets masterVolume for loudness matching), user presets as XML in
  Documents\Dinyth\Presets (*.dinyth), next/previous, Random (picks a kind of sound first).
- `source/ui/`: Theme (colours), LookAndFeel, Controls (Knob, Segmented, Power, Choice,
  Panel, HelpHover), Views (Scope, EnvelopeView, LfoView, HelpBar), PresetBrowser, Pages.
  `PluginEditor` draws everything at 1100x720 and scales it to the window.
- Tests (`tests/`): sound tests render every factory preset and check finite / peak <= 1 /
  not silent / no DC; every parameter at min and max; random sounds; arp; voices; state
  save/reopen; user preset round trip; every page draws. `DINYTH_RENDER_DIR` writes WAVs,
  `DINYTH_SCREENSHOT_DIR` writes page PNGs.
- `HostTests.cpp` ([host]): counts heap allocations inside processBlock (global operator new;
  must be 0), blocks bigger than prepared, mono, 0-sample blocks, MIDI past the block end,
  re-prepare mid-note, playing without ppq; arp switched on while holding, 100% gate ties,
  LFO delay with the arp.
- `TempoTests.cpp` ([tempo]): arp, synced LFO, delay and pump at 12 tempos, 4 sample rates and
  8 buffer sizes, plus loops, jumps, tempo changes and stop/start. `QualityTests.cpp`
  ([quality]): tuning, a click score for ~50 note events and knob/switch moves, stuck notes,
  same sound at every sample rate and buffer size, aliasing at 44.1k, CPU and fading tails.
  `DINYTH_VERBOSE=1` prints per-preset numbers. Keep every click score near 1.

## Rules that keep it clean (learned the hard way, Dec 2026)

- Anything that can change mid-note must glide or crossfade: knobs via the chunk smoothers,
  Stack copies fade in/out (per-copy gains), filter type switches crossfade for 10 ms, chorus
  depth and tape age glide. A new knob that scales the sound needs a smoother too.
- Nothing may depend on the host's buffer size: per-sample or seconds-based clocks only (the
  Vintage wander counts seconds, not chunks).
- Per-sample coefficients must be converted for the sample rate (the reverb damping is tuned at
  48 kHz and converted). Noise has its own random stream and is scaled by sqrt(rate) so it
  sounds the same at 44.1, 48 and 96 kHz.
- The arp re-lines its grid up when the song loops, jumps, starts or stops, and an all-notes-off
  (what a DAW sends on stop) stops it, held chord included. A note up to min(1/4 step, 30 ms)
  after a grid line starts at once; no two arp notes within 30 ms (a note just played stands in
  for the first step after a clock switch).
- Presets and Random set each parameter once, straight to its final value (`applyAll`): never
  reset to defaults first (the audio thread would hear Init for a block).
- The audio thread never allocates (HostTests checks it). The LFO, pump and delay crossfade
  instead of jumping; All Sound Off is a 5 ms fade, not a cut.
- Long times need double precision at 192 kHz: the LFO phase and the envelopes are doubles.
  Bar-long LFO cycles follow the host's time signature and bar count.
- Known gaps: the tape adds about 6 ms of delay while on (not reported as latency); switching
  the delay back on within one delay time can bring back the old echo; Arp Sparkle sits 2.4 dB under the loudness target (its volume is at
  the +12 dB maximum); Chord Stab and Laser Zap 1.5-2.6 dB under (raising them would clip their
  peaks).

## Loudness

Factory presets are matched to about -16 dB (loudest 300 ms) by their masterVolume value. After
changing a preset's sound, re-render (`DINYTH_RENDER_DIR`) and re-match it.

## Coming soon (not in V1)

Chord memory, second LFO / mod matrix, MIDI learn, A/B compare, preset search and tags,
more filter types, flanger and bitcrusher, a step sequencer, drag the arp out as MIDI, CLAP.
