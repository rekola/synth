# Plan: low-frequency oscillators

Status: phase 1 is built, and so are phase 2's shared sources and routings (section 10), which replaced phase 1's one LFO
per track. Sections 1 to 9 describe what phase 1 rests on; where they disagree with section 10, section 10 holds. It comes from
reading the code of `main`. One thing was measured: how the resonant filter and the SoundFont voice's filter take a moving
cutoff (section 5). Other statements about sound are expectations.

## Summary

**Recommendation.** Build the LFO as a modulator on a track. It is stored in the track, shown under the
track in the outline and edited in a form. Its destination is a parameter that the track's instrument,
or a filter around it, advertises. The first version has one LFO on a track and three implementers of
the interface:

| Instrument | Parameter | Offset |
|---|---|---|
| SoundFont | the cutoff of its own per-voice filter | octaves |
| Oscillator stack | the cutoff of the resonant filter around it | octaves |
| FM | the modulation index | octaves, a first try to be tuned by ear |

**How it reaches the sound.** The LFO is not a node of the render tree and sends nothing. Its value is a
pure function of its settings and the position in the song. Whoever renders the parameter's owner works the
value out for the frames it is about to render and adds it to the parameter's base value. This matters
because tracks are rendered ahead on worker threads, at different times and in no fixed order, so no
value could safely be handed from one track to another while they render.

**The resonant filter is not ready for this.** I cannot confirm that it takes a moving cutoff without
clicks: measured, it does so only for slow, shallow movement. A quick fall in cutoff makes a
burst, about 20 to 25 dB above the normal level for two octaves and 43 to 60 dB for four. The cause is
known and the repair is small and local, and it worked in the measurement. It must come before the LFO.
The filter's own envelope does not trigger the fault with the settings of any song in the repository.

**What else the code says**

1. Aftertouch controls brightness almost nowhere today: only in a SoundFont whose file asks for it, and
   in a resonant filter with `aftertouch="true"`, which no song in the repository uses.
2. The SoundFont interface is not fit to be promoted. The table that fits is `EffectParameters`, on the
   rack's branch.
3. The rack's branch already has panels for track effects, and makes a plain panel from a parameter table.

**One decision is left**, and phase 1 does not wait for it: whether the filter's own envelope should also use the repaired
path (section 5). I recommend leaving it.

## 1. What an LFO is here

| Property | Choice |
|---|---|
| Shape | sine, triangle, saw up, saw down, square. Random steps come later; they are another source (section 9). |
| Rate | the length of a cycle in rows, fractions allowed. Hertz in phase 2. |
| Depth | signed, in the parameter's offset unit: octaves for a cutoff or an FM index |
| Sides | two-sided (−1 to 1, around the base) or one-sided (0 to 1, away from it) |
| Starting phase | 0 to 360 degrees |
| Restart | with the song position; in phase 2 also with each note |

With a one-sided LFO the sign of the depth gives the direction, so there is no separate
setting for it. The default should be one-sided and downward, because many
SoundFont patches have their filter fully open and nothing above the base can be heard.

The square and the saws change over 5 ms where they jump. The measurements in section 5 show why.

**"Never restarts" should not be offered.** An LFO that runs on regardless of position gives
another value each time the same bar is played, which section 8 forbids. Counting from row 0
gives what people want from it: a sweep of any length that notes do not disturb.

**Rows, not beats.** The rest of the program counts in rows, and a beat depends on the time
signature. The dialog can show the length in bars beside the number.

An upper limit of about 30 Hz keeps it an LFO. The steps in the value (section 3) are fine
enough for that.

## 2. Where it lives

| Place | For | Against |
|---|---|---|
| Inside an instrument | the only place for an LFO per voice; belongs to the sound, so it follows the instrument to other tracks | instruments have no editor, so it would live only in the file; an instrument shared by several tracks changes in all of them |
| On a track | one visible setting per track; works with any instrument; undo, copying and saving come with the track; becomes a rack panel | per-note restart needs extra work, since the value then differs between voices |
| As pattern commands | visible exactly where it plays; trackers have always done it so | two hex digits hold a depth and a speed and nothing else; a long sweep fills the column on every row |

**Recommendation: the track first**, then the commands, and instruments last.

**`-Vxx` and `-Txy`** use the same machinery and need no LFO on the track. Each is a
source of its own, which exists on the rows that carry it: `-V` adds to pitch, `-T` to volume.
Where a track also has an LFO on the same parameter, the two add up. The alternative, a command
that turns the track LFO's depth, would do nothing on a track with no LFO and is less like the
tracker commands. It can still come later under another letter.

Three details of the commands to settle when they are built:

