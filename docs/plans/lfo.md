# Plan: low-frequency oscillators

Status: a plan, nothing built. It comes from reading the code of `main` and of the effects
rack's branch as they stood on 2026-12-24. No sound was rendered or measured for it, so
statements about how something will sound are expectations.

## Summary

**Recommendation.** Build the LFO as a modulator on a track. It is a setting stored in the
track, shown under the track in the outline and edited in a dialog. The first version is one
LFO that controls the brightness of a track played by a SoundFont instrument.

**How it reaches the sound.** The LFO is not a node of the render tree and sends nothing. Its
value is a pure function of its settings and the position in the song. Whoever renders the
voices works the value out for the frames it is about to render and adds it to the parameter's
base value. This matters because tracks are rendered ahead on worker threads, at different
times and in no fixed order, so no value could safely be handed from one track to another
while they render.

**Three things that differ from the task's assumptions**

1. *Aftertouch controls brightness almost nowhere today.* It does so in a SoundFont whose file
   asks for it, and in a resonant filter inside an instrument that has `aftertouch="true"`, which no
   song in the repository uses. A built-in rule that gave brightness to brass, reeds, pads and
   leads exists, but is off by default. FM, additive, PadSynth, oscillator, noise and
   sample voices ignore pressure. Brightness is therefore new work in every instrument but
   the SoundFont one.
2. *The SoundFont interface is not fit to be promoted.* It is a table of nine generator
   numbers applied once, when the instrument loads, plus a modulator list of which only the
   channel pressure entries are evaluated. Its form is worth keeping (source, amount,
   destination, added in cents). The table that fits is `EffectParameters`, on the rack's branch.
3. *The rack has moved on.* Its branch already has panels for the track effects as well as the
   bus effects, and makes a plain panel from a parameter table. An LFO that has such a
   table gets its panel almost free.

**Decisions I need from you** (the full list is at the end)

| | Decision | I recommend |
|---|---|---|
| A | Which of the three places first | the track |
| B | What brightness is | an offset in octaves on the instrument's own filter or spectrum |
| C | Whether a track also gets a fixed brightness setting | yes, in the first version |
| D | What a launched clip's LFO counts from | the clip's launch |
| E | Whether an LFO may reach another track | no; a group's LFO reaches the tracks in it |
| F | Whether hertz can wait for phase 2 | yes; the first version counts in rows |

## 1. What an LFO is here

| Property | Choice |
|---|---|
| Shape | sine, triangle, saw up, saw down, square. Random steps come later; they are another source (section 9). |
| Rate | the length of a cycle in rows, fractions allowed. Hertz in phase 2. |
| Depth | signed, in the destination's unit: octaves for brightness |
| Sides | two-sided (−1 to 1, around the base) or one-sided (0 to 1, away from it) |
| Starting phase | 0 to 360 degrees |
| Restart | with the song position; in phase 2 also with each note |

With a one-sided LFO the sign of the depth gives the direction, so there is no separate
setting for it. For brightness the default should be one-sided and downward, because many
SoundFont patches have their filter fully open and nothing above the base can be heard.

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
- `docs/commands.md` gives `x` as the depth and `y` as the speed for `-T`; `-V` should match.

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
   compiled tracks: the settings, and the destination as a fixed index. The audio side looks up
   no names.
2. **Schedule.** `SongState::scheduleBlock()` records where each row begins (frame, row number,
   samples in the row) in the `RenderContext`, next to the events it already queues. This is the one
   new thing the sequencer hands over. It is delayed, dropped and restored with the other queues when
   the user seeks or a track moves between a worker and the callback.
3. **Evaluate.** Before `InstrumentTrackState` renders its voices, it fills a small curve: the
   source's value every 64 frames, counted from the start of the row, with straight lines between.
4. **Apply.** Each voice gets the curve through a new `VoiceState` call that, like
   `setPitchRamp()`, passes through the effects inside an instrument to the voices. It adds
   the curve to its base value and limits the sum once.

How this meets the four conditions:

- **Before the audio it affects.** The curve is made by the same thread, just before the voices.
- **No clicks or stepping.** 64 frames are 1.3 ms at 48 kHz. A gain or an FM index follows the lines
  sample by sample. The SoundFont filter sets its coefficients every 64 frames, as it does
  now for the patch's own LFO. The square and saw edges become 1.3 ms ramps. After a jump in position or a
  changed setting, the first 64 frames run from the last value to the new curve, the only place where the
  value depends on what came before. Volume will need longer ramps.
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
A group's and a track's LFO on the same parameter add up.

