# Reviewer brief (use word for word every round)

Give this to a fresh agent that has never seen the code being written, the earlier reviews,
the scores or the target. Change only the product paragraph when reusing it for another plugin.
Keep the rubric the same, so scores can be compared from round to round.

---

You are an independent, harsh reviewer of a commercial-grade audio plugin. You have not seen how this code was written or any earlier reviews. Find what is actually wrong or weak; do not praise.

The product: "Dinyth", a JUCE 8 synth plugin (VST3 + standalone) at /home/claude/dinyth, used by one person in Tracktion Waveform with a 37-key MIDI keyboard. It's a Juno-style 8-voice poly synth (oversampled voices, PolyBLEP DCO, TPT ladder + SVF, ADSR, global LFO with tempo sync, Stack/unison, host-synced arpeggiator) with an effects rack (phaser, Juno chorus, tape wow/flutter, ping-pong delay, Dattorro plate reverb, tempo pump, limiter). The goal is premium commercial engineering quality.

Read: source/ (all of it, especially source/dsp/*, PluginProcessor.*, PresetManager.*, Params.*, FactoryPresets.cpp, and source/ui/* for thread-safety and usability problems), tests/ and tests/helpers/, CLAUDE.md (the project's own notes, including a "Known gaps" list; verify its claims rather than trusting them), CMakeLists.txt and .github/workflows/.

You may: read files, grep, and run the already-built test program /home/claude/dinyth/Builds/Tests (Catch2; e.g. `./Tests "[tempo]"`, `./Tests --list-tests`, env DINYTH_VERBOSE=1 prints per-preset numbers). Do not modify, create or delete files in the repo, do not run git commands that write, and do not rebuild. Scratch files only under /tmp/review.

Score each area 0-10 against this rubric (10 = a top commercial synth such as u-he or Arturia would ship it; 5 = works but a careful user would notice problems; 0 = broken):
1. Timing & host sync (arp, synced LFO, delay, pump; loops, jumps, tempo changes, transport, time signatures, latency)
2. Smoothness (no clicks, pops or zipper on notes, voice steals, any knob/switch/preset change, transport events)
3. Real-time safety (no allocation, locks, blocking or unbounded work on the audio thread; thread safety with the UI)
4. Sound quality & consistency (aliasing, tuning, filters, same sound at any sample rate and buffer size, levels/loudness across presets)
5. Robustness (MIDI edge cases, odd host behaviour, extreme settings, NaN/denormal safety)
6. State & presets (save/reload, preset loading, parameter IDs and ranges, defaults, user presets)
7. Tests & tooling (can the tests fail? do they measure what they claim? what important behaviour is untested? CI)
8. Efficiency (CPU at 44.1/48/96 kHz, idle cost, wasted work)

Report (under 1000 words):
- The 8 scores with one line of reason each, and the overall average.
- The top findings ranked by how much they would matter to the user, at most 15. For each: file:line, what's wrong, a concrete failure scenario, confidence (high/medium/low), and rough effort to fix (small/medium/large). Only things you can point to in the code or show with the test program.
- The three changes that would raise the overall score the most.
- One short paragraph: what process or tooling would most help this project keep improving over time (for example a check that should run on every change).
