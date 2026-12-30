# Launchpad performance follow-ups

Test each stage on hardware before proceeding. Reuse existing pressure routing where applicable. Decide whether Orbit and the throws belong on the master.

## A filter in every voice, the expression axes, and the Filter row

On the master the Filter is one filter on the mix, the classic DJ filter -
it needs none of the voice work below and can come first.

Only SF2 voices have a voice filter today. Give every `PositionedVoice` the
same `Biquad<double>` low-pass on its mono rows before encoding (one filter
per row: FM/Noise/PadSynth one, Oscillator one per bucket, Additive one per
row), instrument attributes `cutoff`/`resonance`/`cutoffKeyTrack`/
`cutoffVelocity`/`cutoffEnv` matching SF2's generators, no cost when unset.

**Expression axes, per instrument.** An instrument says what each of a held
note's axes drives - the MPE dimensions:

| Axis | Source |
|---|---|
| Velocity (strike) | set once at the press |
| Pressure (press, Z) | continuous |
| Slide (Y) | continuous, controller 74 per note channel |
| Glide (X) | continuous, per-note pitch bend |

Each axis names one destination (cutoff, resonance, volume, Send A/B, ...)
with an amount, or none. Which destinations exist is decided later; what
matters now is that every axis has something to drive. A SoundFont's own
pressure modulators stay unless the setting overrides them; the per-effect
`aftertouch` flags (`resonantFilter`, `biquadFilter`, `tremolo`) become a way
of stating the same thing, or go.

The Launchpad X/Pro gives velocity and pressure only, and those are wired
first: note aftertouch from the note grid and MIDI, and the performance
grid's one Filter row. On the Filter pad the press closes the cutoff and the
instrument's velocity and pressure axes do the rest, so "velocity ->
resonance, pressure -> cutoff" is a two-axis filter on a Launchpad: the hit
sets one dimension, held for the press, and pressure moves the other. The
X's velocity is narrow (a hard hit lands around 65-92) and the Mini MK3 has
neither, so true two-axis control needs an MPE controller. MIDI input reads
neither pitch bend nor controllers yet (`AlsaMidiInput.cpp`), so slide and
glide wait for MPE input: one channel per note, controller 74 and
per-channel pitch bend.

Duck and Orbit keep their own meaning for pressure.

## Recording performance

Performance moves recorded during a take as automation, the way fader moves
are (`recordFaderAutomationIfArmed()`), which needs a pattern command per
effect. With the song clock running, a move is simply "this effect from row A
to row B".

## Time (on hold, decide after testing)

Not decided yet; revisit once stages 2-4 have been played with.

- **Tape stop.** True varispeed on the master (the engine renders r times as
  many song frames per output block and resamples; pitch, notes, envelopes
  and reverb slow together, r = 0 stops the song, r > 1 speeds it up), or
  per track a buffer slowing to a stop. Also: a bar-quantized tape stop of
  every track but one, the stopped ones re-entering in phase on the bar line
  after release (gesture open: hold the pad that stays, or toggle pads while
  the master button is held).
- **Holding time.** A stutter (or stop) that freezes the song clock instead
  of running over it: nothing is lost under the repeats and the song lands
  later by the hold. Coherent on the master; on a track it drifts unless it
  re-enters on a bar line. Recorded with wall-clock durations, like the
  `YMxy` glides, since song rows don't pass while time is held.
- Live audio input runs on the wall clock and would bypass varispeed; a
  sample take recorded across a stop would not line up.

## Later: the effect set in the song

The rows become the song's own `<performance>` element, one element per
effect, rows top to bottom, in the style of the track effects
(`<tapeDegradation preset="...">`): the element names the effect, `preset`
picks a named set of its settings, and any attribute overrides one.

```xml
<performance>
  <filter/>
  <stutter/>
  <shuffle/>
  <grains preset="erode"/>
  <grains preset="shatter"/>
  <gate/>
  <crush/>
  <duck/>
</performance>
```

Song-only: the effects are recorded into the song's automation, so the set
belongs with it. A song without one gets the default set. Like the rest of
the song it lives in the document, so editing it is journaled.

## Later candidates

Not in the default set, possible through the XML once built: Reverse, Half
speed; and a Stutter whose loop wears a little more on
every pass, a tape loop disintegrating as it plays.

## Open

- Several devices holding the same effect on the same track: the first
  release ends it.
- A song switch while a pad is held sends the release to the new song.
