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
default device (the unit follows it) or one named `coreaudio:<uid>` (the
system's UID string, `DeviceSettings.h`; an AUHAL unit with that device, output
only). A switch opens the new unit and ring first and only then
lets the old go, with the song's rate kept (the system converts) and the xrun
count carried over; a switch that fails keeps what plays. A chosen device that
is unplugged is noticed by a `DeviceIsAlive` listener (a block on a global queue
that holds a `shared_ptr` to its own gate, so a late call after the output is gone
reaches nothing); it wakes `wait()` through the room notifier and `play()` moves to
the default; about once a second of playback `returnToPreferred()` asks whether
the chosen device is back (also one missing at start) and switches to it, until
the user picks a device (the saved choice is kept). The default
output never reports a loss: the system moves it. A saved device
missing at start falls back to the default. The callback is given its ring, not
the object. `CoreAudioAudio` is unit tested on Linux against a stand-in for
`coreaudio::Output` (`tests/CoreAudioAudioTests.cpp`). The device's buffer is set to the period asked for
and read back, and `OutputRing` (portable, tested) is sized from what the
device really asks for (`capacityFor()`), so a callback larger than the period
does not underrun and a small period stays a small latency. The render callback
only reads the ring (no allocation, lock or wait) and raises a `Notifier` when a
block of room is free, which `wait()` polls with the caller's, so there is no
timed polling. Latency is the queued frames plus the device's, stream's, safety
offset and buffer, read from the system each time; xruns are the callbacks that
found less than they asked for. `CallbackGate` makes teardown safe: the
output's destructor closes the gate (waiting for a callback inside) before the
unit is stopped and before the ring goes.

Capture (`CoreAudioInput.cpp`, an AUHAL unit with input enabled and output off;
what both Apple files read from the system is `CoreAudioHal.h`): the unit is
opened at start but runs only between `startRecording()` and `stopRecording()`,
so the microphone permission is asked at the first take, not at launch. Its
callback renders the device's first channel into preallocated buffers and calls
`CaptureSink::feed()`, which brings it to the song's rate with
`dsp::StreamResampler` (windowed sinc, a whole-number position so the result
does not depend on the callback sizes; AUHAL input cannot convert a rate) and
writes the portable `InputRing`, which wakes `wait()` once a block is queued and
counts input it had no room for (`captureOverrunCount()`). `stopRecording()`
discards what was queued. `setCaptureDevice()` opens the new unit first and
replaces the old only on success, carrying a running take on; an input that is
unplugged moves to the default at the next `record()`, or leaves recording
unavailable if there is none. No input device (the CI runner has none) is
`hasCaptureDevice() == false`, not a failure. Tested on Linux against a
stand-in for `coreaudio::Input`.

MIDI is Core MIDI (`SYNTH_ENABLE_COREMIDI`): a source is chosen
by `coremidi:<unique id>` (`DeviceSettings.h`), not its name; `CoreMidiInput.cpp` follows
it with `MidiSourceFollower` and `CoreMidiPorts.cpp` is the Launchpad's port
backend (a port is a device's entity with a source and a destination).
Both connect with a serial, not a pointer (`MidiInbox`): a late callback for a
connection that ended is dropped, queued messages of it are dropped, and notes it
held pressed are released. An endpoint that came back with the same id and name
but another ref is replaced (`MidiEndpointTracker`, the watcher's signature
includes refs), and the Launchpad's port backend reports it as removed and
added again. All of that is in `MidiInbox.{h,cpp}`, portable and unit tested;
the Core MIDI files only call the system. Both use MIDI 1.0 universal packets (system-exclusive sent as 7-bit packets of up to six bytes) and a `coremidi::Watcher` thread that looks at the lists twice a second, since Core MIDI's change notices need a run loop this program lacks. Core Audio's own `AudioBuffer`
clashes with ours, so Apple's headers are only in `CoreAudioOutput.cpp`, which
includes none of ours. `SYNTH_ENABLE_ALSA` is off there (it can be turned off
on Linux to try the build with no sound system), `AudioDevicesNone.cpp` and
`NoMidi.cpp` (only without Core MIDI) stand in for the audio device lists and MIDI, and `--null-audio` plays
nothing. `.github/workflows/ci-macos-arm64.yml` builds the full
program on a native Apple Silicon runner, runs ctest (`synth_tests`, which
includes the terminal UI tests on the test display, and the two source scans;
cellui's tests are not built in synth), a headless smoke test, a Core Audio start (logged, not checked: the runner opened a default
device, but nothing is heard) and the song renders, checking only the WAVs' sizes. Not run
there: anything audible, a real MIDI source or Launchpad, the the e2e scripts and the dumb prompt. Clang optimizes on `-ffinite-math-only` harder than GCC, so
`CMakeLists.txt` keeps `-fno-finite-math-only` with `-ffast-math` there. The
pixel scopes draw through canvas' Quartz 2D backend (no Cairo or fontconfig);
Core Text falls back to another font for a missing glyph by itself, so
`CanvasRasterizer` has no fontconfig there. `Notifier` is a pipe (no eventfd)
and `executableDir()` uses `_NSGetExecutablePath`.