- `-V` needs depth and speed as `-T` has, so it should be `-Vxy`; `docs/commands.md` lists
  `-Vxx` but gives Renoise's `-Vxy` beside it.
- Their cycle should start on the first of a run of rows with the command. A seek into the
  run then finds the start by reading back up the pattern.
- `x` is the speed and `y` the depth, for both, as in Renoise.

The two LFOs a SoundFont patch has per voice stay as they are. They belong to the patch.

## 3. The coupling mechanism

What decides this is the threading. By default each top-level track is rendered by a worker
thread about 43 ms ahead (2048 frames) into its own queue, while a selected or armed track is
rendered in the audio callback at the playhead. Two tracks reach the same bar at different
moments, on different threads.

| Option | Cost |
|---|---|
| **Push**: a source renders into a buffer, destinations read it | needs an order between tracks, so the workers must wait for each other; the buffer needs sharing rules |
| **A node in the tree** that wraps the track, as effects do | suits audio, not parameters; wrapping a track today cuts its sounding voices |
| **Events**: the sequencer schedules a value every so often | works, but fills every track's queue with values the renderer could work out itself |
| **Pull**: the renderer of the destination evaluates the source | needs the song position in the renderer, which it does not have now; suits only sources that are functions of position or of data already on the track |

**Recommendation: pull.** The existing song-wide pitch slide works in this way: a position-based
offset, evaluated by each track for itself (`RenderContext::globalPitchCents()`).

How it runs:

1. **Compile.** When the song changes, `TrackCompiler` puts the track's modulators into the
   compiled tracks: the settings, and the parameter as a fixed index. The audio side looks up
   no names.
2. **Schedule.** `SongState::scheduleBlock()` records where each row begins (frame, row number,
   samples in the row) in the `RenderContext`, next to the events it already queues. This is the one
   new thing the sequencer hands over. It is delayed, dropped and restored with the other queues when
   the user seeks or a track moves between a worker and the callback.
3. **Evaluate.** Before `InstrumentTrackState` renders its voices, it fills a small curve: the
   source's value every 64 frames, counted from the start of the row, with straight lines between. A
   filter around the track does the same for itself, from the same row records.
4. **Apply.** Each voice gets the curve through a new `VoiceState` call that, like
   `setPitchRamp()`, passes down through everything inside the instrument. The node that owns the parameter
   adds the curve to its base value and limits the sum once.

How this meets the four conditions:

- **Before the audio it affects.** The curve is made by the same thread, just before the audio.
- **No clicks or stepping.** 64 frames are 1.3 ms at 48 kHz, and the owner follows the lines between the
  points, sample by sample for the FM index and the resonant filter. After a jump in position or a
  changed setting, the first 5 ms run from the last value to the new curve, the only place where the
  value depends on what came before.
- **No allocation.** The curve and the row records have a fixed size, set when the track's state is made.
  Voices are not rendered in smaller pieces for the LFO's sake, since every piece costs a buffer.
- **No loops.** The LFO has no inputs, so none can arise. When sources get inputs
  (section 9), the compiler orders them and refuses a circle when the edit is made.

Because the points are counted from the row and not from the block, the result does not depend on the
block size or on which thread renders.

**Another track's parameter.** The mechanism allows it for an LFO, since any track can evaluate any
LFO. I recommend against it: a track would then move with nothing on it that says why, and
sources that come out of audio could never do the same. Two tracks can have the same settings and will
run in step.

**A group's LFO.** It should reach every track inside the group, in phase 2. The compiler copies it
to each track inside, which evaluates it on its own clock, so tracks playing the same rows stay in step.
A group's and a track's LFO on the same parameter add up. A track whose instrument lacks the parameter is left alone.

## 4. Destinations

A parameter can be controlled when it has a base value, a unit in which offsets add, limits, and code that
accepts a changing value without a click. The sum is `limit(base + source 1 + source 2 + ...)`. Cutoff, index and
pitch add in octaves or cents and volume in decibels, so that the same depth sounds alike at any base.

### Is the SoundFont interface fit for this?

No. `SF2GeneratorTable` names nine generators with their ranges, applied once, when the instrument loads.
`SF2Modulator` reads the file's modulators, but only those driven by channel pressure are evaluated;
velocity, controllers, the pitch wheel and the format's standard modulators are not. Its form is worth keeping:
source, amount, destination, added in cents. Of the format's own per-voice sources, both LFOs and both
envelopes are implemented.

### What a parameter advertises

A `ParameterDescriptor` holds:

