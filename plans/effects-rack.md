# Effects rack

A third view that shows the effects as a rack of hardware-like units. Phase 1:
the shared send bus's two effects. Phase 2: the effects in the track tree.
Every effect has a panel designed for it, with its name and its important
parameters. Nothing here is built yet.

"Checked" below means read in the code; nothing was run.

## What decides the shape

1. **A bus parameter cannot be changed while the song plays.** The only live
   path is `SET_BUS_EFFECT`, which puts a default effect in the slot. A knob
   would be silent until the song is loaded again, so the engine comes first.
2. **Undoing a bus change does not reach the audio.**
   `Controller::resendTrackStateToAudio()` sends sends, mutes, solos and
   azimuths, not the bus. From reading only: confirm with a test first.
3. **`Haze::setParameters()` is not safe to call from a drag**, though its
   header says it is. It allocates a 4096-sample vector and runs that much
   silence through the effect each time, which also empties its pre-delay.
4. **No effect describes its parameters.** Ranges, units and names are in the
   DSP code and `docs/bus_effects.md`.
5. **`Dial` is not enough.** It has a one-letter caption, a linear scale, one
   size and one look, and is not a widget (no focus, no semantics).
6. **The bus is two fixed slots**, B feeding A. Adding fills an empty slot.
7. **There is no edit that wraps a track in an effect or takes one off**, and
   a track effect copies its parameters when its state is made. Phase 2 needs
   both.

## The view

`UI::View::RACK`, a workspace of its own as the other two are.

    ┌ Bus ───────────────────────────────────────────── return ┐
    │ A  ⏻ REVERB            Hall ▾                      ⋮     │
    │    (panel)                                         ▐ -6  │
    ├──────────────────────────────────────────────────────────┤
    │ B  ⏻ DELAY             Dub ▾                       ⋮     │
    │    (panel)                              to A ◯     ▐ -3  │
    └──────────────────────────────────────────────────────────┘

- Units are full width and stacked, as in a hardware rack. DAW device views run
  left to right along the bottom of the window; a rack in its own view has the
  height, and a full-width panel has room for a graph and named controls.
- A is above B, the order sends have everywhere else in the program. B feeds A,
  against the reading order, so B carries a knob named "to A". A's own
  chain send is never read, so it is not shown.
- The fader at the right is the bus return: the master track's Send A/B, the
  same value as the clip grid's master column. The effect's own `wet` is on the
  panel as "Level".
- An empty slot is a blank plate with "Add effect".
- The rack scrolls by parts of a row. A panel has a wide and a narrow layout;
  a unit can be folded to its title row (UI state, not saved in the song).

### Tab

Tab goes Live, Arrangement, Rack, Live. Shift+Tab goes the other way, so any
view is one press from any other. Neither the app nor its docs use Shift+Tab
today. In DAWs Tab flips the two main views and Shift+Tab turns to the
devices; this keeps both keys in that role with one ring.

The command `toggle-view` no longer toggles: rename it `next-view`, and add
`previous-view` and `rack-view`. `--view rack` too. Terminals must be checked
for delivering Shift+Tab as Tab with Shift.

About 30 places test the view, many as "Arrangement, else Live". Replace them
with a `switch`, or with a question about what is meant
(`showsClipGrid()`), before adding the third value.

## Working with a unit

| Action | Mouse | Keys |
|---|---|---|
| Choose a unit | click its title row | Page Up / Page Down |
| Go between controls | click | Left / Right, in panel order |
| Change a value | drag up and down, wheel | Up / Down |
| Finer | Shift with drag or wheel | Shift+Up / Shift+Down |
| Type a value | from the context menu | Enter, value, Enter |
| Back to the default | double-click | Delete on the control |
| On / off | the ⏻ button | `toggle-effect` |
| Add | click an empty slot | Enter on it |
| Switch | the name's ▾ | Enter on the title |
| Preset | the preset's ▾ | Enter on it |
| Remove | context menu | Delete on the title |
| Cut, copy, paste | context menu | the keymap's own |
| Move A to B | drag the title row | `move-effect-up` / `-down` |

- Title-row delete, double-click and Delete to reset, Shift for fine, the on/off
  button at the left of the title, and the preset menu in the title are the
  common DAW conventions (checked in the Live and Renoise manuals).
- Differs from the clip grid's dials, where one click opens typing. The rack
  has double-click reset, which cannot share with that. The clip grid stays.
- Note keys keep playing the current track, so one hears a change while making
  it. So no bare letter is a rack shortcut; Live's Q for hot-swap is left out.
