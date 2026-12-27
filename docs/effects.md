# Per-track and per-voice effects

Unlike the shared send bus (`docs/bus_effects.md` - one always-on, song-
wide reverb/delay/granular/saturator bed everything can send into), the
effects on this page each attach to *one specific* track or instrument,
processing only what passes through that one spot.

## Two ways to attach the same element

Every effect element below can be written in either of two places in a
song file, and means something different depending on which:

**Wrapping a `<track>`, under `<tracks>`** - runs continuously for as
long as the song plays, regardless of whether that track currently has
any note sounding:

```xml
<tracks>
  <chorus rate="0.3" depth="6">
    <track id="0" instrument="i1"/>
  </chorus>
</tracks>
```

**Wrapping an instrument, inside `<instruments>`** - built fresh for
every note and torn down with it, so its own internal state (an
envelope, a delay line, ...) belongs to that one note alone, not shared
across a held chord:

```xml
<instruments>
  <chorus rate="0.3" depth="6">
    <envelope attack="0.01" hold="0.2" decay="0.3" sustain="0.4" release="0.3">
      <oscillator type="saw"/>
    </envelope>
  </chorus>
</instruments>
```

Both examples use identical attributes on identical elements - only
*where* the wrapping happens changes which mode it's in. A given song
can freely mix the two: some tracks wrapped once at the track level,
other instruments wrapped per-note inside `<instruments>`.

Nesting works too, and combines: `<resonantFilter><distortion><track
.../></distortion></resonantFilter>` runs the distorted signal through a
resonant filter, both persistent for that one track.

In the program, the outline puts an effect around a track (Add Effect... in
the context menu of its row, `docs/user-interface.md`) with these starting settings, everything else being
the element's default: low-pass filter `<resonantFilter cut="2200" res="0.5">`,
high-pass filter `<biquadFilter type="highpass" fc="200" Q="0.707">`, chorus,
phaser, tremolo `frequency="4" amplitude="0.5"`, distortion `type="tanh"
drive="4"`, bitcrusher `<distortion type="bitcrush" param="8">`, compressor
`threshold="-24" ratio="12" knee="12" postgain="-3"`, tape, and a flat equalizer. A chorus, distortion or
tape reduces what is in it to mono and places the result itself, so it takes
over the position of the track it is put around.

The effects rack (`docs/user-interface.md`) shows the effects around the tracks as a tree of
devices with their controls, one around several tracks once, and adds, replaces, moves and removes them. A track's effect follows edits while the song
plays, and a held note goes on sounding through all of them. Every effect takes `enabled="false"`,
which turns it off without taking it out. One inside an instrument takes edits from the next note, and off it is as if it were not there.

## What effects exist

