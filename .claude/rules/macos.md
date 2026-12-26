---
paths:
  - ".github/workflows/*macos*"
  - "src/util/Notifier.*"
  - "src/util/Paths.*"
  - "**/CanvasRasterizer*"
  - "docs/building.md"
  - "CMakeLists.txt"
---

# macOS port

Builds with Apple clang (Xcode command line tools) and Homebrew: `brew install
cmake ninja pkg-config fmt libsndfile sound-touch utf8proc`. Not GCC:
canvas' Quartz 2D backend includes Apple's framework headers (blocks syntax),
and Homebrew's `fmt`/`sound-touch` are built against libc++, which GCC's
libstdc++ cannot link. Clang does not search `/opt/homebrew`, so set
`CPATH=/opt/homebrew/include` and `LIBRARY_PATH=/opt/homebrew/lib`. Sound is
Core Audio output only (`CoreAudioAudio`, on `SYNTH_ENABLE_COREAUDIO`): the
default device, no capture. MIDI is Core MIDI (`SYNTH_ENABLE_COREMIDI`): `CoreMidiInput.cpp` lists sources by display name and reads notes; `CoreMidiPorts.cpp` is the Launchpad's port backend, a port being a device's entity with a source and a destination, named by the unique ids of the device and the entity. Both use MIDI 1.0 universal packets (system-exclusive sent as 7-bit packets of up to six bytes) and a `coremidi::Watcher` thread that looks at the lists twice a second, since Core MIDI's change notices need a run loop this program lacks. Core Audio's own `AudioBuffer`
clashes with ours, so Apple's headers are only in `CoreAudioOutput.cpp`, which
includes none of ours. `SYNTH_ENABLE_ALSA` is off there (it can be turned off
on Linux to try the build with no sound system), `AudioDevicesNone.cpp` and
`NoMidi.cpp` (only without Core MIDI) stand in for the audio device lists and MIDI, and `--null-audio` plays
nothing. `.github/workflows/ci-macos-arm64.yml` builds the full
program on a native Apple Silicon runner, runs ctest (`synth_tests`, which
includes the terminal UI tests on the test display, and the two source scans;
cellui's tests are not built in synth), a headless smoke test, a Core Audio start (logged, not checked: the runner has no
sound device) and the song renders, checking only the WAVs' sizes. Not run
there: anything audible, a real MIDI source or Launchpad, the the e2e scripts and the dumb prompt. Clang optimizes on `-ffinite-math-only` harder than GCC, so
`CMakeLists.txt` keeps `-fno-finite-math-only` with `-ffast-math` there. The
pixel scopes draw through canvas' Quartz 2D backend (no Cairo or fontconfig);
Core Text falls back to another font for a missing glyph by itself, so
`CanvasRasterizer` has no fontconfig there. `Notifier` is a pipe (no eventfd)
and `executableDir()` uses `_NSGetExecutablePath`.