- A drag, or a run of steps on one control, is one undo step.
- "Default" is the current preset's value. A changed preset shows as "Hall *".
  Choosing a preset drops every stored deviation.
- Switching keeps the slot's on/off state and nothing else; undo brings the old
  effect back with its settings. Swapping A and B swaps the effects, not the
  sends feeding them.
- `set-bus-effect-a/-b` stay, for the line prompt.

**Off** is a new stored attribute, `enabled="false"`, absent when on. A bus
effect that is off gives silence and feeds nothing to A; a track effect that is
off passes its input through. Both fade over about 10 ms and stop using CPU.

## Panels

One frame, one body per effect. The frame (title row, ⏻, name, preset, menu,
return) is the same everywhere, so the hand always finds it. Everything inside
is the effect's own: layout, plate, controls' look, lettering and graph.

A `RackPanel` subclass per effect lays its controls out by parameter name from
the descriptors. An effect with no subclass yet gets a plain generated panel,
which is also phase 2's starting point.

The graph is a control: its handles are the parameters beside it. It is drawn
from the settings, not from the audio, except where marked live.

### Reverb: theme colours

A studio rack unit: plain plate, thin lines, white pointers. The graph is the
decay: a gap for the pre-delay, then a falling tail; damping darkens its end.

    ┌ decay ─────────────────────────┐   ╭──╮   ╭──╮   ╭──╮   ╭──╮
    │      │█▇▆▅▅▄▄▃▃▃▂▂▂▂▁▁▁▁        │   │ ╱│   │╱ │   │ │ │   │╲ │
    │      ○                ○        │   ╰──╯   ╰──╯   ╰──╯   ╰──╯
    └ 0 ─────────────────── 1.8 s ───┘   Size   Decay  Damp   Pre    Level

### Delay: teal, a tape echo

Large time selector, big knobs with skirts. The graph is a top view of the
listener with the four taps where they are heard; the repeats fade outward, and
the pattern shows as movement.

    ┌ echoes ───────┐   Time            ╭────╮    ╭────╮
    │    2 · 1      │  ◂ 3 rows ▸       │  ╱ │    │ ╲  │   Level
    │  4 · ◉ ·      │                   ╰────╯    ╰────╯
    │      · 8      │  [Static|Ping-pong|Orbit|Recede]  Speed
    └───────────────┘                  Feedback   Damp

Time is a stepper over useful fractions of a row, with free typing, since
`baseRows` is a fraction in the file.

### Granular: violet, a modern digital module

Black screen, small flat knobs, a big lit FREEZE button.

    ┌ last 5 s ─────────────────────────┐ ┌ direction ─┐
    │  ▁▂▅▃▂▁▁▃▆▅▃▁▁  ▒▒▒▓▓█▓▓▒▒▒  ▁▂▃  │ │    ░▒░     │ ╔════════╗
    │                 └ position ±      │ │   ▒◉▒      │ ║ FREEZE ║
    └───────────────────────────────────┘ └────────────┘ ╚════════╝
    Grain   Density   Pitch ±   Level ±   Spread   Elevation    Level

The screen shows the scan position and its jitter as a window over the buffer
(the waveform is live, and comes last). The direction pad sets azimuth by
angle and spread by radius. Density must show the value in use, since the
engine raises it to keep the grains overlapping.

### Haze: burnt orange, a valve saturator

Cream lettering, one oversized Drive knob, a glowing window whose light follows
the drive. The graph is the transfer curve; under it a filter line whose ends
are the two cut-offs.

    ┌ curve ──────┐   ╭──────╮   [Tanh|Asym|Soft|Fold]
    │        ╭─── │   │   ╱  │    Bias   Tilt   Trim   Diffuse   Level
    │     ╱       │   │  ╱   │   ┌ band ──────────────────────┐
    │ ───╯        │   ╰──────╯   │   ○▔▔▔▔▔▔▔▔▔▔▔▔▔▔▔▔▔▔▔○     │
    └─────────────┘    DRIVE     └ 20 Hz ─────────────── 16 k ┘

### Colour

- New `SynthPalette` entries per panel: plate, ink, accent, screen. Dark and
  light themes each have a set; the 16- and 8-colour themes use a palette entry
  for the accent and the terminal's own background for the plate.
- Playing green and recording red are never a panel's colour. Haze's orange must
  be kept apart from `clip_override`, and the hues from the track colours.
- A picture covers the text under it in cellui, so a plate cannot be one big
  picture with text on it. A plate is a plane (colour, border, rounded corners,
  elevation), and the drawn detail (knobs, graphs, screens, screws, vents) is
  pictures in cells with no text. Names and values stay cell text, so they are
  sharp and work in a terminal.
