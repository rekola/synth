# src/ui — the interactive UI

Toolkit-agnostic plumbing plus the one concrete backend, `InteractiveUI`.
Widgets are built on cellui (cellui's CLAUDE.md); what stays here is what
knows the song or the controller: `PatternEditor`, `ClipGrid`,
`ArrangementGrid`, `OutlineView`, `InfoLine`, `PatternScroll`,
`TerminalMenu` on `MenuBarWidget`, the pixel charts. Many `ui/*.h` are forwarding
headers for what moved to cellui. The UI sources are the `synth_ui` library.

## Structure

- `UI` owns the app-level lifecycle every backend needs (audio and
  visualization threads, running until quit, status) and nothing
  widget-shaped; a subclass owns its widgets, layout and Launchpad wiring
  (`UI::wireLaunchpad()`). `InteractiveUI` is the sole screen backend, on a
  `cellui::Application`, which opens the display (terminal, GTK or Win32 window)
  and owns the root plane, charts, input dispatcher, key reader and theme
  setup; `InteractiveUI` draws on a plane of its own over the root plane and
  runs the application's loop (`Application::run()` from `startUI()`), which
  reads the display, waits for its deadlines (a held Escape, a frame the pacer
  held back) and echoes "ESC-". `initialize()` installs the turn's hooks, so
  `run()`, `step()` and `settle()` take the same turn: `setBeforeTurn()`
  (statistics and the next musical/control tick),
  `setAfterTurn()` (quit, controller deadlines, explicit input and idle probes)
  and `setFrameHook()` (`renderComponents()`; a frame with nothing new is not
  shown). The application requests urgent frames for input. Playback/visualization
  changes, image slots and animations request autonomous frames; cellui
  coalesces them and applies its backend cadence or transport pacer.
  Unannounced state changes are probed at most every 100 ms on ordinary
  wakes (a probe may find nothing to draw). Musical/control timers tick
  independently of presentation. `startUI()` adds only the program's own
  sources (stderr, MIDI, Launchpad) before it runs. Most tests drive the UI with
  `InteractiveUI::step()` instead (`readInput()`, control tick, then a frame);
  the loop tests use the application's `step()`/`run()`. `HeadlessUI` is the one with no screen (headless, dumb and line: on a `cellui::Application` over `NoScreenBackend`, which handles the shutdown signals, and on dumb and line the command prompt (a pipe's lines included), whose commands are `Controller::commandCompletions()` through an `Application::CommandSource`; `hasCommandPrompt()` is what tells them from headless). `UI::View` (`ARRANGEMENT`/`LIVE`) is UI state independent
  of which buffer is active; a buffer is a `Buffer` (`src/Buffer.h`) of a kind: a `SongBuffer`, or the one `MessagesBuffer`
  (`*Messages*`: the history of every `UI::setStatus()` message, `Controller::messageLog()`, 1000 entries).
  `Controller` keeps them all in `buffers_` and one is active (`getActiveBufferName()`/`getActiveBufferKind()`);
  `getCurrentSongName()` is the last song that was in front, which the transport, the Launchpad and the
  audio thread follow, so a song plays on while another kind of buffer is in front. `InteractiveUI`
  shows the workspace of the active kind (`layout()`, `renderComponents()`, `focusableElements()`,
  `syncShownBuffer()`): for a song the song's widgets, for the messages `MessagesView`, the song's widgets
  being hidden and left alone (their state is kept). Kill puts a buffer that is not closable
  away (back to the current song). `view-echo-area-messages` (C-h e) shows the messages, `q` or
  `kill-buffer` puts them away. `MessagesView` selects and copies by itself (a drag, the mark and movement keys, `mark-whole-buffer`; `kill-ring-save` copies through `Backend::setClipboardText()`), so the mouse stays the application's and the menu works there. A UI backend implements `showStatus()`, never `setStatus()`, which records first.
  A message is a `cellui::StyledLine` (`setStatus(StyledLine)`, `Controller::log(StyledLine)`; a string is one
  plain span), kept as such in the log and drawn span by span by `MessagesView` and, where it has styling, in
  cells by `StatusLine`; headless prints its text. A message that names notes is `Controller::logNotes()`,
  which the UI styles with `styledNoteText()` (`NoteText.h`: the name in the normal text colour, a comma arrow in its
  hue, as the pattern editor draws it); the engine's code calls it without knowing of colours.