| Field | For SoundFont | For the resonant filter | For FM |
|---|---|---|---|
| Name in the file | `soundfont.cutoff` | `resonantFilter.cutoff` | `fm.index` |
| Label | Filter cutoff | Resonant filter cutoff | Modulation index |
| Unit of the base | hertz | hertz | none (radians) |
| Limits of the sum | the format's, about 20 Hz to 20 kHz | 20 Hz to just under half the sample rate | 0 to a ceiling against aliasing |
| Unit of an offset | octaves | octaves | octaves |
| One value per | voice | voice inside an instrument, track around a track | voice |

These are the fields the three need between them, and none is about filters. That is the check that SoundFont has not
shaped the design: its generator numbers and cents stay inside `SoundFont.cpp`.

### How it is asked for and used

- **Advertising.** A virtual function on `Track` returns a node's descriptors. `Instrument` and `Effect` both derive from `Track`,
  so one function serves both. SoundFont, FM and `ResonantFilter` answer it; everything else returns an empty list.
- **Collecting.** The track's list is found by walking its instrument, through an `instrument` element to what it
  resolved to. The form offers this list, and the compiler checks the LFO's target against it.
- **Several of the same.** An instrument may hold several FM pairs, or a SoundFont patch several regions. Equal names are one entry,
  and the LFO moves them all, each around its own base. Offsets in octaves make this right: the pairs keep their proportions.
- **Applying.** One virtual call on `VoiceState` takes the parameter's index and the curve. Three classes override it:
  `SoundFontVoice`, `FMVoice` and `ResonantFilterVoiceState`.

An instrument can advertise more than one parameter: a SoundFont inside a resonant filter offers both cutoffs.
The form starts on the outermost.

### Named parameters or one "brightness"

| Option | Cost |
|---|---|
| Every instrument maps a common "brightness" to something of its own | the setting survives a change of instrument, but does not say what moves, and a SoundFont inside a filter has two answers |
| **The LFO names the parameter it moves** | after a change of instrument the LFO may have no destination |

**Recommendation: the second.** It is what you described, and nothing about it is hidden. An LFO without its destination stays in the song,
does nothing, and says so in the outline and the form. The case to know about: an `instrument` element
names a path, and a machine without a SoundFont resolves it to a built-in instrument. There such an LFO is idle.

### The table on the rack's branch

`EffectParameter` there already has the name, label, unit, range and scale of a knob. The offset unit and the scope are what
it lacks. The two should become one table, named `ParameterDescriptor` since it is no longer about effects only. The rack is merged first, so phase 1 extends that table.

### Candidates after the first three

| Destination | One value per | What it takes |
|---|---|---|
| Pitch | voice | little: added to the slide's ramp. Additive voices cannot move in pitch once started, and noise has none. |
| Volume | voice or track | a gain curve where voices are mixed |
| Cutoff of the `biquadFilter` effect | voice or track | what the SoundFont filter needs, section 5 |
| Azimuth, sends | track | ramps exist (`LeafTrackState`); the LFO must add to them without writing over the setting or the commands |
| Other track effects | track | each effect needs a way to take a changing value. The rack's live editing rebuilds the effect and crossfades, which is right for a knob but not for an LFO. |
| Bus effects | song | the same, and the bus is rendered at the playhead in the callback, so it needs row records of its own |

Pitch and volume should come next, since `-V` and `-T` need them.

## 5. Brightness in the three instruments

There is no shared low-pass in the voices and no brightness setting on the track. The base is the value that exists already.

**SoundFont.** The patch's own LFO, envelope and pressure already add to the cutoff in one sum; the curve is one more term.
Two details:

- The filter switches itself off when the cutoff passes the format's upper limit, and switching in mid-note can click. A
  modulated voice should hold the cutoff at the limit instead.
- The coefficients are set every 64 frames. Measured, that is too coarse for fast or wide movement (below), so a modulated voice sets them every 16 frames and
  moves them in straight lines between. An unmodulated one keeps today's path and stays bit-identical.

**Oscillator stack.** The oscillators advertise nothing. The parameter belongs to the resonant filter around them, which can stand in two places:

| Place | What it is | In the repository's songs |
|---|---|---|
| Inside the instrument | one filter per voice, with its own envelope | over 70 times |
| Around the track | one filter for the whole track, running all the time | twice |

Both use the same filter code. The app's own "add effect" puts it around a track; inside an instrument it can only be
written in the file. The first version should therefore take both, listed separately in the form. The one around the track counts only
when nothing else is inside it; a filter around several tracks belongs with the group's LFO in phase 2.

With `cutmin` and `cutmax` the filter's envelope moves the cutoff, and the LFO's octaves are applied to the result. Since the
filter does not care what is inside it, PadSynth, additive and noise instruments with a resonant filter around them work too, with no code of their own.