- With no pictures, a knob is a small arc of characters or a bar with its value,
  and a graph is braille or blocks. Colour and layout still tell the panels
  apart.

Before any panel code: an HTML mock of the four panels in both themes, as
`modern-look-mock.html` was, to settle the looks cheaply.

## New widgets, in cellui

All are focusable widgets with semantics, a disabled state, a tooltip, and a
look passed in (`ControlSkin`: colours, cap shape, pointer, tick marks). They
know nothing of effects.

**`ValueControl`** is the shared base: the value, its `ValueScale`, drag, wheel,
arrows, fine, typed entry, reset, and turn begin/end for undo. Each widget below
adds only its picture and geometry. `Dial` gets its gestures from here
later, so there is one implementation; not needed for phase 1.

**`ValueScale`** maps a value to 0..1 and to text: linear, logarithmic (Hz,
seconds), dB with an off position, or steps; bipolar or not; unit and precision
("1.8 s", "2.4 kHz"). It also reads typed text ("2.4k").

| Widget | What | First used by |
|---|---|---|
| `Knob` | S, M, L; name under it, value on hover, focus or drag; bipolar arc from the centre; skins | all |
| `Fader` | vertical or horizontal, tick marks, optional level behind it | bus return |
| `SegmentedControl` | all of a few options shown, one lit | Haze shape, delay pattern |
| `LampButton` | a latching button that lights | ⏻, Freeze |
| `Stepper` | a value in a window with arrows; from `Spinner`'s compact form if it fits | delay time |
| `CurveView` | a curve with draggable handles, each tied to one or two values | decay, transfer, band; later EQ, compressor, envelope |
| `PolarPad` | direction by angle and a second value by radius, plus marks | granular; shows the delay's taps |
| `RangeBar` | two ends dragged alone or together | granular scan; later filter min/max |
| `LevelBar` | a meter; gain reduction runs downward | phase 2 |

`DropDown`, `PopupMenu` and `DragGhost` exist. `Checkbox` is replaced by
`LampButton` here for looks.

Knob pictures go through `drawSharedImageAt()`. A finely turned knob has many
positions, so its angle is rounded to what a pixel can show, and the cache of
shared pictures needs a limit or it grows with every drag.

## Engine, phase 1

**Descriptors** (`model/EffectParameters.h`), one table per effect, used by both
phases:

    { "decay", "Decay", Unit::SECONDS, 0.1f, 20.0f, Taper::LOG }
    { "shape", "Shape", choices... }

The attribute name is the key. The default is asked of the effect, since it
depends on the preset. The display range may be narrower than what the file
allows (`decay` has no upper limit); a value outside it is shown, pinned at the
end, and not changed until turned. `BusEffectDescriptor` gets a display name.

A test checks each descriptor against its class: every attribute is one that
`storeParameters()` writes, and both ends of the range survive a round trip.

**Editing**: `Song::editBusEffect(slot, fn)`, as `editTrack()`: a scratch copy
is changed and what differs is written to the node. Today the only write
replaces the node.

**To the audio**: the published `CompiledTracks` already holds the bus slots
with their settings. At the start of a block, `SongState` compares each slot
with the last one it applied:

- same effect, other settings: `copyParameters(from)`, plain numbers, no
  allocation, no strings;
- another effect: the running one fades out and the new one comes in.

Knobs, presets, undo and redo then all work with no event, and none can be
forgotten. A slot must be recompiled only when its node changed, so that an
unrelated edit does not look like a bus change.

The new effect must not be constructed on the audio thread: its buffers are
large (`setBusEffectKind()` does this today). The UI thread makes it at the
engine's sample rate and `SET_BUS_EFFECT` carries it with its node's id; it is
swapped in when the two agree. The old one goes back to be freed.
`BusEffectLiveUpdateTests` pins the opposite of this (a model edit does not
reach the audio) and changes with it.

**Without clicks**, per effect:

- Haze: no warm-up and no allocation on a change; glide its gains and filter
  settings; warm up only at construction and on a change of shape.
- Delay: a new time jumps the read position today; crossfade the old and new.
- Reverb: size already fades; damping, decay and pre-delay need checking.
- Granular: settings apply to new grains; check the direction and level.

Default settings must leave the golden renders as they are.

## Phase 2: the track tree

