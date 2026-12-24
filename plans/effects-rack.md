# Effects rack

A third view that shows the effects as a rack of hardware-like units. Phase 1:
the shared send bus's two effects. Phase 2: the effects in the track tree.
Every effect has a panel designed for it, with its name and its important
parameters. Nothing here is built yet; `effects-rack-mock.html` is a mock of the
four bus panels that can be operated: a direction, not a specification.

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
7. **A track effect can be added, removed and moved** (the outline does it), but
   the track is cut off when it is, and only the equalizer takes a change of
   settings while it plays. Phase 2 needs both for all of them, without
   disturbing what sounds.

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

So neither key moves the focus between a panel's controls, which is what cellui
does with a Tab nobody took. In the rack Left and Right do that, through the same
focus order.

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

**A panel is composed of widgets and nothing else.** It places cellui widgets on
a coloured plane, gives them values and colours, and listens to them. It draws no
picture, loads none, and has no drawing code of its own: every graph below is a
general widget fed with numbers. It never asks what the display can do.

A `RackPanel` subclass per effect lays its widgets out by parameter name from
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
    │    2 · 1      │  ◂ 3/16  ▸        │  ╱ │    │ ╲  │   Level
    │  4 · ◉ ·      │                   ╰────╯    ╰────╯
    │      · 8      │  [Static|Ping-pong|Orbit|Recede]  Speed
    └───────────────┘                  Feedback   Damp

Time is a stepper over useful fractions of a row, with free typing, since
`baseRows` is a fraction in the file.

### Granular: violet, a modern digital module

Dark screen, small flat knobs, a big lit FREEZE button.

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

Cream lettering and one oversized Drive knob. The graph is the transfer curve;
beside it a filter line whose ends are the two cut-offs.

    ┌ curve ──────┐   ╭──────╮   [Tanh|Asym|Soft|Fold]
    │        ╭─── │   │   ╱  │    Bias   Tilt   Trim   Diffuse   Level
    │     ╱       │   │  ╱   │   ┌ band ──────────────────────┐
    │ ───╯        │   ╰──────╯   │   ○▔▔▔▔▔▔▔▔▔▔▔▔▔▔▔▔▔▔▔○     │
    └─────────────┘    DRIVE     └ 20 Hz ─────────────── 16 k ┘

### Colour

- New `SynthPalette` entries per panel: plate, ink, accent, screen. Dark and
  light themes each have a set.
- Playing green and recording red are never a panel's colour. Haze's orange must
  be kept apart from `clip_override`, and the hues from the track colours.
- A plate is a plane: colour, border, rounded corners, elevation. What sets a
  panel apart is its colours, which widgets it has, their sizes and their
  arrangement. No screws, vents or other decoration.

`effects-rack-mock.html` shows the direction, in both themes. It is not a
specification: the first version is expected to look bad, and is improved in the
widgets, where every panel gains from it.

## New widgets, in cellui

All are focusable widgets with semantics, a disabled state, a tooltip, and a
look passed in (`ControlSkin`: colours and a few choices such as cap shape and
tick marks). They know nothing of effects.

**Each widget degrades by itself.** It draws what the display allows, in the
space it was given, and the application neither knows nor plans for it. Where a
widget cannot show or let one change everything it holds, it shows a short
reading of it and opens a popup with the rest on Enter or a click. The popup is
the widget's own, in cellui, and sets the same values through the same signals,
so the panel cannot tell the difference. For example, without pictures
`PolarPad` reads "0° ± 60°" and its popup has the two values as fields;
`CurveView` draws its line in characters and its popup has a field for each
handle's values. The same happens when a widget is given too little room.

`Knob` and a horizontal `Fader` on one row are `drawBarGauge()` (`Gauge.h`) with
the value beside it: characters on every display, in eighths of a cell. It fills
from the left only, so a bipolar value needs it to take a start as well as an
end. The pie beside it is not used for values: it reads as progress.