**FM.** The index is multiplied by 2 to the offset, sample by sample. Velocity, key tracking and decay keep acting on the base.

### Where a base is missing

| Where | Effect | Suggestion |
|---|---|---|
| Resonant filter with no `cut`, `cutmin` or `cutmax`, or with `cutmin="0"` while its envelope is at rest | the base is 0 Hz, and octaves from 0 are 0: the LFO cannot open it | the form says that the filter has no cutoff. One song in the repository has such a filter. |
| FM with `indexDecay` | the index decays towards 0 and the LFO's effect fades with it | accept it: it is the sound's own decay |
| FM with `index="0"` | nothing to multiply | the form says so |
| SoundFont patch with its filter fully open | the base is there, at the upper limit, so only downward movement is heard | a lower `initialFilterFc` generator gives room both ways |
| Oscillators, PadSynth, additive or noise with no filter around them | no parameter is advertised | the form says that a resonant filter is needed |

Neither the generator nor a filter inside an instrument can be edited in the app today, only in the file.

### Can the resonant filter take a moving cutoff?

**Not as it is.** I ran the repository's own filter code (`dsp::MoogBank`) at 48 kHz in a small program outside the repository. The
input was a 110 Hz sine, so anything above 3 kHz in the output is a click or stepping. Resonances from 0.5 to 3.5, base cutoffs of 1.1 to 5 kHz.

| Movement | As it is | Repaired |
|---|---|---|
| Sine, 5 Hz, ±1 octave | residue −41 to −66 dB; level right | below −119 dB |
| Sine, 30 Hz, ±1 octave | residue −28 to −52 dB; level up to 4 dB too high | below −88 dB |
| Square, ±1 octave | **bursts about 20 to 25 dB above the normal level** | no burst; residue −70 to −88 dB with 5 ms edges |
| Square, ±2 octaves | **bursts of 43 to 60 dB** | no burst; residue −32 to −80 dB with 5 ms edges |

*Why.* The filter applies its whole gain, which goes with the fourth power of the cutoff, at its input. The signals stored between its four
stages are therefore at a level that belongs to the cutoff of that moment. When the cutoff falls, they are suddenly far too large for
the new one, and the filter amplifies them until they have died away. On top of that it moves in steps of 64 frames.

*The repair*, both parts in the filter:

1. Give each of the four stages its own share of the gain, so that the stored signals no longer depend on the cutoff.
2. Move the cutoff along the curve's lines at every sample. Both together cost about a fifth more than the plain filter.

It is a second call, `MoogBank::applySweep()`, beside the plain one. When the cutoff stands still it is the plain one, bit for bit.

*What is left.* With a resonance of 4 the filter is at the edge of ringing by itself, and movement can still excite it: with a sawtooth as input
the output rose by up to about 17 dB in the repaired version too. Some songs in the repository use 4. A modulated filter is therefore held at 3.5, and the form says so when the filter is set higher. Square and saw
edges must be at least 5 ms long; with 1.3 ms the residue reached −20 dB.

### Does the filter's own envelope burst today?

**Not with any setting in the repository's songs.** I ran the filter with its real envelope code (`EnvelopeState`), driven as `ResonantFilter` drives it, for each combination of
`cutmin`, `cutmax`, `res` and envelope found in the songs, and for the library's sweeping pad. The input was a 110 Hz sine at −6 dBFS. The steps are what is left above 3 kHz.

| Setting | Decay | Level, now and repaired | Steps now, after the attack |
|---|---|---|---|
| 1100–11000 Hz, `res` 0.1, attack 1.1 or 10 ms (10 songs) | 1.17 s | equal within 0.1 dB | −57 dBFS |
| 1100–17500 Hz, `res` 0.9, attack 3 s (8 songs) | 3 s | equal | −63 dBFS |
| the other settings and the library pad | none | equal | none |

The cutoff falls by at most 0.014 octaves per step in these songs. Shortening the first setting's decay by hand shows where the fault begins:

| Decay | 0.3 s | 0.1 s | 0.05 s | 0.02 s | 0.01 s |
|---|---|---|---|---|---|
| Level too high by | 0.4 dB | 1.1 dB | 2.4 dB | 4 dB | 5 dB |

With a sawtooth and a decay of 10 ms it was 11 to 15 dB. So the fault is there for very short decays, which none of these songs has.

Two other things showed up:

- The envelope is never released: `ResonantFilter` does not react to the end of a note. The `release` that several songs give it has no effect. Giving it one
  would make the cutoff fall in every song that has it.
- The 1.1 ms attack opens the filter in one step, with a click of about −31 dBFS on the sine. It may well be part of those sounds' attack.

