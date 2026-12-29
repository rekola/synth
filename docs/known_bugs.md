# Known bugs

Found 2026-07-11, not yet fixed.

- **`SongState::getRelativePosition()` doesn't wrap back to pattern 0** once
  playback advances past the last pattern in the song's pattern list — it
  only handles moving *forward* between multiple existing patterns in
  sequence, so for a short or single-pattern song (e.g. a freshly created
  new-song, 64 rows / 1 pattern), once playback runs past row 64 it starts
  reporting an out-of-range pattern index (`Song::getPattern()` bounds-checks
  and returns a static empty pattern, so this doesn't crash, but the
  displayed pattern/row numbers become nonsensical and playback presumably
  renders silence instead of looping).

- **Space (toggle-playing) can become unresponsive for several seconds
  while a busy song is actively playing** — reproduced repeatedly with
  `songs/demo3.xml` (multiple tracks, high simultaneous voice counts):
  pressing Space had no effect at all for 3+ seconds of continuous
  playback in one run, while the same key reliably worked instantly
  against a freshly created (empty, `Ctrl-N`) song. Not yet root-caused;
  suspect keyboard input getting starved behind a backlog of
  playback/render work in `InteractiveUI`'s shared `poll()` loop when the
  audio-event descriptor is almost always ready, though this wasn't
  confirmed (the existing anti-backlog skip in `UI::handlePlaybackEvent`
  addresses redundant *rendering* work for superseded events, not input
  responsiveness specifically). Worth a closer look if users report the
  UI feeling unresponsive during dense playback.

- **`effects/Distortion.cpp` likely distorts Main and AuxA/AuxB
  inconsistently whenever clipping is involved.** It applies its curve
  (`HARD_CLIP`/`SOFT_CLIP`/`TANH`) independently to each channel, and now
  intentionally processes Aux channels too (not just Main - amplitude/
  dynamics effects were changed to affect the send bus the same way the
  dry signal does), but Main and Aux carry *differently scaled* copies of
  the same underlying dry signal (Main is gain-encoded per direction/
  distance; Aux is `dry * sends.a`/`dry * sends.b`, whatever the track's
  own Send A/B knobs are). Distortion curves here are nonlinear and
  amplitude-dependent (that's the whole point of a clipper), so feeding
  differently-scaled copies of the same waveform through the same curve
  does not produce a uniformly-scaled version of the same distortion
  character - a channel loud enough to actually clip sounds audibly
  different (harmonically) from one that stays under threshold, even
  though both started from the same dry signal. In practice: if Send A/B
  is set low relative to the dry level, Main may clip hard while Aux stays
  clean (or vice versa with a hot send and quiet dry mix), rather than the
  reverb/delay bus hearing "the same distortion, just quieter." Not fixed -
  would need normalizing each channel to a common reference level before
  the curve and undoing it after, or accepting the mismatch as a known
  character quirk of this effect.

- **`LaunchpadManager`'s fader glide/micro-value feature
  (`resolveSendFaderTarget()`/`resolveAzimuthFaderTarget()`) has no e2e
  coverage for the Pan path**, only Send A
  (`verify_launchpad_sendmode.py`/`verify_launchpad_sendmode_autocreate.py`)
  - Pan's own wraparound branch (row 7 neighboring row 0, unlike a Send's
  true ceiling there) is exercised only by reasoning/code review, not a
  real simulated press sequence. Not fixed - would need a new
  `fake_launchpad_pan.c`/`verify_launchpad_pan.py` pair.

- **A voice's envelope keeps progressing while playback is stopped**, so a
  long-held note can resume out of sync with the (frozen) row/pattern
  position once playback restarts. `SongState::renderBlock()` calls every
  track's own `render()` unconditionally, every block, regardless of
  `isPlaying()` - only the note-scheduling/position-advance section is
  gated behind it - so any already-sounding voice's envelope, LFO, or
  effect tail keeps advancing through however long the transport sits
  stopped. Whether
  keeping every track "live" through a stop is even the right behavior at
  all is genuinely undecided, not just unfixed - it's also what a real
  reverb/delay/decaying-note tail continuing to ring out after Stop relies
  on, which is arguably a deliberate, valued feature, not an oversight. Not
  fixed; the two directions are freezing rendering entirely while stopped,
  or re-syncing envelopes to the playhead on restart.

- **The tape effect's low cut adds rounding noise.** `TapeDegradation`'s
  `low_cut` is a single-precision `Biquad` highpass near 20 Hz, whose poles
  sit next to z=1: measured against a double-precision copy of the same
  filter, its output is off by about -69 dB. It is also where the last-bit
  differences between builds grow from inaudible to about -66 dB in a tape
  render. Not fixed; a double-precision state or a different filter form
  would change the sound of existing songs and the golden renders.