**`ValueControl`** is the shared base: the value, its `ValueScale`, drag, wheel,
arrows, fine, typed entry, reset, turn begin/end for undo, and the popup. Each widget below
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
| `PowerButton` | the round on/off button with the power symbol, lit while on; a standard cellui widget with a fixed look, so on/off is the same everywhere | every unit |
| `LatchButton` | a labelled button that stays down and lights | Freeze |
| `Stepper` | a value in a window with arrows; from `Spinner`'s compact form if it fits | delay time |
| `CurveView` | a curve from points it is given, with draggable handles, each tied to one or two values and with a short label; the plot and markers of the equalizer's editor are the start of it | decay, transfer, band; the equalizer, compressor, envelope |
| `PolarPad` | direction by angle and a second value by radius, plus marks | granular; shows the delay's taps |
| `RangeBar` | two ends dragged alone or together, over an optional waveform it is given | granular scan; later filter min/max |
| `LevelBar` | a meter; gain reduction runs downward | phase 2 |

`DropDown`, `PopupMenu` and `DragGhost` exist. `PowerButton` is a toggle to
semantics (`Role::CheckBox`, `Action::Toggle`), and shows its state
by shape as well as colour.

`Knob` draws itself with canvas and shows the result with `drawSharedImageAt()`,
as `Dial` does. A finely turned knob has many
positions, so they are rounded to a fixed number of steps, as the pie gauge does
with its 64, enough that one step is about a pixel at the rim. That bounds the
cache of shared pictures to steps times sizes and skins.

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

**Edits**: `Song::wrapTrack()`, `unwrapTrack()` and `reparentTrack()` exist, are
one undo step each and keep the ids of the tracks inside, and `effectRegistry()`
with `makeEffect()` is the list to add from, with settings that can be heard.
Still to write: switching an effect for another in one step, and exchanging two
in a chain. Mind:

- effect tracks have a column in the pattern editor and can hold commands;
  removing one drops them, so undo must restore them;
- the last playable track must survive;
- two effects can only trade places along one unbranched chain.

**Live**: adding, removing, reordering, switching and turning a track effect is an
ordinary thing to do while playing, so held notes go on through all of it.

A track's voices are in the track's own state, which does not know its parent. So
a new effect takes that state as its child (`releaseChild()`, `addChild()`) and
the voices are untouched; removing hands it back. Every change of structure is
that move. The effect fades from dry to wet over about 10 ms, or back. What
makes it more than two calls:

- Today `SongState::retireRestructuredTracks()` finds the tracks whose nesting
  has changed (`matchesTrack()`) and throws their states away, so they are cut
  off until their next note. This is the one place to change: instead of retiring
  such a state, take the leaf states out of it by id and put them under the new
  effect states. It sees undo and redo too. Only what is really gone is retired.
- With tracks rendered ahead, the queues, FIFO, render context and job progress
  are kept by the id of the top-level track, and wrapping changes which track
  that is. They must move to the new id, between two jobs of that track's worker.
  What is already rendered plays out dry, so the effect is heard a lead later.
- Chorus, Distortion and Tape work in mono and have their children built in mono,
  while a running track's state and voices are ambisonic, a format fixed when
  they are made. For a state that was moved in, the effect must derive its mono
  input itself. The W channel looks like the right source: test that it gives
  the same level and sound as a track built in mono. Removing is the reverse: the
  mono track has to be placed at its position again until its state is remade
  when nothing sounds.

Settings: the route exists. An effect gives `EffectTrackState` its id and
implements `settingsChanged()`, called on the rendering thread when the tracks
were edited, so knobs, undo and redo all arrive. Only `Equalizer` does it; the
others follow, one small change each. The selected track is rendered at the
playhead already, and the rack follows it, so a turned knob is heard at once.
Other tracks in the same effect may hear it a lead later.

Changes must also be free of clicks. The equalizer puts new coefficients in at a
block's edge, and a band that is switched on, off or to another type changes at
once. Glide the first and crossfade the second, in the DSP blocks, for all.

Test each of the effects: hold a note, add, turn, switch and remove the
effect, and check that the note never stops or clicks.

Effects inside instruments, which have a state per note, are not part of this.

**Panels**, with the attributes on them:

| Effect | Colour | Panel |
|---|---|---|
| Amplifier | theme | one Gain fader |
| Equalizer | theme | below |
| Biquad filter | theme | response curve with a handle; type; Freq, Q, Gain |
| Compressor | theme | transfer curve, live gain reduction; Threshold, Ratio, Knee, Pre, Post |
| Envelope | theme | envelope drawn with handles; the key scaling small |
| Resonant filter | silver-blue | big Cutoff, Resonance, a range where min and max differ |
| Tremolo | cream | Rate, Depth, a moving wave |
| Chorus | blue | Rate, Depth, Delay, Mix; Voices as lamps |
| Phaser | magenta | notches over the sweep; Rate, Min/Max, Feedback, Mix, Stages |
| Distortion | yellow | pedal: Type, Drive, Param (named by the type), curve |
| Tape | walnut and cream | preset large; Wow, Flutter, Saturation, Hiss, Dropouts, Rolloff, Mix; the other 25 or so under "More" |

### The equalizer

It has an editor already (`EqualizerDialog`, from the outline and
`edit-equalizer`), which becomes a panel. What becomes of its parts:

| Part | In the rack |
|---|---|
| `Equalizer`, `responseDb()` | as they are; the curve is `responseDb()` sampled |
| `UI::showEffectSettings(id)` | the way in from anywhere: goes to the rack with that unit selected |
| `Controller::findEqualizer()`, `setEqualizerBand()` | replaced by one for any effect, on `Song::editTrack()` |
| `begin`/`endEqualizerGesture()` | nothing in them is the equalizer's: rename them, and use them for every drag, the bus effects' too |
| `eqeditor`: axes, units to values, value text | `ValueScale` |
| `eqeditor`: nearest marker, move by an offset | `CurveView` |
| `eqeditor`: band rules (type cycle, no gain on a filter) | stay in synth |
| the plot, its markers and its drag | `CurveView` |
| the table of bands, drawn as text | widgets: the eight bands as a `SegmentedControl`, and `PowerButton`, type `DropDown`, Freq, Gain and Q knobs for the band chosen |
| the letter and digit keys, Space | dropped: they play notes and start playback in the rack |
| `EqualizerDialog` | removed once the panel does all it does; its tests move to the panel |

What it settled, to carry over: a press selects and only a drag moves; a drag
moves by as much as the pointer does, and straight up leaves the frequency alone;
Escape during a drag takes it back; each marker is a one-cell plane over the
plot, so its number shows over a picture; the view draws from the song, so undo
shows by itself.

## Order of work

Each step can be merged alone.

1. synth: tests for the two suspected faults (undo of a bus change, Haze during
   a drag), then the content-driven bus update, `editBusEffect()`, `enabled` and
   the click-free changes.
2. synth: descriptors and their test.
3. cellui: `ValueScale`, `ValueControl`, `Knob`, `Fader`, `PowerButton`,
   `LatchButton`, `SegmentedControl`, each in the gallery with its popup and its form without
   pictures. Bump the pin.
4. synth: third view, view ring, frame, generated panels, all actions. Usable
   here, and expected to look bad.
5. cellui `CurveView`, `PolarPad`, `RangeBar`; then the four panels: Reverb,
   Delay, Haze, Granular. Looks are improved from here on, in the widgets.
6. Phase 2: track racks with the equalizer's panel first, since its settings
   are live already; then the other effects' live settings, notes held through a
   change of structure, and the other panels a few at a time.

## Tests and docs

- Behaviour only, no layout or colour tests: a turned knob is heard (render and
  compare), one drag is one undo step, undo restores the sound, add, switch,
  remove and off, a save and load round trip, view ring and focus, no heap use on
  the audio thread (`RtHeapTests`).
- How a widget degrades, and that its popup sets the same value, is tested in
  cellui, once per widget. synth tests nothing about pictures.
- Update `docs/user-interface.md`, `docs/bus_effects.md` (it says there is no live
  control), `docs/glossary.md` (rack, unit, panel), `--help`,
  `CommandDescriptions.cpp`, `src/ui/CLAUDE.md` and cellui's `CLAUDE.md`.

## Not in this plan

More than two bus slots, effects inside instruments, user presets, A/B compare,
automation or a Launchpad page for effect parameters. The descriptors are what
the last two would need.

## Decided

- Tab goes round the three views, Shift+Tab goes back; neither moves the focus
  inside a panel.
- Panels are composed of widgets only; each widget degrades by itself, with a
  popup for what it cannot show.
- Units are stacked.
- Track effects can be changed while notes are held, without cutting them.
- Phase 2 is track effects only, not effects inside instruments.
- The on/off button is a standard cellui widget.