**Recommendation: leave the envelope's path as it is.** Changing it alters nearly every song with a sweeping filter by a little and repairs none. It would
become necessary with a release or a very short decay.

### The SoundFont voice's filter

`dsp::Biquad` does not have the fault, but it is audible when its coefficients are set too seldom: with today's 64 frames, a square of ±2 octaves overshoots by up to about 16 dB. **Finer coefficients fix it, and the depth need not
be limited.** Setting them exactly at every sample is not needed either. The worst residue of each way, over bases of 1.1 to 5 kHz and Q of 0.7 and 4:

| Coefficients set | Square ±2 octaves, 5 ms edges | Same, 10 ms edges | Sines | Cost of a voice's filter |
|---|---|---|---|---|
| every 64 frames, as now | −5 dB | −8 dB | −27 dB | 4.5 ns a sample |
| every 8 frames | −14 dB | −20 dB | −40 dB | 8 ns |
| at every sample | −47 dB | −50 dB | −71 dB | 35 ns |
| **every 16 frames, straight lines between** | **−38 dB** | **−45 dB** | **−71 dB** | **7 ns** |

At a Q of 0.7, which is what a patch without resonance has, the widest square was at −22 dB when set every 8 frames, and is at −43 dB with lines between every 16.

The cost of every sample comes from the tangent in each setting: about 0.17 % of a core for each voice, so 17 % for a hundred voices, against 3.4 % with lines and 2 % today. The times are
from one machine and a loop with nothing but the filter. A filter between two stable settings is stable too, so the lines are safe.

**Recommendation: lines between settings 16 frames apart, for modulated voices only.** At −38 dB the widest square at 5 kHz is what remains of a jump of four octaves in 5 ms,
and the repaired resonant filter leaves about as much. If it can still be heard, 10 ms edges are the next step.

## 6. Aftertouch and the LFO together

**They add**, in the parameter's offset unit, and the sum is limited once: an LFO of ±1 octave and a pressure
worth +2 octaves swing between +1 and +3. SoundFont files already do this between their own sources.

The other well-known use, pressure that brings the LFO in, is a source controlling another's depth. It belongs
to a later phase.

**Aftertouch should become a source in the same mechanism**, in phase 3, not in the first version. What it needs:

- **Smoothing.** It arrives as steps and is applied as steps today.
- **A resting value of 0.** Per-note pressure rests at 1 now because the resonant filter and the tremolo use it as a factor.
  Those two keep their rule until they are destinations themselves.
- **The Launchpad's pressure floor**, now built. A hard strike reads as
  high pressure at once, which is why the built-in brightness rule was turned off.

It should be a visible setting on the track, off until chosen. Pressure that a SoundFont file asks for stays in the
instrument and adds to the rest.

## 7. Nothing hidden

**Phase 1.**

- *Seen:* a row under the track in the outline, such as "LFO: resonant filter cutoff, 16 rows, −2 octaves".
- *Edited:* a form like the song settings (`FormModal`), opened by Enter or the context menu on
  that row, or by a command from the palette. It works in the terminal and in the window. A form applies on
  OK, so you hear a change after closing it.
- *Destination:* the form lists the parameters advertised by the instrument and the filter around the track. If there are
  none, or the chosen one is not there, the form and the row say so.

The form is enough until the rack is there, as you have confirmed.

**Phase 2** replaces the form with the rack (section 10).

**In the song file**, phase 1 wrote an `<lfo>` element inside the track. Phase 2 removes it, with its reader (section 10).

## 8. Time

The value depends on a row position with its fraction, `phase = start + position / rows`.

| Situation | What happens |
|---|---|
| Seek, offline render | the same position gives the same value; nothing is replayed |
| Loop, pattern break | the position jumps and so may the LFO, smoothed over 5 ms. There is no jump when the loop's length is a multiple of the cycle. |
| Tempo change | a rate in rows follows the tempo, with no jump |
| Swing | ignored: it moves notes, not rows |
| Clip in the arrangement | the song position, not the clip's start |
| Launched clip | rows since its launch (below) |
| Transport stopped | the LFO runs on (below) |

**Hertz (phase 2).** The same position must give the same value, so the phase is the time in seconds from row 0 to
the position, through every tempo change on the way. `SeekIndex` already lists the tempo
changes; it would add the seconds at each. Editing a tempo early in the song then shifts the LFO everywhere after
it. An LFO restarted by the note avoids that, needing only the voice's age.

**Launched clips** count rows from their launch, as you decided. The count is not reset when the clip loops, so a sweep can be longer than the
clip, and clips launched together, as in a scene, run in step. Its cost stays: a show recorded into the
arrangement can play back with another phase, since the arrangement counts from row 0. With cycles that divide a
bar there is no difference, as long as the song keeps one time signature.

