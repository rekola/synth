# Launchpad

A connected Novation Launchpad (Mini MK3 / X) is optional; the
terminal UI does everything without one. Each connected device has its own
grid mode, so one can sit in Live View while another does note entry.

## Where it comes from

- **Buttons.** The right-hand column carries the Launchpad X's own labels
  (Record Arm, Volume, Pan, Send A, Send B, Stop Clip, Mute, Solo) and
  launches a scene while mixer submode is off. In the shift layer, Undo, Redo
  and the click sit where Novation's Launchpad Pro MK3 puts them, and the Tempo
  and Swing views follow that device's views; the other shift functions are
  ours.
- **Custom.** A grid of held, non-destructive per-track effects is the
  performance mode of hardware trackers (Polyend Tracker); the layout (a
  column per track, a row per effect, pressure for depth) and the effects
  themselves are ours. Stutter is the buffer repeat of beat
  repeaters and DJ loop rolls, and Shuffle their slice rearranger. Erode and
  Shatter follow granular processors that grain their live input (Mutable
  Instruments Clouds), set sparse and dense. Gate is the trance gate, Crush
  the bitcrusher.

## Note mode

Note mode (96) is the playing surface: a 4x4 drum rack on a percussion track,
an isomorphic keyboard on a pitched one, and, with a clip open, 32 steps
above it. It is described in [drums-and-sequencer.md](drums-and-sequencer.md).

