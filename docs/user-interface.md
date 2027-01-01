# User interface

Everything the program does is a named command (`kill-region`, `launch-scene`,
`undo`, ...). Every command can be run by name from the
[command palette](#command-palette), most are in the menus, and a keymap binds
keys to them.

## The note symbols and fonts

Note names use musical symbols (♭ ♮ ♯, 𝄪 𝄫 and the other accidentals from U+1D12A to U+1D133) that few fonts have.
The window UIs (`--ui window`, `--ui vulkan`, and the Windows window) draw them with Noto Music, which comes with
synth, whatever fonts the machine has. The arrows ↑ and ↓ come from the ordinary font.

A terminal draws its text with its own font, which synth cannot change: where a symbol shows as a box, install a font
that has it (Noto Music, as `fonts-noto-core` on Ubuntu, for one) or set the terminal to fall back to one. On Windows,
text inside synth's drawn pictures does not use the shipped font yet.

## Rendering quality and refresh cadence

The View menu has separate Rendering Quality and Cadence Divisor controls.
Quality is also available as `--quality auto|full|economy|reduced|low|minimal`.
Full and economy quality keep every scope live. Reduced quality limits
scope updates to 25 per second; low updates only a hovered scope and
minimal pauses them all. Meters stay active at every quality. Low and minimal
also use page scrolling. Basic pointer interaction stays available at every
quality.

On a graphical display, `--cadence-divisor 4` (or `1/4`) selects one quarter
of the reference refresh, with whole physical refresh intervals. For
example, a 240 Hz display then updates autonomously at 60 Hz. Use
`--cadence-divisor auto` to return to automatic cadence. The divisor never
changes visual quality. Key and mouse changes need not wait for a skipped
refresh. Terminals use their own transport pacer and have no display
divisor. The previous combined option, `--link-class`, is no longer
accepted: choose quality and cadence independently.

## Scopes

`toggle-scopes` (View menu) shows or hides the scopes: beside the
arrangement grid in Arrangement view, under the outline in Live View.
Each shows only where there is room for it. In Arrangement view the grid
keeps at least 40 columns, and the scopes are added in the order Level,
Spectrum, DirAC, Waveform (all four from 156 columns). In Live View the
outline keeps at least 20 rows, and the order is Spectrum, DirAC, Waveform
(all three from 41 rows). The degree graph goes with them ([below](#the-degree-graph-in-live-view)).

All of them show the current song before the limiter, so they show what it
is given to limit.

- **Waveform** - the last 20 ms of the signal, left and right together. The
  edges are always full scale; a wave that lies flat along an edge is over it.
  It starts at a rising zero crossing, so a steady tone stands still.
- **Spectrum** - level by frequency, on a logarithmic frequency axis.
- **DirAC** - where the sound comes from, by direction.
- **Level** - the level of each channel (Arrangement view only).

## Keymaps

There are two keymaps, and a display uses one of them: the terminal the
terminal keymap, the window the desktop one. `--keymap gui` or `--keymap
terminal` picks one regardless of the display. The command names are the same in
both. The terminal keymap is based on Emacs's keybindings (mark and point, kill
and yank, M-x, the C-x prefix), but it is this program's own and not Emacs's:
it adds shortcuts Emacs has no counterpart for. It is used in the terminal because a terminal can't send many of the
key combinations the usual desktop shortcuts rely on (most Ctrl+Shift shortcuts,
and Ctrl-C, Ctrl-Z and Ctrl-S belong to the terminal itself), while Emacs's
prefix keys work in any terminal. The desktop keymap follows the usual desktop,
DAW and tracker conventions. A binding that has not been given a desktop shortcut
works in both. The commands that have one so far:

| Command | Desktop shortcut | Terminal shortcut |
| --- | --- | --- |
| command palette | Ctrl+Shift+P | M-x |
| `undo` | Ctrl+Z | C-x u, C-/ |
| `undo-redo` | Ctrl+Shift+Z, Ctrl+Y | C-M-_ |
| `kill-region` (cut) | Ctrl+X | C-w |
| `kill-ring-save` (copy) | Ctrl+C | M-w |
| `yank` (paste) | Ctrl+V | C-y |
| `clear-cell` (pattern editor) | Delete | Delete |
| `clear-cursor` | Shift+Delete | M-d |
| `clear-cell-backward` | Backspace | Backspace |
| `clear-cursor-backward` | Shift+Backspace | M-Backspace |
| `kill-row` (cut track row) | Alt+Delete | C-k |
| `insert-row` | Insert | Insert |
| `remove-row` | Ctrl+Delete | M-Delete |
| `insert-column-cell` | Ctrl+Shift+Insert | C-Insert |
| `remove-column-cell` | Ctrl+Shift+Delete | C-Delete |
| `rename` (scene, clip or track, in the clip grid) | Ctrl+R | C-c r |
| `song-settings` | Ctrl+, | C-c s |
| `add-sample-track` | Ctrl+T | C-c t |
| `add-instrument-track` | Ctrl+Shift+T | C-c T |
| `add-group-track` | Ctrl+G | C-c g |
| `group-track` | Ctrl+Shift+G | C-c G |
| `add-percussion-track` | Ctrl+Shift+D | C-c d |
| `set-mark` (start a selection; on the desktop Shift+arrows set it and extend it) | Shift+Up/Down/Left/Right | C-SPC |
| `keyboard-quit` (cancel the selection) | Escape | C-g |
| `toggle-edit-arm` (pattern editor: whether notes are written or only play, see [Edit arm](#edit-arm)) | Escape | Escape |
| `mark-whole-buffer` (select all) | Ctrl+A | C-x h |
| `widen-cursor`, `narrow-cursor` (a note more or less in the chords of the open chord palette) | Ctrl+Shift+Right, Ctrl+Shift+Left | C-S-Right, C-S-Left |
| `chord-palette` (open the chord palette; Up and Down choose in it) | Ctrl+Space | M-/ |
| `toggle-stop-button` (clip grid) | Ctrl+E | |
| `stop-track-clips` (the cursor track's clips, not the others) | Ctrl+Enter | |
| `menu-bar-open` (the arrows move in it, Enter chooses, Escape or F10 closes) | F10 | F10 |
| `toggle-record-arm` (record) | F9 | F9 |
| `toggle-fullscreen` (window only; `--fullscreen` starts so) | F11 | F11 |
| `quantize-clip` (the clip under the cursor in the clip grid; in the pattern editor the same shortcut is `quantize-region`, below) | Ctrl+U | |
| `quantize-region` (the pattern editor's selection) — **not built yet**, shortcut reserved | Ctrl+U | |
| `insert-scene` (an empty scene below the cursor's, shifting the later ones down) — **not built yet**, shortcut reserved | Ctrl+I | |
| `duplicate` — **not built yet**, shortcut reserved | Ctrl+D | |
| `double-clip-length` | Ctrl+Up | |
| `halve-clip-length` | Ctrl+Down | |
| `capture-midi` — **not built yet**, shortcut reserved | Ctrl+Shift+C | |
| `find-file` | Ctrl+O | C-x C-f |
| `save-buffer` | Ctrl+S | C-x C-s |
| `save-buffer-as` | Ctrl+Shift+S | C-x C-w |
| `save-buffers-kill-terminal` (quit) | Ctrl+Q | C-x C-c |

The desktop shortcuts follow Ableton Live's shortcuts where this program has the
same thing, except that F10 opens the menu bar, as it does on most desktops and in
Emacs, so `back-to-arrangement` is in the Clip menu and the command palette only; an empty Terminal cell means the Emacs keybindings it is based on have no obvious counterpart, so the
shortcut is left free. `toggle-track-collapse` therefore has its shortcut (Ctrl+Shift+C) on
the terminal keymap only, as Capture MIDI has it on the desktop one.

Ctrl+X is cut there, so the `C-x` prefix sequences are terminal-only; the buffer
commands (`next-buffer`, `kill-buffer`, ...) have no desktop shortcut yet and are
in the menus and the command palette. As in Emacs, the status line shows `C-x-`
while a prefix waits for its key, and a sequence bound to nothing says so
(`C-x C-z is undefined`) instead of doing anything else. What the terminal can't do is listed
under [Terminal](#terminal) at the end.

## Saving songs

Save and Save As stage files next to the destination, so the containing
directory must be writable. An existing song file must be writable and must
be a regular file. To save a song opened through a symbolic link, choose the
target file directly with Save As.

Keep the song XML and its `<stem>.samples/` directory together. The XML
records the current sample filenames, which may change between saves. A
successful save removes obsolete WAVs referenced by the previous XML.
Unreferenced files, including some left by an interrupted save, may remain.

Save reports write errors and keeps your edits marked as unsaved on failure.
After power loss, recovery depends on what the filesystem had written to disk.

## Command palette

M-x (Meta-x: the Alt key with x, or Escape and then x) on the terminal keymap and
Ctrl+Shift+P on the desktop one open the command palette, which runs any
command by name. It sits on the last rows of the
screen, where the status line is: the query on the last row (`M-x ` or `> `),
the selected command's description above it, and the matching commands above
that, best match first. The list is a raised panel; the description (quiet and
italic) and the query are on the display's own background. The status line is
still used for messages and for prompts that ask for a name.

- Typing narrows the list by fuzzy matching: the letters in order, not
  adjacent (`nxv` finds `next-view`); an exact name ranks first, then a
  prefix, then matches at the start of words, then scattered letters.
- Tab completes what is typed as far as every command starting with it agrees,
  the way Emacs completes a command name; `[No match]` shows when none does. It never runs
  anything.
- Each row shows the command's keybinding in the display's keymap.
- Up/Down or C-n/C-p move, Enter or a click runs the selected command, Escape,
  C-g or a click outside cancels.

The palette takes M-x and Tab completion of the name from Emacs, and from the
command palette of Sublime Text the shortcut Ctrl+Shift+P, matching the typed
letters in order, and showing each command's keybinding and description. There is no minibuffer: the status line only shows
messages and asks for names (a file, a buffer, a new name).

## Terminal keymap

The rest of this page gives the terminal keymap, unless it says otherwise. Mark and point selection, kill and yank, M-x for any named command, ESC as the
Meta prefix, C-x C-c to quit and C-k to kill a row. Each open song is a buffer,
as in Emacs, and `next-buffer` and `previous-buffer` switch between them. The
`*Messages*` buffer (`view-echo-area-messages`, C-h e) is the history of the
status line's messages, with the time of each; it is not a song, so it is shown in
place of the song's views while the song keeps playing. Up/Down, Page Up/Down and
Home/End (or C-n, C-p, C-v, M-v, M-<, M->) scroll it, and `q` or `kill-buffer`
returns to the song. Its text can be selected with the mouse (drag), with the
mark (C-SPC, then the arrow keys; Shift+arrows on the desktop keymap) or all of it
(`mark-whole-buffer`, C-x h or Ctrl+A), and copied to the clipboard with `kill-ring-save`
(M-w or Ctrl+C). An
operation that is a copy or a move is done with the kill ring rather than with
a command of its own, so there is no "duplicate" or "delete" command for clips.

## Kill, copy and yank

| Key | Command | What it does |
|---|---|---|
| M-w | `kill-ring-save` | Copy |
| C-w | `kill-region` | Cut |
| C-y | `yank` | Paste at the cursor |
| C-g | `keyboard-quit` | Cancel the selection |

Which thing they act on depends on the focused widget.

### Pattern editor

They act on the region: the note under the cursor, or the marked block of rows
and tracks (C-SPC sets the mark). C-x h (`mark-whole-buffer`) selects the whole song
instead, by view: in Live View every clip of every track, placed or not; in
Arrangement view every track's background pattern and the clips the
arrangement places (a clip placed twice is one pattern, acted on once). Any
cursor movement or C-g ends it. Transpose, humanize and the tuning commands act
on it; cut, copy and yank say they do not. To duplicate a track's notes, select
the track, copy it, move to another track and yank.

### Clip grid (Live View)

Each track is a column, and so is each group, before the tracks it holds. A group holds no clips: its slot is filled,
in the colour of its first track's clip, when a track in it has a clip in that scene, and launching it launches the
clips of all of them on the next bar, without the scene's tempo and time signature (an empty slot acts as a stop
button the same way). Mute, solo and stopping a group's column act on all its tracks. Moving the cursor to a group with
a chord stack selects the group in the pattern editor below. `toggle-track-collapse` on a group's column, or a click on
the mark beside its name, folds its tracks out of the grid (and off a Launchpad); the pattern editor still shows them. The clip commands below are refused on a group's slot.

Cut, copy and yank act on the clip under the cursor.

- **Duplicate a clip:** copy it, move to another slot (the one below, say) and
  yank. The paste is an independent copy under a fresh id and replaces what is
  in the slot, together with that clip's arrangement placements.
- **Move a clip:** cut it, move, yank.
- **Between tracks:** yank only onto a track of the same kind, because a drum
  note has no pitch and audio only fits audio. A clip yanked into a song in
  another tuning moves to it by pitch, as notes do (below).
- **Delete a clip:** cut it. Del, Backspace and C-k do the same, so a deleted
  clip can always be yanked back. On an empty slot they remove the slot's stop
  button instead, which is not clip content and never reaches the clipboard.
- A clip that is playing is not pulled out from under the playhead: its track
  stops at the next bar and the clip is removed then.
- **Drag a clip:** press on a clip and move: the clip comes
  off its slot and follows the pointer, and the slot it would land on shows
  it. Release to drop it there (a cut and a yank in one undo step, with
  the same rules: only onto a track of the same kind, and what is in the slot
  is replaced). Ctrl copies instead of moving (the slot stays filled while
  it is held). Escape, or a release where it cannot land, puts it back. On a
  terminal the clip moves by whole cells, and some terminals keep Ctrl with
  the mouse for themselves; copy and yank (above) copy a clip there.
- **Drag a placed clip (Arrangement view):** press on a
  block and move: the block lifts off its bars and follows the pointer as one
  pass of the clip (a looping clip will run on once placed, as it did), and
  the bars that pass would cover show it. Release to put it there; the bar under the
  point you grabbed is where that point lands. The clip itself and its other
  placements stay. Dropped on another track of the same kind, the clip goes
  there as its own copy. Ctrl places another and keeps the first placement.
  Escape puts it back.
- **Reorder tracks:** press on a track's header in the clip grid, or its name
  in the arrangement grid, and move: a copy of the header follows the pointer
  and the one it would take the place of is marked with an arrow to the side
  the track lands on. Release to move it there (one undo step; the tracks
  between shift one place, and the track numbers, which follow position, with
  them). A track moves only among those in its own group, or at the top
  level. It stays the current track. Escape puts it back.

A group with a chord stack can be armed like a track (`toggle-record-arm` on its column). A take on an empty slot of
its column records what the stack sounds into one clip for each of its tracks, all looping at one length; launching the
scene, or `launch-clip` with the group selected, does the same. Its tracks are armed and disarmed with it:
`toggle-record-arm` on one of them disarms the group. A note that sounds while another holds its column is written in the
columns after the stack's; with those taken too it sounds but is not recorded.

### Track status (Live View)

The row between a track's clip slots and its Sends shows, from the left:

- **A stop button:** click the square to stop the track's clips at the next bar, whatever
  track is selected (the selection stays). It is dim with nothing to stop and
  green while a stop waits for its bar. `stop-track-clips` does the same for the
  cursor's track.
- **The input it monitors:** 🎹 on a note track whose live notes are heard, 🎤
  on an audio track whose input is heard. With Monitor on Auto that is the
  selected note track, or an armed audio track; `cycle-monitor` changes it.
- **The clip it plays:** a looping clip shows a pie that fills once a pass (full on its last row), with
  the number of passes it has completed at its left and the loop's length in
  beats at its right. A one-shot shows a bar and the time left in minutes and
  seconds. Both are dim while the transport is paused; a track with no clip
  playing, or one recording a new take, shows neither. Where the display has no
  pictures the pie is one of ○ ◔ ◑ ◕ ●.

### Clip properties (Live View)

Click a clip's body to select it. Click its launch icon or press Enter with
the clip grid focused to launch it. Right-click a clip and choose
**Clip Properties…**, or run `M-x clip-properties`.

The dialog edits the name, length in rows, and loop mode. It shows the
duration in the scene's meter. Note clips also have an independent pattern
repeat length. Set it to zero to follow the clip length. Single-layer audio
clips expose start and end trim, source tempo, and source pitch. **View sample
details…** shows the duration, sample rate, and source settings for every layer.

Use **Action on OK** to quantize or humanize notes, fit the clip to its stored
rows, duplicate into the next empty slot, or run the clip's playback and
clipboard commands. The action runs after the property edits are applied.
Escape closes the dialog without applying edits or running an action.

**Clip → Set Clip Length…** opens the same dialog on the length field.
**Double Clip Length** and **Halve Clip Length** are also available directly
from the context menu and M-x. In the Desktop keymap, use Ctrl+Up or Ctrl+Down.
Halving rounds odd lengths down, with a minimum of one row. Resizing changes
the loop period or one-shot end for every arrangement instance, preserving
stored notes and audio. Stop the clip before changing its playback properties.

### Outline (Live View)

A heading with rows under it shows a chevron, ▾ when open and ▸ when closed.
Left closes an open heading, and on any other row goes up to its heading;
Right opens a closed heading, and on an open one goes down into it. Enter or a
click toggles a heading. Library > Instruments starts closed. Shift and the
wheel (or a sideways wheel) still scroll a wide name sideways.

The keys are commands (M-x lists them). The tree's: `tree-previous`/`tree-next`
(Up/Down; C-p/C-n on the terminal keymap), `tree-page-up`/`tree-page-down`
(Page Up/Down; M-v/C-v), `tree-first`/`tree-last` (Home/End; M-</M->),
`tree-close-or-up`/`tree-open-or-in` (Left/Right; C-b/C-f) and
`tree-toggle-or-activate` (Enter). The outline's own: `outline-info` (`?`),
`outline-delete-row` (Delete or Backspace), `outline-preview-rhythm` (`p`) and
`outline-choose-target-track` (`t`), the last two on a Library rhythm only,
and `outline-stop-preview` (Caps Lock, `` ` `` or `§`). A right click on a row,
or `outline-context-menu` (Shift+F10) for the one under the cursor, opens a menu
of what can be done with it. On a Library instrument
or a pool instrument every other key plays a note, so no bare letter other than
these is bound. The button bar under the tree names each key from the keymap; the Stop button shows ⇪ (Caps Lock) where the display delivers that key (the window) and the backtick where it does not (a terminal sends no Caps Lock key), whatever the keymap.

#### Effects and order

Song > Tracks shows the whole track tree: an effect or a group has the tracks
in it under it. The context menu of a track, group or effect works on it with
everything in it, and each action is one undo step:

| Menu | Command | Key | |
|---|---|---|---|
| Add Effect... | `outline-add-effect` | | asks for an effect and puts it around the row (around an effect too, so effects chain, the last one added outermost) |
| Settings... | `outline-effect-settings` | | shows the effect in the rack ("Effects rack" below) |
| Move Up, Move Down | `outline-move-up`, `outline-move-down` | Alt+Up, Alt+Down (M-Up, M-Down) | trades places with its neighbour in the same parent; a pool instrument too |
| Move Out of ... | `outline-promote` | | out of its effect or group, to the place after it |
| Move Into ... | `outline-demote` | | into the effect or group just above it, last |
| Remove Effect, Delete ... | `outline-delete-row` | Delete | takes an effect away and leaves its tracks; deletes a track, a group with its tracks, or a pool instrument |
| Routings... | `outline-routings` | | on an instrument track: its routings in the effects rack ("Sources and routings" below) |

#### Sources and routings

A song has a list of **sources**, which produce a value over time, and
**routings**, each of which takes one source to one parameter. The LFO is the
only kind of source. Sources are numbered per kind: LFO 1, LFO 2.

The effects rack has a column, **Sources**, with one panel for each
source and a unit that adds one (`show-sources` goes there). Editing a source
changes every routing that uses it; the panel's title says how many there are.

| LFO setting | |
|---|---|
| Shape | sine, triangle, saw up, saw down, square; a jump of the last three takes 5 ms |
| Rate in | rows or hertz: which of the next two sets the speed |
| Rows | the length of one cycle in rows, fractions allowed (`3/2`); no cycle is faster than 30 Hz |
| Hertz | cycles in a second, 0.05 to 30, whatever the tempo |
| Restart | with the song, or with each note |
| Phase | where row 0, or the note's start, is in the cycle, in degrees |

A routing is shown in the rack at its destination: in the unit of the resonant
filter around the track, or in the instrument's unit for a parameter inside the
instrument. `edit-routings` shows the current track's.

| Routing setting | |
|---|---|
| Source | one of the song's sources, or aftertouch |
| Depth | how far it moves the parameter, signed: negative moves down from the base. Octaves for a cutoff or an index, cents for the pitch (to 2400), decibels for the volume (to 48) |
| Sides | from the base to the depth, or as far to the other side too |

**Add routing** offers each source, or a new LFO, to each parameter of the unit:
the cutoff of a SoundFont instrument's filter, the cutoff of a resonant filter
(in each voice, or around the track), an FM instrument's modulation index, the
pitch or the volume.

Vibrato is a pitch routing that swings both ways, from an LFO with a short cycle
(1.5 rows is about 5 Hz at 120 BPM); tremolo a volume routing. The pitch can be
routed on an oscillator, FM, SoundFont or PadSynth instrument: additive voices
cannot move in pitch once started, and noise has none. The volume can be routed
on every instrument track (the percussion track takes no routings).

**Aftertouch**, the pressure on a held note, is a source every song has. Nothing
follows it until it is routed. Each note has its own: it is 0 until the note is
pressed, so a routing only adds (its depth is what full pressure does, and it
has no sides), and it adds to what other sources do to the same parameter. It
comes from a pad or keyboard as it is played and from the velocities stored on
rows under a held note. A note keeps its last pressure through its release. A
filter around a track is one for all the track's notes and does not take it.
What a SoundFont's own file does with pressure happens as well.

A routing is kept on a track or in an instrument. One in an instrument applies
on every track that uses that instrument, and all routings to one parameter add.
A track shows its instrument's routings too, marked "instrument" with the number
of tracks that use it; changing one there changes the instrument. Adding offers
the track first, then the instrument. An instrument that no track uses is edited
only in the song file.

Removing a source (`remove-effect` on its panel) removes every routing that uses
it, in one undo step, and says how many went.

The outline shows a track's routings as rows under it, the instrument's marked
"(inst)". Enter on a row shows it in the rack; Delete removes it.

A source that restarts with each note counts from that note's start, so every
note of a chord or a melody has its own. A filter around a track is one for all
its notes and does not take such a source.

Otherwise a source's value follows the position in the song, so playing from any row gives
what playing from the start does there. A launched clip counts from its launch,
so two tracks that use one source can be out of phase. With the transport
stopped it runs on at the song's tempo.

A resonant filter around a track takes routings when that track is the only one
inside it. While routed to, the filter's resonance is at most 3.5. A filter with
a cutoff of 0 Hz cannot be opened by a routing, and an index of 0 cannot be
raised; the routing says so.

Where the display drags, the rows can be dragged as well: onto an effect or a group puts the track
in it, onto another track takes that track's place, and onto the Tracks heading
puts it last at the top level. A pool instrument is dropped on another one to
take its place; every track keeps the instrument it had.

What a track is sounding goes on when it is put in or taken out of an effect
while the song plays. An effect starts with settings that are easily heard, but
for the equalizer, which is flat (`docs/effects.md`); they are changed in the
rack ("Effects rack" below).

## Moving a paused playhead

Once anything has played, a clip the arrangement has at the transport's row has
a playhead in Live View, paused or not. With the transport paused, the pattern
editor's cursor in such a clip is that playhead: Up and Down move it, and so
move the arrangement's position (reaching the clip's first row does not detach
it), and playing resumes from there. A launched clip's playhead moves the same
way, taking the other launched clips along. A song that has never played has no
clip playing, so there the cursor moves alone.

## Undo

`undo` (C-x u, C-_ or C-/) takes back the last edit to the song; repeating it
walks further back. `undo-redo` (C-M-_) puts back what the last undo took away,
and works only while the newest thing done is a run of undos. Any other edit
ends that run, and the next `undo` then undoes that edit (Emacs's own rule,
where an undo is itself an edit that can be undone). Moving the cursor or
scrolling is not an edit and does not end the run. Both are in the Edit menu
and M-x, and are the Launchpad's shift + Record Arm and shift + Mute.
A terminal sends C-_ and C-/ as the same single control byte (0x1f), and
Ctrl+Shift+- is how C-_ is typed in the Kitty protocol; all of them are bound.

Only the song is undone: tempo, notes, clips and placements, tracks,
instruments and bus effects. The view and the clipboard are not. The current
track moves to the track the change was on, the cursor returns to the velocity,
delay, command or note cell that changed, and the transport row moves to the row
of an arrangement note or placement (never while the song plays). A change to a clip's notes shows that clip: the
clip grid's cursor goes to its scene and, in Live View, the pattern editor to
the changed row (unless that track is playing).
Changes that follow the playing song (a scene launch setting the tempo) are
never undone; so are mute and solo, which are performance state rather than edits. A velocity or delay is one integer, not a string of characters as
in Renoise, so it is atomic: its hex digits are held in the cell (shown, but not
in the song, so playback never hears half a value) and committed together when
the cursor leaves the cell, the pattern editor loses focus or any other key is
pressed; Enter commits it and moves to the next column. A delay needs a note (or
aftertouch) to belong to, so typing one on an empty column is refused; a velocity
there makes an aftertouch. An OFF row shows its release velocity (its *lift*) in the velocity
column and edits it the same way; velocity 00 on a note-on is a real note that starts from silence, never an OFF. `?` in the note column enters a lost note, `???`: a note whose pitch is unknown; it makes no sound but ends the previous note in its column. A lost note and a lacuna show `--` in the velocity and delay columns, which refuse a typed value. `~` enters a lacuna, `~~~`: a span of missing notes, which makes no sound and ends the previous note in the same way. Both are marks of one note: a wide cursor, on a group too, writes one in its first column.
**OFF** (`a`) with a cursor wider than one column writes an OFF in every
column under the cursor, in the cursor's first row only, over whatever those
cells held; the cursor then steps on as after any entry, keeping its width,
and it is one undo step. This holds in every scale. With one column it writes
the one OFF.
A newly entered note-on gets velocity 200 (shown `c8`), a newly entered OFF the neutral 128 (shown `80`),
Launchpads included. A command is text and is written as it is typed. Typed digits are amalgamated as Emacs does with typed characters: the hex
digits of a velocity or delay, the characters of a command, and typed notes
(a chord counts as one, an off or a delete as one), run on from one cell to the
next, undo as one step. The run ends when you move the cursor or press any
other command, edit something else, pause for two seconds, or reach 20 edits.

The keys of a chord are one step, however long they are held (on a terminal
that reports key releases; elsewhere, keys typed within about 0.1 s of each
other). Held keys behave alike in both views: the cursor
stays on the row and steps once when the last key lifts; nothing starts the
transport. A live recording take is one step: its notes appear as they land, and
`undo` takes the whole take back once it has ended. Undo and redo do nothing
while a take is still recording, and they leave a clip that is playing (or
queued, or being recorded) alone: an undo that would change its notes says so
and waits until the clip is stopped.

## Edit arm

Notes are written into the pattern editor only while **edit arm** is on (`toggle-edit-arm`). Disarmed, which is
how a song opens, a note key, a MIDI key or a Launchpad pad only plays: nothing is written and the cursor stays.
On a group track the keys are still completed to a chord, which is named and sounds, but is not written. Armed, a note is written at the cursor and the cursor then moves down by the edit step; a
group track makes a chord of notes played together; and a Launchpad in Note mode enters its pads the same way
(while the pattern editor has the input, nothing records and no clip is open for step editing). Delete,
Backspace and the other columns are not entry and work either way. The cursor (its band and the field it marks) and
the playhead are drawn in the recording red while it is on, from the moment it is toggled.

Edit arm is the one **armed track**, the same arm the Launchpad's track picker and Live View use: arming selects the
track, only one track is armed, and a Launchpad shows it armed too. While you only enter notes the arm follows the
cursor from track to track. A clip take, running or waiting for its bar, pins it: while the transport plays
the cursor cannot leave the take's track (the status line says so), and disarming (Escape) is how the take ends. With the
transport paused the cursor is free, and arming another track, as entering notes there does, ends the take. Live input, monitoring and recording all go to the selected track.

| Shortcut | Keymap |
|---|---|
| Escape | terminal and desktop (on the desktop `keyboard-quit` takes it first while there is a selection or a chord palette to cancel) |

On the terminal Escape is also the first half of Meta (the status line shows "ESC-" while it waits for its key),
so it toggles at once and a character key following it
within a second (`ESC x` is M-x) takes the toggle back; an arrow or function key after it is just itself, and the
Escape stays an Escape. The status line says what the Escape did only once it stands alone (a second passes, or a
non-Meta key follows), because the "ESC-" echo would cover it before. A second after an Escape the next key is
an ordinary one again. Where the terminal reports key releases (kitty), holding Escape while a key is pressed
makes that key a Meta key without toggling anything, and the second counts from the Escape's release, which is
also when a tapped Escape toggles.

## The cursor's height and the edit step

The pattern editor's cursor is a rectangle. Its height is the **edit step**:
the number of rows the cursor moves down after an entry. They are one value,
so changing the edit step changes the height at once.

| Shortcut (both keymaps) | Command | Action |
|---|---|---|
| Ctrl-+ | `edit-step-increase` | One row higher |
| Ctrl-- | `edit-step-decrease` | One row lower |
| Ctrl-1 ... Ctrl-9 | `set-edit-step-1` ... `set-edit-step-9` | That many rows |

Each of them shows the new edit step on the status line.

- The cursor's position is its first row. Notes, chords and every command
  that acts at the cursor act there. The cursor's own mark, the lighter
  colour over its columns on a terminal and the border round them in a
  window, reaches down over all its rows; the cell being edited is marked in
  the first row only. Nothing is entered or played in the rows below the
  first (except a chord, which fills them, and Clear Cursor, copy and the commands
  that act on a region): the next entry goes in the row just below the last of
  them.
- The height is at least 1 and at most one bar at the cursor (16 rows in 4/4).
  There is no edit step of 0 any more: `set-edit-step-0` and Ctrl-0 are gone, and
  the cursor always moves on after an entry. Where the bar is shorter than the
  cursor (after a change of time signature, or in a scene or a part of the
  arrangement with shorter bars), the height is reduced to the bar and stays so.
- At the end of a clip the cursor is drawn only over the rows that exist.
  The view scrolls to keep the first row in sight, and the whole cursor where
  it fits.
- **Delete and Backspace** clear just the current cell, without shifting any
  other cells. In a note field the note, velocity, delay and fx are removed
  together; in a note's fx field just the fx is cleared; velocity and delay
  fields reset to neutral and zero respectively; in the track effect field
  the command is cleared. Backspace then moves up by one edit step.
- **Clear Cursor** (Shift+Delete on desktop, M-d in the terminal) clears the
  fields in the entire cursor rectangle. **Clear Cursor and Step Back**
  (Shift+Backspace / M-Backspace) also moves up by one edit step. With a mark,
  the clear commands clear the selection without changing the clipboard.
- **Cut Row** (Alt+Delete / C-k) copies and clears the current track's row
  without shifting it; on a row where a placed clip plays it stops the clip
  there instead and leaves the clip's pattern alone. **Insert Row** and **Remove Row** explicitly shift
  the subsequent rows of the current track (on a placed clip's row also the
  track's commands in the background); **Insert Column Cell** and
  **Remove Column Cell** do the same for one complete note column, including
  its per-note fields, leaving other columns and track commands where they are.
  A clip's length is unchanged; insertion discards the last cell and removal
  leaves an empty cell at the end. An unbounded arrangement background can
  grow when inserting. No ordinary note or chord entry shifts later rows.
- **Copy** with no selection copies everything under the cursor, all its rows
  and columns (a selection is copied as it is, whatever the cursor's height).
- **A chord** entered, or chosen in the chord palette, with a cursor of more
  than one row is written as an arpeggio inside the cursor: each note in its
  own column, as with one row, and the first note in the first row, the second
  in the second row, and so on. So the cursor's height only spreads the chord
  over time. A chord of more notes than the cursor has rows puts the notes
  beyond the last row in it; one with fewer leaves the remaining rows empty.
  Every other cell under the cursor is emptied, as the columns a short chord
  does not use are with a cursor of one row. Cancelling the palette gives back
  every row.
- While the cursor is a playhead (the transport running in Arrangement view,
  or a playing clip in Live View) only its first row is shown.

## Chord entry

Chords are entered on a **group track** ([below](#chords-on-a-group-track)). On any other track a note key writes one note
in the cursor's column, with or without Shift. `group-track` puts the current track alone into a new group, where all
the registers are its own; add more instrument tracks to the group to share them out. A track of the group shows columns only for
the registers that have notes: the first Alto adds the Alto's columns, and without one they are not there. A track may hold a chord in
several note columns: `add-note-column` and `remove-note-column` (command palette) add and remove them, a track has at
most 16, and empty columns at its right end go when the cursor leaves it and when the song is saved.

**The levels.** A chord is a stack of levels, one per octave, each dividing its octave one round further than the
one below: Bass, Tenor and Alto (the Soprano above them is switched off for now: no key writes it). With K the keyboard's octave:

| Level | Anchor | Upward | Downward | Written by |
|---|---|---|---|---|
| Bass | the bass note, K − 2 | the anchor | the anchor | a bass key |
| Tenor | the bass note, K − 1 | anchor × 1, 3/2 | anchor × 1, 2/3 | a bass key with Shift, a chord key (on its own note) |
| Alto | the key's note, K | anchor × 1, 5/4, 3/2, 7/4 | anchor × 1, 4/5, 2/3, 4/7 | a chord key with Shift |

Each register prefers one chord: the Bass the note, the Tenor the fifth, the Alto the seventh.

A downward chord hangs from the key's own note: its anchor is the key's note, not an octave above it, and a downward
block is written falling from its anchor. The bass is always two octaves below the chord keys (a harmonic seventh is
the overtones 4 to 7 of the note two octaves below its root, so a bass key plays the chord's fundamental); the
keyboard's octave moves both.

The stack has eight columns:

| Columns | Levels |
|---|---|
| 1 + 2 + 4 + 1 | Bass, Tenor, Alto, the column for the Alto's closing note |

The last column holds only a closing note: the first column of the next register.

**What each key writes.** Without Shift a bass key writes the Bass and a chord key the Tenor, on its own note. Shift moves each key up a register.

| Key | Without Shift | With Shift |
|---|---|---|
| bass key | Bass | Tenor and its closing note (no Bass) |
| chord key | Tenor and its closing note | Alto and its closing note |

**Shift after the key.** Shift pressed while a note key is held plays the key's note again a register up, and letting Shift go
while the key is still held brings it back down. A chord key's Alto follows its Tenor. A bass key's Tenor is added over its Bass,
which goes on; the Tenor ends with the key, or when another note key is pressed, so that a bass key and then Shift and a chord key
still give the Bass and the Alto alone. With a chord key held only the chord moves, and of several keys held the newest does. In
step entry the chord key's Alto goes on a new row one edit step below its Tenor, as a hammer-on does, and the Tenor it goes back
to on another; a bass key's Tenor goes beside its Bass, and stays written when Shift is let go. While the transport runs it is all
written on the row reached; on the row the key itself wrote, the new notes replace the old. A key and Shift let go together write
nothing more. A key pressed with Shift already down keeps its register when Shift goes. It needs a display that reports the Shift
key itself: a window, or a terminal with the kitty protocol. Pads and MIDI keys do not move.

Existing notes are
replaced according to the register clearing rules below. The Tenor of a chord key is on the key's note at K − 1, with the fifth above it for a harmonic chord and the
fifth below it for a subharmonic one. Pads and MIDI keys have no Shift: a bass pad
writes the Bass and a chord pad the Tenor (provisionally, [launchpad.md](launchpad.md#note-mode)), and a MIDI chord key the Alto.

**The closing note.** The Tenor's closing note goes in the first Alto column. It is the anchor of the next register up, for an upward and a downward chord alike: the key's note at K (after a triad, the same note the Alto's would be, at K + 1 after the Alto). The Bass has none. A closing note adds nothing to a name.

Over C otonal:

| Keys | Bass | Tenor | Alto |
|---|---|---|---|
| bass | C2 | | |
| chord | | C3 G3 | closing C4 |
| Shift + bass | | C3 G3 | closing C4 |
| Shift + chord | | | C4 E4 G4 A♯↑4, closing C5 |
| bass, Shift + chord | C2 | | C4 E4 G4 A♯↑4, closing C5 |

A triad leaves the Alto's fourth column empty: the closing note does not move to fill it. A key whose chord ends at the Tenor has no Alto: with Shift it
writes its own note alone, and the status line says so ("D♯ has no Alto: its chord ends at the Tenor", in the diamond scale; every note of otonal and utonal has one). Only a bass key writes the Bass, and a chord key alone leaves it empty (no default bass).

**What is already on the row.** A Tenor, from a chord key or from a bass key with Shift, replaces the Tenor of the row, clears the whole Alto with the Alto's own closing note and writes its closing note as the Alto's new anchor; the Bass and any other note in the last column stay. This is the same while the transport runs and in a recording, and for a Launchpad's pads (`launchpad.md`). Only an Alto still held under a bass key's Tenor can stay, and only where its anchor is the closing note itself, the same pitch in the same octave at the same ratio; any other Alto is replaced. That note is then the Alto's: letting go of the Alto first ends it, and the Tenor held on is left without its closing note. A bass key without Shift replaces the Bass and nothing else. In step entry an Alto clears the Tenor and keeps the Bass; while the transport runs it clears nothing. Notes written by keys held together are left as they are. The clearing and the entry are one undo step. With a multi-row cursor, a Tenor clears its registers in every row and an Alto the entire note rectangle, before the arpeggio is written. OFFs on the row stay under a Tenor, except in the columns it writes.

**Letting go.** While the transport runs, letting go of a key writes an OFF on the row reached, but never over a note that is already there: that note ends the one before it anyway. One Tenor sounds at a time, whether a chord key, a bass key with Shift or a pad entered it: a new one ends the one before it. A key whose chord another has replaced plays and writes nothing more, however long it is held. A Bass held under them goes on until its own key is let go.
A Launchpad pad's Tenor has a rule of its own: it replaces the Tenor and the whole Alto and leaves the Bass and the Soprano, also while recording (`launchpad.md`). A pad of a supporting note has no closing note and leaves an Alto that is on the row.

Shift is the key itself held, with no command and no mode. It is read from the key's place, not the character it makes,
wherever the display says which key that is: in the GTK window (on any layout) and in a terminal that reports keys by the
kitty protocol, every note key takes it. In a terminal that does not, Shift works on the letter keys only; the digit and
punctuation keys ignore it, since the terminal sends a character that depends on the keyboard layout.

A chord key's Alto is always its own chord, the *preferred* chord of its note. The other chords the note has, the larger ones (ninths and the rest) included, are in the chord palette.

The names say what is written: the Bass alone is the note's name (C); the Tenor "C harmonic fifth" (or
"subharmonic"); the Alto the chord's name ("C harmonic seventh", "G harmonic triad"); the palette's larger chords the name of the library chord ("C
harmonic ninth"). A downward chord of any size is named by the note it hangs from ("D subharmonic ninth"), and
"from X" is added only where it is read from another note. A chord key under a bass gets "/ bass" as before, unless the bass is the chord's own root.
The status line says it once the keys have settled: a bass key and a chord key pressed within about 80 ms of each
other (nobody presses two keys at the same instant) give the one name, the chord over the bass ("C harmonic seventh / F"),
whichever key came first, and not the bass's name and then the chord's. A key alone is said after the same moment.

**Humanizing.** The notes of a Tenor or an Alto, with the closing note, start in
turn from the lowest, each a random 4 to 10 ms after the one before it. The velocities get a random offset: a Bass and the lowest note of an Alto
±3% of the velocity played, the Alto's other notes ±5%, the Tenor's lower note 85% ±5%, its higher note (and the closing note) 75% ±5%. The values are
drawn once, when the entry is made, and written in the delay and velocity columns, so playback repeats what is written and
undo restores it. Notes that are only played are spread alike. A downward Tenor starts with the fifth below the anchor,
then the anchor. A cursor of several rows writes a chord as an arpeggio, which is not humanized.

**The bass and the chord.** Each key gives the chord of its own note, and neither changes the other's: a bass held under a chord key does not choose
the chord, and a chord held over a bass key does not choose its Tenor. In C otonal, Shift and the bass key C give C3 G3 with the closing C4, and Shift and the bass key B give B3 E3 with the
closing B4, since the chord of B is subharmonic. In C utonal a bass C gives C3 F2.

In step entry (transport stopped) there is no timing: an entry lasts from the first key pressed until every
key is released, and everything pressed during it is written on the same row, so a bass held for five seconds
and then a chord key give one row, with the bass in the bass column. To put the bass on a row of its own,
release it first; a chord key pressed afterwards goes on the next row, whose bass column is left empty (no
note and no OFF), so the bass goes on sounding. Of several bass keys held, the lowest is written. While recording the
transport gives the timing: each key is written on the row the transport is at when it is pressed, the bass
column left empty on a chord's row so that a bass still held is not cut off. In a terminal that reports no key
releases the keys are grouped by their timing as before, and each bass key is a row of its own. Backspace,
Clear Cursor and OFF act on the whole cursor, the bass column included; Delete clears just the active cell.

**Completion.** In a song whose scale is otonal, utonal or diamond, a chord key on a group track plays the chord *anchored* on its note.
A chord is built in one of two directions from its anchor. A **harmonic** (upward) chord rises from it: the fifth (3/2), then the third (5/4), then the
seventh (7/4), so the seventh chord is 4:5:6:7. A **subharmonic** (downward) chord hangs from it with the same
intervals below, 1/4:1/5:1/6:1/7; what is usually called a minor triad is one: C F A♭ hangs from C.
A line of subharmonic chords follows the melody by their top notes.

Each step needs the one before it and its own exact ratio on the scale's side of the gamut. So a note's chord is a power chord (the Tenor), a triad or a seventh
chord, and nothing is put in the place of a step that is missing: a note whose chord ends at the Tenor has no Alto, and with Shift its key
writes its note alone. In otonal and utonal every key has a seventh chord. The gamut has 75 notes on the side of each scale, its 16 and 59 more that support its chords, and a chord has
notes of one side only. A supporting note is no root: a pad plays it alone. The keys of the computer keyboard are roots of the song's scale; a pad may play a root of the
other scale too, with that scale's chord ([Roots and supporting notes](extended-diamond.md#roots-and-supporting-notes)). A note you write yourself may be any note.

Where a note has a chord in both directions, the key plays the larger one; if they
are equal the one whose notes are all in the second-order diamond, from which the scales are made, and if they are still equal the harmonic one in otonal and the diamond and the subharmonic one in
utonal. It is the same chord in every register, so a Tenor is always the beginning of its Alto. No other chord replaces it because
it has more notes or fills more columns. Every note's chords are tabled in [extended-diamond.md](extended-diamond.md#chords).

The key's note is the chord's first column. A harmonic chord rises from it left to right, a subharmonic one falls: otonal C gives
C4 E4 G4 A♯↑4, utonal C gives C4 A♭3 F3 E𝄫3. A chord that would need a note below the lowest the track can hold is not offered. The added notes have the
velocity and delay of the played one, every column of the register is rewritten, and one the chord does not use is emptied.
The status line shows its name, with the name of the scale if its root is of the other one ("E𝄫 subharmonic seventh (utonal)"). One entry is one undo step.

**A chord's notes sound at the chord's ratios.** Several ratios of the gamut can be on one key
([Two ratios on a key](extended-diamond.md#two-ratios-on-a-key)). A key you play is the ratio of the scale, and a note of a chord is the
ratio of the chord, which is written in the note's tuning correction: the F in the harmonic seventh of an otonal D♭↓ is 75/56, although the key F plays 4/3.

**Several notes played** without a root are completed from the library of chord forms
([The chord library](extended-diamond.md#the-chord-library)): a harmonic chord is found from the lowest note and a subharmonic
one from the highest, it must contain every note played, and the played notes keep their octaves. The chord palette does this for
the notes of an entry.

**Root and body.** The keys of the `q` row and the number row are *body* keys: the chord is
worked out when the key goes down, with nothing waiting for more keys, and it is
written and sounds at once. The bottom row and the home row are *root* keys: each
is written and sounds exactly as played, one column each, and nothing completes it. A body key pressed
while a root is held gives its own chord whatever the root is, never turned over it or voiced again for it, and the root has the bass column. Neither key decides what the other plays. The name ends "/ root" unless the
root is the root of a harmonic chord ("C harmonic seventh / F").

Only the
body is ever changed by the program. A new body key pressed after the old one is let go replaces the body (its notes stop and the
new ones sound; pressed while the old one is held it is a hammer-on, below), a root pressed after it is added after the body's columns and never
retriggers it, and a new root is added to the old one (both stay). Letting go of a root leaves the body sounding; the body sounds as
long as its key is held, and a quick tap rings on for a moment.

The body's notes sound lowest first a few thousandths of a second apart, just enough to break
their phases, and the same gaps are written into the notes as their delays, so playback
sounds as the keys did. With a cursor of more rows the notes are written down the
rows as before, one to a row, and sound as playback will play them. The cursor steps on when the
keys are released; on a terminal that reports no key releases it steps at once.
One entry is one undo step.

Nothing is completed on a track that is no group, or when the key's note has no chord of the register: with Shift a note whose chord ends at the Tenor, without it the two
tritones of the diamond, and a pad or a MIDI key that is no note of the gamut. The note is written as played, and the status line says why. Other scales have no chords.

### Chords on a group track

A group track turns chord entry into the entry of a **stack**: its pitched instrument tracks, in their order in the
group, are the instruments that play the chord's registers. Drum tracks and nested groups in the group are skipped, and
only the first four instrument tracks count. How the registers are shared depends only on how many there are, so adding,
removing or reordering the tracks changes it:

| Instruments | First | Second | Third | Fourth |
|---|---|---|---|---|
| 1 | B T A S | | | |
| 2 | B | T A S | | |
| 3 | B | T | A S | |
| 4 | B | T | A | S |

To reach the group, move left or right, by columns or by tracks: it is a stop just before its
first track. A click on the group's heading selects it too, here or in the clip grid.
It stays selected when you switch views. The master is selected the same ways: by its heading,
and in Live View's pattern editor as the last stop, after every track.
A group has no effect column: effect commands belong to a track, an effect or the master.

On the group the cursor covers every column of the stack and is as high as the edit step, and nothing changes its width.
The keys write what they write at the widest cursor of one track (8 columns): a bass key the Bass, a chord key the
Tenor, and with Shift the Alto. The Soprano is not played: its column only takes the Alto's closing note.
Each column belongs to one track, and its note is written there and sounds on that track's instrument. Delete and note
off act on the row in every column of the stack. The chord palette, hammer-ons, recording and a pair of Launchpads
made with `group-launchpads` work on the stack as they do on one track. A MIDI keyboard plays the stack while nothing is
written; with edit armed its note is written to, and sounds on, the first instrument track.

Other commands on the group:

| Command | On a group |
|---|---|
| mark, kill, copy | the stack's columns over the marked rows (the cursor's row with no mark); other tracks and columns are left |
| yank | a stack's (or one track's) copied notes go into the stack's columns; whole-track and effect copies are refused |
| `toggle-mute`, `toggle-solo`, `toggle-track-collapse` | every instrument track of the stack: on for all unless all were on |
| `rename-track` | refused: rename the tracks one at a time |
| `insert-row`, `remove-row`, `kill-row` | every track of the stack together, as one undo step; rows are not moved where the tracks' clips differ |
| `insert-column-cell`, `remove-column-cell`, `add-note-column`, `remove-note-column`, `copy-to-clip` | refused: move into one of the tracks |
| `launch-clip`, `launch-scene` | the scene the cursor is in; `launch-clip` launches that scene's clip of every track of the stack |

Undo and redo of notes in the stack leave the group selected. On a Launchpad, the lights take a selected group as its
first instrument track, and the next and previous track buttons step over the whole group.

A stack plays only in the otonal, utonal and diamond scales. On a track inside a group the cursor is one column wide and
a note key writes a single note.

### Hammer-on and hammer-off

A note key pressed while another key of the same kind is held is a *hammer-on*: a bass key under a held bass key, or a chord key under a held chord key, in every register. A bass key with Shift is a Tenor's: it hammers on from another with Shift, and neither from nor to a Bass, which it leaves alone. A chord key under only a bass key is no hammer; it is ordinary two-handed entry. Letting go of the newest held key of a kind while an older one is still held is a *hammer-off*: the notes go back to the older key's. Letting go of an older key while a newer one is held changes nothing.

The first key writes its row as usual. Each hammer-on and hammer-off writes the target notes on a new row one edit step below the row before it, with the glide duration `YGxx` in the effect column of each track that has a note gliding (`commands.md`, "Track-wide duration legato"). By default each voice slides to the nearest note of the new chord (voice leading): the sounding and the new notes are matched in order from the lowest so that together they travel least and no voice crosses another; a note with no partner gets an OFF and a new note no voice reaches is played as usual. The voices of a track glide for the same time, so they land together however far each goes, and the intervals between them change on the way. `toggle-hammer-voice-leading` switches to the parallel slide, where the root moves to the new key's note and every sounding note moves as far as the root does, so the intervals between them hold all the way (a shape sliding along a string); the notes are not played again in either. The new key writes the same registers as the key it follows (its own Shift is ignored). In the parallel slide a note whose moved pitch the new chord does not have gets an OFF (the interval is not needed), and a note of the new chord that no moved note reaches is played as usual, in a column where nothing sounds (the interval is missing). How long the glide takes is the instrument's: a set time, or for guitars, basses and solo strings a speed, by which the track's furthest note sets the time. It does not follow the tempo, and a glide longer than a row goes on through the rows after it with no command on them. Pianos, organs, plucked and struck instruments do not glide: a hammer-on and a hammer-off strike the new chord, and no command is written. Hammered notes are not humanized. The cursor moves down at each hammer, to one edit step below its row, and the whole entry is one undo step. Keys let go within 40 ms of each other are let go together: no hammer-off is made for the newest of them, so letting go of a whole hand writes no extra row. While recording, the rows are the transport's rows at each press and release; a key hammered on in the very row its first key was struck on is written as a strike, since a row holds one note a column. A chord struck over a hammered row takes the row's `YGxx` off when it replaces all the track's notes there; a note key that cannot hammer, with the transport stopped, leaves the command, so a typed one can be given its note.

The same glide is heard when nothing is written (edit arm off). The target chord is chosen as for any key press, and the status line shows its name.

A terminal that does not report key releases cannot hammer: it cannot tell a held key from a pressed one, so keys are entered as before. Launchpad pads do not hammer (`launchpad.md`): a pad strikes its chord whatever is held, and ends a hammer that is under way.

## Chord palette

`chord-palette` (M-/, or Ctrl+Space on the desktop keymap) opens the chord
palette, a list of a degree's chords to choose from, across the bottom rows
of the pattern editor like the command palette. It works like a candidate
window in Japanese text input: each move writes the chord it lands on.

- **What it acts on.** If the last thing you did was enter notes, and nothing
  has been edited or moved since, it acts on that entry, although the cursor
  has stepped on: the given notes are the notes you played, not the ones a
  completion added. Otherwise it acts at the cursor, and the note in the
  cursor's first column is the one given note. To change a chord entered
  earlier, put the cursor on its lowest note and open the palette. With no
  note there, the palette opens with no chord (below). A note that is not a note of
  the scale, or a song whose scale is not otonal, utonal or diamond, does not open
  it, and the status line says why.
- **The register.** The palette is on the register that the entry wrote, or at the cursor on the row's Alto, else its Tenor. On the *Tenor* it offers the note's power chords, in both directions. On the *Alto* it offers triads, seventh chords and larger ones, and never a power chord. For otonal F𝄪 the Tenor has the subharmonic fifth and the harmonic one. For the diamond's D♯, whose key writes no Alto, the Alto has the chords of other notes that hold it.
- **The bass.** The palette leaves the bass column alone and names its chords over it ("C harmonic seventh / F"). If the chord columns hold no chord of the library the palette says it does not recognise the chord and changes nothing.
- **Size.** An Alto has 3 to 6 notes and a Tenor 2. The size starts at
  the number of notes of the chord the cursor holds; with no chord column, where there are no registers and the size is from 2, at the size last used
  there, 4 the first time. So you can play one or more
  notes and open the palette to complete them. While it is open,
  `widen-cursor` and `narrow-cursor` change the size of an Alto.
- **Lines.** One line per chord, no chord twice: its name, then its notes. For one given note the chords anchored on
  it come first, the preferred one (what its key plays) and then the other direction, each cut to the size; then the other chords of the
  library that have the note. For several notes they are the chords of the library that have
  them all. They are chords of the song's scale, or of the other one where the notes are only on its side, which the names then say.
- **Opening** selects the chord now in the pattern, if it is in the list, and
  plays it. If it is not (two notes written one by one, say), the
  first chord is selected and written.
- **Up and Down** move the selection, round the list. Each move writes the
  selected chord in place of the last and plays it on the track's instrument,
  tuned as it sounds in the song, for a moment or until the selection moves.
  A chord of fewer notes empties the columns it leaves.
- **Enter** accepts; so do the palette's own key, any other key (which then
  does what it always does) and a click. `keyboard-quit` (C-g, or Escape on
  the desktop keymap) cancels and puts back the notes that were there when
  the palette opened.
- One session is one undo step, however many chords were tried.
- **Without a note.** In a pattern of an otonal, utonal or diamond song the palette
  opens also with no entry and no note under the cursor (or where the cursor is not on
  a note column). It then shows an empty list, and accepting writes nothing.

## Degree graph

`degree-graph` (M-x, or Degree Graph... in the Song menu) shows the degrees of an
otonal, utonal or diamond song's scale as a graph, to find where the music may go
next. Another scale has no chords, and the status line says so.

There are three ways to go somewhere, and the graph has the first two. To move melodically or harmonically is to change the *degree*,
to elaborate the harmony is to change the *register*, and to modulate is to change the *scale*, which is done in the song's settings.

- **A node is a degree**: one for each note of the scale, with its exact ratio ("G 3/2"). It is not a chord, so its other
  chords and their inversions are in the chord palette and not here. Every degree is shown, whether or not it has an Alto. The color
  says whether its Tenor is harmonic, built up from the root, or subharmonic, hanging down from it. A comma arrow, alone or in a
  sharp or flat, has its own color, as in the pattern editor, and the other accidentals are a little whiter than their letter.
- **An edge joins two degrees that are near each other** by the exact interval between them: a fifth or a fourth is nearest (affinity 1),
  then the third 5/4 and its inversion (0.68), then 7/4 and its inversion (0.56), then 9/8 and its inversion (0.50). The stronger it is drawn the nearer they are. Degrees a
  fifth, a 5/4, a 7/4 or a 9/8 (or the inversion of one) apart are always joined, each degree at least to its two nearest,
  and every degree can be reached from every other. The chords on the degrees have no part in it, so the graph is of the
  scale itself. It is the same both ways: nothing in it says which degree wants to resolve to which.
- **Moving to a degree plays its Tenor.**
- **While Shift is held**, only the degrees with an Alto are destinations. The others are dimmed and passed over, and a move plays the
  destination's Alto. Nothing else changes: the degrees and the edges stay where they are, and letting Shift go brings
  all of them back. It is where you go that needs an Alto, not where you are. In a terminal or window that does not report Shift by itself
  the moves are the same and the dimming shows once a key or the pointer is used with it.
- **Under the graph** is the degree at the cursor with its Tenor and its Alto, and the three degrees nearest to it, also those not joined to
  it. Beside the affinity of the degrees stand those of their Tenors and, with Shift, of what sounds and the destination's Alto: 0 to 1 for the notes
  the two chords share, how far the voices move, the roots and the likeness of the two structures. These are for information.
- **What was played last** has a line of its own, a chord or a single note, since it need not be what the degree at the cursor has.
- **Note keys play as in the outline's instrument preview** (and as chord entry's
  keys do): a chord key (the `q` and number rows) the Tenor, with Shift the Alto; a
  bass key (the bottom and home rows) the Bass, with Shift its Tenor. A second key of a kind pressed while one is held
  hammers on, and off when let go. The cursor goes to the degree of the key's note.
  A bass key under a held chord leaves the cursor where it is, and so does a key with Shift whose note has no Alto, which sounds alone.
- **On a group track** the Tenor sounds on the track that has that register and the Alto on the one that has the Alto.
- **The mouse, Enter and the moves** sound the notes at once, each voice going the shortest
  way from the chord heard before, whether that was played so or with the note keys: the button for as long as it is held, Enter for
  a moment. They and the keys give way to each other. Where the display reports no key
  releases a note key sounds for a moment. Nothing is written in the pattern, nor
  recorded in a running take.
  A percussion or sample track, a group with no instrument, or a track in a tuning of
  its own sounds nothing, and the dialog says so.

| Key | Does |
|---|---|
| A note's key | play it (Shift: a register up) and go to its degree |
| Arrows (C-b C-f C-p C-n) | the nearest degree that way, and its Tenor |
| Page Up / Page Down, Home / End | the previous or next degree by pitch, the first or last, and its Tenor |
| Shift with any of these | the next degree that way that has an Alto, and the Alto |
| Enter, Shift + Enter | the degree's Tenor, its Alto |
| Press on a degree, with Shift | its Tenor, its Alto, until the button comes up |
| Ctrl with `+` / `-` / `0` | zoom in / out / show the whole graph |
| `+` / `-` / `0`, `q` | zoom, or close with `q`, where the key has no note |
| Escape, C-g | close |

### The degree graph in Live View

Live View has a small copy of the graph at the right of the clip grid, which follows the song. It is
square, as high as the grid, and shows where the grid keeps at least 80 columns beside it and is at least 14 rows high.
`toggle-scopes` hides it with the scopes. It is the dialog's graph with the dialog's colors, without the keys and the details.

- **The cursor is the song's position**: the degree whose chord, harmonic or subharmonic, best accounts for the notes that sound
  in all the tracks together. A bass note that is a degree itself decides between chords that fit equally well, and a melody
  within the present chord, or with a passing note, does not move the cursor. When nothing sounds it stays.
- **An arpeggio is one chord.** The written notes before and after the position count too, so the cursor goes to an arpeggio's degree
  as it begins and stays there. Notes at the change that both chords have may be counted to either, unless a bass note tells.
- **Chords of the other scale** have their degrees too: a utonal chord in an otonal song and an otonal one in a utonal song. Such a degree
  is in the graph once the song, or a chord just played, has it, and has its ratio beside its name where a degree of the scale has the same name.
  A chord that both scales explain equally well is the song's own scale's.
- **While the transport is stopped** it is the degree of the chord last played on keys, pads or as a preview, or, on an armed
  track, of the chord last written, whether or not it sounds. A chord played by one key shows that key's degree: B's subharmonic fifth and E's
  harmonic fifth are the same two notes. Over a held bass note the notes decide, as in the song. It stays there after the release and when entry steps the cursor on. Once a track's
  position in the pattern editor is moved it is the degree at the tracks' positions.
- **The degrees the song goes through** have their full color and the rest are faint: those of each scene, its clips
  played together from their start, and of the arrangement's own notes. While there are none every degree has its full color.
- **A press on a degree plays its Tenor** on the current track until the button comes up, with Shift its Alto, as in the dialog:
  degrees without an Alto are dimmed while the pointer is over the graph with Shift, and the status line says why one does not
  sound. Nothing is written or recorded. While the transport is stopped the cursor goes to the degree played; over a running
  song it stays with the song. Each is voiced after the one pressed before it in the panel.

It is a guess from the written notes: percussion, audio and tracks in a tuning of their own are left out, and so is what is played over a
running transport without being recorded. The wheel and a drag move the map.

## Just intonation

`apply-just-intonation-region` (M-x or the Edit menu, no key binding) gives
every pitched note in the region a tuning correction: the cents that move it
from its equal-tempered pitch to a just ratio (`model/JustIntonation.h`),
rounded to what a note can store. The
correction goes in the note's fx as the fine `+hh`/`-hh` (sixteenths of a
cent) where it fits, else the coarse `>hh`/`<hh` (whole cents) (commands.md),
and `+00` marks a note as tuned that needs none. The ratio is exact; the
stored correction is its cents rounded to the nearest sixteenth where the fine
form fits (up to 15 15/16 cents) and otherwise to the nearest whole cent, so a
tuned note is within 1/32 cent of its ratio, or within half a cent where only
the coarse form fits.

The ratios come from the song's scale. Every scale names a gamut (the glossary
defines the word) and selecting the scale selects the gamut; the song stores
nothing else:

| Scale | Gamut |
| --- | --- |
| major, minor | duodene (Ellis's 12 notes: 1/1 16/15 9/8 6/5 5/4 4/3 45/32 3/2 8/5 5/3 9/5 15/8) |
| otonal, utonal, diamond | the extended diamond (147 ratios; [extended-diamond.md](extended-diamond.md)) |
| the seven Babylonian modes (nīš tuḫrim, išartum, embūbum, nīd qablim, qablītum, kitmum, pītum) and Phrygian tonos | Pythagorean (53-EDO only) |
| none, the maqamat | no gamut: tempered, no corrections |

Each key, a step above the song's key, gets the gamut note whose nearest step
in the song's tuning is that key. Where several notes have the same key (46 of the 53 keys of 53-EDO, and most or all in the coarser tunings), one in the song's scale has it, then one of the other
scale, then a supporting note of the scale's side; of two alike the one closer to the key in cents. A key no gamut note is nearest to
stays tempered (`+00`). The rule looks at the key and the note alone, never at
the chord, so a note sounds the same whatever else is playing, and it sounds
that way as it is played too - pads, MIDI and keyboard notes - with the same
rounded correction a recorded or typed note is written with.

A note that already sounds at a ratio of the gamut, to within a cent, is in tune and keeps its correction. Chord entry writes such notes on
keys that have several ratios: a chord may have another one there than the scale. To tune every note to its key's own ratio, clear the corrections first.

The price is that some triads are a comma off. The duodene has one note for
each of its twelve keys, so in C major the D is 9/8, the pure fifth G-D and
fourth, but D-A is 40/27, 81/80 flat of 3/2, and F-B♭ in minor is 27/20. Any
fixed twelve-note just scale leaves a comma somewhere; B♭ is 9/5 rather than
16/9 so that in minor the v and ♭III triads come out pure. (Tuning notes against each other, adaptively, is not done.)

Percussion, offs and aftertouch are skipped; any other fx a note had is
replaced, and the message says how many. A correction over 255 cents, which no real gamut needs, is never clamped: the note is left untuned and the message counts those too. In a song with no scale, or a scale
with no gamut (the maqamat), the command writes nothing and says so. A run
replaces every other correction, so it can be repeated after editing; the mark
stays.

Select all first (C-x h) to tune every clip (Live View) or the arrangement
(Arrangement view); a clip's notes are tuned against the key, so one tuning
fits every place it is put. `clear-tuning-correction-region`
removes the corrections again, fine and coarse, whatever put them there.

**A correction is only ever changed when tuning is asked for.** Everything else keeps the pitches as they sound, and their intervals:

- *Transposing* moves notes by steps of the tuning and leaves their corrections as they are written, so a chord keeps its ratios and a move up and down again
  changes nothing. When the whole song is transposed with no pitched note left outside the selection, the song's key goes along, and every note is as far from the
  tonic as before. Otherwise the key stays, and the moved notes are no longer at the scale's ratios to it; apply just intonation to have them there.
- *Changing the scale or the key* (`set-song-scale`, `set-song-key`, Song Settings) changes the frame and not the notes there are: the keys, the chords and the notes entered from
  then on follow the new one.

A correction in a song file counts in the
current units (sixteenths of a cent for `+hh`/`-hh`); files are not migrated.
Changing the tuning (`set-song-tuning`, or Song Settings) converts the song by
pitch: the key moves to the new tuning's nearest step, every other pitched
note to the step nearest its interval to the key (a tuning correction
counted; a tie takes the lower step), and a tuned note keeps what is left
over as its correction, so a tuned chord keeps the ratios it had (to the rounding of its corrections)
and converting there and back gives the same notes. Percussion is untouched; one undo step.
Notes yanked into a song in another tuning, in the pattern editor or as a
clip, are converted the same way, counted from C rather than the key (C stays
C), and the status line says so. A drum note yanked onto a pitched track, or
the other way round, is refused.
`undo` takes any of these back. Not on the Launchpad.

## Effects rack

The third view (Tab goes round Live View, the arrangement and the rack,
Shift+Tab the other way; `rack-view`, `--view rack`) shows the song's devices
as the tree the sound goes through, from the top down. At the top are the
tracks side by side, each with its instrument and then its effects, the
innermost first. Where several tracks go into one effect, or stand in a group,
their wires come together in a **join bar**, and what processes them together
is below it, once. At the bottom is the master. A track's own settings, such as
its position and its sends, are not there.

To the right of the tree, behind a rule, are the send bus
(`docs/bus_effects.md`) and the sources ("Sources and routings" above). No wire
leads to them. The returns of the bus are added after the whole tree, so no
effect in it processes them, not even one around everything: the row of the
master says which returns it adds, and Enter on it goes to the bus.

An instrument that several tracks play has a unit on each of them, marked
"shared with" and their names: each track sounds by itself. An effect around
several tracks is one device that gets their sum.

The tree is one surface that scrolls both ways. A device several branches share
moves along its join bar and stays in view as long as one of them is; its wires
follow. A device keeps its layout and its size whatever the size of the window.
**More** opens further rows below a panel. The focus is brought into view when
it moves by a key; what is pressed with the pointer stays where it is.

### Folding

Anything with an arrow in its title can be folded, with the arrow, Alt+Up and
Alt+Down (M-Up, M-Down) or its menu:

- a device, to its title;
- on the heading of a track, the bus or the sources, all the devices beside it
  up to the next join;
- on a join bar, the branches above it: they are hidden, and the bar names them.

`focus-rack-path` hides every branch that is not on the current track's way to
the master and opens the devices on it: one chain, which fits a narrow terminal
best. `open-rack` shows and opens everything, `fold-rack` folds every device.

A song is first shown with the devices of the current track open and those of
other branches folded. After that nothing is folded by itself: moving the focus
changes no folding, and choosing another track elsewhere only opens the way to
it, leaving folded what was folded by hand. `toggle-rack-follow` is a mode for
the opposite: it always shows the current track's path and nothing else, until
it is turned off, when the folding is as it was. Folding is not saved in the
song.

The focus on something of one track makes that the current track, here and in
the other views. Its heading and its way through the tree are coloured.

Each unit has a title row and the panel of its effect. The title row has the
power button, the effect's name and its preset where it has presets (`*` when
something differs from the preset). A bus effect's return level stands beside
its panel.

Everything turned here is heard at once and is an ordinary edit of the song,
so undo works as everywhere. A drag is one undo step, and so is a run of key
steps on one control. A held note goes on sounding when an effect is changed,
turned off, added, moved or taken away.

| Key | Does |
|---|---|
| Left / Right | the control before / after, going on into the next unit |
| Ctrl+Left / Ctrl+Right (C-Left / C-Right) | the branch before / after; after the last the send bus and the sources |
| Page Up / Page Down | the unit before / after along the signal: from a branch into the join, from a join into the branch of the current track |
| Alt+Up / Alt+Down (M-Up / M-Down) | fold / open the device, all of a track's, or the branches of a join |
| Shift+F10 | the menu of the unit |
| Up / Down | turn the control (Shift: fine steps); on a title, the unit before / after |
| digits, `-`, `.` | type a value; Enter takes it, Escape does not |
| Delete, Backspace | on a control its default; on a title, remove the effect |
| Enter | on a heading, a join bar or a folded device, fold or open it; on a name, choose another effect for this place; on a button, press it; on a graph, a form with its values |
| Home / End | the ends of a control's range; on a curve, the point before / after |
| Ctrl+Up / Ctrl+Down (C-Up / C-Down) | move the effect up / down |
| Ctrl+X, Ctrl+C, Ctrl+V (C-w, M-w, C-y) | cut, copy, paste the effect with its settings |

With the pointer: drag a control up or down (Shift: finer), wheel over it to
step it, double-click it for its default, right-click for its menu. Drag the
points of a curve. Drag a title onto another unit to move the effect there. A
right-click on a title has all that can be done with the unit. The wheel beside
the controls scrolls the tree, with Shift sideways. The
note keys play the current track, to hear what is being turned. Leaving the rack gives
the focus back to what had it before, where the next view shows it.

`add-effect` puts the new effect directly after the unit with the focus, and on
the join bar of an effect between the two. Each branch ends in a row that adds
one there. An effect is moved only between two joins: past one it would process
other tracks.

`toggle-effect`, `switch-effect`, `add-effect`, `remove-effect`,
`move-effect-up`, `move-effect-down`, `choose-effect-preset`,
`next-rack-branch`, `previous-rack-branch`, `fold-in-rack`, `open-in-rack`,
`fold-rack-branch`, `fold-rack-upstream` and `rack-context-menu` are the same as commands (M-x). Switching to another effect starts from that
effect's own settings.

The equalizer's graph shows the combined response from 20 Hz to 20 kHz, +-24
dB, with a numbered marker for each of the eight bands. A click chooses the
nearest band and a drag moves it (frequency across, gain up and down); the
wheel changes its Q and a double-click turns it on or off. The controls beside
it are the chosen band's. `edit-equalizer` (M-x) goes to the equalizer on the
current track, the innermost one around it.

## Humanize

`humanize-region` (M-x or the Edit menu, no key binding) loosens the region's
notes: each sounding note's velocity moves by up to ±12 and its delay later by
up to 32/255 of a row. Offs and aftertouch are left alone, percussion is
included, and the mark stays, so repeated runs keep adding variation. Every
run draws new values; `undo` takes a run back. Not on the Launchpad.

## Other clip commands

Available from M-x and the Clip menu: `launch-clip`, `launch-scene`,
`stop-all-clips`, `back-to-arrangement`, `track-back-to-arrangement`,
`quantize-clip`, `toggle-stop-button`, `copy-to-clip` (new clip from the
selection) and `merge-clip-to-background`.

## Commands that only a controller uses

A command that only a pad controller dispatches, and that nothing else
registers, is named with a `pad-` prefix (`pad-next-track`, `pad-prev-track`).
A pad gesture whose keyboard equivalent is copy, kill or yank gets no command
of its own: the device calls the underlying function directly. That is why the
Launchpad's delete never touches the clipboard.
See `launchpad.md` for the gestures.

### Note keyboard

The laptop/PC keyboard plays notes on the row `q w e r t y u i o p` and the
rows around it; the layout is made for a Finnish keyboard, and a US one lacks
the keys `ö` and `ä`. In an otonal or utonal song all sixteen notes of the scale
are on keys, in two layouts that run in parallel: each key holds a note of otonal and one of utonal (neither is the other reversed; spellings as in
[extended-diamond.md](extended-diamond.md)). The keys of the `q` row and the number row play a note with its
chord on a group track; the bottom row and the home row play roots alone (below). The number row is
staggered, so a key on it sits between two keys of the `q` row. The `q` row has the seven notes of the scale's core with
its principal tritone between F and G on `q w e r t y u i`, then
the tonic and the next note of the row an octave up on `o p`. The number row has the other eight notes in rising
order on `1` to `8`, then the first two of them an octave up on `9` and `0`. `+` plays nothing: with Shift it is `?`, which writes a lost note or opens the outline's Info.

| Key | `q` | `w` | `e` | `r` | `t` | `y` | `u` | `i` | `o` | `p` |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| otonal | C | D♯ | E | F | F♯↑ | G | A | A♯↑ | C′ | D♯′ |
| utonal | C | E𝄫 | E♭ | F | G♭↓ | G | A♭ | B𝄫 | C′ | E𝄫′ |

| Key | `1` | `2` | `3` | `4` | `5` | `6` | `7` | `8` | `9` | `0` |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| otonal | D♭↓ | D | D𝄪 | F↓ | F𝄪 | G𝄪 | B♭ | B | D♭↓′ | D′ |
| utonal | D♭↓ | D↓ | F𝄫 | G𝄫 | A𝄫 | A♭↑ | B♭↓ | B | D♭↓′ | D↓′ |

The number row is in order of pitch, so its keys are not always between the notes beside them on the `q` row. The dead key `´` and `ä` play nothing.
D♭↓ and B (`1` and `8`) are the same names and the same 53-EDO keys in both scales, and stand for a different ratio in each: D♭↓ is 15/14 in otonal and 16/15 in utonal.
The supporting notes have no key. Where two notes of a scale share a key of a coarser tuning,
each keyboard key still plays its own ratio.

**Root keys.** The bottom row `z x c v b n m , . -` plays the roots of `q w e r t y u i o p`, and the home row
`a s d f g h j k l ö` the roots of `1 2 3 4 5 6 7 8 9 0`, each the note of the chord key it lies under. A root is never completed to a chord, so a left hand can play the root and a
right hand the chord. The root keys, the bass keys, sound two octaves below the chord keys (a harmonic seventh is the overtones 4 to 7 of the note two octaves
below its root, so the root key plays the chord's fundamental), whatever the keyboard's octave. A root held under a chord key is not turned
over or merged into the chord: the chord stays as the key gives it.
Not Caps Lock, the backtick or `§`: those are the note-off keys.
The table is the layout in the key of C. A key stands for a ratio of the scale's
gamut, not for a fixed note: `q` is the tonic (1/1) in whatever key the song is
in, and each other key is its ratio above it. In a song in A otonal `q` writes
A and `e` (5/4) writes C♯, each with the correction that brings it to that
ratio (rounded as under [Just intonation](#just-intonation)), and playing a key
sounds that ratio with the same rounded correction. The octave is counted from
the tonic: `q` in the current octave is the tonic in that octave, and the keys
above it rise from there. Chord entry takes the ratios of the keys pressed.
With the chords on the `q` row and the
roots on the bottom row this gives an accordion's bass and chords, such as a waltz
with the root on beat 1 and the chord on beats 2 and 3.

In a **diamond** song the 13 notes are on two rows like a piano: the eight
otonal ones on the `q` row, the five utonal ones on the number row, each on the
digit between the keys of its two neighbours in pitch. Read along the rows the
keys run `q 2 w 3 e r t 6 y 7 u 8 i` and rise in pitch; `o` is the tonic of the
next octave. No other key gives a note (Caps Lock, the backtick or `§` (the key left of `1`) is note-off).
In the GTK window on X11 Caps Lock does not stay on while the pattern editor or the outline has the keyboard
(the window turns the lock off after each press, so the LED may flicker). Under Wayland and in a terminal the
lock still toggles, and the terminal sends no Caps Lock key at all: use the backtick or `§` there.

| Key | `q` | `2` | `w` | `3` | `e` | `r` | `t` | `6` | `y` | `7` | `u` | `8` | `i` | `o` |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| Ratio | 1/1 | 8/7 | 7/6 | 6/5 | 5/4 | 4/3 | 7/5 | 10/7 | 3/2 | 8/5 | 5/3 | 12/7 | 7/4 | 2/1 |
| In C | C | E𝄫 | D♯ | E♭ | E | F | F♯↑ | G♭↓ | G | A♭ | A | B𝄫 | A♯↑ | C′ |

In the key of C the names are as shown; in any key the keys give the same
ratios above that song's tonic.

The `[` and `]` keys are octave down and up. In a song in one of the Pythagorean
scales (the seven Babylonian modes, Phrygian tonos) or in Rāst the scale's degrees are on
`q w e r t y u i o p` in ascending order, followed by the tonic and second an
octave up where keys remain; Phrygian tonos has ten degrees and fills the row.
A song with any other scale (or none) keeps the layout that does not follow
the scale. The layouts of the Pythagorean scales, Rāst and the layout for no scale
give fixed notes named from C, so in a key other than C they are not transposed. The Launchpad's step view steps through
all sixteen notes of the scale.

## Terminal

### Limitations

The terminal interface does everything the program does, with these limits:

- **Key releases.** Only terminals with the Kitty keyboard protocol (kitty,
  foot, WezTerm, Ghostty) report a key going up. Elsewhere keyboard note entry
  can't tell how long a note is held. Keys typed within about 0.1 s of the first
  key of a chord still go on one row, in successive note columns (a note
  already in the chord starts a new one, so a held key's repeats each get a
  row); the Launchpad and MIDI input are unaffected.
- **Key combinations.** Without that protocol many combinations arrive as the
  same byte (C-_ and C-/, for example) or not at all (most Ctrl+Shift shortcuts),
  so some commands have fewer bindings there, and M-x is always the way in.
- **Pixel graphics.** Terminals with Kitty graphics or Sixels draw the waveform,
  the spectrum analyzer and the DirAC heatmap as real pixels; the rest get braille cells.
- **Color.** A terminal without true color (xterm) is limited to the
  256-color palette.
- **Motion.** Everything moves in whole cells: scrolling, playheads and fades
  step rather than glide.

### Supported terminals

Known to work are kitty, xterm, GNOME Terminal and foot. The table of terminals
(graphics, mouse, notes) and xterm's recommended settings are in
[cellui's README](https://github.com/rekola/cellui#supported-terminals).

## Tempo and time signature changes

In Arrangement view the Song menu (and M-x) has `set-signature-change` and
`set-tempo-change`, which ask for a signature or a tempo from the bar under the
arrangement grid's cursor, and `clear-arrangement-changes`, which removes both
there. The changes show in the grid's header at their bar (`3/4`, `♩90`) and are
undone like any edit. `set-time-signature` still sets the song's starting
signature. See time_signatures.md.