**The transport stopped.** The LFO runs on. These were the options, which differ in what you hear when you play live notes:

| Option | What you hear | Cost |
|---|---|---|
| **1. Runs on** from where it stopped, at the song's tempo | live notes sweep as they do in the song | the same note at the same place sounds different each time; starting the transport makes the LFO jump to the position, over 5 ms; the renderer must count frames past its last row record |
| 2. Held at the position's value | live notes sound as that row does, without movement | the LFO cannot be tried without playing the song; at an unlucky row the sound is dull for no visible reason, and moving the cursor changes it. The least work. |
| 3. Off, the base value alone | live notes sound the same wherever the cursor is | the LFO is not heard at all, and the sound changes when the transport starts |
| 4. Starts with each note | each live note sweeps from the start, the same every time | needs a phase per voice, which is planned for phase 2; notes struck apart are out of step, unlike in the song, so what you try is not what plays |

You chose the first: sounds are tried with the transport stopped, and an LFO that stands still then cannot be judged.

## 9. Other sources, for later phases

Every source ends as the same curve, added to the same base. What differs is where the curve comes from.

| Kind | One value per | Known before rendering | Runs or is started | What it needs that an LFO does not |
|---|---|---|---|---|
| **Set by each note**: velocity, pitch, random per note | voice | yes | started | a value kept in each voice; the random one hashed from the note's place, as start phases are |
| Envelope started by the note | voice | yes, from the note's start and end | started | a state per voice, and the release |
| **Played by hand**: aftertouch, wheels, controllers, pads, faders | track, or voice for per-note pressure | yes, as events | runs | smoothing; recording into the pattern, or the take cannot be played back |
| **Running in time**: LFO, step sequence, slow drift | track, or voice when restarted | yes | runs | steps: a list of values. Drift: values hashed from the position, as the oscillators' pitch drift does. |
| **Written in the song**: commands, automation | track or note column | yes | runs | after a seek, the last value written before the position |
| **Taken from audio**: a track's level | track | **no** | runs | an order of rendering, or a delay |
| **Built from others**: one control on several destinations, a source on a source | that of its inputs | that of its inputs | that of its inputs | sources worked out in order, and circles refused |

The three differences you name come down to this:

- **Track or voice.** The voice call in section 3 takes a curve and does not ask who else got it, so each voice can
  get its own. A source per voice cannot control a track's parameter; the compiler refuses that.
- **Known before or after rendering.** Everything but a track's level is known before and fits as it is. A level must come from
  audio that is already rendered. Inside one top-level track, siblings can be rendered in order. Across top-level
  tracks the listening one must wait for the other or use a level that is up to 43 ms old, which would
  depend on the machine's settings and break section 8. That needs its own plan.
- **Running or started.** A running source reads the position; a started one reads the voice's age. Both reach
  the evaluator as a number.

One limit to know now: a source may change an LFO's *depth* freely, but changing its *rate* makes the phase depend on
everything before it, and a seek could no longer work it out directly.

## 10. Phases

**Phase 1: one LFO on a track, three instruments.** The five shapes, rate in rows, signed depth, sides, starting phase; the parameter
interface with SoundFont, the resonant filter and FM behind it; the outline row and the form; the song file; the song position, launched
clips and the stopped transport.

The order inside it, each step testable alone:

1. The resonant filter's repair, for a cutoff that follows a curve: `MoogBank::applySweep()` and its tests, in a pull request of its own. Nothing calls it before step 4.
2. The interface, and the three that advertise.
3. The oscillator, the row records and the curve.
4. The three that follow the curve.
5. The song file, the outline row and the form.

| Area | Files and classes | Added by the wider version |
|---|---|---|
| The oscillator | a new pure function and its settings, in `src/dsp/`. `LFOState` stays with SoundFont: it has only a triangle and counts instead of reading a position. | |
| Song | `LeafTrack`, `Song.cpp` (reading and writing), `TrackNodes`, `TrackCompiler` | `TrackCompiler` also resolves the target against the advertised list |
| Position | `RenderContext` (row records), `SongState::scheduleBlock()` | |
| Evaluation | `InstrumentTrackState` | `EffectTrackState`, for the filter around the track |
| Interface | `Track` (the function), a new `ParameterDescriptor` | `GenericInstrument` (passing on what it resolved to), `ResonantFilter`, `FM` |
| Voices | `VoiceState` (the call), `SoundFont.cpp` | `ResonantFilter.cpp`, `FM.cpp` |
| Filter code | | `MoogBank` in `dsp/ChannelBank.h` |
| User interface | `OutlineView`, `InteractiveUI`, `UI`, `CommandDescriptions.cpp` | the form's list of destinations |
| Documents | `docs/user-interface.md`, `docs/glossary.md` (LFO, modulation, parameter) | `docs/effects.md`, `docs/fm.md` |

