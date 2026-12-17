# Dinyth

A JUCE audio plugin (VST3 and a standalone app) for Windows, made from Matthew's plugin
template: Melody Maker's setup with none of its code.

## Starting a new plugin from the template

1. On GitHub, open **PluginTemplate** and press **Use this template**, then **Create a new
   repository** (public). Name it after the plugin, with no spaces (e.g. `VocalChopper`).
2. Clone it, with its submodules, next to the others in `D:\Plugin`:
   ```powershell
   git clone --recurse-submodules https://github.com/matthewbellis-DINGO/VocalChopper D:\Plugin\VocalChopper
   ```
3. Name it:
   ```powershell
   cd D:\Plugin\VocalChopper
   .\new-plugin.ps1 -Name "Vocal Chopper" -Code Vch1 -Type Instrument
   ```
   `-Type` is `Instrument`, `Effect` or `Midi`. `-Code` is 4 characters, unique to the plugin.
4. Build it and open Waveform: it's in the plugin list as the new name.
   ```powershell
   .\build.cmd
   ```
5. Commit and push. The cloud build runs the tests, pluginval and makes an installer.

## Everyday commands

| Command | What it does |
| --- | --- |
| `.\build.cmd` | Debug build, copied to `D:\Plugin\VST3` (quit Waveform first) |
| `.\build.cmd -Release` | Release build |
| `.\build.cmd -Test` | Builds and runs the tests (Waveform can stay open) |
| `.\build.cmd -Clean` | Deletes the Builds folder first |
| `git tag v1.0.0` then `git push origin v1.0.0` | Makes a GitHub release with the installer |

## What's in here

- `source/`: the plugin. `Params.h` holds its settings, `Theme.h` its colours.
- `tests/`: Catch2 tests, run locally with `-Test` and in the cloud on every push.
- `.github/workflows/build_and_test.yml`: the cloud build (Windows, MSVC), tests, pluginval,
  installer and releases.
- `build.ps1` / `build.cmd`: local builds with Visual Studio's own CMake.
- `packaging/`: the Windows installer (Inno Setup).
- `JUCE`, `cmake`, `modules/*`: submodules (pamplejuce's setup).