- **Rendered output isn't bit-exact across genuinely different builds**
  (compiler version, optimization level, or CPU architecture), only across
  repeated runs of one fixed build. `-ffast-math` (`CMakeLists.txt`)
  permits reassociating floating-point operations, and floating-point
  addition/multiplication isn't associative - the compiler is free to
  group a reduction differently depending on its own vectorizer/target,
  so identical source can round to different bits on GCC vs. Clang,
  `-O2` vs `-O3`, or x86 vs. ARM. `SYNTH_MARCH` (pinned to `x86-64-v2` in
  CI) only fixes *which instructions* get used, not *what order*
  operations happen in, so `tests/RenderTests.cpp`'s golden-render hash
  test already gates its exact-hash assertions on that one canonical
  build rather than expecting them cross-platform. Not fixed - would need
  dropping `-ffast-math` (and default FP contraction) for a real
  performance cost on the per-sample DSP hot paths, or hand-controlling
  evaluation order in every reduction that needs to be portable; out of
  scope for now.

- **SoundTouch-based tempo change (`TimeStretcher.h`'s `stretchMono()`)
  sounds metallic.** The output quality doesn't sound good - a metallic,
  reverb-like character - for reasons not yet root-caused; `stretchMono()` only
  calls `setSampleRate()`/`setChannels()`/`setTempo()` before processing, using
  every other SoundTouch setting (WSOLA sequence/seek-window/overlap length,
  `AA_FILTER`, etc.) at its own compiled-in default, which may simply not suit
  this engine's typical content/stretch ratios - not confirmed against tuning
  those settings, or against an entirely different algorithm. (The stretch no
  longer runs on a live engine's audio thread: a thread of its own builds it and
  the launch waits for it, `model/SampleVariants.h`.) Not fixed - would need a
  real investigation into SoundTouch's own tunable parameters, or replacing the
  library entirely if tuning doesn't resolve it.

- **A pause leaves sustained voices ringing, and what survives it is an
  interim choice.** The transport toggle only pauses and resumes: launched
  clips keep their clip and row, queued changes and taken-over tracks stay,
  and play resumes them where they were (`Player`'s `STOP` no longer silences
  the session). That is not the live-sequencer convention, which stops every
  session clip with the transport. Open: a pause releases sample-track voices
  but leaves an instrument's voices as they are, so a held note rings on
  through the pause and whatever starts on resume layers over it. Releasing
  every voice on a pause would break what relies on them ringing - a demoted
  buffer's held notes, a song end's tail in an offline render - so the answer
  likely distinguishes a pause from those. Needs a design decision first.

- **`0Uxx`/`0Dxx` pitch slides and `0Gxx` glides don't move `Additive`
  instruments.** An `AdditiveVoice` builds its partial bank once, at note-on,
  from the note's frequency (`AdditiveVoice::trigger()`), so the slide offset
  (`InstrumentVoice::setPitchRamp()`) and the glide
  (`InstrumentVoice::advancePitchGlide()`) never reach it and a held note keeps
  its pitch during an up/down slide. A glide target instead starts its own
  voice, because Additive cannot bend. Continuous pitch motion would need
  the bank rebuilt or its partials scaled as the pitch changes.

- **A terminal whose 256-colour palette was changed with OSC 4 shows wrong
  colours, and cellui never resets it.** On a terminal that cannot show
  24-bit colour (xterm with `directColor` off, the Linux console), text
  colours go through `nearest256()`, which assumes the standard xterm table
  (cube levels 0, 95, 135, 175, 215, 255 and the grey ramp 8 + 10k). If a
  terminal theme or another program has redefined entries with OSC 4 and not
  put them back (OSC 104), the colour picked as nearest is not the one shown,
  and pictures, which carry exact colours, no longer match the text beside
  them. cellui neither reads the palette (OSC 4 query) nor resets it. Not
  fixed - would need querying the 256 entries at start-up to build the table,
  or an opt-in that sets the theme's own colours and restores the user's on
  exit, including after a crash.

- **A bass key played without writing rings on where the display reports no key releases**
  (`ChordPlayer::press()`). With edit arm off on such a terminal, a chord key's notes end by
  themselves after a moment, but a bass key's Bass, or its Tenor with Shift, has no
  such end and sounds until something else stops it. Not fixed: a bass key would need the
  chord key's timed audition.
- **A Bass recorded over two overlapping ones replaces only the first.** Two bass pads
  held together in a group take are recorded in the Bass's column and in its second voice;
  a Bass recorded on that row later takes the place of the first and leaves the second
  voice (`ChordPlayer::press()`; a Tenor clears both, `Controller::clearTakeTenor()`).