The wider version drops two things the first plan had: the brightness attribute on the track and the shared low-pass filter.

**After the rack.** Phase 1 starts when the rack is merged, except step 1. The rack's branch changes many of the same files and
brings the parameter table, which phase 1 then extends.

Step 1 touches `MoogBank`, where the rack's branch adds a function that copies the filter's state. The two merge easily: the new state is inside the structure that is copied.

### Phase 2: shared sources and routings

The word is **source** for what produces a value, and **routing** for what takes it to a parameter. "Modulator" stays
SoundFont's word for a whole routing.

**Sources.** The song has one list of sources. The LFO is the only kind now; step sequences, drift, envelopes and a control
that moves several destinations come later. An LFO holds its shape, rate in rows and starting phase. Entries are numbered
per kind: LFO 1, LFO 2. A new one takes the lowest number that neither a source nor a routing uses.

**Routings.** A routing holds the source it names, the target, the depth and the sides. It sits on an instrument track or
in a pool instrument. One in an instrument applies on every track that uses the instrument. All routings to one parameter
add, wherever they sit, and the sum is limited once. Built-in sources (velocity, aftertouch, wheels) will be named without
an entry in the list; a name that is neither is kept in the file and does nothing.

**The file.**

```xml
<sources>
  <lfo id="lfo1" shape="sine" rows="16" phase="0"/>
</sources>
<instruments>
  <instrument id="i1" from="piano">
    <routing source="lfo1" target="soundfont.cutoff" depth="-2"/>
  </instrument>
</instruments>
...
<track instrument="i1">
  <routing source="lfo1" target="resonantFilter.cutoff" on="track" depth="-1" sides="two"/>
</track>
```

The element's name is the kind, so another kind is another element. `on="track"` is only for a routing on a track. The
phase 1 `<lfo>` element inside a track goes, with no conversion on load.

**Classes.** A `Source` is a number and a variant of the settings of each kind; a kind adds its settings, its table of
`ParameterDescriptor`s (which the rack makes its panel from, and the file is read by) and the function of position that gives its value.
Routings, the compiler, the curve and the voices do not know the kinds.

**Playback.** `TrackCompiler` gathers for each track its own routings and those of its instrument, resolves each source and
target, and gives the track one list. The track's state sums depth times source value into one curve per target, on the
points phase 1 uses. A launched clip still counts from its launch, so two tracks sharing a source can be out of phase there.

**The rack.** Its list gets an entry, Sources, with one panel for each source: shape, rate and phase, and the number of
routings that use it. A routing is no panel. It is a row at its destination: in the unit of the effect around the track, or
in the instrument's unit for a parameter inside the instrument, holding the source, depth, sides and a remove button. The
same unit has the control that adds one.

**Editing an instrument's routing.** Instruments have no editor, and this needs none: the instrument's unit on a track is
where the instrument's routings are shown, marked "instrument", and edited. A change there changes the pool instrument, so
it is heard on every track that uses it; the row says how many. Adding asks where the routing goes, this track or the
instrument, and offers the track first. An instrument that no track uses cannot be reached this way, only in the file.

**Removing a source** removes every routing that names it, in tracks and instruments, as one undo step, and the reply says
how many went. Keeping them idle would leave settings that a later source with the same number would silently pick up.
A routing whose source is missing can only come from a file: it is kept, does nothing, and says so.

Removing a track or an instrument removes its routings with it. Giving a track another instrument leaves the track's
routings, which are idle where the new one lacks the parameter.

The order, each step testable alone: the model and file; the compiler and the curve; the rack; the outline, commands and
documents.

**Phase 2, afterwards:** routings on a group, which replace "a group's LFO"; percussion tracks; the `biquadFilter`.
Hertz and restart with each note are built.

**Phase 3: pitch, volume and aftertouch.** Built. Aftertouch reaches each note's own parameters; a filter around a
track does not take it. The pressure floor is still to be tuned on hardware.

**Phase 3 as planned: pitch, volume and aftertouch.** Pitch and volume as destinations, then `-Vxy` and `-Txy`; the pressure floor, then
aftertouch as a built-in source. Phase 3 was taken up before the rest of phase 2.