## 4. Destinations

A parameter can be controlled when it has a base value, a unit in which offsets add, limits, and code that
accepts a changing value without a click. The sum is `limit(base + source 1 + source 2 + ...)`. Pitch and
brightness add in octaves or cents and volume in decibels, so that the same depth sounds alike at any base.

### Is the SoundFont interface fit for this?

No. There are two parts to it:

- `SF2GeneratorTable` names nine generators with their ranges: the filter's cutoff and eight settings
  of the volume envelope. A `generator` element in the song replaces the patch's value. It has no labels and no
  way to change a value while a note sounds.
- `SF2Modulator` reads the file's modulators with their curves. Only those driven by channel pressure
  are evaluated. Velocity, controllers, the pitch wheel and the format's standard modulators are not.

Of the format's own per-voice sources, the vibrato LFO, the modulation LFO, the modulation envelope and the
volume envelope are all implemented.

### The interface

| Option | Cost |
|---|---|
| Extend the generator table to all instruments | other instruments would have to speak in SoundFont numbers and units |
| **One table for instruments and effects, from the rack's `EffectParameter`** | depends on an unmerged branch, so phase 1 needs a small stand-in |
| A new table for instruments only | two descriptions of the same idea, and two kinds of rack panel |

**Recommendation: the second.** `EffectParameter` already has the name, label, unit, range and scale of a knob.
It needs two more facts: whether a parameter can be controlled while it sounds, and whether it has one value per
voice or one per track. It should then lose "Effect" from its name (`ParameterDescriptor`). An instrument
lists its own through a virtual function on `Instrument`; one that contains others lists what they have. SoundFont
becomes one implementer, mapping brightness to its cutoff in cents.

Phase 1 needs only the function and one entry, brightness, so it takes nothing from the rack's branch.

### Candidates

| Destination | Scope | What it takes |
|---|---|---|
| Brightness | voice | section 5 |
| Pitch | voice | little: added to the slide's ramp. Additive voices cannot move in pitch once started, and noise has none. |
| Volume | voice or track | a gain curve where voices are mixed; square and saw need softer edges |
| Azimuth, sends | track | ramps exist (`LeafTrackState`); the LFO must add to them without writing over the setting or the commands |
| Track effect parameters | track | each effect needs a way to take a changing value. The rack's live editing rebuilds the effect and crossfades, which is right for a knob but not for an LFO. |
| Bus effect parameters | song | the same, and the bus is rendered at the playhead in the callback, so it needs row records of its own |

Pitch and volume should come next, since `-V` and `-T` need them.

## 5. Brightness in each instrument

| Instrument | What it has now | What brightness would be |
|---|---|---|
| SoundFont | a low-pass filter per voice; the patch's LFO, envelope and pressure add to the cutoff | an offset on the cutoff: one more term in a sum that is there |
| FM | the modulation index, fixed at the note apart from its decay | the index multiplied by 2 to the offset, with a ceiling against aliasing; applied per sample |
| Additive | the excitation's low-pass, applied to the partials when the note starts | a filter on the finished sound at first; later a gain per partial, as overtone glides have |
| PadSynth | a table built before the note | a filter |
| Oscillator | none | a filter on each group of voices that has its own direction |
| Noise | white or pink | a filter |
| Sample track | none | a filter; these voices are of another class, so later |

| Option | Cost |
|---|---|
| One low-pass on every voice, SoundFont included | one piece of code, but a patch whose own filter is already low would not react to an LFO on a second, open filter |
| Each instrument its own | the best sound, and the most work |
| **Its own where it has one (SoundFont, FM), a shared low-pass elsewhere** | two paths to test |

**Recommendation: the third.** The shared filter is called from each voice's render, as the overtone comb
is now, and costs nothing until used. It should be a state-variable filter, which stays well behaved while its
cutoff moves; the existing biquad is safe only with small steps.

**Why a track needs a fixed brightness setting too.** An open filter sits near 20 kHz. Two octaves down is 5 kHz, which
hardly touches a low pad, and nothing at all happens upward. With a base of, say, −3 octaves the LFO can
swing both ways and later pressure can open the sound. It is one number added to the same sum, visible beside the
LFO, and useful alone.

