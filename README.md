# Dinyth

A psychedelic synth plugin (VST3 and a standalone app) for Windows: a Juno-style polysynth
with a Tame Impala-flavoured effects rack (phaser, Juno chorus, tape, delay, plate reverb,
pump), an arpeggiator, four macro knobs and 39 sounds.

- **Install:** download the installer from [Releases](https://github.com/matthewbellis-DINGO/Dinyth/releases).
- **Learn it:** the [user manual](https://claude.ai/artifact/JDdEcP3LFgAacnTU2uqi5M) explains
  every control and has recipes for building sounds.
- **Hover** over any control in the plugin and the help bar explains it.

Made from Matthew's PluginTemplate (JUCE, CMake, pamplejuce).

## Everyday commands

| Command | What it does |
| --- | --- |
| `.\build.cmd` | Release build, copied to `D:\Plugin\VST3` (quit Waveform first) |
| `.\build.cmd -Debug` | Debug build: only for hunting bugs, it uses many times the CPU |
| `.\build.cmd -Test` | Builds and runs the tests (Waveform can stay open) |
| `.\build.cmd -Clean` | Deletes the Builds folder first |
| `git tag v1.0.0` then `git push origin v1.0.0` | Makes a GitHub release with the installer |

## What's in here

- `source/`: the plugin. `Params.h` holds its settings, `ui/Theme.h` its colours, `dsp/` the sound. See `CLAUDE.md` for the map.
- `tests/`: Catch2 tests, run locally with `-Test` and in the cloud on every push.
- `.github/workflows/build_and_test.yml`: the cloud build (Windows, MSVC), tests, pluginval,
  installer and releases.
- `build.ps1` / `build.cmd`: local builds with Visual Studio's own CMake.
- `packaging/`: the Windows installer (Inno Setup).
- `JUCE`, `cmake`, `modules/*`: submodules (pamplejuce's setup).