The two destinations are built. A pitch routing counts in cents (to 2400), a volume routing in decibels (to 48).
`-Vxy` and `-Txy` are built as row commands (not yet as a note's fx), `x` the speed and `y` the depth as in Renoise,
which the earlier note here had the other way round.
Pitch is offered by the oscillator, FM, SoundFont and PadSynth, goes into each voice's slide ratio, and cuts chunks to
128 frames while routed. Volume is offered on every instrument track and is a gain on the track's mixed voices, so it
needs nothing of the instrument. Both are one value per track, running with the song position.

**Phase 4: the rest of the destinations.** Azimuth, sends and effect parameters, each effect in turn.

## 11. Tests and risks

**Tests, none of which needs listening**

- The oscillator alone: value at given positions for each shape, side and phase.
- *Same position, same sound:* the curve at a row is the same after playing from row 0, a seek, a loop and a pattern break,
  and across a tempo change, apart from the 5 ms after a jump.
- *Same whoever renders:* the curve is identical for different block sizes, with rendering ahead on and off.
- *Nothing changes without it:* the golden renders keep their exact hashes, and depth 0 is bit-identical to no LFO.
- *No allocation* in the evaluation, checked with `RtAudit`.
- Saving and loading, undo, and an edit during a held note, which must not cut it.
- The form and the outline row, through `TestBackend`.

**Added by the wider version**

- *It reaches the sound, in each of the three:* a held note's spectral centroid, measured per row, rises and falls with the LFO and the right way round. SoundFont uses the
  generated font (`Sf2LayersFixture`); the oscillators and FM need no fixture.
- *The filter alone:* a cutoff falling two and four octaves in 5 ms leaves the output's peak near that of a still filter, and its residue under a limit. Run at resonances of 0.5, 2 and 3.5.
  Today's filter fails this, which shows that the test works.
- *A still cutoff is bit-identical* to today's filter.
- *Both places of the filter:* inside the instrument and around the track, the centroid follows the same rows.
- *Advertising:* each of the three lists its parameter, also through an `instrument` element and nested effects; equal names are listed once; bare oscillators list nothing.
- *Several of the same:* in an instrument with two FM pairs, both indices move and keep their ratio.
- *A target that is not there:* the song loads, plays as without the LFO, keeps the element when saved, and the form says so.
- *Missing bases:* a filter with no cutoff and an FM index of 0 give finite output.

**Risks**

| Risk | Answer |
|---|---|
| The rack's branch changes `SongState`, `RenderContext`, `LeafTrackState`, `EffectTrackState`, `TrackCompiler`, `Song.cpp`, `ResonantFilter.cpp` and `ChannelBank.h`, as phase 1 must | start after its merge |
| The group track work changes the same track code. What is merged so far touched `Song`, `Controller`, `ClipPlayer`, `OutlineView`, `InteractiveUI` and `UI`, and more may follow in the playback code. | keep phase 1's changes small and additive, and bring in `main` before each step. Launching a group must start its tracks' LFOs together: test it. |
| A group's LFO (phase 2) depends on what a group becomes | leave it until that work has settled |
| The row records are missed in one of the places that move queued events, giving a wrong phase after a seek or a selection change | the test that compares renderers covers a seek and a selection change |
| The repaired filter still rings at a resonance near 4 | hold a modulated filter at about 3.5, and say so in the form |
| Nothing is heard, because the patch's filter is open or the base is missing | the downward default, and the messages in section 5 |
| Finer coefficient steps in the SoundFont filter cost time in every voice | lines between settings 16 frames apart, about half as much again as today for the filter; measure on a large song |
| An octave of FM index does not sound like an octave of cutoff | tune by ear, as agreed; the scale is one number in FM's code |

## 12. Decided and open

**Decided**

- Sources are shared by the song; routings are on tracks and in instruments. The pattern commands come later.
- Offsets are octaves on a cutoff. For FM, octaves on the index, to be tuned by ear.
- No fixed brightness setting on the track; the base is what exists.
- The first version covers SoundFont, the oscillator stack through its resonant filter, and FM. No low-pass is added inside the voices.
- The resonant filter around a track counts too, beside the one inside the instrument.
- An LFO names one parameter and is idle without it.
- A modulated resonant filter is held at a resonance of 3.5, and the form says so.
- A launched clip's LFO counts from the launch. While the transport is stopped the LFO runs on.
- A source can be used by any track, but only through a routing on that track or on its instrument, so nothing moves unseen.
- Removing a source removes its routings.
- The phase 1 `<lfo>` element is removed from the format, with no conversion.
- Hertz and the restart with each note wait for phase 2.
- `-V` becomes `-Vxy`, with speed and depth as in `-Txy`.

**Open, not needed for phase 1**

1. Should the resonant filter's own envelope use the repaired path, although no song in the repository needs it?