**One detail in SoundFont.** The filter switches itself off when the cutoff passes the format's upper limit, and
switching in mid-note can click. A track that is modulated should hold the cutoff at the limit instead. A track that
is not must keep today's path, so that its output stays bit-identical.

## 6. Aftertouch and the LFO together

**They add**, in the destination's unit, and the sum is limited once: an LFO of ±1 octave and a pressure
worth +2 octaves swing between +1 and +3. SoundFont files already do this between their own sources.

The other well-known use, pressure that brings the LFO in, is a source controlling another's depth. It belongs
to a later phase.

**Aftertouch should become a source in the same mechanism**, in phase 3, not in the first version. What it needs:

- **Smoothing.** It arrives as steps and is applied as steps today.
- **A resting value of 0.** Per-note pressure rests at 1 now because the resonant filter and the tremolo use it as a factor.
  Those two keep their rule until they are destinations themselves.
- **The Launchpad's pressure floor** (`plans/launchpad-pressure-floor.md`), not built yet. A hard strike reads as
  high pressure at once, which is why the built-in brightness rule was turned off.

It should be a visible setting on the track, off until chosen. Pressure that a SoundFont file asks for stays in the
instrument and adds to the rest.

## 7. Nothing hidden

**Phase 1.**

- *Seen:* a row under the track in the outline, such as "LFO: brightness, 16 rows, −2 octaves", and
  the brightness setting in the same place.
- *Edited:* a form like the song settings (`FormModal`), opened by Enter or the context menu on
  that row, or by a command from the palette. It works in the terminal and in the window. A form applies on
  OK, so you hear a change after closing it.
- *Not supported:* if the instrument has no brightness yet, the form and the row say so.

The alternative is a dialog that writes each change at once, as the equalizer's does. It is nicer to
use, but it is thrown away when the rack arrives. I would not build it.

**Phase 2, in the rack.** The LFO gets a parameter table, from which the rack makes a panel. It stands
apart from the chain of effects, since no audio passes through it. The rack panel replaces the form, and the
outline row opens the panel. Later the knob it moves can show the range of the movement.

**In the song file.** The LFO is an element inside the track, and the base is an attribute of the track:

```xml
<track instrument="i1" brightness="-1">
  <lfo target="brightness" shape="sine" rows="16" depth="-2" sides="one" phase="0"/>
</track>
```

An element, not attributes, leaves room for several. In the document it is a node in a slot of its own, as an instrument's `generator` elements are
nodes, so undo, copying and publishing come with it. It must not be a child track, because a change in the
nesting of tracks cuts sounding voices. Values at their default are not written, and existing songs need no change.
A build from before the LFO will refuse a song that has one, because it takes any element inside a track for a track.

## 8. Time

The value depends on a row position with its fraction, `phase = start + position / rows`.

| Situation | What happens |
|---|---|
| Seek, offline render | the same position gives the same value; nothing is replayed |
| Loop, pattern break | the position jumps and so may the LFO, smoothed over 1.3 ms. There is no jump when the loop's length is a multiple of the cycle. |
| Tempo change | a rate in rows follows the tempo, with no jump |
| Swing | ignored: it moves notes, not rows |
| Clip in the arrangement | the song position, not the clip's start |
| Launched clip | rows since its launch (below) |
| Transport stopped | the LFO runs on at the song's tempo from where it stopped, so live notes have it. Starting returns it to the position. |

**Hertz (phase 2).** The same position must give the same value, so the phase is the time in seconds from row 0 to
the position, through every tempo change on the way. `SeekIndex` already lists the tempo
changes; it would add the seconds at each. Editing a tempo early in the song then shifts the LFO everywhere after
it. An LFO restarted by the note avoids that, needing only the voice's age.

**Launched clips.**

| Option | Effect |
|---|---|
| The live clock, shared by all launched clips | tracks with the same settings always run in step; the same launch gives another phase each time, unless the cycle divides a bar |
| **Rows since the launch** | each launch sounds the same; clips launched together, as in a scene, run in step |
| The row inside the clip | the cycle starts over each time the clip loops, so no sweep can be longer than the clip |

**Recommendation: rows since the launch**, not reset when the clip loops. The cost is that a show recorded into
the arrangement can play back with another phase, since the arrangement counts from row 0. With cycles that divide a
bar the choice makes no difference, as long as the song keeps one time signature. If this turns out to matter, a "restart with the clip" setting covers both views.