The rack gets a list at the left: Bus, then the tracks, then the master. It
follows the current track when a track is chosen elsewhere, unless Bus is
selected. Units run from the sound outward, as the signal does: instrument,
innermost effect, outermost effect, sends. The sound's source is a plain unit
with the instrument's name.

An effect can wrap several tracks. Such a unit appears in each one's rack marked
"also on T3, T4", since a change is heard on all.

**Edits**: `Song::wrapTrack(id, effect)`, `unwrapTrack(id)` (its children take
its place), `replaceEffect(id, type)` and `moveEffect()`. Each keeps the ids of
the tracks inside, so clips and arrangement still find them. Mind:

- effect tracks have a column in the pattern editor and can hold commands;
  removing one drops them, so undo must restore them;
- the last playable track must survive;
- two effects can only trade places along one unbranched chain.

**Live**: `Track::getState()` finds a running state by id and keeps it, so
neither new settings nor a new wrapper reaches it.

- Settings: `EffectTrackState::copyParameters(const Track &)`, applied through
  `SongState::onTrack()`, since a track may be rendered ahead by a worker. The
  change is then heard up to that lead later, unless the track is in the realtime
  set; put the track being edited there.
- Structure: the old state must move under the new wrapper with its voices
  intact. If that is too intrusive, `retireTrackState()` and a short fade are
  the first version: DAWs promise uninterrupted audio here, this would cut
  held notes.

**Instrument effects**: the same elements also sit inside instruments, with one
state per note. By count they are most of the effects in the example songs
(116 envelopes, 75 resonant filters; not split by place). They come last, marked
"per note" and naming the tracks that share the instrument. New settings apply
to new notes. An instrument that comes from the library is shown, not edited.

**Panels**, with the attributes on them:

| Effect | Colour | Panel |
|---|---|---|
| Amplifier | theme | one Gain fader |
| Biquad filter | theme | response curve with a handle; type; Freq, Q, Gain |
| Compressor | theme | transfer curve, live gain reduction; Threshold, Ratio, Knee, Pre, Post |
| Envelope | theme | envelope drawn with handles; the key scaling small |
| Resonant filter | silver-blue | big Cutoff, Resonance, a range where min and max differ |
| Tremolo | cream | Rate, Depth, a moving wave |
| Chorus | blue | Rate, Depth, Delay, Mix; Voices as lamps |
| Phaser | magenta | notches over the sweep; Rate, Min/Max, Feedback, Mix, Stages |
| Distortion | yellow | pedal: Type, Drive, Param (named by the type), curve |
| Tape | walnut and cream | reels, preset large; Wow, Flutter, Saturation, Hiss, Dropouts, Rolloff, Mix; the other 25 or so under "More" |

## Order of work

Each step can be merged alone.

1. synth: tests for the two suspected faults (undo of a bus change, Haze during
   a drag), then the content-driven bus update, `editBusEffect()`, `enabled` and
   the click-free changes.
2. HTML mock of the four panels; settle looks with the user.
3. synth: descriptors and their test.
4. cellui: `ValueScale`, `ValueControl`, `Knob`, `Fader`, `LampButton`,
   `SegmentedControl`, each in the gallery. Bump the pin.
5. synth: third view, view ring, frame, generated panels, all actions. Usable
   here, if plain.
6. cellui `CurveView`, `PolarPad`, `RangeBar`; then the four panels: Reverb,
   Delay, Haze, Granular.
7. Phase 2: read-only track racks, live settings, wrap/unwrap, the panels a few
   at a time, instrument effects.

## Tests and docs

- Behaviour only, no layout or colour tests: a turned knob is heard (render and
  compare), one drag is one undo step, undo restores the sound, add, switch,
  remove and off, a save and load round trip, view ring and focus, no heap use on
  the audio thread (`RtHeapTests`).
- e2e: the rack in a terminal without pictures.
- Update `docs/user-interface.md`, `docs/bus_effects.md` (it says there is no live
  control), `docs/glossary.md` (rack, unit, panel), `--help`,
  `CommandDescriptions.cpp`, `src/ui/CLAUDE.md` and cellui's `CLAUDE.md`.

## Not in this plan

More than two bus slots, user presets, A/B compare, automation or a Launchpad
page for effect parameters. The descriptors are what the last two would need.

## To decide

1. Tab as a ring of three, with Shift+Tab back? Assumed yes.
2. Stacked units, not a left-to-right chain? Assumed yes.
3. Colours: Reverb in the theme's, Delay teal, Granular violet, Haze orange?
   To be settled on the mock.
4. Is a cut in held notes acceptable at first when an effect is added to a
   playing track? Assumed yes, for the first version of phase 2 only.
