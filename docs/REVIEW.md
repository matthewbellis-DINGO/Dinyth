# How Dinyth keeps improving

The goal is a 9/10 on the scorecard below, from a reviewer who didn't write the code.

## One round

1. **Review.** Brief a fresh agent with [review-prompt.md](review-prompt.md), word for word. It
   must never have seen the code being written, earlier reviews, earlier scores or the target.
2. **Record.** Add its scores to the history below, unedited, with the commit it reviewed.
3. **Test first.** Turn every finding into a test that fails. Only then fix it. A bug that has
   a test can't quietly come back.
4. **Fix**, run everything (`Builds/Tests`), push, and wait for CI to pass.
5. **Listen.** Matthew runs the listening checklist below in Waveform.
6. Back to 1.

## Rules (so the score can't be gamed)

- Claude never scores its own work. Only the reviewer's numbers go in the history.
- The reviewer isn't told the target, the old scores or what was fixed.
- Pass marks only get stricter. If one is ever loosened, the commit message says so and why,
  and the next reviewer is told to check that change.
- Tests play the way a person does: default settings, varied velocities, held keys, pedal,
  presets changing while notes ring. No test setup that switches off the thing being tested.
- A known problem that isn't fixed yet gets a test tagged `[!shouldfail]`: it shows up in every
  run until it's fixed, and fixing it makes that test complain until the tag comes off.
- Reference numbers (`tests/reference/`) only change in a commit that says
  `REFERENCE CHANGE` and what changed in the sound.

## Scorecard

Each area 0-10: 10 = a top commercial synth (u-he, Arturia) would ship it; 5 = works, but a
careful user would notice problems; 0 = broken.

1. Timing & host sync
2. Smoothness (clicks, pops, zipper)
3. Real-time safety
4. Sound quality & consistency
5. Robustness
6. State & presets
7. Tests & tooling
8. Efficiency

## Score history

| Round | Date | Commit | Timing | Smooth | RT safety | Sound | Robust | Presets | Tests | CPU | Overall |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 1 | 18 Dec 2026 | a0ed014 | – | – | – | – | – | – | – | – | 5 (no scorecard yet) |
| 2 | 18 Dec 2026 | working tree after a0ed014 | – | – | – | – | – | – | – | – | 6.5 (no scorecard yet) |
| 3 | 18 Dec 2026 | e49db8a | 7 | 5 | 8 | 6 | 7 | 6 | 6 | 6 | 6.4 |
| 4 | 18 Dec 2026 | 4ce155e | 7 | 7 | 8 | 7 | 6 | 7 | 7 | 6 | 6.9 |
| 5 | 18 Dec 2026 | 655584d | 8 | 9 | 7 | 7 | 8 | 7 | 7 | 6 | 7.4 |
| 6 | 19 Dec 2026 | 4b42d1b | 8 | 8 | 8 | 6 | 7 | 6 | 7 | 6 | 7.0 |
| 7 | 22 Dec 2026 | 9dfa4b0 | 8 | 8 | 9 | 7 | 7 | 6 | 8 | 8 | 7.6 |
| 8 | 22 Dec 2026 | f596921 | 8.5 | 8.5 | 9 | 8 | 6.5 | 8 | 8 | 9 | 8.2 |
| 9 | 22 Dec 2026 | 7c18737 | 7.5 | 6.5 | 8.5 | 7.5 | 7 | 7.5 | 8 | 8.5 | 7.6 |
| 10 | 22 Dec 2026 | b2b8ab8 | 8 | 7.5 | 8.5 | 7 | 8 | 7 | 8 | 8.5 | 7.8 |
| 11 | 23 Dec 2026 | 6a8f37c | 7.5 | 8 | 9 | 8.5 | 8.5 | 8 | 8 | 8.5 | 8.25 |

## Listening checklist (Matthew, in Waveform, about 5 minutes)

1. Loop 4 bars with the arp on. Does it keep playing, in time, every time round?
2. Hold a chord and switch the arp on. Does it start straight away?
3. Play the same key soft, then hard, on a mono sound (Rubber Bass). Any click?
4. Turn Cutoff, Resonance and Volume quickly while a pad plays. Any crackle or steps?
5. Change preset while holding a chord. Any pop, or a sudden jump in volume?
6. Flick through presets at your normal Volume. Do they all sit at about the same loudness?
7. Play the top C of your keyboard with the octave up on Supersaw. Any harsh whistles?
8. Stop and start the song with a reverb tail ringing. Any click?

Note anything that sounds wrong, even if you can't say why. That goes into the next round.