| Element | What it does |
|---|---|
| `<chorus>` | Multi-voice, LFO-modulated delay-line chorus. `voices`, `rate` (Hz), `delay`/`depth` (ms, center/modulation range), `mix`. |
| `<phaser>` | Swept-notch phaser - `stages` cascaded first-order allpass filters (`dsp/AllpassFilter.h`), one shared LFO sweeping every stage's crossover frequency exponentially between `minFreq`/`maxFreq` (Hz), summed back with the dry signal. `stages` (default 4 - even counts, 4/6/8/12, are the classic choices), `rate` (Hz, sweep speed), `minFreq`/`maxFreq` (Hz, sweep range), `feedback` (-0.95 to 0.95 - routes the cascade's own output back into its input for a more resonant, pronounced sweep), `mix` (0.0-1.0 wet/dry blend). Unlike `<chorus>`/`<distortion>` (`MonoEffect` - a decorrelation trick or a nonlinear waveshaper doesn't commute with ambisonic encoding), a phaser's allpass stages are linear, so - like `<biquadFilter>` - every channel (Main and AuxA/AuxB alike) is filtered independently, no mono reduction/re-encode needed. |
| `<distortion>` | Waveshaping distortion. `type` (`hardclip`/`softclip`/`tanh`/`bitcrush`), `drive` (pre-gain before the nonlinearity, all types), `param` - meaning depends on `type`: clip threshold for `hardclip`, bit depth (1-24, default 8) for `bitcrush`, unused for `softclip`/`tanh`. |
| `<compressor>` | Dynamics compressor. `pregain`/`postgain` (dB), `threshold` (dB), `knee` (dB), `ratio`. |
| `<envelope>` | ADSR amplitude envelope. `attack`/`hold`/`decay`/`release` (seconds), `sustain` (0.0-1.0 level). `decay` is the time to fall 80 dB. `keynumToHold`/`keynumToDecay` (timecents per key, as in SoundFont 2) scale the hold and decay by the note's pitch, unchanged at middle C (key 60, one key per 12-EDO semitone in any tuning): positive values make low notes last longer; 100 doubles the time an octave down. The building block almost every instrument definition wraps its oscillator/padsynth/additive/sample in. |
| `<amplifier>` | Flat gain. `gain` (dB). |
| `<tremolo>` | Amplitude LFO. `frequency` (Hz), `amplitude` (0.0-1.0 depth), `aftertouch` (boolean - depth follows channel pressure instead of being fixed). |
| `<biquadFilter>` | A single biquad (see `dsp/Biquad.h`'s `FilterType`). `type`, `fc` (Hz - `BiquadFilter::createVoiceState()` normalizes it internally by the output sample rate, so it's authored as a real cutoff frequency, e.g. `fc="2000"`, not a pre-normalized 0.0-0.5 fraction), `Q`, `peakGainDB`, `aftertouch` (boolean - `fc` follows channel pressure). |
| `<equalizer>` | Eight-band parametric equalizer. Band n (1-8) is `bnType` (`peak`, `lowshelf`, `highshelf`, `lowpass`, `highpass`, `bandpass`, `notch`), `bnFreq` (Hz, 20-20000), `bnGain` (dB, +-24, peak and shelves only), `bnQ` (0.1-18, a shelf's up to 2) and `bnOn` (boolean). Defaults: 1 high-pass 30 Hz (off), 2 low shelf 100 Hz, 3-6 peaks at 250/800/2500/6000 Hz, 7 high shelf 10 kHz, 8 low-pass 18 kHz (off); a peak or shelf at 0 dB is skipped. A shelf has half its gain at its frequency, and its Q sets how steeply it gets there (over 0.71 it overshoots). A frequency past what the device's sample rate can carry is kept in the song and filtered just below half that rate. Every channel, the aux sends too, is filtered alike. Edit it with `edit-equalizer` (`docs/user-interface.md`). |
| `<resonantFilter>` | Moog-style resonant lowpass (`dsp/MoogVCF.h`). `cut`/`cutmin`/`cutmax`, `res`, `aftertouch`. |
| `<tapeDegradation>` | Tape/media degradation - wow/flutter, hiss, dropouts, saturation. See `docs/tape_degradation.md` for the full reference; it's also the one effect here where the track/voice distinction above changes its *character*, not just its scope - worth reading if you only read one section of that page. |

`<tapeDegradation>` has its own dedicated reference page
(`docs/tape_degradation.md`); the rest of the effects above are
documented here at the attribute-name level - read the corresponding
`effects/*.h`/`.cpp` for exact defaults and ranges if something isn't
obvious from the name. The oscillator-family elements an `<envelope>`
here commonly wraps (`<padsynth>`, `<additive>`, `<fm>`) are `Instrument`
leaves, not effects, so they're out of this page's scope - see
`docs/padsynth.md`/`docs/additive.md`/`docs/fm.md`.

A `<resonantFilter>` inside an instrument also takes `<envelope>`'s attributes:
its envelope moves the cutoff from `cutmin` towards `cutmax`. With `release`
above 0 the cutoff falls back to `cutmin` when the note ends, over that time (the
time to fall 80 dB, scaled by the release velocity as other releases are). A
`release` of 0, the default, means **hold**: the envelope goes on towards its
sustain level as if the note were still down. This differs from `<envelope>`,
where 0 is a short fade of 10 ms. A filter around a track hears no note ends, so
its `release` does nothing.

A routing can move a `<resonantFilter>`'s cutoff, the one inside an instrument
or the one around a track (`docs/user-interface.md`, Sources and routings). In
the song file the sources are a list, and a routing is an element of a track or
of an instrument:

```xml
<sources>
  <lfo id="lfo1" shape="sine" rows="16" phase="0"/>
</sources>
...
<resonantFilter cut="4000" res="1">
  <track id="0" instrument="i1">
    <routing source="lfo1" target="resonantFilter.cutoff" on="track" depth="-2"/>
  </track>
</resonantFilter>
```

`shape` is `sine` (default), `triangle`, `sawUp`, `sawDown` or `square`; `rows`
the cycle (16); `phase` in degrees (0). `target` is `resonantFilter.cutoff`,
`soundfont.cutoff`, `fm.index`, `note.pitch` or `track.volume`. `on="track"` means the filter around the track,
not the one in each voice, and is only for a routing on a track. `depth` is
signed, in octaves, cents for `note.pitch` or decibels for `track.volume` (0:
nothing happens); `sides` `one` (default) or `two`. A routing
whose source is not in the list is kept and does nothing.

## Position, sends, and other track-only attributes

`azimuth`/`elevation`/`distance`/`extent`, `sendA`/`sendB`/`sendMain`,
`solo`/`mute`, and `id` only ever mean something on a real `<track>`
element itself (`InstrumentTrack`) - none of the wrapper effects above
have their own position or sends. A voice-attached effect's *output*
position is always just whatever position the note it's wrapping was
already given; wrapping a track-attached effect around an `<track>`
doesn't move that track, the position stays on the `<track>` element
underneath. `<chorus>`, `<distortion>` and `<tapeDegradation>` are the
exceptions: around a track they mix it to mono and place the result at their
own `azimuth`/`elevation`/`distance`/`extent`.