With nothing recording and no clip open for step editing, a pad also reaches the pattern editor, whichever widget has
the keyboard (see [Edit arm](user-interface.md#edit-arm)). Armed, it enters its note at the cursor: the
cursor steps down by the edit step, and on a group track a pad enters the Tenor of its note, the power chord, in the Tenor's columns and so on the track that has
that register. Disarmed, a pad plays the same and nothing is written, and a take on the group records the same. The Tenor is
provisional, as the one register every degree of otonal and utonal has: which registers a Launchpad, or each of several, should play is not decided. A
pad whose note has no fifth (a supporting note of the Extended Diamond, or the Diamond's tritones) plays that note alone, and never another register. On a track of its own
a pad plays one note, and the root device of two grouped Launchpads plays the Bass. Neither the device's
mode nor where the notes go follows the window's focus. `toggle-edit-arm` arms and disarms it.

The Tenor always comes with its closing note, which balances it, whether the chord stands on its root or hangs from it. That note is a
boundary the two registers share: it closes the Tenor and is the Alto's anchor, and it sounds on the Alto's track. (Which
instrument should finally have a shared note is open.) The registers are played and let go independently, but a new
Tenor moves the Alto's anchor, so entering one replaces, in every row of the cursor:

| Register | |
|---|---|
| Bass | stays |
| Tenor | replaced |
| Alto | cleared, whatever it was, its own closing note in the last column too, and the Tenor's closing note written as its anchor |
| Soprano | stays |

It is the same with the transport stopped or running and in a take over a group's clips, and for a Tenor from the computer
keyboard. A pad of a supporting note or outside the gamut enters no Tenor. The first plays its note alone in the Tenor's place, and since it has
no closing note an Alto on the row stays; only the closing note of the Tenor it replaces goes. The second plays nothing on a group track and changes nothing.

An entry is one undo step (a take is one as a whole). Note-offs stay, as they end earlier notes. A pad that only
plays changes nothing on the row.

A chord pad pressed while another is held strikes its chord and ends the other's, armed or not and in a take; pads do not glide
as the computer keyboard's keys do. Once the transport has moved on, the new chord is written on the row reached. The first pad
is then out of play: holding it on or letting it go changes nothing. A pad let go ends its notes with note-offs on the row
reached, never over a note that is there. The same goes for a pad pressed while a key's Alto or Tenor is
held, a Tenor of a bass key with Shift included, and the other way about; a Bass that is held goes on.

On a Launchpad X or Pro MK3, pressing harder on a held pad is heard in the notes it sounds, those of a chord and of a
group track's stack included. To have pressure move a filter, the pitch or the volume, route aftertouch to it
(user-interface.md, Sources and routings). Where the pattern editor wrote the notes and the transport runs in the arrangement, the
pressure is also stored after them, in the same columns. The Mini MK3 senses no pressure.

A pad has one sensor for both the strike and the pressure, so what counts as pressure is what you add after the
strike. It is measured from a floor that starts at the strike's velocity and follows the pad down as you ease off; the
range left above the floor is the whole range of pressure. A hard strike held steady is no pressure, and a pad struck
at the maximum has none to give. What is stored is this value, not the sensor's reading. Performance pads and Draw mode
read the sensor as it is, and so does a device set to send channel pressure.

## Two Launchpads as a split keyboard

`group-launchpads` makes the two lowest connected Launchpads a pair: the first is the root device (the left hand, its octave the keyboard's
two octaves below, and its own octave buttons on top of that) and plays roots alone, the second the chord device. Both
play the current track: on a group track the root device is the bass of its stack and the other its chords, and on
any other track each pad plays one note. `swap-launchpad-roles` exchanges them and `ungroup-launchpads` lets each follow the cursor again.

## Grid modes

Selected with the top-row buttons. 95, 96, 97, Draw, Tempo and Swing are one
exclusive group; pressing one always selects it, and the only way out of a mode is
selecting a different one (Tempo and Swing also close by repeating their
gesture).

| Button | Mode |
| --- | --- |
| 95 | Session: opens Live View's clip grid on the pads |
| 96 | Note: the drum rack or isomorphic keyboard (plus the step rows while a clip is open for editing) |
| 97 | Custom: the performance grid (below) |
| shift + 97 | Draw: a per-pad coloring toy, independent of the song |
| shift + Send B | Tempo: the song's tempo as a number on the pads |
| shift + Stop Clip | Swing: the song's swing as a number on the pads |

The button is labelled Session on the device; here it selects the Live mode,
the pad view of Live View. The button's LED is dim green away from the clip
grid, bright green on it, and orange in mixer submode.

On the Launchpad X, a second press of 95 while on the plain clip grid toggles
**mixer submode** (see below). The Mini has no mixer mode.

## Right-side buttons

The right column differs per model. Pads, the top row and the shift
functions below are the same on both. The Pro MK3 has no layout of its own and
is untested.

### Launchpad X

Record Arm (19), Volume (89), Pan (79), Send A (69), Send B (59), Stop Clip
(49), Mute (39) and Solo (29) share one dispatch.

In Note mode, Record Arm (19) instead starts and stops recording the arrangement
(arming the selected track too); its LED is bright red while capturing, dim red
otherwise.

| Button | Mixer submode off (default) | Mixer submode on |
| --- | --- | --- |
| each of the eight | launches the scene at its row | the mixer radio group below |
| Volume / Pan / Send A / Send B | | enter that fader mode |
| Stop Clip / Mute / Solo / Record Arm | | open the track picker |

The Volume and Send faders rest on 16 levels: off, then -42 to 0 dB in 3 dB steps (the clip grid's dials and the recorded glide commands use the same). Rows 1-7 are -36 dB up to 0 dB in 6 dB steps; pressing the same pad again goes 3 dB below it, and again back. Row 0's first press is -42 dB and pressing it again is off.

All eight show a uniform dim white while mixer submode is off. In mixer
submode each shows its own color, bright for the active one. A press that
switches to a different member of the group applies immediately; holding it
for 600 ms or more previews it and reverts on release.

The track picker lights the bottom grid row, one pad per track, in the color
of the action: red for Stop Clip and Record Arm, yellow for Mute, blue for
Solo. Picking a track toggles that action for it and leaves the picker open;
the same button again closes it.

### Launchpad Mini MK3

The Mini's buttons are labelled differently: seven scene launch buttons, and
the lowest one is Stop/Solo/Mute. The Mini has no mixer mode at all (no
Volume/Pan/Send faders, and a second press of 95 does nothing special), but it
keeps the shift actions below.

| Button | Function |
| --- | --- |
| 89, 79, 69, 59, 49, 39, 29 (top to bottom) | launch the scene at that row (rows 1-7 from the top) |
| 19 (Stop/Solo/Mute) | cycles the bottom pad row between clips, Stop, Solo and Mute |

The bottom pad row starts out showing clips like the rest of the grid. Each
press of the Stop/Solo/Mute button moves to the next function, and the press
after Mute returns to clips:

| Press | LED | Bottom row |
| --- | --- | --- |
| default / fourth | white | clips |
| first | red | Stop: bright pad = a clip is playing on that track; pressing it stops the track |
| second | blue | Solo: bright pad = the track is soloed; pressing it toggles solo |
| third | yellow | Mute: bright pad = the track is audible; dim = muted; pressing it toggles mute |

In Note mode the Stop/Solo/Mute button still starts and stops capture, as
Record Arm does on the other models. While shift is held the right column
shows the shift functions below by position (Volume, Pan, ... are the Mini's
scene buttons 89, 79, ...).

### Shift

Holding the up arrow (91) turns the eight right-side buttons into the
alternate functions below. Their LEDs show only these while shift is held, and
the others do nothing. A plain tap of 91 still means move-row-up, deferred to
release so a combination never has to be undone.

| Button | Action |
| --- | --- |
| Record Arm (19) | **Undo** (lit while there is something to undo) |
| Mute (39) | **Redo** (lit only while an undo can be taken back) |
| Solo (29) | **Metronome** click |
| Volume (89) | **Duplicate** |
| Pan (79) | **Delete** |
| Send A (69) | **Quantise** |
| Send B (59) | **Tempo** view |
| Stop Clip (49) | **Swing** view |
| 97 | **Draw** mode |
| a clip pad | **Select** the clip without launching it |
| 96 (Note) | **Step edit**: open or close the selected clip's step grid |

Following the Pro MK3's own shift layer, Undo, Redo and the click sit where
Novation puts them; the rest are ours. Undo and Redo are the `undo` and
`undo-redo` commands (below). LEDs: Undo white while there is something to
undo, Redo white only while an undo can be taken back (dim otherwise), Delete
magenta (red is Quantise's off state).

#### Select a clip

Hold shift and press a clip pad to select it without launching it, empty slots
included. The track and clip become the cursor, so the next recording or paste
lands there. Nothing opens by itself: shift + Note (96) then opens the
selected clip for step editing, as under the drum machine, and closes it again.

#### Duplicate

Hold shift and Volume, then press a populated clip pad to copy that clip into
the slot below it, overwriting whatever is there (an overwritten clip's
arrangement placements are removed). One hold can copy several clips.

#### Metronome

Press shift + Solo to toggle a click on every beat while the transport plays,
accented on the first beat of the bar. The same action is the
`toggle-metronome` command. It is not saved with the song. The LED is amber,
bright while on.

#### Quantise

Quantise follows the convention of a dedicated Quantise button: hold it and
press a clip to quantise it, tap it with shift to toggle recording quantised.
Here shift + Send A stands in for that button.

- **Quantise a clip:** hold shift and Send A, then press a populated clip pad.
  Every note in that clip snaps to the closest row (a row is a 16th note) and
  its sub-row delay is cleared. Note-offs move with their notes. A note that
  lands on an occupied slot takes the next free column, and an off the next
  row. A move past the end of the clip wraps in a looping clip and clamps in
  a one-shot. Several pads can be quantised in one hold. Audio clips and empty
  slots are left alone. From the terminal, `quantize-clip` does the same for
  the clip under the cursor in the clip grid.
- **Record Quantise:** tap shift + Send A with no pad pressed to toggle it
  (`toggle-record-quantize`). The toggle happens on release, because the same
  hold also quantises clips. With it off, the default, clip recording keeps
  the exact timing of every press and release. With it on, each press and
  release snaps to the nearest row as it is recorded. The setting is saved
  with the song.
- **LED:** while shift is held, Send A shows red when Record Quantise is off,
  green when it is on, and white while held.

#### Delete

Hold shift and Pan, then press a clip pad to delete what its slot holds, one
layer per press: a populated slot loses its clip (leaving an empty slot in
place, so the scene rows of every other track stay aligned), and an empty slot
loses its stop button. Live View only. The terminal's `kill-region` in the clip grid
does the same, but also puts the clip on the clipboard (see `user-interface.md`).

With the transport stopped, or when the clip is not sounding, the delete is
instant. A clip that is playing, or queued, on its track while the transport
runs is never pulled out from under the playhead: its track is stopped at the
next bar, and the clip is removed once that has taken effect. There is no
confirmation, but `undo` brings the clip back. The LED is red, bright while held.

#### Tempo and Swing views

Shift + Send B opens the **Tempo** view (blue and white) and shift + Stop Clip
the **Swing** view (orange and white), as on Novation's Launchpad Pro MK3. The
value is drawn as a number on the pads, the digits side by side with no
margin: the colour change between neighbours keeps them apart. The tens digit
is the white one, always in the same place (columns 3-5); the units digit
beside it and a narrow two-column hundreds digit before it are in the view's
colour. 120 shows a blue 1, a white 2 and a blue 0, 50 a white 5 and an orange
0, and a one-digit value has nothing white.

- **Arrows:** the up arrow (91) and down arrow (92) change the value by one,
  on press. A hold repeats, after 400 ms and then every 100 ms. 91 is not
  shift in a view.
- **Leaving:** repeat the gesture that opened the view to go back to the mode
  you came from, or select a mode with 95, 96, 97 or Draw. Plain Send B and
  Stop Clip (no shift) switch between the two views. The pads, 93, 94 and the
  rest of the right column do nothing in a view.
- **LEDs:** the arrows are white. Send B (Tempo) and Stop Clip (Swing)
  show their colours, bright for the view showing and dim for the other, which
  a press switches to.
- **Tempo** is 20 to 300 bpm and takes effect immediately, also while playing
  (commands `tempo-increase` and `tempo-decrease`).
- **Swing** is 50 to 75 per cent, the range of the Akai MPC's swing
  (commands `swing-increase` and `swing-decrease`). 50 is straight; about 67 is triplet swing. The second
  note of every eighth-note pair plays late, applied at playback to everything,
  never changing the notes themselves. Library rhythms carry a swing of their
  own: it is heard when previewing one, and Add to Song sets the song's swing
  to it.

## Live View

Rows are a track's clip list, columns are the tracks, with a group's own column before the tracks it holds (a folded
group's column alone): its pads launch and stop theirs together, and what needs one track's clips does nothing there. Every connected device
follows one shared cursor track. Launching is quantized to the next bar and
plays inside the one transport, per track: a launch takes the track over from
the arrangement, a stop takes it over silently, and "back-to-arrangement"
hands it back. Pressing the active pad relaunches its clip from the start at
the next bar.

Pad lighting: green pulses while playing and flashes while queued. On an armed
track the column is red instead: dim for an empty slot, flashing when queued
to record, pulsing while recording.

Arming a group that has a chord stack arms the group as one. A press on an empty slot of its column starts a take on
every track of the stack, at the next bar. The pads then play the stack, and each note is recorded in the clip of the
track that sounds it; the clips loop at one length. Pressing the slot again stops the take. A press on a slot that
already holds clips launches them. A scene button treats the group's tracks the same way, and picking one of them in the
Record Arm picker disarms the group. A chord is recorded whole on the row its pad or
key was pressed on, though its notes start a little apart: without quantizing, their delays say when, and a delay ends with its
row. The glides of the computer keyboard's hammer-ons are recorded as new notes.

### Session Record (98)

A tap overdubs the playing clip of the armed track (the followed track's if
none is armed) from the next bar. Only one track is armed at a time, and it is the selected one: arming
another disarms the first and ends its take, and while a take runs the selection stays on its track
(disarm or pause to leave it). While a take is running, a tap stops it
at the next bar and leaves the clip playing. A long hold is Capture MIDI,
which is not implemented. Shift + 98 toggles the arrangement's own Record Arm,
which makes a pad press in Live View write the clip into the arrangement. Its LED
is bright red while anything records, dim red otherwise.

Notes played on the grid during a take are recorded with their exact timing
unless Record Quantise is on (see Quantise above).

## Performance grid (Custom)

Custom (97) turns the grid into performance effects. Columns are the tracks,
in the same order as Live View's. Rows are effects. Holding a pad applies that
row's effect to that column's track, and releasing it ends the effect, which
glides back over 10 ms so a press never clicks. Several pads can be held at
once. Pressing harder deepens an effect on a Launchpad X or Pro MK3; the Mini
MK3 senses no pressure, so it gets the plain press amount. Nothing is written
to the song: the track's own sends and azimuth stay as they are, and the
effects are not recorded. Leaving Custom, or unplugging the device, releases
everything it holds.

| Row (top to bottom) | Effect | Holding it |
| --- | --- | --- |
| 8 | (Filter, not built) | dark |
| 7 | Stutter | From the next row, the track's own sound is captured and then repeated: a quarter note on a press, an eighth, a sixteenth and a 32nd pressing harder (a shorter loop repeats the start of what was captured). It repeats everything the track sends, sample tracks included, until the pad is released, when it fades back to the live track. With the transport stopped it starts capturing at once. |
| 6 | Shuffle | From the next row, the track is recorded for up to a bar and played back as slices in a random order: each slice is any part already recorded, the part being recorded included, so it starts as the live track and scatters from there. Slices are an eighth note on a press, then a sixteenth, a 32nd and a 64th pressing harder. Released, it fades back to the live track. |
| 5 | Erode | The track is broken into large, patchy grains: pieces of 40-250 ms of its own recent sound, taken from up to 300 ms back, each at its own level, slightly off pitch and turned a little around the listener, with silence between them. A press leaves it grainy but mostly there; pressing harder thins the grains out until only fragments survive. Works on every track type. |
| 4 | Shatter | Erode's engine set the other way: a dense spray of tiny grains (5-30 ms) from up to a second back, pitched up to a few semitones off, half of them backwards, scattered all round the listener and fed back into themselves a little. Pressing harder makes it denser, up to an octave off and the full circle. |
| 3 | Gate | The track is cut on and off on the beat grid - open for the first half of each period - while the song carries on underneath: eighth notes on a press, sixteenths and 32nds pressing harder. With the transport stopped it runs from the press. |
| 2 | Crush | Lower sample rate and fewer bits: a quarter of the rate and 8 bits on a press, down to a 32nd and 4 bits at full pressure. |
| 1 | Duck | The track's dry signal drops by 12 dB, to silence at full pressure; its sends are untouched. |

Each row has its own colour, dim while idle and bright while held: cyan for
Stutter, blue for Shuffle, rust for Erode, violet for Shatter, yellow for
Gate, green for Crush, red for Duck. A column with no track is dark.

The right-hand button at the end of a row holds that row's effect on the
master - the whole mix, the reverb and delay returns included - in the row's
colour. A button senses no pressure, so it always gives the plain press
amount. With shift held the buttons keep their shift functions.

Orbit and the Send A/B throws exist but are not on the grid at
present.

## Step grid

In Live View, hold 91 and press a pad to open the corresponding clip for step editing; the
steps and the playing surface are described in
[drums-and-sequencer.md](drums-and-sequencer.md).