Two existing effects do not follow this rule: the tremolo and the phaser keep a phase that a seek does not
set. This plan leaves them alone; an LFO on volume will be the better tremolo.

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

**Phase 1: one LFO, brightness, one track.** The five shapes, rate in rows, signed depth, sides, starting phase; the fixed
brightness setting; SoundFont instruments only; the outline row and the form; the song file; the song position, launched
clips and the stopped transport.

| Area | Files and classes |
|---|---|
| The oscillator | a new pure function and its settings, in `src/dsp/`. `LFOState` stays with SoundFont: it has only a triangle and counts instead of reading a position. |
| Song | `LeafTrack`, `Song.cpp` (reading and writing), `TrackNodes`, `TrackCompiler` |
| Position | `RenderContext` (row records), `SongState::scheduleBlock()` |
| Evaluation | `InstrumentTrackState` |
| Voices | `VoiceState`, `EffectVoiceState`, `Instrument`, `SoundFontVoice` |
| Interface | `OutlineView`, `InteractiveUI`, `UI`, `CommandDescriptions.cpp` |
| Documents | `docs/user-interface.md`, `docs/glossary.md` (LFO, brightness, modulation) |

**Phase 2: every instrument, and the rack.** FM and the shared filter; percussion tracks; groups; the shared parameter table; the panel, once
the rack is merged; hertz; restart with each note.

**Phase 3: pitch, volume and aftertouch.** Pitch and volume as destinations, then `-Vxy` and `-Txy`; the pressure floor, then
aftertouch as a source; several LFOs on a track.

**Phase 4: the rest of the destinations.** Azimuth, sends and effect parameters, each effect in turn. LFOs inside
instruments, if they are still wanted.

If the rack is not merged when phase 1 is done, the part of phase 2 that needs no rack can go ahead.

## 11. Tests and risks

**Tests, none of which needs listening**

- The oscillator alone: value at given positions for each shape, side and phase.
- *Same position, same sound:* the curve at a row is the same after playing from row 0, a seek, a loop and a pattern break,
  and across a tempo change, apart from the 64 frames after a jump.
- *Same whoever renders:* the curve is identical for different block sizes, with rendering ahead on and off.
- *It reaches the sound:* a held note from the generated SoundFont (`Sf2LayersFixture`), its spectral centroid measured per row, rises and falls
  with the LFO and the right way round.
- *No clicks:* with a square LFO, the largest jump between samples stays near that of the same note unmodulated.
- *Nothing changes without it:* the golden renders keep their exact hashes, and depth 0 with base 0 is bit-identical to no LFO.
- *No allocation* in the evaluation, checked with `RtAudit`.
- Saving and loading, undo, and an edit during a held note, which must not cut it.
- The form and the outline row, through `TestBackend`.

**Risks**

| Risk | Answer |
|---|---|
| The rack's branch changes `SongState`, `RenderContext`, `LeafTrackState`, `TrackCompiler` and `Song.cpp`, as phase 1 must | keep phase 1's changes there small and additive; expect one merge by hand |
| The row records are missed in one of the places that move queued events, giving a wrong phase after a seek or a selection change | the test that compares renderers covers a seek and a selection change |
| Nothing is heard, because the patch's filter is open | the downward default and the fixed brightness setting |
| The filter's coefficients for every voice, every 64 frames | the cost patches with their own filter LFO already have; measure on a large song before phase 2 |
| Depth means different things in different instruments | the unit is octaves everywhere, but it will not sound equal; tune FM's scale by ear |

## 12. Open questions

1. Track first, then pattern commands, then instruments: is that the right order?
2. Is brightness in octaves, meaning cutoff for a filter and index for FM, what you had in mind?
3. Should a track have a fixed brightness setting in the first version?
4. Should a launched clip's LFO count from the launch, or from the clock all launched clips share?
5. Is it right that an LFO cannot reach another track, except from a group to the tracks in it?
6. Can hertz and the restart with each note wait for phase 2?
7. Is a SoundFont-only first version enough, or must it include FM or PadSynth to be useful to you?
8. Should the LFO keep running while the transport is stopped?
9. Should `-V` become `-Vxy`, with depth and speed as in `-Txy`?
10. Is a form that applies on OK good enough until the rack arrives?
11. Existing plans are in `plans/` and are deleted when done; should this one move there?