- Planes: the tree is nested (cellui's CLAUDE.md). A widget's own planes (rows, columns, cursors, the clip grid's
  body, the outline's tree) are children of its plane, placed with `placeChild()` in its cells and clipped to it;
  a child is drawn over its parent, so what lies over them (the pattern editor's headings, the outline's heading and
  button bar) is a child of its own made after them. What may reach beyond the widget (the drag ghosts, the outline's
  details box) is made from `UIElement::overlayParent()`, the plane the widget was made on; modals and pop-ups from
  `InteractiveUI`'s own plane. A pointer position is in screen cells: `screenPosition()`, never `getPosition()`.
- Threads: a status message from UI code is `Controller::log()`. The audio
  and visualization threads send plain event structs with
  `Controller::postToUI()` into the `cellui::ThreadInbox` that `UI::start()`
  makes over the loop, handled by `on<E>()` handlers; MIDI and Launchpad
  input is read on the UI thread and delivered to the same handlers
  (`UI::deliver()`). The other way are plain structs on `MessageQueue<T>`:
  `PlaybackControlEvent` to audio, `AudioBlockEvent` to visualization. There
  is no `Event` base class; `InputEvent` is `cellui::Input`.
- Info dialogs (outline details, About) are Markdown parsed by `cellui/Markdown.h`
  (headings, paragraphs, `*italic*`, `**bold**`, `\` escapes, nothing else) so
  any backend can show them; `UI::showInfoDialog(title, markdown)` is the
  hook, `InfoDialog` draws it (proportional in a window, cells in a terminal). Modal dialogs are made on the stack
  and shown with `showModal()` (`cellui::ModalDialog`): a nested event loop
  returns the result; the dialog owns its scrim and takes every event through
  capture handlers on the root; `InteractiveUI` only knows one has the input.
  `showChoiceDialog()`/`showInfoDialog()` therefore return once closed; tests
  run their checks in `UIFixture::inModal()`.

## Rendering quality and cadence

`InteractiveUI::applyProfile()` uses the independent cellui quality budget.
Full and economy show every scope live; reduced limits their painting to
25 updates per second without stopping either analysis. Low uses the same
limit on the hovered scope; minimal pauses them all. Basic hover and tooltips
remain available; optional pointer shapes follow the quality budget.
Meters stay active at every quality. Reduced and lower use the latest RMS
and the highest reading between frames instead of animated ballistics.
The backend chooses the meter representation independently of quality.
Track clip lamps retain clipping reported between frames. Low and minimal
use page scrolling; custom scroll easing and fades use
`StyleProvider::reducedMotion()`, which combines the explicit preference
with the toolkit's quality budget. The user's preference itself stays unchanged.

Graphical cadence is a separate positive reference divisor, rounded by
cellui to a whole physical refresh interval. No quality features depend
on the refresh or divisor; terminal pacing has no graphical divisor.
The View menu and command palette expose `set-quality` and
`set-cadence-divisor`. On the CLI use `--quality` and `--cadence-divisor`;
the old combined option is rejected rather than interpreting a Hz value
as a divisor. Input and essential changes ask for an urgent frame.
Image-slot writers use the application's thread-safe autonomous requester.
Musical timers, clip bookkeeping and Launchpad refresh run on the control
clock even if the display cannot present a frame.

## Where commands live

Commands (`CommandRegistry` names, run by a key or M-x) live in
`UI::initializeCommands()`, not `InteractiveUI`: a GUI backend shares the
names and behaviour, only the *binding* is backend-specific. A command stays
in `InteractiveUI` only while it needs a `cellui::StatusLine` prompt or a concrete
widget pointer with no abstract stand-in. The permanent exception is
pattern-editor selection/copy-paste (`set-mark`/`kill-region`/
`kill-ring-save`/`yank`/`exchange-point-and-mark`): a GUI's copy-paste
follows GUI conventions, not Emacs mark-and-kill, so these stay in the
widgets' own registries (`PatternEditor`, `ClipGrid`) for good.

Dispatch: cellui's `KeyStroke.h`/`Keymap.h`/`CommandRegistry.h` map key stroke →
command name → callable. The app-wide bindings are the `cellui::Application`'s
keymap (`app_.keymap()`, filled in `InteractiveUI::initializeWidgets()`), with
`KeymapOrder::PROGRAM`: `offerKeyLayers()` offers a key to it (`offerKey()`)
after the octave editor and only while no prompt or inline editor is reading,
ahead of the focused widget; a bound name runs `InteractiveUI`'s own registry
(`CommandSource::run_binding`), and the application says "C-x-" and "C-x C-z is
undefined" on the status line. Widgets fill their own `keymap_`/`commands_` in
their constructor and call `dispatchCommand()` early in their key handler,
anything unbound falling through to manual handling. `Controller::sendCommand()`
(what the palette calls) falls back to `UI::executeCommand()` — the active
element's registry, then UI's — for names it doesn't know, so M-x reaches both
Controller-level and per-widget commands. Not migrated: `StatusLine`. Every command needs a line in `ui/CommandDescriptions.cpp`
(a test fails otherwise).
A command whose input is a line of text (`find-file`, `save-buffer-as`, `select-named-buffer`, `set-time-signature`,
`set-launch-quantization`, `set-bus-effect-a/b`, and `kill-buffer`/`save-buffers-kill-terminal` whose input is
a confirmation) is still one command, defined in `UI::initializeCommands()` with `defineWithArgs()`: given its input
as the argument (the line prompt of `--ui line` types it after the name) it does the work, and with none it calls the
virtual `UI::ask()` with a `Question` (prompt, starting text, completion, what to do with the answer), which the
interactive UI shows at its status-line prompt and any other UI turns into "needs ...". The dumb prompt reaches them
through the `CommandSource`'s `accepts_args`/`execute_with_args`.
A command that picks one of a fixed list (`set-song-scale`, `set-song-tuning`, `select-theme`, the device pickers) calls
`UI::choose()` with the typed text: with none it shows the choice dialog (`showChoiceDialog()`), which at the line prompt
prints the list, one label per line, the one in use marked `*`; with some, the label it names is chosen
(`matchChoice()`, `ChoiceMatch.h`: the label itself, else a unique prefix, case and accents ignored; the label is the only
identifier since a label may be a number) or `reply()` says that none or which several match. `song-settings` shows the song's key, scale, tuning, time signature, launch quantization, tempo and limiter on one
page (`InteractiveUI::showSongSettings()`, a cellui `FormModal` with drop-down fields and the key as a spinner wheel whose names follow the tuning field; `ui/SongSettings.h` holds the fields,
the check of them together and `apply()`, which does what differs in one edit, tuning first, then scale, then key); the
commands above still set each alone (`set-song-key` through the same check and apply). `UI::showEffectSettings(effect id)` shows an effect in the
rack by its internal id, from wherever the effect was picked (`edit-equalizer` finds the current track's, the outline's `outline-effect-settings` its row's). `degree-graph` (`UI::showDegreeGraph()`, `DegreeGraphDialog`) shows the
scale's degrees in a `DegreeGraphView` (a cellui `Graph` with the model, the colours, the voicing and what a press plays, shared with Live View's `DegreeGraphPanel`; the dialog adds the keys and the details), one node to an exact ratio. The edges and the layout are `degreeEdges()` (`model/DegreeGraph.h`): the simplicity of the interval alone (always an edge up to `kEdgeOddProduct`), never the chords, whose comparison (`transition()`) is only
shown. The voicing is `voicedAfter()` from `heard_`, which the note keys' reports set too, and `ChordPlayer::soundChord()` plays it in the columns of its register, all its notes in one turn. `go()` moves and sounds: a degree's Tenor, or with Shift its Alto, a degree without one being no destination (`DegreeGraphView::isDestination()`; `setShifted()` dims
those and touches nothing else, from the Shift key itself where the display sends it, else from an event's modifiers). The mouse button sounds on `Graph::pressed` and lets go on `released`; note keys go through `ChordPlayer::press()` with the current track listened to (`listenOn()`: completed as the library preview is, never recorded), and its `Sounding` reports move the cursor and say what was played (hammer-offs arrive from `tick()`), so the cursor's degree and what sounds are two things; note keys win over the dialog's plain keys.
The dialog hands its keys and pointer to the graph (`postDirect()`), which is attached to the UI only for its frames. What needs a cursor
(`set-tempo-change`, `set-signature-change`) or the display (`set-quality`, `set-cadence-divisor`) is not here.
The transport commands (`toggle-playing`, `play`, `pause`) change it and say nothing: `UI::noteTransport()`,
called for every playback snapshot, says "Playing" or "Paused" when a buffer's state changes, so the one report
covers a command, a key, a pad and autoplay alike.

## Keymaps and the command palette

- A display declares its `cellui::KeymapProfile` (`TERMINAL` for the
  terminal, `DESKTOP` for a window), reaching widgets through
  `UiContext::keymapProfile()`; `--keymap gui|terminal` overrides it.
  Escape-as-Meta stays the display's: it is about how the display reports
  Alt, not the keymap. `Keymap::bind(stroke, name)` is for both profiles;
  `bind(profile, stroke, name)` for one, and wins over a shared binding.
  Profile-specific so far: the command prompt (M-x / Ctrl+Shift+P), undo/redo,
  cut/copy/paste, save/open/save-as/quit (Ctrl+S/O/Shift+S/Q on the desktop;
  Ctrl+Q exists only there, Emacs has no Ctrl-Q convention), and the `C-x`
  prefix (Emacs only, since Ctrl+X is cut on the desktop). There is no
  new-song binding (`select-named-buffer` starts one by name). Ctrl-K is
  `PatternEditor`'s kill-row (Emacs's C-k repurposed). `docs/user-interface.md`
  has the tables.
- The command palette is the `cellui::Application`'s (`openCommandPalette()`,
  called by `InteractiveUI::showCommandPalette()`, which first cancels a
  widget's half-typed edit): a modal panel across the bottom rows with no
  scrim: the query on the last row ("M-x " or "> "), the selected command's
  description above it (quiet, italic, on the display's own background so it
  isn't taken for a command), and above that the `cellui::fuzzyMatch()`-ranked
  commands with their bindings, growing upward. While open, the application's
  capture handlers on the root take every key, click and wheel event ahead of
  `InteractiveUI`'s, and `takeEscape` hands it a bare Escape at once.
  `InteractiveUI` gives the application its commands as an
  `Application::CommandSource`: the names of `Controller::commandCompletions("")`
  (the Controller's own commands and every registry `InteractiveUI` reaches,
  less the Buffers menu's `switch-to-buffer:<name>` entries),
  `commandDescription()`, `bindingFor()` (the focused widget's binding first,
  spelled by `KeyStroke::describe()`) and `Controller::sendCommand()`, which
  runs the choice after the palette has closed; the application's `message`
  (an unknown name) goes to the status line. Tab completes Emacs-style to the
  longest shared prefix.
- Key bindings are written as a person reads them and name a `cellui::Command`:
  `keymap.bind(cellui::Shortcut{.terminal = "C-x C-s", .desktop = "Ctrl+S"}, cellui::Command{"save-buffer"})`
  binds both profiles in one checked step, `Shortcut{"F10"}` is shared
  (`cellui::KeyStroke::parse()`), a prefix and a key in one string. A
  registry's `define()`/`defineWithArgs()` take a `Command` too. `KeyStroke::pack()` stays only for what that cannot spell: a raw
  control byte a terminal sends, and a capital letter with Shift.
- `cellui::StatusLine`'s M-x detection (the bottom row's message and prompt live
  in cellui, `cellui/StatusLine.h`) is a single check for a Meta-x `Input`:
  `cellui::KeyReader` folds a bare `ESC` followed, within a second, by `x`
  into one Meta event (Emacs's ESC-as-Meta, "ESC-" indicator
  included, within `KeyReader`'s 1 s deadline) and holds a bare Escape until the next key,
  asking the app's `takeEscape` hook whether something closes on it at once.
  A widget can take a bare Escape via `UIElement::wantsBareEscape()`, and is told by
  `bareEscapeBecameMeta()` if a key folds into it (only a character key, Enter or Backspace does) or
  `bareEscapeStood()` when it stood alone (`PatternEditor`'s `toggle-edit-arm` is the Escape key: it toggles at
  once, takes it back on a Meta key and says what it did when the Escape stands alone, since the "ESC-" echo would
  cover it). The reader's deadline (1 s) ends the wait,
  so a lone Escape means something; `ESC x` typed as two strokes is inside it. The wait is no longer indefinite.
  `Reader::showReader()` takes the prompt string itself and draws it before
  the reader's child plane; a `setMessage()` after `showReader()` is deferred
  and never shows.

## Pattern editor: selection, regions, cursor

- Mark-and-point on both keymaps (`C-SPC` mark, `C-w` kill, `M-w` copy,
  `C-y` yank, `C-g` cancel; Ctrl+X/C/V on the desktop, the same commands).
  The region is a rectangular row×track block; within one track it is scoped
  to note columns (voices): a fresh mark starts on the cursor's note column
  and moving sideways widens it; widen across all to select the whole track.
  `num_subtracks_` is derived from the widest visible row, not a fixed cap.
- **There is always a region**, degenerating to the single note under the
  cursor (`getEffectiveSelectionBounds()`); kill/copy/yank/transpose never
  say "No selection". It is therefore always shown: the region highlight *is*
  the cursor (no separate current-column highlight). The region's
  `SelectionScope` decides what it carries: within note columns only,
  `NOTE_COLUMN`; on the effect column only, `COMMAND` (just the track's
  `Command`s, `PatternBlockOps`' `...PatternBlockCommand()`); spanning both,
  or several tracks, `TRACK` (whole cells) — an effect command applies to the
  whole row. `transpose-region-*` never touch `Command`. The effect
  column's character validation stays permissive (any letter: mnemonics use
  non-hex letters); only velocity/delay nibble entry is strict `0-9a-f`.
- `getEffectiveSelectionBounds()` must run *after* `render()` commits
  `current_cursor` from `new_cursor`, or the region lags a frame. Killing a
  track's last note in its last voice slot shrinks `num_subtracks_` and can
  reinterpret a stale column index as another column; clamp through
  `getNoteNumber()`, not a raw bounds check.
- `transpose-region-up/-down` (Ctrl+Shift+Up/Down) act on the effective
  region and never clear the mark. To transpose a whole track or pattern,
  select it; there is no unmarked whole-pattern fallback.
- `mark-whole-buffer` selects the whole song by view (`SelectionScope::
  SCENES` in Live View: every clip; `ARRANGEMENT`: every background and
  placed clip): no mark, ended by any cursor move or `keyboard-quit`, since
  the single-block region can't express it. Transpose, humanize and the
  tuning commands act on it through the `...Song()` functions in
  `PatternBlockOps.h`; kill, copy and yank refuse.
- In Arrangement view a region acts on the notes it shows: per track,
  whatever supplies that track at the anchor row (a placed clip, the focused
  clip, or the background), stopping where other content takes over
  (`PatternSource::sourceRows()`). A yank writes into whatever the cursor is
  on and stops where that ends.
- Tuning corrections: a note's local fx can be `+hh`/`-hh` (sixteenths of
  a cent) or `>hh`/`<hh` (whole cents, for what the fine one does not reach;
  `Note::setTuningCorrection(double cents)` picks, never clamps and returns false
  past 255; played as `NoteOverride::detune_cents`, a float); the
  empty fx character is `.` (shown `·`) since `-` is a sign.
  `apply-just-intonation-region` tunes each pitched note to the gamut note
  of its key (`model/JustIntonation.h`): the scale names its gamut
  (`scaleGamut()`: duodene for major/minor, none for the maqamat and
  `Scale::NONE`), each key gets the gamut note whose nearest step it is, the
  scale's own note if several, else the closer, else it stays tempered. No
  chord context, so some triads are a comma off (`docs/user-interface.md`).
  A scale with no gamut writes nothing and the command says so. Live notes get
  it too (`SongScalars::scale_corrections`, `tuneNewNote()`). Two gamut ratios may share a key: an explicit
  correction then names the ratio (`ScaleCorrections::tunedTo()`, `ScaleChords::noteAt()`), so applying keeps it. `+00` marks a note needing none;
  `clear-tuning-correction-region` removes them. Nothing else
  touches a correction: transposing, `set-song-scale` and a key change keep every note as written, and equal
  corrections on different keys say nothing of a note's origin (28/15 is `-64` in 53-EDO and 7/5 `-63`). `set-song-tuning` converts by pitch
  (`convertSongTuning()` moves every note to the nearest step, a tuned note
  keeping the rest as its correction; a yank from a song in another tuning,
  notes or a clip, converts the same way, from C: `convertBlockTuning()`/
  `convertClipTuning()`, refusing only drum against pitched); `transposeSong()` moves the key with
  the notes when none is left outside its scope. "Tuning" means the song's
  EDO; the offset is a tuning correction (`docs/glossary.md`).

## Chord cursor and chord entry

- A group track with pitched instrument children is a chord stack (`model/ChordStack.h`). It has no column: the cursor
  sits on its first track's column with `group_id_` set, and is a stop before that track. The stack's columns are those
  of the width-8 cursor, so entry code works in (group, column) and every cell and sound goes through
  `noteColumnOf()` (`noteAt()`/`setNoteAt()`, `ChordPlayer::sendNote()`). A grouped track's cursor is one column.

- In Live View the master has no column and is the last stop, after every track: `group_id_` names it (`onMaster()`) and the
  cursor's track is the last one, so whatever acts on the cursor's track asks `refusedOnMaster()` first.

- The cursor is one note column wide on a track and the stack's eight on a group (`ChordPlayer::widthOf()`), drawn across them. No command changes it; `group-track` (`Song::wrapTrack()`) is how a track gets chords. `widen-cursor`/`narrow-cursor` only size the open chord palette's chords, which opens on a group only.
- The cursor's columns are by level (`chords::cursorColumns()`: the Bass, the Tenor's two, then a triad and its closing note, or the Alto's four and its closing note; the closing note is one column holding the next level's anchor, in the first column of that level).
  `chords::chordLevels()` works out what a chord key gives at a width (the one function: the key's preferred anchored chord, whatever bass is held, or its note alone with `Status::NO_CHORD` where that chord ends at the Tenor; a bass is only added to the name; a triad and its closing note at 7, the Tenor and the closing note at 4, the Alto and its closing note at 8; the cursor stops at 8 (`kMaxCursorWidth`), the Soprano is off, so `shifted` below is not reached from a key (a key's width is `chordKeyWidth(shifted)`: Shift keeps the cursor's width, plain gives 4, so plain chord key = Tenor, Shift = Alto; a Shift bass key writes the Tenor with no Bass note, `silent_bass`; a pad passes the register its controller names, the Tenor, and a MIDI chord key shifted = true); at 11 the Alto and the Soprano of `largerChord()` (`sopranoOf()`: anchor, added notes, closing note), the Alto's own ninth first, else the first other five-note chord of the library, six-note chords last, that has the Alto's four notes, an upward chord's extra notes in the lowest octave above the Alto and each above the one before, a downward chord's hanging from the anchor, else the Alto and its closing note with the message "No larger chord"; below 11 the key as without Shift and a message that the cursor does not reach the register). `Levels::closing` (with `closing_from`/`closing_to`) says which column is a closing note. Every Tenor (chord key, Shift bass key, pad; stopped, running or in a take) clears the Tenor and the Alto of its row first and writes it: `PatternEditor::clearForTenor()`, `Controller::clearTakeTenor()`; only a held Alto that has the closing note itself, value and ratio, stays (`altoSupplies()`, in the editor and in `ChordPlayer`). A plain bass key clears nothing. One Tenor is live on a track: every Tenor entry first ends the others' voices, notes still to sound and ownership (`endBassTenors()`, `endHeldChord()`; `ChordPlayer::endChord()`) and writes their offs once its own notes are there (`writeEnds()`, `recordEnds()`). A Shift bass key and a plain one are never one hammer line. A take records a chord whole at the key press (`Controller::recordTakeChord()`), never as its staggered notes sound. Which entry owns a note column is `Controller::claimNoteColumn()`: whatever writes a note claims its column, and a key's off and its clearing of passed rows (`writeReleaseOff()`, `clearPassedRows()`) act only while its `NoteOwner` still holds it, an off never over a note (`Controller::takesOff()`). `chords::shiftedBassLevels()` is what a bass key with Shift adds to the Bass: the Tenor and its closing note; a plain bass key writes the Bass alone. `chords::bassTenor()` says the Tenor, which only a bass key with Shift writes and nothing rewrites. The Tenor is the anchor and the fifth of the same preferred chord, for a bass key and a chord key alike. Notes of a stack start in turn (`Spread`: a delay and a velocity share drawn once at random by `chords::humanize()`: `kStaggerMinSeconds`/`kStaggerMaxSeconds`, `kFirstJitter`, `kLowerTenorPercent`, `kUpperTenorPercent`, `kTenorJitter`; `seedHumanizer()` for a test). The Shift key itself, pressed after its keys, is `ChordPlayer::raise()` and, for what is written, `PatternEditor::raiseHeldKeys()`: a held chord key is entered anew as its Alto, else the newest bass key gets its Tenor over its Bass, kept apart (`raised_`) and ended by the next note key. Shift is read in `PatternEditor::keyDown()` from `KeyDown::base_key` (the key without Shift, from the GTK window and the kitty protocol) or the lower-cased letter; `PatternEditor` (`applyChordCompletion()`,
  `writeBassMid()`) writes them as delays and velocities and `ChordPlayer::press()` sounds the same notes, sent at once with their delays (`ChordPlayer::Together`). A member the chord lacks is an empty
  `chords::Column` and its column stays empty.
- The cursor has a height too, which is the edit step (`edit_step_size`, one
  value: `edit-step-increase`/`-decrease`, `set-edit-step-1`..`9`), from 1 to
  the bar at the cursor (`PatternSource::barRows()`; `fitEditStep()` reduces
  it in `render()` and `keyDown()` when the bar is shorter). Entry and every
  command act on the first row; the rows below are only drawn (the cursor's
  band in `updateCursorBands()` is that tall, `Band::border_skip_rows` keeping
  the field's gap in the border to the first row; one row while the cursor
  is a playhead) - except Delete and Backspace, which empty the whole
  rectangle (`cursorRows()` cuts it off at the pattern's end). With no mark the
  region of `getEffectiveSelectionBounds()` is that rectangle (copy, kill,
  transpose), and a chord is written by `writeChordCells()`: side by side with
  one row, with more an arpeggio (note i in column i and row i, the last row taking
  the rest), the rest of the rectangle emptied (`chordAt()` reads it back the same way for the palette).
- In a scale with a gamut layout (`keyboardGivesRatios()`: otonal, utonal and
  diamond) a note key gives a ratio, not a fixed note (`keyToNote()`, `playback/KeyboardNotes.h`):
  the song's tonic in the keyboard's octave plus the ratio's steps, written with
  the ratio's own correction (`ratioCorrectionCents()`). Chord entry passes those
  ratios to `chords::complete()` (its `known` map) and writes each note with its
  ratio's correction.
- On a group a note key goes to `enterChordKey()`, not the single-note
  path: a `ChordEntry` collects the keys of one entry (held together, or
  within `kCompletionInterval` where no release is reported), writes each
  as it is pressed, and `applyChordCompletion()` rewrites the cursor's columns
  with `chords::complete()`'s first result (`model/Chords.h`). For one note that is its preferred anchored chord
  (`anchoredChords()`: the exact fifth, third and seventh in each direction, each on top of the one before, then the one rule
  that ranks the two directions: more members, then all in the reference diamond (`GamutNote::reference`), then the scale's own; no table and no exception by degree), then the other direction, then the library
  (`degreeChords()`: every chord of the known forms (`forms()`) named after a note of the scale, with notes of its side only).
  Several notes take the library only. Upward chords are built from
  their lowest note, downward ones from their top note, which is the first column, the column order falling. No chord made for
  the user has notes of both harmonic sides: `complete()` takes the lists of the song's scale, or of the other one where the given notes are only on that side ("(utonal)"/"(otonal)" in the name). A supporting note (on the scale's
  side, `JustScale::isNative()`, and no degree of it, `contains()`) is in chords and is no root. A pad's
  root of the other scale has that scale's chords (`scaleOfRoot()`; "(utonal)"/"(otonal)" in the name). The diamond's six notes without a third have no Alto: the library's
  chords that hold them are listed and not `preferred`. There are names and completion for the otonal, utonal and diamond scales only) when the deadline passes
  (`tickChordEntry()`, from the independent control tick) or the last key is released. A held
  key's voice stays on the column it started on, whatever column its note is
  written in; added notes sound on free columns (`freeVoiceColumn()`),
  one after another (with a cursor of more rows the way playback will play the chord: note i at the time of row i, one sixteenth apart, in column order; with one row, or by key, always lowest to highest — `Arpeggio`: the first with the completion, each gap
  after it half the one before, starting from half the interval or half a
  quick tap's length; played from `render()`, so no finer than a frame; a played pitch the chord does not write stops when the completion is applied), though they are written at once. The
  entry holds the note-held undo group open, so it is one step, and breaks
  the typing run on both sides.

- The chord palette (`chord-palette`, `ChordPalette`) is the
  editor's own panel on a child plane over its bottom rows, not a modal
  dialog: `keyDown()` gives it its keys first (`chordPaletteKey()`: Up and Down
  choose, the keys of `widen-cursor`/`narrow-cursor` size the chords, Enter
  or its own key accepts, `keyboard-quit`'s cancels; any other key accepts
  and is then handled as usual), and `isReaderActive()` keeps global
  shortcuts off them. It acts on `last_entry_` (the notes played, recorded by
  both entry paths) while the song's version and the cursor are as
  `settleLastEntry()` left them, else on the note in the cursor's first
  column. Its lines are `chords::complete()` at the palette's size (`ChordPalette::tenor`: on the Tenor's columns
  the note's power chords only; an Alto has three notes or more);
  `writePaletteChord()` rewrites the columns and auditions the chord. The
  session holds the note-held undo group open; cancel writes `original` back.
  It opens with no note too (empty `given`, empty list; accepting writes nothing).

## Cursor, focus and colours

- A cursor shows only while the window has focus (`StyleProvider::
  window_focused`, from `BackendEvent::FOCUS`); a playhead always shows. Every
  widget's cursor uses the same colours, leaning cyan so it never reads as
  the grey bar/beat highlight: dark on bright grey focused
  (`highlight_fg/bg_color`), plain text on faint grey unfocused — an
  unfocused widget still shows where its edits land, except `ClipGrid` and
  `OutlineView`, which show none. A coloured cell brightens toward
  `cursor_tint_color` instead. A marked row (the cursor row, a scene row, the
  arrangement's playing row) takes `cursorRowTint()`; in Live View each
  column marks only its own position (`PatternSource::positionRow()`), so no
  column shows two marked rows. Velocity/delay's bright colours switch to the
  region foreground inside it. The theme is `InteractiveUI`'s `styles_`,
  handed to widgets in `render()` and carried by every `Plane`.
- Theme split: cellui's `Theme`/`StyleProvider` hold only the generic roles
  (surfaces, text, accent, cursor, menus, buttons, level and line ramps). The
  tracker's own roles (clip and transport states, beat/bar rows, data columns,
  comma arrows, track flags, locators, `TrackPalette`) are `SynthPalette`
  (`ui/Theme.h`); the app's `Theme` is a cellui `Theme` plus its palette, and
  `ui/StyleProvider.h`'s `StyleProvider` derives from cellui's and adds the
  palette's colours, the note flash and `trackColor()`. Every plane of the app
  is made with one, so a widget reaches a tracker role with
  `UIElement::synthStyles()` (or `synthStyles(plane)`); code that needs only
  generic roles takes a `cellui::StyleProvider`. A new tracker colour goes in
  `SynthPalette`, never in cellui. On a terminal of 16 or 8 colours the theme is
  `ansi16`/`ansi8` (`Theme::ansi16()`, made from the terminal's own text and background colours by
  `UI::themeHints()`): every colour is a palette entry's own value, so the encoder's nearest-colour step returns
  the index meant, and `TrackPalette::Model::ANSI` is a fixed order of the six hues, warm and cool
  alternating, then their bright forms.

## Arrangement view, Live View, clip grid

- `next-view`/`previous-view` (Tab, Shift+Tab) go round live, arrangement and rack; `arrangement-view`/`live-view`/
  `rack-view`/`outline-view` select one. The rack and the messages give the focus back to what had it (`covered_element_`): the clip grid has no note keys. `PatternEditor` reads and writes through a
  `PatternSource`: `ArrangementPatternSource` (the one timeline and placed
  clips, the transport as cursor row) or `ScenePatternSource` (clips directly,
  no locators).
- **Arrangement view**: `ArrangementGrid` in the top band — one column per
  bar, running one past the content's end, rows = tracks named at the left
  under a bar ruler and the locators (`›` + name); height follows the track
  count up to a third of the screen, with the waveform, spectrum, DirAC heatmap and
  channel meter stacked to its right under title bars. The bars are a plane
  of their own, scrolled by parts of a bar on a smooth display, the playhead
  a vertical `Band`. A placed instance is a block in the track's identity
  colour showing its clip's hex ordinal on its leading bar, resolved as real
  playback does (`ArrangementOps::resolveInstanceAt()`); a bar with no
  instance shows `*` (sounding) or `.` (only note-offs/commands) for the
  background. No per-cell copy/paste: placing clip content is
  `copy-to-clip`'s job from `PatternEditor`. Enter moves the transport to the
  cursor's bar. A track Live View has taken over shows disabled (dim name,
  empty bars): the arrangement doesn't play on it, and the pattern editor fades its notes there with no flash. The scope row is optional
  (`toggle-scopes`).
- **Live View**: `ClipGrid` (per-track clip slots, Sends, Direction) with
  `OutlineView` as a narrow panel on its left (`toggle-outline`; a button
  bar in three fixed rows under its tree, a panel on a plane of its own on the tree's own surface, with a rounded border (windows and kitty) and a diagonal hatch in the cells no key hint is written to (every display with pictures); details in a `?` popup) above
  `PatternEditor`; no scope row. At the clip grid's right, where there is room and the scale has chords, `DegreeGraphPanel`
  (a `ScopePanel` holding the dialog's `DegreeGraphView`, whose `struck` makes the stopped cursor follow a press): `model/SongDegrees.h` gives
  the degrees the song uses (`degreesUsed()`) and the one it is on (`degreeAt()`: the cheapest way through the chords over the written notes round the
  position, so an arpeggio is one degree), of either scale in an otonal or utonal song (`DegreeGraphView::setOtherDegrees()` adds the other one's), and that of notes struck
  together (`degreeOf()`, ordered rules); `InteractiveUI::updateDegreePanel()` collects each track's pattern and row. While the transport is
  stopped `updateDegreeSource()` picks what it follows: the chord last struck (`Controller::liveNotes()`; send note events with
  `Controller::sendNoteEvent()`, or it misses them), the one note entry last wrote (`PatternEditor::lastEntered()`), or the tracks' positions once the user moves one. The outline's tree is cellui's `Tree`
  (rows, chevrons, collapse by path, cursor, scrolling), non-focusable because `OutlineView` holds the focus: it
  builds its rows from the song and the library, passes the tree the keys and the wheel (the tree takes its own pointer; its navigation is `tree-*` commands in the tree's own keymap), has its own `outline-*` commands (context-menu, info, delete-row, add-effect, move-up/-down, promote/demote, preview-rhythm, choose-target-track, stop-preview; the note keys stay by hand after them), and
  draws the heading above it, the button bar under it and the modal details dialog over it (Library > Instruments
  starts closed). The grid's columns are `Song::getClipColumnIds()`, groups
  included: a group's holds no clips, so anything written to a slot checks
  `isGroupTrack()`, and what acts on tracks goes through
  `getPlayableTrackIdsUnder()`. The clip grid and pattern editor share the
  current track; the clip grid marks the clip the editor is on with a pencil
  (✎) beside its loop icon — an icon, not a colour, so a Launchpad can show
  the same. The clip grid's cursor row is its own and never moves a track's
  position; a position moves only in the pattern editor or when a launched
  clip starts.
- In Live View each track has its own position (a clip and a row in it): a
  playing track's is its playhead (immovable; Up/Down say so), a stopped
  track's is wherever it was left, per buffer. The cursor is the cursor
  track's position and every other column is shown relative to it
  (`ScenePatternSource::trackAddress()`), so one screen row can show a
  different clip per column and regions act per track at its own rows. Each
  other track shows its position on a line of its own. Moving the cursor by
  hand moves every stopped track by as many rows, each on its line, so the
  highlighted rows move across still columns; the view scrolls only within
  `kScrollMargin` of an edge (Arrangement view too, but never before its
  first row). A playing track's line follows its playhead by the same margin
  rule (`keepTrackLinesVisible()`). A looping clip is periodic: the passes
  either side of the current one are shown dimmed, with no accents or row
  tint; rows before the launch are blank. Each column draws its own row
  numbers, bar/beat accents (from the scene's signature) and dimming, and
  blank where it has no row.
- Track headers end in "◆IMS" (◆ double width): orange ◆ while Live View has
  taken the track over, then Monitor, Mute, Solo. Only leaf tracks have
  Mute/Solo/Monitor and Direction. The last column is the master's,
  scrolling with the tracks: its slots launch scenes, its last row stops
  every track, and its Sends/Main dials are the song's dry level and the
  bus's two returns (sends are every `Track`'s, stored and set the same way).
- Each clip slot shows its state as its Launchpad pad does
  (`ClipPlayer::clipHighlight()`, the one source for both): a glyph in the
  icon's place — green ▷ playing or queued, dim ▷ paused, red ● recording /
  ○ queued to record, dim red ○ armed-empty or ● take stopping — and the slot
  background pulses like the pad (`statePulse()`: smooth over a second for
  playing/recording, a 250 ms flash for queued), so shape tells queued from
  running without motion.
- The row between the slots and the Sends is the **track status** (`TrackStatus.h`, `ClipGrid::putTrackStatus()`):
  a stop button in the slots' launch cells (`isStopButton()`; it leaves the selection alone), 🎹 or 🎤 while
  `Controller::isMonitoring()` (never the Monitor setting alone), then how far the playing clip is, from
  `ClipPlayer::playheads()` through the pure `clipProgress()`: a `cellui::drawPieGauge()` with passes completed
  and loop length in beats for a looping clip, a `drawBarGauge()` with the time left for a one-shot, nothing for
  a fresh take. The cursor never stops there and the master column leaves it blank.
- **Sends** are `cellui::Dial`s (`Dial.h`) in identical 5x3 slots: A and B in
  a 4-row Sends group, Main centred in a 3-row group of its own
  (`SendsDirectionRow`). The pointer is the send's dB over the arc
  (`model/SendFader.h`: 16 positions, off then -42 to 0 dB in 3 dB steps; the
  Launchpad faders and the recorded glide commands rest on the same ones). The plane decides picture or
  text (`dial_image::render()` or letter over dB), so a backend without
  pictures needs nothing. Gestures are the widget's: click starts typing a
  value over the dial (rounded to a position, no unit, nothing above 0; Enter
  commits, Escape, focus loss or a click elsewhere closes), drag turns it
  (a position a row, one undo step per drag), wheel turns it (a position). `ClipGrid` only
  places the dials, gives them values and `DialSpec`, passes on input, and
  calls `Dial::startEdit()` on Enter. A dial has four looks (normal, pressed, selected from half the cursor's ease-in, and hover, set from the grid's pointer motion), so a position has four pictures. Every column has a vertical level meter
  beside its Main and Direction rows (`LevelMeter.h`: one dB mapping,
  `Ballistics` smoothing block RMS in the power domain, a bar of one hue, the theme's
  greens, shaded by height via `StyleProvider::levelColor()` like the spectrum's and the heatmap's, its loud
  end lit past white in a picture (`levelLitColor()`) so the window blooms it in the bar's own green, a
  `PeakHold` marker). Clipping is not the bar's to show: a meter has a clip lamp (a `cellui::Lamp`,
  `cellui/Lamp.h`, which knows nothing of clipping), one cell wide, a round glass in a grey border where the
  display has pictures and a dot where it has none: grey while the track is not clipping, and when it is the alarm
  colour lit well past white, which a display that blooms light shows as a glow. A clip is one audio block's and a snapshot is taken every several blocks, so the audio side remembers
  a clip until a snapshot has reported it (`TrackState::snapshotTrackInfo()`, `SongState::takeMasterClipping()`),
  and whoever owns a meter's state holds the lamp lit for `ClipHold::kHoldSeconds` after the last clip it was
  told of. The clip grid draws it in the meter's own column, in the Sends group's last row, above the meter's
  bar (`ClipLamp.h`, one per track); the scope row's channel meter has none; the pattern editor's heading has no room
  and shows the held clip on the track's status dot;
  the pattern editor's track meters and the scope row's channel meter
  (`getChannelLoudness()`, per-channel RMS) share it, and the master's reads
  the master track's `TrackInfo`.
- **Direction** is three fields (`kDirectionFields`: azimuth, elevation, distance), each a stop for Left and Right
  as the Sends' dials are; Enter or a click opens the grid's `InlineEditor` on one (`startDirectionEdit()`). A group has none.
- **Context menus**: a right press (`MouseDown` button 3) makes the widget under it the active one and opens a menu where
  the pointer is. A widget builds an `OpenContextMenu` (`ContextMenu.h`: labels and actions, a separator) and posts it to
  the root; `InteractiveUI::showContextMenu()` shows it as a cellui `PopupMenu` and runs the chosen action once the menu
  has closed, so a widget names what is on offer and never how it is shown. The clip grid offers the track on its header
  (monitor, mute, solo, arm, rename, stop its clips), a populated slot (launch, stop, rename, quantize, arm, cut, copy,
  paste, delete) and an empty one (paste, stop button, arm); the pattern editor the selection (cut, copy, paste,
  transpose; with no selection the cursor first goes to the cell) and, on its heading, the track (monitor, mute, solo,
  arm, collapse); the outline what its row can do (add an effect, open an effect's settings, move, delete; a library row's add, target and preview). New outline actions go in that menu; a key is only for a standard shortcut (Delete, Alt+Up/Down, Shift+F10 for the menu itself). An item that is an application action carries its `cellui::Command` (`ContextMenuItem::named()`): the popup runs it through the application, as the palette does, once it has closed, and shows its binding. Only an item that depends on what the menu was opened on (launch the slot, delete that clip) keeps a local `action`, which `showContextMenu()` runs when the item has no command.
- **The menu bar**: `TerminalMenu`, a `cellui::MenuBarWidget`, gives its `MenuBar` each item's `cellui::Command` and nothing else; the bar shows the command's binding from `Application::bindingFor()` (`CommandSource::binding`, so the focused widget's first) and runs it through the application after the menu has closed, the same path as the palette. The Buffers section's items are `switch-to-buffer:<full name>`.
- **Scrolling and the mouse**: the wheel scrolls the widget under the mouse
  without moving focus, and its view, never its cursor (so never the
  transport); Shift or the sideways wheel scrolls tracks, and the next cursor
  move brings the view back. A notch moves three rows (the outline: one), more while notches
  come quickly (`cellui::WheelAcceleration`); scrolling widgets ease to the
  new position. Left press picks cells: `ClipGrid` shows the cell pressed and
  on release moves cursor and track there and presses the slot like Enter;
  `ArrangementGrid` moves the cursor to bar and track (Enter still commits);
  `PatternEditor` moves the cursor to the cell (one past the last track picks
  the locator slot) and clears the mark, and a
  drag sets the mark at the press cell and extends to the pointer. Its heading is
  buttons (`HeadingBox`, recorded as drawn): a box shows hover and press, and the
  release on it selects its track, group, effect (only where it has a
  column, in the arrangement) or master; a press there never becomes a drag of the rows. A drag is
  a `MouseMove` with the button held (`MouseMove::buttons`), sent to the
  widget that got the press; a `MouseDown` is always a fresh press.
  **Dragging a clip** (`cellui/DragDrop.h`): a press on a
  populated clip slot is a candidate (its own slot is one too, and dropping there
  does nothing); once the pointer has moved
  (`dragStarted()`) `ClipGrid` posts `StartDrag` (refused where the display has
  no drag and drop, and the press stays a click) and holds a `DragGhost`
  drawn by the same `putClipSlot()` as the grid's slots, its own slot showing
  empty meanwhile (while Ctrl is held, the drop copies and it stays). As the
  target it accepts a clip slot of a track that `trackHoldsKind()` the clip's
  kind (the rule of `yank`), shows the clip in it at half strength, and a
  `Drop` is `placeClipCopy()` plus `ClipPlayer::deleteClip()` of the source (so
  a playing clip stops first, as for a cut) in one edit.
  **Dragging a placed clip** (`ArrangementGrid`, same session): a press on a
  block is the candidate, the block is found with `resolveInstanceForBar()` as
  the bars it spans (a looping clip's run ends with the shown bars; its bars
  show empty while it is lifted); what is dragged and shown is one pass of the
  clip (its length in bars), however long it runs once placed, and keeps the
  bar grabbed under the pointer; the bars one pass would cover show it at
  half strength. A drop moves the placement (`removeInstanceLeavingSilence()` then
  `placeClipInstance()`, one edit) to the bar under the grabbed point; onto
  another track of the same kind the clip goes there as an independent copy in
  the first free slot. Ctrl places another and keeps the first. The clip and
  its other placements stay.
  **Dragging a track** (`TrackDrag.h`; the clip grid's header, the arrangement
  grid's name): a candidate on a press there, a ghost of the header, the source
  dim, and the target marked (tint and an arrow to the side it lands on); any
  cell of a column or row is a target if `Song::canMoveTrack()` (siblings only);
  a drop is `Song::moveTrack()` (the document's `moveChild`, one undo step; the outline's rows, `TrackDrag` too, drop with `Song::reparentTrack()`, in and out of effects and groups, from capture handlers ahead of the tree's own pointer handling) and
  makes the moved track the current one, which the grids' cursors follow.
  `ClipCard.h` is how a clip looks on a grid wherever one shows (slot, block,
  ghost): a card lifted off the grid so the display lights and shadows it.
- **The meter on a slot**: where the display has pictures (`MeterSlotSink`, `ChannelLevels`) the visualization thread keeps the
  meter's smoothing, draws its picture with its own canvas context and publishes it to a `cellui::ImageSlot` over the meter's
  rectangle, so it reaches the screen with no hop through the UI thread (`VisualizationThread::setMeterSink()`, `UI::meterSink()`).
  The UI thread decides visibility: `updateMeterSlot()` allows the slot in Arrangement view with the scopes shown
  and says whether the meter is live; the sink draws from the slot's `snapshot()` (size, scale and colours; redrawn when its generation differs from the one it last published, and a refused publish is not counted as drawn), and the app's `InteractiveUI::applyTheme()` and reduced-motion changes say `Application::stylesChanged()`, which hands every writer a new snapshot of the synth `StyleProvider` (cast it back to reach the tracker's colours); the result events then leave the meter
  alone (`meterOnSlot()`), and the frame hook shows a frame for a `fresh()` slot. A display that consumes cell grids uses a `cellui::CellSlot` (`meter_cell_slot_`) over the same
  rectangle: `updateMeterSlot()` allows exactly one of the two slots, and the sink draws with its own renderer from `Backend::createCharts()` on a private plane
  and publishes the whole grid (`drawCells()`), again with no hop through the UI thread.
  The quality profile selects direct interval measurements rather than smoothed ballistics
  independently of that transport; graphical meters always remain pictures. Headless keeps no meter. The spectrum and the heatmap do the same (below): each has a `CellSlot` over the same rectangle for a display with no pictures,
  and its sink draws with the backend's renderer on a private `CellCanvas` plane and publishes the grid, so no scope is drawn on the UI thread by a result event where its slot is allowed.
  No scope is drawn on the UI thread: the three widgets that did (a line chart, the heatmap, `ChannelMeter`) are gone, the panels' content planes hold only the slots, and the visualization thread posts nothing to the UI.
  The spectrum is on a slot the same way (`SpectrumSlotSink`, `SpectrumSink`, `UI::spectrumSink()`, `updateSpectrumSlot()`): the slot lies over the
  spectrum chart's rectangle in either view and the cell chart under it is hidden; the sink draws `spectrum_curve::values()` through the trace painter from the writer snapshot,
  keeps these skips (an unchanged analysis, a curve no pixel of which moved, silence painted once and never before a sound) and is flushed every audio block so
  an analysis the rate held back is drawn without waiting for the next. The slot opts in to pausing under a backdrop. No sink has a rate: a writer draws only while `wanted()`, which is false from a publish until the compositor
  has loaded that picture, so it draws at most one picture for each frame composed, at whatever rate the backend presents frames (the graphical cadence
  or transport pacer applies to the autonomous frame requests), while `accepting()` keeps the readings current (the meter's smoothing, the last analysis, the heatmap's reference) so the next picture is of the newest data, up to one frame interval old (67 ms at 15 Hz).
  The DirAC heatmap is on a slot the same way (`HeatmapSlotSink`, `DiracSink`, `UI::diracSink()`, `updateHeatmapSlot()`): the sink keeps the brightness reference (running maximum, log1p of the
  ratio, quantised at 1/512 and taken when a cell moved by 4), paints the empty grid once under `kDisplayFloor` and never before a sound, and each publish is a whole new picture
  (`heatmap_image::renderPicture()` with the four axis labels; float where the display takes them). Its figures: about 0.35 ms to make (the first, with canvas text start-up, up to 10 ms), 248x80 px
  for 31x5 cells at 8x16 px, 79 KB as 8-bit and 317 KB as float.
  The waveform is on a slot the same way (`WaveformSlotSink`, `WaveformSink`, `UI::waveformSink()`, `updateWaveformSlot()`): every audio block of the signal the
  spectrum analyses (the active buffer decoded, left and right averaged, before the limiter and the clamp: `Mixer::setOutputBounded(false)`), silent blocks as zeros. The sink keeps 40 ms and draws 20 ms from the
  rising zero crossing before the largest positive lobe (`ui/WaveformCurve.h`), always at full scale (never enlarged: the height is the level), brighter the further it swings.
- **Scopes**: the channel meter's legend is the sparkline's own label (`SparklineLook::label`), written over the bars on the bottom row and not a row of its own; the backend decides how the chart is drawn.
  The spectrum is a `cellui::LineChart` fed by
  `spectrum_curve::values()` (`ui/SpectrumCurve.h`: dBFS bins on a log axis,
  80 dB range); it, the DirAC heatmap and the level meter sit side by side in Arrangement view's top band
  and in Live View's left column under the outline (only while the outline is shown).
  `layout()` shows each scope only where there is room (`*_on_screen_`): in order of importance, while the grid keeps
  `kMinGridCols` or the outline `kMinOutlineRows`; off-screen scopes are not updated. Under the display floor (the spectrum below its 80 dB range, DirAC energy under
  `DiracAnalyzer::kDisplayFloor`) a scope paints its empty state once and asks for no frames until a value
  crosses the floor upward; a voice that never ends (a note held when the transport pauses) keeps them going. Renderers are supplied by the backend, never chosen by synth's quality profile.
- A fresh session opens in Live View on the clip grid
  (`UI::setInitialView()`, `--view`).

## Effects rack

- `EffectsRack` is the third view: the song's own tree (`Track::getChildren()`), a unit for each instrument, effect and join,
  then the send bus and the sources as roots of their own, with no wires (the returns are added after the whole tree, in
  `SongState::render()`). An effect has one unit however many tracks are in it; an instrument has one on each track.
- `RackLayout` (no widgets, no song, tested alone) turns the tree and the sizes of the units into places. It never gets the
  size of the view. `stand()` gives where a segment is displayed as the view scrolls: a shared device slides along its
  join bar within its subtree. `arrange()` lays out, after a change of the tree, the folding or a size; `place()` only
  moves planes and draws the wires, and is all that scrolling does. Neither runs while a control is dragged (`turning_`).
- The focus is brought into view at the next frame (`reveal_`), and a press cancels it: what is pressed must not move.
- Devices out of view keep their widgets but are not fed (`Unit::stale`, `in_view`); a panel is made when it first opens.
- Folding is the rack's, by the identity of the device (`keyOf()`) and of the hidden branch, not in the song: undo and
  resizing leave it. A focus move never changes it; a track chosen elsewhere opens only what is `Fold::AUTO`
  (`revealPath()`). The follow mode is a filter over it (`isHidden()`, `isFolded()`) and writes nothing.
- The focus on something of one track makes that the current track; on something of several the current one stays if it is
  among them.
- A panel's layout never depends on the room there is: `RackPanel` puts authored bands of controls into its `format()`
  (`kFull` or `kHalf` wide, 1 or 2 rack units of `kUnitRows` high, the unit's title row one of them; a bus panel is
  `kBus` wide, beside the return fader), and the rack scrolls (`reveal()`) to what does not fit. A test checks that every
  panel fits. The More controls and the `RouteRow`s come below; "Add routing" is on the title of a
  unit with a panel. Half the width is only for the sources.
- A unit is a
  `RackTitle` and a `RackPanel`; it is made again only when its `Model` (kind, place, element) changes, and everything
  else is fed from the song after every version change, so undo needs nothing of its own.
- All edits go through `effectedit` (`effects/EffectEdits.h`), the same functions for a bus slot and a track effect. A
  drag is one undo step (`Controller::beginEffectGesture()`), a run of key steps is one until the focus moves
  (`Song::breakTypingRun()`).
- `effects/EffectParameters.h` describes each effect's settings (range, unit, taper, choices). A new effect needs its
  parameters there; without a panel of its own it gets `GeneratedPanel`.
- The sources have a panel for each of the song's sources (the same `RackPanel`, from `sourceParameters()`).
  A routing is no panel but a `RouteRow` in the unit of its destination: the instrument's unit (the instrument's own and
  the track's) or the unit of the filter around the track. `RoutingText` words them for the rack and the outline.
- A panel (`RackPanels.cpp`) composes cellui controls and draws nothing itself; a graph is a widget fed with numbers.
  Its colours are a `PanelColors` of the `StyleProvider`. What a display cannot show is the widget's to degrade.
- Left and Right move the focus between controls in every panel, so no control may use them bare. Tab is the views'.

## Edit arm

The chord width is `Controller::chordPlayer().width()` (`ChordPlayer`, `src/playback/`), not the editor's: the cursor draws it and
A note that is not written (a disarmed key,
pad or MIDI key, with or without an editor, a modal open or not) goes to the player, which completes keys played together to a named
chord that sounds as a quick arpeggio; it is ticked by the musical control loop of `InteractiveUI` and `HeadlessUI`, which is independent of the display cadence. Armed writing (`ChordEntry`) stays in the editor and does not use the player yet. A Library > Instruments row's note keys go through the
player too, on `ChordPlayer::kPreviewTrack` (no track: `setPreviewInstrument()` names the instrument, notes go out as `PREVIEW_COLUMN_NOTE`/`PREVIEW_COLUMN_STOP`, one
`Player` voice per column): keys are completed, shifted and hammered on (`PREVIEW_COLUMN_GLIDE`) as on a track, but the cursor's width is ignored (`widthOf()`: always the Alto's): a chord key sounds its Tenor, with Shift its Alto. A drum kit (`isKitPath()`, a `kit.*` library row) takes neither: its keys are the percussion rack's (`Tuning::PERCUSSION`), one `PREVIEW_NOTE` each, played in that tuning.

A held bass stops no chord and chooses none; it is only in the name. Names: "X from N" is a chord read from the key's note N (`ScaleChords::chordName()`), "/ B" ends it for the bass B, left out for the root of an upward chord; nothing else uses a slash. A written row does not say which of its notes was the bass.

Chord entry is on group tracks only: `ChordPlayer::widthOf()` is a stack's eight columns or one, so the `cursorWidth() > 1` paths of `PatternEditor` run only on a group. `routeKey()` (`playback/NoteRoute.h`) reads a root key two octaves down.

The edit arm is `Controller`'s one armed track (`isEditArmed()` is whether any track is armed; `toggle-edit-arm` arms the selected track or disarms). It starts off, follows the cursor from track to track while notes are only being entered, and a running clip take pins the selection (the cursor snaps back; disarming ends the take). It gates every note write: a note key (`keyDown()`'s
note branch, chord entry included: a disarmed key only plays through the chord player, never written), a
MIDI key (`MidiNoteInput::Options::write`) and a pad (`padNoteInput()`, also the Launchpad's offer through
`LaunchpadManager::setEditorNoteInput()`). Delete, Backspace and the non-note columns are not gated. Armed, the
cursor, its border and the playhead's row tint draw in `clip_recording_color` (`rowTint()`, `updateCursorBands()`);
toggling sets `force_full_redraw_`. Escape is `toggle-edit-arm` on the terminal keymap and, on the desktop one,
`keyboard-quit`'s fallback when it has nothing to cancel (`last_key_was_escape_`).
