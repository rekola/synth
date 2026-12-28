#ifndef _LAUNCHPADMANAGER_H_
#define _LAUNCHPADMANAGER_H_

#include "PressureFloor.h"
#include "../doc/Document.h"
#include "../model/Chords.h"
#include "../playback/NoteOwner.h"
#include "../model/Tuning.h"
#include "../model/Color.h"
#include "LaunchpadProtocol.h"
#include "ClipHighlight.h"
#include "LaunchpadTiming.h"

#include <array>
#include <chrono>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

class LaunchpadIO;
class Song;
class PlaybackInfo;
class Controller;
class Command;
class Pattern;
class LaunchpadPadEvent;
class LaunchpadChannelPressureEvent;
class PercussionTrack;
class Track;

// Owns everything about how connected Launchpads relate to the song being
// edited: per-device track assignment and octave, the isomorphic/
// percussion layout math needed to map a pad to a note and to an LED
// color (via LaunchpadLayout), the active-note/redraw-row bookkeeping for
// chord-safe note entry, and (handlePadEvent()) the actual pattern edit
// itself. Deliberately self-sufficient - it only needs a Controller
// reference (never a PatternEditor/UI), so Launchpad note entry keeps
// working the same way whether or not any particular UI (or any UI at
// all - a headless setup) happens to exist; a caller with its own cursor/
// edit-step-size UI state (see UI::handleLaunchpadPadEvent) just passes
// those in as plain values. Musiceditor-only (depends on LaunchpadIO),
// like LaunchpadIO itself - the pure math it delegates to
// (LaunchpadLayout) stays in synth_engine and is unit-tested there.
class LaunchpadManager {
 public:
  void setLaunchpadIO(LaunchpadIO * io) { launchpad_io_ = io; }

  struct ActiveNote {
    int note_column;
    int row, track_id;
    NoteOwner owner = 0; // 0: it wrote no note
  };

  // One pad can hold several of these at once now - multi-track record
  // fan-out (handlePadEvent()'s own comment) means a single press can
  // target more than one track's own take simultaneously, each needing
  // its own note_column/row bookkeeping for correct release timing and
  // aftertouch modulation. The ordinary (non-recording) case is just the
  // one-element vector it always effectively was.
  std::vector<ActiveNote> * findActiveNotes(int device_id, int x, int y);
  void recordActiveNote(int device_id, int x, int y, ActiveNote note);
  void clearActiveNotes(int device_id, int x, int y);
  bool hasAnyActiveNotes(int device_id) const;

  // Resolved absolute octave: the global octave (Controller::
  // getGlobalOctave(), cached once per refresh() - see
  // cached_global_octave_) plus this device's own octave_offset, clamped
  // to [constants::MIN_OCTAVE, constants::MAX_OCTAVE].
  int octave(int device_id) const;

  // Two devices grouped play the selected tracks together as a split keyboard: the root device (the left
  // hand) plays roots alone, `octave()` holding the bass octave offset (kBassOctaveOffset);
  // the chord device plays chords. Ungrouped devices follow the one shared cursor as before.
  enum class Role { NONE, ROOT, CHORD };
  Role role(int device_id) const;
  // The register a chord pad plays, whatever its degree has at it. Provisional: the Tenor is the one register every degree has.
  chords::Register chordRegister(int /* device_id */) const { return chords::Register::TENOR; }
  // Reads the keyboard's octave from the controller (once per refresh()).
  void cacheOctaves(const Controller & controller);
  // The two lowest connected devices become the root and the chord device; false with fewer than two.
  bool groupDevices();
  void groupDevices(int root_device, int chord_device);
  void ungroupDevices();
  // Exchanges which of the two grouped devices is the root one.
  bool swapRoles();
  // Adjust this device's own octave_offset by +/-1 - relative to the
  // global octave, not an absolute octave shift.
  void octaveUp(int device_id);
  void octaveDown(int device_id);

  // Resolves which track_id `fallback_track_index` (the one shared cursor
  // every connected device follows - see track_move_callback_'s own
  // comment on why there's no more per-device assignment of its own)
  // names - -1 if track_ids is empty or the index is out of range. The
  // one place "device -> target track_id" is computed, so a caller (the
  // Launchpad command-dispatch path) doesn't need to duplicate this
  // bounds-clamping. Still takes device_id, even though it no longer uses
  // it, so call sites don't need their own special-casing for "this is
  // the one lookup that isn't device-specific."
  int resolveTrackId(int device_id, const std::vector<int> & track_ids, int fallback_track_index) const;

  // Which of the 8x8 grid's meanings a device is currently showing - normal
  // note entry, a per-track SendA/SendB/SendMain fader, a per-track Pan
  // (azimuth) control, DRAW (a plain coloring toy - see advanceDrawColor -
  // no Song/Track meaning at all), or CUSTOM (see its own comment below):
  // for SEND_A/SEND_B/SEND_MAIN the row pressed within a column sets that
  // (first-8-root-track) column's send level (a bargraph, filled
  // bottom-up); for PAN it sets that column's azimuth to one of 8 compass
  // points around the full circle (only the one matching row lights up - a
  // direction, not a magnitude, so a fill doesn't make sense). Mutually
  // exclusive - always exactly one state. Ordered to match the physical
  // buttons' own row order (Volume/Pan/Send A/Send B, CC 89/79/69/59 - see
  // handleRawButton()'s own comment); those four, plus the track-picker
  // overlay's own four purposes (Stop Clip/Mute/Solo/Record Arm, CC49/39/
  // 29/19 - see DeviceState::track_picker_active's own comment), are
  // Live View's own "mixer submode" radio group (DeviceState::
  // mixer_mode, toggleGridMode()/toggleTrackPicker()/
  // inMixerFamily()) - only reachable while already showing
  // GridMode::LIVE (a no-op from NOTES/CUSTOM/DRAW), only one of the
  // eight ever active at a time (pressing a different one always switches
  // straight to it, even crossing between the fader-as-GridMode and
  // picker-as-overlay mechanisms; pressing the one already active closes
  // back to the plain Live grid, not NOTES, since that's the only
  // place any of them are ever entered from any more). This is also what
  // keeps the fader column mapping (the first 8 root tracks) from ever
  // disagreeing with the track-picker overlay's own column mapping
  // (live_.track_ids, Live View's own filtered list) - the two
  // lists could differ, which used to read as the grid visibly "rotating"
  // underneath the picker row whenever both happened to be showing
  // together; restricting both to Live View removes the only
  // situation where that could happen. Mixer submode itself defaults off
  // - see mixer_mode's own comment for what the same eight
  // buttons do instead while it's off, and how it's toggled. LIVE/
  // NOTES/CUSTOM/DRAW (CC95/96/97/98) are a separate, four-member group
  // that behaves differently - a true radio group, never toggled off by
  // a repeat press of the button already selected, only by pressing a
  // different one of the four (handleRawButton()'s own comment) - purely
  // per-device state
  // either way, not tied to whether the overview widget has terminal UI
  // focus: one connected Launchpad can sit in Live View while another
  // stays on NOTES.
  //
  // CUSTOM is the performance grid (handlePerformancePadEvent()): columns
  // are Live View's tracks, rows are performance effects, held to apply.
  enum class GridMode { NOTES, SEND_MAIN, PAN, SEND_A, SEND_B, DRAW, LIVE, CUSTOM, TEMPO, SWING };
  GridMode gridMode(int device_id) const;

  // See ClipHighlight.h.
  using ClipHighlight = ::ClipHighlight;
  void toggleGridMode(int device_id, GridMode mode);
  // Opens the step view on the device the performer last touched: opening
  // a clip is a Launchpad gesture, so that is the device that opened it. It switches to NOTES, whatever mode it was in, and starts
  // from a known place: step offset 0, the first pad as the selected sound,
  // octave 0, and the preview clock restarted so the clip is heard from its
  // row 0. Other devices keep their mode. Called from the drum-edit request
  // listener's "opened" callback.
  void openStepView();
  // Hands the device that opened the step view back to Live View, once the
  // clip is closed.
  void closeStepView();

  // The Launchpad's own Live View - rows are a
  // track's own available clips (Song::getClips()), columns are tracks,
  // same layout ArrangementGrid's own terminal grid uses. Which of two
  // things a press does is gated by Record Arm (Controller::
  // isArrangementRecordArmed()), not a Live-specific toggle of its own (see
  // handleLivePadEvent()'s own comment): armed, it places an instance
  // of that clip into the pressed column's track (ClipPlayer::
  // triggerClip()); disarmed, it instead launches the clip live for that
  // track, quantized to the shared bar grid, touching nothing in the song.
  // `track_ids` is the overview's own filtered column list (color-
  // eligible tracks only - ArrangementGrid::getVisibleTrackIds()),
  // deliberately not Song::getRootTrackIds(): a Launchpad in LIVE mode
  // must address the exact same columns the terminal widget does, not a
  // separately-derived list that could disagree with it. Passed to
  // refresh() every call regardless of which device (if any) currently has
  // grid_mode == LIVE, or whether the overview has terminal focus -
  // it's just "where would an assign/audition press land right now,"
  // meaningful independent of both. No scroll position of any kind yet,
  // row or column - a track with more than 8 clips only shows
  // the first 8 for now, and Up/Down instead move the overview's own
  // bar cursor (see live_move_bar_callback_'s own comment), not a
  // row window.
  struct LiveWindow {
    std::vector<int> track_ids;
  };

  // Called with +1/-1 when "move-row-up"/"move-row-down" is pressed while
  // a device is in GridMode::LIVE - moves the overview's own bar
  // cursor (see live_move_bar_callback_'s own comment) rather than
  // scrolling a pad-grid row window.
  void setLiveMoveBarCallback(std::function<void(int delta)> cb) { live_move_bar_callback_ = std::move(cb); }

  // Called with the new track index when "pad-next-track"/"pad-prev-track" is
  // pressed outside GridMode::LIVE (see track_move_callback_'s own
  // comment) - moves the one shared cursor every connected Launchpad
  // (and PatternEditor itself) follows, rather than giving the pressing
  // device its own independent assignment. Wired to PatternEditor::
  // setCursorTrack() in UI::start().
  void setTrackMoveCallback(std::function<void(int new_track_index)> cb) { track_move_callback_ = std::move(cb); }

  // Offers a NOTES-mode pad to the pattern editor, which enters the note at its cursor when it has the
  // input focus and is armed. Called with the note, its 7-bit velocity, press or release, a pad id, the note's ratio, whether
  // it is a root device's and the register its chord is played in otherwise; returns
  // whether the editor took a press (a release is only offered for a press it took). Only when nothing records
  // and no clip is open for step editing: those paths keep their own writing. Unset where there is no editor.
  using EditorNoteInput = std::function<bool(int note_value, int velocity, bool press, int pad_id, std::optional<std::size_t> ratio, bool root, chords::Register at)>;
  void setEditorNoteInput(EditorNoteInput cb) { editor_note_input_ = std::move(cb); }
  // The pressure on a pad the editor took: its pad id and 7-bit value.
  void setEditorPadPressure(std::function<void(int pad_id, int velocity)> cb) { editor_pad_pressure_ = std::move(cb); }

  // DRAW mode only: registers a touch-down on pad (x,y) - starts (or, for a
  // hold-continuation resend, extends) its held-duration tracking and
  // rebases its brightness intensity to this press's own velocity. Does
  // NOT touch the pad's hue - that decision is deferred to releaseDrawPad(),
  // which needs to know how long the pad was held before it can decide
  // what the release should do. No-op for an out-of-range (x,y) or a
  // device not currently in DRAW mode.
  void pressDrawPad(int device_id, int x, int y, int velocity);

  // DRAW mode only: raises pad (x,y)'s brightness intensity to `velocity`
  // if that's higher than what's already stored, never lowers it - so
  // holding a pad and pressing harder mid-hold (aftertouch) brightens it
  // further, but easing off afterward doesn't dim it back down; the pad
  // keeps showing the loudest hit it ever received since it was last
  // pressed. No-op for an out-of-range (x,y) or a device not currently in
  // DRAW mode.
  void updateDrawIntensity(int device_id, int x, int y, int velocity);

  // DRAW mode only: the release half of pressDrawPad() - this is where the
  // hue decision actually happens, based on how long the pad was held and
  // whether it was already lit: pad was off -> lit with the default hue
  // (palette index 1) either way, short or long, since there's nothing yet
  // to just brighten; pad was already lit and released quickly -> cycles
  // to the next palette hue; pad was already lit and held past the
  // long-press threshold -> hue is left exactly as it was, since a long
  // hold means the user was only adjusting brightness (already live via
  // pressDrawPad/updateDrawIntensity), not choosing a new color. No-op for
  // an out-of-range (x,y) or a pad with no press currently in flight
  // (stray/duplicate release).
  void releaseDrawPad(int device_id, int x, int y);

  // The Send A/B/Main fader rows<->dB mapping - row 0 is a hard "off"
  // (matching a real mixing console's fader bottoming out at true silence,
  // not just a very quiet dB value), rows 1-7 span a floor up to 0dB/unity
  // at row 7 in even steps. Same static, stateless pair convention as
  // LaunchpadLayout::panBarPads/panPadToAzimuth: the pad-press handler and refreshLeds'
  // own bargraph readback (which only ever sees the linear gain
  // LeafTrack::getSends() stores) both go through these, so a press
  // and its own LED redraw always agree.
  static float sendRowToDb(int row);
  static int sendLinearToRow(float linear);

  // The Send A/Pan/Send B/Volume/Session/Note/Custom/Record-Arm buttons,
  // plus Stop Clip/Mute/Solo and their Pro MK3 left-column twins (raw CC
  // 69/79/59/89/95/96/97/19/49/39/29/30/20 - 69/79/89 confirmed against a
  // real Launchpad X, 59 inferred from the standard Launchpad
  // right-column "Track" control row order documented across DAW
  // controller scripts for this hardware, 95/96/97 from the top row's own
  // Up/Down/Left/Right/Session/Note/Custom/Capture layout, 19/49/39/29
  // inferred by continuing that same right-column row order one further
  // (Volume/Pan/SendA/SendB/Stop Clip/Mute/Solo/Record Arm) - 91/92/93/94
  // already confirmed as Up/Down/Left/Right) are intercepted here, by raw
  // CC number, *before* any command-name resolution happens at all (see
  // UI::handleLaunchpadButtonEvent) - pressing one only ever flips this
  // one device's own transient grid-display state, never Song/Track data
  // directly, so it isn't a "command" (which implies "reachable
  // identically from a keybinding or M-x") at all, just a direct
  // hardware-state toggle.
  //
  // 89/79/69/59/49/39/29 (and Pro MK3 twins 30/20) share one dispatch:
  // Live's own "mixer submode" (DeviceState::mixer_mode, off
  // by default) decides what all seven mean together. Off (the default -
  // the classic Launchpad right-column convention), each one launches a
  // whole scene instead (triggerSceneRow(), row = (cc_number - 19) / 10,
  // the same right-column row order this comment's own first paragraph
  // establishes) - Record Arm (19) is deliberately excluded from this,
  // its own meaning is untouched either way. On, they're the mixer radio
  // group instead (GridMode's own comment) - Volume/Pan/SendA/SendB enter
  // that fader GridMode (toggleGridMode()); Stop Clip/Mute/Solo
  // open/retarget the track-picker overlay with their own purpose
  // (toggleTrackPicker(), DeviceState::track_picker_active's own
  // comment) - which track the action actually lands on is decided
  // later, by handleTrackPickerPadEvent(), once one is picked. Either
  // way, Mute/Solo no longer act on the currently-followed track
  // directly the way "toggle-mute"/"toggle-solo" (still reachable via
  // keybinding/M-x - PatternEditor's own commands_) do.
  // Returns false for any other CC, so the caller proceeds to the normal
  // command pipeline. 95 ("Session"), 96 ("Note") and 97 ("Custom" - see
  // GridMode::CUSTOM's own comment) are three of a four-member exclusive
  // group with DRAW: each of these three presses *selects* that mode
  // unconditionally, even if it's already the current one - the only way
  // to ever leave a mode is to select a *different* one of the four.
  // DRAW is the one member not reached by a plain press: shift + Custom
  // enters it, or blanks its canvas when it is already showing, and the
  // only way to leave it is selecting one of 95/96/97. 95 also doubles as the mixer-submode toggle - a repeat press
  // while grid_mode is already LIVE flips mixer_mode instead
  // of being a no-op, while still (unconditionally, either way) landing
  // on the plain Live grid. Takes Controller (unlike every other
  // toggle here) for the eight mixer-submode buttons' own scene-launch
  // case (triggerSceneRow() needs the playback event queue, same as an
  // ordinary pad press in Live View) and for toggleTrackPicker()'s RECORD_ARM
  // case.
  //
  // Per-model right column (LaunchpadProtocol::ModelInfo::
  // stop_solo_mute_cycle_button): the Mini MK3 has seven scene-launch
  // buttons (89..29, always launching their scene) and CC19 below them,
  // which cycles the bottom pad row Clips -> Stop -> Solo -> Mute -> Clips
  // through the track-picker overlay. It has no mixer submode.
  bool handleRawButton(int cc_number, int device_id, Controller & controller);

  // CC98 ("Session Record") on its own, separate entry point: it needs
  // both press and release to tell a quick tap from a long hold. A tap is
  // Session Record (ClipPlayer::toggleOverdub()): overdub the playing
  // clip, or stop the takes in flight. A long hold is Capture MIDI
  // (retroactive capture; not built yet - it only says so). With shift
  // (CC91) held, it is the arrangement's own Record Arm instead: the
  // terminal's "toggle-record-arm", which makes a pad press in Live View write
  // the clip into the arrangement. Nothing fires until release settles
  // which one it was. Always returns true (handled)
  // for both press and release. Routed here directly from CC98 by
  // UI::handleLaunchpadButtonEvent.
  bool handleRecordButton(int device_id, Controller & controller, bool is_press);

  // CC91 ("move-row-up") on its own press/release entry point, alongside
  // handleRecordButton() above - see DeviceState::row_up_shift_held's
  // own comment for why a shift-combo needs press and release told apart
  // the same way a tap-vs-hold gesture does. is_press true for a press,
  // false for a release. handleLivePadEvent() itself is what actually
  // reacts to the held state (opening a clip's step grid instead of
  // triggering it) - this method only tracks the modifier's own on/off
  // state and reports whether "move-row-up" should still fire: true on a
  // release where nothing was ever combined with it (a plain tap - never
  // on press itself, since move-row-up never fires until release either
  // way, avoiding ever having to undo it), false otherwise (every press,
  // and a release that did combine with a pad).
  bool handleShiftButton(int device_id, bool is_press, Controller & controller);

  // Shift (CC91 held) turns the right-side buttons into their labelled
  // alternate functions (handleRawButton()): Record Arm (CC19) is Undo and
  // Mute (CC39, Pro MK3 CC30) Redo ("undo"/"undo-redo"), Solo
  // (CC29, Pro MK3 CC20) the metronome click, Volume (CC89) Duplicate, Pan
  // (CC79) Delete, Send A Quantise, Send B Tempo and Stop Clip Swing. Shift +
  // CC97 is Draw. Duplicate lasts as long as Volume stays held: a press on a
  // populated pad in Live View copies that clip into the slot below it,
  // overwriting (handleLivePadEvent()).

  // The Tempo (shift + Send B) and Swing (shift + Stop Clip) views show the
  // value as a number on the grid (LaunchpadLayout::renderNumber()), and CC91
  // / CC92 become its up / down arrows (CC91 is no longer shift there). A
  // press steps once and a hold repeats (tickNumberView(), once per frame).
  // Plain Send B / Stop Clip switch between the views. Pad presses and the
  // other arrow-row buttons do nothing in a view.
  void tickNumberView(Controller & controller);
  void handleArrowRelease(int device_id, int cc_number);
  // Quantise (shift + Send A): held, a press on a populated pad in Live View
  // quantizes that clip's notes to the nearest row (quantizeClip()); a tap
  // with no pad pressed toggles Record Quantise instead
  // ("toggle-record-quantize"), decided on release.
  void endQuantize(int device_id, Controller & controller);

  // True for the mixer radio group's own nine CC numbers (Volume/Pan/
  // Send A/Send B/Stop Clip/Mute/Solo, plus Pro MK3's left-column Mute/
  // Solo twins) - handleRawButton()'s own big dispatch condition reuses
  // this rather than repeating the list, and UI::handleLaunchpadButtonEvent
  // uses it the same way it singles out CC98 - these also need both press
  // and release (momentary hold-to-preview - see armMixerHoldPreview()'s
  // own comment), not just handleRawButton()'s press-only entry point.
  static bool isMixerFunctionButton(int cc_number);
  // The release half of the momentary hold-to-preview gesture above - a
  // no-op unless the press this releases actually armed one (only a
  // press that switched to a genuinely different mixer-family member
  // does, never a repress of the one already active - see DeviceState::
  // mixer_hold_pending's own comment). A quick tap (released before the
  // threshold) leaves the switch that already happened on press standing
  // - sticky, the ordinary case; a real hold reverts the display back to
  // whatever was showing right before this press, Novation's own "press
  // and hold Volume ... release Volume to return to mute view"
  // convention. Routed here directly from these CCs'
  // release, the same way CC98's own release reaches
  // handleRecordButton() - never through handleRawButton(), which is
  // press-only.
  void handleMixerFunctionRelease(int device_id, int cc_number, Controller & controller);

  // Whether pad (any x, `y`) on this device should be captured by the
  // track-picker overlay rather than whatever grid_mode would otherwise
  // handle it - true only for the picker row itself, and only while the
  // overlay is actually open (DeviceState::track_picker_active's own
  // comment); every other row falls through to normal handling (Live
  // view, the overlay's only ever host - see GridMode's own comment)
  // unchanged, so it stays fully interactive underneath. UI::
  // handleLaunchpadPadEvent() checks this ahead of even DRAW mode - though
  // since the overlay is Live-View-only, grid_mode can never actually
  // be DRAW (or anything but LIVE) while it's open in the first place.
  bool isTrackPickerRow(int device_id, int y) const;

  // The track-picker overlay's own pad-press handling (see
  // DeviceState::track_picker_active's own comment) - mirrors DRAW mode's
  // own separate entry point (pressDrawPad()). Only ever called for the
  // picker row itself (isTrackPickerRow() is what the caller uses to
  // decide that); the row-index check here is just a defensive echo of
  // that same condition, not a second dispatch decision. Only a PRESS
  // does anything, matching every other grid-mode's own press-only
  // convention. Stays open after a pick, deliberately - picking is a
  // toggle for every purpose today (mute/solo/stop), so several picks in
  // a row let a performer mute/solo/stop a handful of tracks without
  // reopening the overlay each time; only toggleTrackPicker() (the same
  // opener button pressed again) closes it.
  void handleTrackPickerPadEvent(const LaunchpadPadEvent & ev, Controller & controller);

  // Handles this device's own pure per-device commands - octave,
  // track-follow navigation, and (only while this device is actually
  // showing a Live-View-focused drum clip's own step grid) paging
  // through it - entirely from LaunchpadManager's own state (`controller`
  // is only needed to recognize that last case - Controller::
  // getFocusedClipTrackId() - and to resolve fallback_track_index into a
  // real track id via its own Song). Returns false for any other command
  // name: Song/Track-mutating commands like "toggle-mute" are defined
  // centrally instead (see PatternEditor's commands_) and reached via
  // UI::handleLaunchpadButtonEvent's generic executeCommand() fallback
  // once this declines the name - the same cellui::CommandRegistry lookup a
  // keybinding or M-x invocation goes through.
  bool handleCommand(std::string_view name, int device_id, int fallback_track_index, int num_tracks, Controller & controller);

  // Resolves the note this pad currently maps to for this device: the
  // fixed 4x4 GM kit on a PercussionTrack, the isomorphic keyboard on
  // anything pitched (resolveKeyboardNotes()). Returns -1 for a pad with
  // no sound or a tuning with no interval structure - callers treat that
  // as "ignore this press".
  // With `step_view` (a pitched track with a clip open for editing) the playing rows are the song's scale degrees in
  // order, tonic first, left to right and then bottom to top, as the step rows above them are laid out.
  int resolveNote(const Song & song, int device_id, int track_id, int x, int y, bool step_view = false) const;

  // The note one scale degree above (direction > 0) or below `note` in the
  // song's scale at this device's octave, or `note` itself at either end.
  int neighbourScaleNote(const Song & song, int device_id, int note, int direction) const;

  // The 64 pad notes of the isomorphic keyboard for this device's octave,
  // indexed x + 8*y; all -1 when the tuning has no interval structure.
  std::array<int, 64> resolveKeyboardNotes(const Song & song, int device_id, bool step_view = false) const;

  // The actual pattern-editing entry point for Launchpad pad (note) input -
  // handles both grid-mode-as-fader (Send A/B/Main/Pan, mutating tracks via
  // Controller's existing setters) and normal NOTES-mode chord-safe note
  // entry (auto-creating tracks as needed, writing into the pattern,
  // pushing PLAY_NOTE/STOP_NOTE/NOTE_PRESSURE/MOVE_POSITION playback
  // events). Only needs Controller (Song/PlaybackInfo/event queue) - no UI
  // of any kind - which is what lets Launchpad note entry work whether or
  // not a PatternEditor (or any UI at all) exists. fallback_track_index
  // and edit_step_size are supplied by the caller rather than read from
  // any UI cursor state (see UI::handleLaunchpadPadEvent, which passes
  // PatternEditor's own getCursorTrackIndex()/getEditStepSize() when a UI
  // happens to be present).
  void handlePadEvent(const LaunchpadPadEvent & ev, Controller & controller, int fallback_track_index, int edit_step_size);

  // GridMode::LIVE's own pad-press handling - mirrors DRAW mode's own
  // separate entry point (pressDrawPad()) rather than living inside
  // handlePadEvent() above: UI::handleLaunchpadPadEvent() already checks
  // gridMode() before ever calling handlePadEvent(). x = column, indexing
  // into live_.track_ids exactly like refresh()'s own clip_colors
  // computation (see its comment for the y-flip); y = which of that
  // track's own clips (Song::getClips()) was pressed.
  // Only a PRESS does anything (matching every other grid-mode's own
  // press-only convention). Needs Controller (unlike DRAW/the old plain
  // navigation this replaces) to reach the Song and the playback event
  // queue. Which of two things a press does is exactly Record Arm
  // (Controller::isArrangementRecordArmed()) - the same "just play" vs. "store into
  // the pattern" choice it already makes for ordinary note entry, one
  // level up: off launches/queues the clip for live playback
  // (ClipPlayer::triggerClip()) without touching the song at all; on
  // instead places an instance of it into the pressed column's track and
  // stays in Live View rather than switching focus away -
  // a player assigning several patterns in a row needs to keep pressing
  // pads, not get bounced out after the first one. Deliberately not a
  // separate toggle, so switching between Live View and the ordinary
  // NOTES grid never leaves Record Arm's own state (and its LED) out of
  // sync with what a press here is about to do.
  void handleLivePadEvent(const LaunchpadPadEvent & ev, Controller & controller);

  // GridMode::CUSTOM, the performance grid: x is a column of Live View's
  // tracks (live_.track_ids), y a row of performance::kGridRows. A press
  // holds that effect on that track until the pad is released, pad pressure
  // deepening it on a model that senses pressure. A pad still held when the
  // device leaves CUSTOM, or is unplugged, is released for it (refresh()).
  void handlePerformancePadEvent(const LaunchpadPadEvent & ev, Controller & controller);
  // GridMode::CUSTOM's right column: the button at the end of a row holds
  // that row's effect on the master - the whole mix - until released (a
  // button senses no pressure, so at the plain press amount). With shift held
  // a press keeps its shift function. Returns whether it took the event.
  bool handlePerformanceMasterButton(int device_id, int cc_number, bool is_press, Controller & controller);

  // Starts the transport for a Live View launch that writes into the
  // arrangement (ClipPlayer::setAssignPlaybackStarter()), recorded as
  // auto-started so disarming Record Arm stops it again.
  void startAssignPlayback(Controller & controller);

  // Device-wide aftertouch (the alternative to handlePadEvent's per-pad
  // AFTERTOUCH case - see LaunchpadChannelPressureEvent) - there's no
  // pad, so no single note_column/track to target the way per-pad
  // aftertouch has; instead this applies to every track this device
  // currently has a held note on (its active_notes bookkeeping), the same
  // "one shared pressure value, not per-note" semantics
  // InstrumentTrackState::broadcastChannelPressure() already gives poly
  // pressure once aggregated up to channel level.
  void handleChannelPressureEvent(const LaunchpadChannelPressureEvent & ev, Controller & controller);

  // Called whenever the UI thread learns of a new playhead position (see
  // UI::handlePlaybackEvent, right after Controller::receivePlaybackSnapshot() -
  // that ordering matters, see this method's own definition) - while a
  // realtime auto-play-while-held recording session is active (see
  // auto_started_playback_), sweeps every row the playhead just passed
  // through and clears each currently-recorded track's notes there, so a
  // live take replaces whatever was previously on that stretch instead
  // of merging with it. A no-op outside such a session.
  void onRowAdvanced(Controller & controller);

  // Which real Clip (by id) this session has created so far, keyed by
  // track_id (Controller::ensureNoteRecordingClip()) - Controller::
  // extendRecordingClipsIfNeeded() (UI::handlePlaybackEvent()) reads/mutates this directly to
  // grow each one's own window as the take continues.
  std::unordered_map<int, std::string> & getAutoRecordClipIds() { return auto_record_clip_ids_; }

  // Every track_id currently receiving live input, across every device -
  // same computation onRowAdvanced() uses for sweepAutoRecordRows(), shared
  // here so Controller::extendRecordingClipsIfNeeded() can grow a track's
  // recording clip only while a note is actually being held on it, rather
  // than for as long as the session merely stays armed (Record Arm has no
  // auto-stop-on-release the way PatternEditor's own keyboard session
  // does, so an unheld clip would otherwise keep growing, and clearing
  // everything in its path).
  std::vector<int> getActiveNoteTrackIds() const;

  // Called once per render() frame: recomputes each ready device's LED
  // colors (base consonance-hierarchy/percussion palette plus a
  // brightness overlay for whatever notes are currently sounding on its
  // assigned track, from playback_info) and pushes an LED refresh only
  // when the resulting
  // colors actually changed - the multi-device generalization of the old
  // single-device diff block. track_ids is whatever root-track-id list
  // the caller already computed (avoids this class needing to know how
  // to walk the track tree itself); fallback_track_index is the one
  // shared cursor every connected device follows - see
  // track_move_callback_'s own comment for why there's no more per-device
  // assignment of its own. `controller` is only needed for the
  // free-running drum-machine audition clock below (to reach the
  // playback event queue) - every other per-device computation here
  // still only touches `song`/`playback_info` directly, unchanged from
  // before that clock existed.
  void refresh(const Song & song, const std::vector<int> & track_ids, const PlaybackInfo & playback_info, int fallback_track_index, Controller & controller, const LiveWindow & live);

 private:
  struct DeviceState {
    // Relative to Controller::getGlobalOctave(), not an absolute octave -
    // 0 means "follow the global octave exactly". See
    // LaunchpadManager::octave()/cached_global_octave_.
    int octave_offset = 0;
    Role role = Role::NONE;
    // One pad can hold several entries at once - multi-track record
    // fan-out (handlePadEvent()'s own comment) means a single press can
    // target more than one track's own take simultaneously (the assigned
    // track plus every other compatible currently-recording one), each
    // needing its own note_column/row for correct release timing, voice-
    // stealing avoidance, and aftertouch modulation. The ordinary
    // (non-recording) case is just the one-element vector it always
    // effectively was.
    std::map<std::pair<int, int>, std::vector<ActiveNote>> active_notes;

    // Inputs refreshLeds() needs to compute this device's colors.
    bool connected = false;
    Tuning tuning = Tuning::EDO12;
    int key = -1;
    bool utonal = false; // the song's scale is utonal: which notes of the 53-EDO lattice are its own
    // note_value -> loudness (0..1) for the assigned track's currently
    // sounding notes, used to brighten pads above LAUNCHPAD_IDLE_BRIGHTNESS.
    std::unordered_map<int, float> active_note_loudness;

    // What CC98's own LED shows - "is anything recording right now": a
    // clip take in flight, or any of the three mutually-exclusive
    // things "toggle-record-arm" can arm: arrangement recording
    // (isArrangementRecordArmed()), or a SampleTrack's own threshold-armed/
    // already-recording state (Controller::isThresholdArmed()/
    // isRecording(), neither of which arrangement recording ever reflects - a
    // SampleTrack's own arm cycle doesn't touch that flag at all). A
    // separate field rather than folding this into the arrangement recording flag
    // itself, which must stay scoped to arrangement recording only -
    // widening it to include SampleTrack recording would wrongly gate note
    // writes on other tracks while a SampleTrack is recording.
    bool record_arm_led_on = false;

    // Matches the terminal UI's own default focus (UI::initialize()'s
    // active_element_) - a freshly connected Launchpad starts in the same
    // bird's-eye Live View a fresh session opens to, not straight into
    // note entry.
    GridMode grid_mode = GridMode::LIVE;

    // Live View's own scene-launch vs. mixer submode (see
    // handleRawButton()'s own comment) - false (the default) means
    // Volume/Pan/SendA/SendB/Stop Clip/Mute/Solo (89/79/69/59/49/39/29,
    // and Pro MK3 20/30) each launch a whole scene (triggerSceneRow())
    // instead of their fader/picker meaning, the classic Launchpad
    // right-column convention; true means those seven act as one shared,
    // mutually-exclusive radio group instead (inMixerFamily()).
    // Toggled by pressing CC95 ("Session") again while already showing
    // GridMode::LIVE - pressing it from anywhere else just returns to
    // the plain grid, leaving whichever submode was already selected
    // untouched. Record Arm (CC19) is deliberately unaffected either way.
    bool mixer_mode = false;

    // Step view: not a GridMode value of its own - within grid_mode==NOTES
    // it replaces the top half of the playing surface (show_step_grid).
    // Recomputed fresh every refresh() call, never read back by
    // handlePadEvent(), which always re-resolves the track itself - this
    // cache exists purely for refreshLeds()'s drawing.
    bool assigned_track_is_percussion = false;
    // Whether refreshLeds() should draw the split step view this frame:
    // the bottom four rows stay the playing surface, the top four are 32
    // steps of selected_step_note. True for a PercussionTrack or a pitched
    // InstrumentTrack with a clip open for editing
    // (Controller::getFocusedClipTrackId()); false whenever any track is
    // being recorded via a clip take (a live take needs the plain
    // playing surface), and whenever no clip is open - the step view only
    // ever edits a clip, never the track's own background Pattern, which
    // has no pagination and spans the whole song.
    bool show_step_grid = false;
    // The sound the step rows currently show and edit: the last pad pressed
    // on the playing surface while a clip is open (-1 = none yet, which
    // means the first pad - the kick, or the tonic). Cleared whenever a
    // clip is opened (openStepView()).
    int selected_step_note = -1;
    // Which of the 32 steps from drum_edit_step_offset hold the selected
    // sound, bit n = step n.
    uint32_t step_view_bits = 0;
    // How many of those 32 steps lie inside the clip (the rest draw dark).
    int step_view_length = 0;
    // Keyboard note per pad (x + 8*y), -1 where there is none; the
    // percussion kit has no use for it.
    std::array<int, 64> keyboard_notes {};
    // The highest step offset this device could still scroll to and have
    // its 32-step window stay within the focused clip's own length
    // (`max(0, clip_length - 32)`),
    // refreshed alongside show_step_grid above (0, its own default,
    // whenever show_step_grid is false - irrelevant then). refreshLeds()
    // checks whether this is > 0 to decide whether pad-prev-track/pad-next-track's
    // own paging gesture (handleCommand()'s own comment) has anything
    // left to do - at 0, the window already shows the whole clip, so paging
    // would be a no-op; those two LEDs go dark in
    // exactly that case, matching every other "nothing a performer could
    // see would happen" button here.
    int drum_edit_max_step_offset = 0;
    // Step within the shown 32-step window (0-31) of the song position
    // while playing, or of the preview clock's own step while stopped (see
    // LaunchpadManager::preview_clock_) - or -1 when there's
    // no playhead to show at all (stopped, but the preview clock isn't
    // currently running because Record Arm is on -
    // see refresh()'s own gating check).
    int drum_playhead_step = -1;

    // True while this device is showing the track-picker overlay - a
    // Live-View-only accessory (like Send A/B/Pan/Volume - see
    // GridMode's own comment): only ever opened while grid_mode ==
    // LIVE (toggleTrackPicker()), and closed again - track_picker_active
    // set back to false directly - by every grid_mode reassignment site
    // that moves off LIVE, so it can never be left open over anything
    // else. Unlike Send/Pan/etc. it isn't a GridMode of its own - it just
    // lights the bottom grid row with one pad per selectable track
    // (refreshLeds()) on top of Live View's own rendering, which is
    // left completely untouched otherwise: no dimming, and every row but
    // the picker row still reaches Live View's own pad handling
    // exactly as if the overlay weren't open at all (UI::
    // handleLaunchpadPadEvent()'s own isTrackPickerRow() check only ever
    // intercepts the picker row itself). Opened by whichever button owns
    // track_picker_purpose below (see handleRawButton()'s own comment);
    // picking a track pad in the picker row (handleTrackPickerPadEvent())
    // performs track_picker_purpose's action but deliberately leaves the
    // overlay open - every purpose today is a toggle (mute/solo/stop), so
    // several picks in a row can act on several tracks without reopening
    // it each time - only pressing that same opener button again closes
    // it (toggleTrackPicker()).
    bool track_picker_active = false;

    // What picking a track actually does, while track_picker_active -
    // kept as its own field rather than folded into track_picker_active
    // itself so every button that opens the overlay (CC49/39/29, and
    // their Pro MK3 left-column twins 30/20, plus CC19 - see
    // handleRawButton()'s own comment) can reuse the exact same
    // open/dismiss/dim-background mechanics with its own action, and so
    // pressing a different opener button while the overlay's already open
    // just retargets it (toggleTrackPicker()) instead of requiring a
    // cancel press first. RECORD_ARM is CC19's own purpose - the eighth
    // member of the same mixer-submode radio group the other three come
    // from (GridMode's own comment): Live View has no single "current
    // track" the way ordinary note entry does (every column is shown at
    // once), so Record Arm needs the exact same "pick any column" overlay
    // the other three already use.
    enum class TrackPickerPurpose { STOP_CLIP, MUTE, SOLO, RECORD_ARM };
    TrackPickerPurpose track_picker_purpose = TrackPickerPurpose::STOP_CLIP;

    // Momentary hold-to-preview across the mixer radio group's seven
    // members (armMixerHoldPreview()/handleMixerFunctionRelease()) -
    // whether the press currently switching the display was itself a
    // switch to a genuinely different member (as opposed to a repress of
    // the one already active, which closes it outright and needs no
    // preview tracking), and if so, what was showing right before it, to
    // restore on release if the press turns out to have been a real hold
    // rather than a quick tap. `mixer_hold_previous_track_picker_purpose`
    // is only meaningful together with
    // `mixer_hold_previous_track_picker_active`, same as
    // `track_picker_purpose` itself is only meaningful together with
    // `track_picker_active`.
    bool mixer_hold_pending = false;
    std::chrono::steady_clock::time_point mixer_hold_press_time;
    GridMode mixer_hold_previous_grid_mode = GridMode::LIVE;
    bool mixer_hold_previous_track_picker_active = false;
    TrackPickerPurpose mixer_hold_previous_track_picker_purpose = TrackPickerPurpose::STOP_CLIP;

    // Same "computed once in refresh(), copied into every device
    // identically" shape as clip_colors below - one flag per selectable
    // track (column index matches live_.track_ids, the same list
    // Live View's own columns already address), read by refreshLeds()
    // to pick each picker-row pad's bright/dim purpose color while
    // track_picker_active (see LAUNCHPAD_TRACK_PICKER_ROW's own comment
    // in LaunchpadManager.cpp for what each one means): a track currently
    // has a clip playing (STOP_CLIP), is soloed (SOLO), is muted (MUTE),
    // or is armed (RECORD_ARM) - only whichever one matches
    // track_picker_purpose is ever actually read, but all four are kept
    // refreshed regardless so a purpose switch (toggleTrackPicker()
    // retargeting an already-open overlay) never shows a stale value on
    // its very first frame.
    std::array<bool, 8> track_picker_playing {};
    std::array<bool, 8> track_picker_soloed {};
    std::array<bool, 8> track_picker_muted {};
    std::array<bool, 8> track_picker_armed {};

    // The first column (step) of a Live-View-focused drum clip's own
    // pattern this device currently shows/edits on its step grid - a raw
    // step offset, not a page index, so it can land anywhere, not just on
    // an 8-step boundary (a clip's own length can span more rows than the
    // grid's fixed 8 columns, so this device shows one 8-wide window of
    // it at a time). Adjusted via the pad-prev-track/pad-next-track buttons
    // (repurposed while this device is actually showing a focused drum
    // clip's own step grid - see LaunchpadManager::handleCommand()'s own
    // comment), kStepGridScrollStep at a time so consecutive windows
    // overlap rather than jumping a whole 8-step page at once, reset to a
    // 0 (openStepView()) each time a fresh clip is opened for editing
    // (Controller::drum_edit_requested's own "opened" callback,
    // UI::start()) - out of range for whatever the clip's own current
    // length actually is gets clamped wherever this is read, not here,
    // since the clip can change length after this is set.
    int drum_edit_step_offset = 0;

    // First 8 root tracks' current SendMain/SendA/SendB/azimuth - refreshed
    // every frame (refresh()), same as muted/solo above, so the fader/pan
    // display always reflects the live value even before any pad press
    // (e.g. right after opening a mode). Only meaningful/painted when
    // grid_mode selects the matching one.
    std::array<float, 8> track_send_main {}, track_send_a {}, track_send_b {}, track_azimuth {};
    // Each column's own current micro-value step (0-2, see
    // fader_state_send_main_/etc.'s own comment) - refreshLeds() uses this
    // to brighten/dim just the fader's own top pad, the same "mirror
    // everything a device needs into DeviceState" rule track_send_main/
    // etc. above already follow.
    std::array<int, 8> track_send_main_micro {}, track_send_a_micro {}, track_send_b_micro {};
    // Which row refreshLeds() should actually treat as "the fader's own
    // current top pad" - the row this fader was last explicitly pressed
    // to (FaderState::last_pressed_row) when it's ever been touched, -1
    // otherwise (no press to prefer - refreshLeds() falls back to
    // deriving a row from the live value itself, sendLinearToRow(),
    // the same way it always did). Needed because that
    // value->row derivation rounds to the *nearest* row - correct for a
    // value that arrived some other way (loaded from a song, automation,
    // a different device), but wrong once a micro-value cycle
    // (FaderState::micro_step) pushes the live value more than halfway
    // toward the *next* row: rounding would flip the displayed "current"
    // row to that neighbor, bleeding the micro-value's own brightness
    // scale onto the row above instead of the one actually pressed. Only
    // trusted when the live value is still within this row's own span
    // (refreshLeds()'s own guard) - a value that's since moved somewhere
    // else entirely (a stale last_pressed_row from a much earlier press)
    // falls back to the plain derived row instead of showing a wrong one.
    std::array<int, 8> track_send_main_row {}, track_send_a_row {}, track_send_b_row {};
    // How many of the 8 columns actually have a track behind them (0-8) -
    // a column past this has no real value to show (its array slot is
    // just a stale/default 0.0f, not "this track's level is 0"), so
    // refreshLeds must go fully dark there rather than painting whatever a
    // default value happens to map to (row 0 for Send A/B, dead-center for
    // Pan - both misleadingly "lit").
    int grid_track_count = 0;

    // Each of the first 8 root tracks' own identity-hue color (same
    // computation/lightness as GridMode::LIVE's own clip_colors
    // below, just one entry per track rather than per clip pad) - Pan's
    // own row indicator uses this instead of a single fixed hue, the same
    // "which track is this" cue Live View's columns already give.
    std::array<Color, 8> track_colors {};

    // GridMode::LIVE: each of the 64 pads' own identity-hue static color
    // (x + y*8, y flipped from the overview's own top-down column order -
    // see refresh()'s own comment), off where a track has no clip in that
    // row - refreshLeds() just reads this directly, same "computed once in
    // refresh(), copied into every device identically" shape as
    // track_send_main/etc. above. Plain black (Color's own default)
    // wherever LIVE isn't active at all, so this never needs a separate
    // "is this valid" flag. The triggered/queued transport-state overlay is
    // clip_highlight below, not folded into this color - real hardware
    // shows that as a fixed-hue flash/pulse animation, not a lighter/darker
    // shade of the clip's own identity color.
    std::array<Color, 64> clip_colors;
    // GridMode::LIVE: parallel to clip_colors above (same x+y*8
    // indexing) - whether each pad is idle, queued to launch/stop at the
    // next shared bar boundary, or actually playing right now (the plain
    // three), or - within an armed track's own column instead, see
    // ClipHighlight's own comment - empty-and-armed, queued to
    // record, actually recording, or about to stop recording (the other
    // four). NONE wherever LIVE isn't active, same as clip_colors'
    // own default.
    std::array<ClipHighlight, 64> clip_highlight {};

    // CUSTOM: which pads hold a performance effect (x + y*8), the track
    // each one holds it on (fixed at the press, so a release reaches the
    // same track) and the pressure last sent.
    std::array<bool, 64> performance_held{};
    std::array<int, 64> performance_track{};
    std::array<int, 64> performance_pressure{};
    // CUSTOM: which right-column buttons hold their row's effect on the
    // master, by row.
    std::array<bool, 8> performance_master_held{};

    // DRAW mode: each of the 64 pads' own index into the color palette
    // (see releaseDrawPad/refreshLeds), independent of Song/Track state
    // entirely and of each other - x + y*8.
    std::array<int, 64> draw_color_index {};
    // DRAW mode: each pad's own current brightness intensity (0-127),
    // driven by the largest press velocity/aftertouch pressure seen since
    // that pad was last pressed - see pressDrawPad()/updateDrawIntensity()/
    // colorForDrawPad(). Rebased (not maxed) on a fresh press, since a
    // press starts a fresh intensity history, not a continuation of the
    // previous press's.
    std::array<int, 64> draw_intensity {};
    // DRAW mode: whether each pad currently has an unreleased press "in
    // flight" - see pressDrawPad()/releaseDrawPad(). Some Launchpad units
    // resend Note On instead of real Polyphonic Key Pressure while a pad is
    // held; without this, each resend would look like a brand new press and
    // restart the held-duration measurement releaseDrawPad() relies on to
    // tell a short click from a long press.
    std::array<bool, 64> draw_pad_held {};
    // DRAW mode: when each currently-held pad's press started (only
    // meaningful while draw_pad_held is true for that pad) - releaseDrawPad()
    // measures against this to decide short click (cycle the hue) vs. long
    // press (leave the hue alone, brightness-only).
    std::array<std::chrono::steady_clock::time_point, 64> draw_pad_press_time {};
    // CC98 (Session Record) press/release tracking - see
    // handleRecordButton() for why a tap and a long hold need to be told
    // apart: nothing fires on press, only release decides between them.
    bool record_button_pressed = false;
    // Whether shift (CC91) was held when it was pressed.
    bool record_button_shifted = false;
    std::chrono::steady_clock::time_point record_button_press_time;
    // CC91 ("move-row-up", printed with an up-arrow icon) doubles as a
    // held modifier for opening a Live-View clip's own step grid
    // directly (LaunchpadManager::handleShiftButton()) - a shift-clip
    // combo, not a separate gesture of its own, so it needs press/release
    // tracking the same reasoning CC98's own tap-vs-hold split already
    // has: its own ordinary "move the pattern-editor cursor up a row"
    // meaning has to keep firing on a plain tap (deferred to release, not
    // fired on press, so a press that turns out to combine with a pad
    // never has to be undone), but never fires at all once it's actually
    // been combined with a pad press during this same hold.
    bool row_up_shift_held = false;
    bool row_up_shift_combined = false;
    // The pad-press half of the same combo - also resolved on release,
    // not press (handleLivePadEvent()'s own comment), so the actual
    // open/close only ever commits once the pad is let go, never on the
    // press that starts it. row_up_shift_pending_pad marks a press
    // currently in flight; x/y are that press's own coordinates, checked
    // against the matching release rather than trusted blindly (a stray
    // release for some *other* pad must never fire this). Deliberately
    // independent of row_up_shift_held's own state by the time the
    // release actually arrives - CC91 may already have been released
    // first, and the combo should still complete either way, using
    // whichever pad this was, not whatever's currently held.
    bool row_up_shift_pending_pad = false;
    int row_up_shift_pending_x = -1, row_up_shift_pending_y = -1;
    // Duplicate (shift + Volume): held while Volume is.
    bool duplicate_held = false;
    // Quantise (shift + Send A, endQuantize()): held while Send A is, and
    // whether a pad was pressed during the hold.
    bool quantize_held = false;
    bool quantize_used = false;
    // Tempo/Swing views (shift + Send B / Stop Clip): the mode to go back
    // to when the view is left by repeating its gesture.
    GridMode number_view_return_mode = GridMode::LIVE;
    // The arrow (CC91 up / CC92 down) held in a number view, 0 for none,
    // and its auto-repeat: after kArrowRepeatDelay held it steps again
    // every kArrowRepeatInterval (tickNumberView()). `arrow_repeating` stops
    // CC91's release from adding one more step.
    int arrow_held_cc = 0;
    bool arrow_repeating = false;
    std::chrono::steady_clock::time_point arrow_press_time, arrow_last_step;
    // Delete (shift + Pan): held while Pan is - a pad press in Live View
    // deletes what its slot holds (ClipPlayer::deleteClip()).
    bool delete_held = false;

    // LED diff cache: refreshLeds() only calls sendLeds() when the newly
    // computed colors differ from what was last actually sent, so
    // brightness fades (which change every refresh() call while a note is
    // decaying) don't retrigger a send once the colors settle back to idle.
    std::vector<LaunchpadProtocol::PadColor> last_sent_colors;
  };

  // The clip last selected with shift + pad (track id, clip index), -1 for
  // none; shift + Note opens it for step editing.
  int selected_track_id_ = -1, selected_clip_index_ = -1;

  DeviceState & deviceState(int device_id);
  // Releases every performance effect this device holds.
  void releasePerformancePads(DeviceState & state, Controller & controller);
  const DeviceState * findDeviceState(int device_id) const;
  void refreshLeds(int device_id, DeviceState & state);

  // A press on the step rows of the split view (x + 8*(y-4) is the step
  // within this device's window): toggles `note` at that step - written
  // unconditionally, since "the arm flag gates performance capture, not
  // editing" - and auditions it when it was just set, at a fixed velocity.
  // A pitched note also gets a note-off one row later so it lasts a step.
  void handleStepGridPadEvent(const LaunchpadPadEvent & ev, Controller & controller, int note, int track_id, bool pitched);

  // The sound the step rows edit for this device: its selected pad, or the
  // first pad until one has been pressed. -1 if the track has no pad there.
  int stepEditNote(const Song & song, int device_id, int track_id) const;

  // True iff some currently-held note (on any device, not just the one
  // about to claim a column) already occupies (track_id, note_column) -
  // needed alongside the pattern's own defined-note check in
  // handlePadEvent()'s PRESS free-slot search: with Capture off, a held
  // note is never written to the pattern at all, so the pattern-only
  // check can't see it and would hand out the same "free" column to
  // every simultaneously-held note, each PLAY_NOTE then stealing the
  // previous one's voice via Player.cpp's stopVoices(column) - killing
  // polyphony entirely. Scans every device, not just the caller's own,
  // since two different Launchpads could be assigned to the same track.
  bool isColumnLiveHeld(int track_id, int note_column) const;

  LaunchpadIO * launchpad_io_ = nullptr;
  std::map<int, DeviceState> devices_;

  // Whether this code (not the user manually pressing Space) was the one
  // that pushed PLAY for the realtime-advance-while-held feature - only
  // set when a capture-armed device's held-note count goes 0->1 while
  // the transport wasn't already running; only consulted (and cleared)
  // when it goes back to 0, so a manually-started session is never
  // stopped just because a Launchpad note happened to be released. One
  // instance-wide flag, not per-device - there is only one shared
  // playhead/transport (see the plan's "separate playheads" caveat).
  bool auto_started_playback_ = false;

  // Which (row, track_id) pairs have already been cleared this recording
  // session (see Controller::ensureRowCleared, which owns the actual
  // clear-once-per-session logic - this is just the per-session
  // bookkeeping it's called with) - reset whenever a fresh session
  // starts (auto_started_playback_ false -> true). last_cleared_row_
  // tracks how far onRowAdvanced()'s sweep has already reached, so it
  // only clears newly-passed rows - reset the same way, and resynced
  // (rather than trying to backfill a range) if the row goes backwards,
  // since a range spanning a jump has no single well-defined meaning.
  std::set<std::pair<int, int>> auto_record_cleared_rows_;
  int last_cleared_row_ = -1;

  // Which real Clip this session has recorded into, per track (see
  // getAutoRecordClipIds()'s own comment) - reset the same moments
  // auto_record_cleared_rows_ above is, so a finished session never
  // leaves a stale entry for a later, unrelated one to stumble over.
  std::unordered_map<int, std::string> auto_record_clip_ids_;

  // The step grid's free-running preview clock, playing the clip open
  // for editing while the transport is stopped - wall-clock-timed from
  // refresh(), independent of the transport and of ClipPlayer's own
  // clock. StepClock (LaunchpadTiming.h) is the pure step-advance logic;
  // preview_clock_last_refresh_ turns "now" into a dt to feed it.
  StepClock preview_clock_;
  std::chrono::steady_clock::time_point preview_clock_last_refresh_;

  // Fires `track_id`'s own getHitNotesForRow(step) as a PLAY_NOTE
  // audition event - the free-running clock's own per-step action,
  // factored out of refresh() since it's called from two places there
  // (the moment the clock (re)starts, and once per row boundary crossed
  // while it's already running). A single track, not every
  // PercussionTrack in the song - refresh() only ever calls this for
  // whichever track's clip is currently focused
  // (Controller::getFocusedClipTrackId()), deliberately independent of
  // any Launchpad device/GridMode (hearing the clip you're editing
  // doesn't need hardware connected at all) and deliberately exclusive
  // (a single focused clip, not Live-View-style multi-track
  // simultaneous launching - Controller::setFocusedClip() silences the
  // *previous* focus's track on any change, so only ever one track
  // previews at a time). A further no-op unless the focus actually
  // resolves to a real clip on this specific track
  // (Controller::getFocusedClip(), checked via resolveReadTarget()'s own
  // is_focused_override) - idle auditioning never plays the background/
  // whatever instance happens to be active there otherwise.
  void triggerAuditionStep(const Song & song, int track_id, Controller & controller, int step);

  // Volume/Pan/Send A/Send B's own fader-press state - shared across every
  // connected device the same way track_send_main/etc. mirror one live
  // model value everywhere, not per-device: a press glides the pressed
  // track's own value toward that row's canonical one (rate scaled by
  // press velocity - a harder hit arrives sooner) rather than snapping
  // instantly, and repressing the row the fader is already resting on
  // instead cycles 2 finer "micro" values around that row's own canonical
  // one. The glide itself is entirely server-side now for all four
  // parameters (LeafTrackState::glideSendMain()/A()/B()/glideAzimuth()) -
  // `ramping`/`start_time`/`duration_seconds` below are passive
  // bookkeeping only, never ticked from here (see resolveSendFaderTarget()/
  // resolveAzimuthFaderTarget()'s own comment for what they're still used
  // for). A track absent from a given map has never had that fader
  // touched - there's nothing to offset, so it just shows the model's own
  // value directly, same as before this existed.
  struct FaderState {
    bool ramping = false;
    std::chrono::steady_clock::time_point start_time;
    float duration_seconds = 0.0f;
    // Whether this fader has ever actually been pressed via a Launchpad
    // before, and if so, which row that (most recent) press landed on -
    // *not* derived by re-resolving the live value back to a row, since
    // the live value can coincidentally already sit at/near a given row
    // for reasons that have nothing to do with ever having pressed it
    // there (loaded from a song file, set from the terminal UI, or simply
    // rounding into the same row a different value already occupied) -
    // resolveSendFaderTarget()/resolveAzimuthFaderTarget() need to tell
    // "you just pressed the row you're already sitting on again" (a
    // micro-value tap) apart from "you pressed a row that happens to
    // already match the value" (a plain, if silent, press - still not a
    // repeat), and only genuine repetition of the *press itself* means
    // the former.
    bool touched = false;
    int last_pressed_row = -1;
    // 0 (this row's own plain canonical value, no micro-offset at all -
    // what a first, non-repeated press onto this row leaves it at) or 1-2
    // (one of the 2 real micro-values between this row and the next,
    // dimmest at 1 up to full brightness again at 2). Repressing the row
    // already at 0 enters micro-adjustment at 1; repressing again at 2
    // wraps back to 1, never back to 0 - only pressing a genuinely
    // *different* row does that (see resolveSendFaderTarget()'s own
    // comment).
    int micro_step = 0;
    // recordFaderAutomationIfArmed()'s own "which column am I writing
    // this fader's automation into" state - which Pattern, row and
    // command column its most recent write landed on, so a second press landing on the
    // *same* still-current row (the transport hasn't advanced since the
    // last one) updates that one column in place rather than each
    // claiming a fresh column via pushCommand() and leaving a trail of
    // near-duplicate commands behind. A genuinely new row claims a fresh
    // column instead (Arrangement::pushCommand()) - never column 0
    // unconditionally, since that could already hold an unrelated
    // hand-typed command this shouldn't silently overwrite.
    // Not session-scoped: revisiting the exact same row number much
    // later (e.g. after a jump back) could in principle reuse a stale
    // column from an earlier, disconnected recording pass rather than
    // claiming a fresh one - a known, narrow edge case, not solved here.
    doc::NodeId automation_pattern = doc::kNoNode; // the pattern the last automation landed in
    int automation_row = -1;
    int automation_column = -1;
  };
  std::unordered_map<int, FaderState> fader_state_send_main_, fader_state_send_a_, fader_state_send_b_, fader_state_azimuth_;
  // Send Main/A/B's own press resolver, called once per press from
  // handlePadEvent()'s own SEND_A/SEND_B/SEND_MAIN branches - decides
  // which of the two press behaviors this is (a fresh glide, or a
  // same-row micro-value cycle - see FaderState's own `touched`/
  // `last_pressed_row` comment) and resolves the target either way,
  // without itself touching the model or the live engine (the glide
  // itself is server-side - Controller::glideTrackSendA()/B()/Main(),
  // fired once as a (target, duration) pair). `fader`'s own
  // ramping/start_time/duration_seconds fields are written here purely as
  // passive bookkeeping (never ticked/advanced by anything any more) so a
  // second press landing on the same row *while the server-side glide it
  // kicked off is probably still in flight* is still resolved as
  // "retarget the glide", not misread as a micro-value tap the way it
  // would be once that glide has genuinely had time to finish. Sets
  // `is_micro_tap` (instant, no glide at all - see FaderState's own
  // micro_step comment) or `out_duration_seconds` (a fresh row's own
  // velocity/distance-scaled duration) depending on which this press
  // turned out to be; always returns the resolved target itself either
  // way, for the caller to record via recordFaderAutomationIfArmed()
  // below.
  static float resolveSendFaderTarget(FaderState & fader, float current_value, int pressed_row, int velocity,
    bool & is_micro_tap, float & out_duration_seconds);

  // Pan's own equivalent of resolveSendFaderTarget() above, minus the
  // micro-value cycle: a pad always means one exact azimuth
  // (panPadToAzimuth()), so a press is always a glide. Same "already
  // gliding" bookkeeping; the duration scales with the shorter way around
  // the circle from `current_value` to `target_degrees` - see
  // LeafTrackState::glideAzimuth()'s own comment for why the engine picks
  // that direction itself, this only picks a *duration*.
  static float resolveAzimuthFaderTarget(FaderState & fader, float current_value, float target_degrees, int velocity,
    float & out_duration_seconds);

  // Glides a track's azimuth to `target_degrees` (and records it while
  // Record Arm is on) - what a resolved Pan press or chord does.
  void applyPanTarget(Controller & controller, int track_id, float target_degrees, int velocity);

  // Two pads of one Pan row held together are a gesture: the outermost two
  // (columns 0 and 7) put the track behind the listener, the two inner
  // ones (3 and 4) back to dead front. Those four pads are the only ones
  // whose single press waits kPanChordWindow for a partner before
  // applying, so a chord never first glides toward the lone pad's own
  // azimuth. Keyed by (device id, track id).
  struct PanChord {
    unsigned held_columns = 0;
    int pending_column = -1;
    int pending_velocity = 0;
    std::chrono::steady_clock::time_point pending_time;
  };
  std::map<std::pair<int, int>, PanChord> pan_chords_;
  // The shared cursor's track index, as of the last refresh().
  int cursor_track_index_ = -1;
  void handlePanPress(Controller & controller, int device_id, int track_id, int column, int velocity);
  void handlePanRelease(Controller & controller, int device_id, int track_id, int column);
  // Applies a held-back single press whose window has run out.
  void flushPendingPanPresses(Controller & controller);

  // Live-recording's own write path: while a clip take records on
  // `track_id` (Controller::isClipRecording()), writes `command` into
  // that take's clip at its current row - the same row a note
  // pressed now would land on - since a track Live View has taken
  // over ignores its arrangement automation. Otherwise, while Record Arm
  // is on and the transport is genuinely playing (the same condition
  // arrangement note entry gates on), writes it into the current playback
  // row of the track's own background Pattern. Either way a fresh column
  // (Arrangement::pushCommand(), never unconditionally column 0, which could
  // already hold an unrelated hand-typed command) the first time this
  // fader (`fader`, for its own automation_row/automation_column - see
  // FaderState's own comment) records into a given row, reused in place
  // if a later press lands on that same still-current row rather than
  // spawning a new column each time. Auto-creates the Pattern to
  // write into if this track has never had any content at all
  // (Arrangement::patterns_by_track_id_'s own map access already does this -
  // no separate "ensure a place to write exists" step needed the way a
  // Clip would). A no-op otherwise - a fader move made while just
  // auditioning (not recording) still moves the live value, same as
  // always, just doesn't get captured anywhere. Called exactly once per
  // press (handlePadEvent()'s own SEND_A/SEND_B/SEND_MAIN/PAN branches,
  // using resolveSendFaderTarget()'s/resolveAzimuthFaderTarget()'s own
  // returned target and duration, encoded together into a single
  // YMxy/YAxy/YBxy/YZxy `command` via Command::volumeGlide()/
  // sendAGlide()/sendBGlide()/azimuthGlide()) - never called again as
  // that press's own glide actually plays out (LeafTrackState::
  // glideSendA()/glideAzimuth()/etc.): the glide itself is real-time/
  // audio-feel interpolation only, not a second thing to trace into the
  // data here. Playback reproduces it directly from the recorded command
  // instead (SongState.h's own command-handling loop, starting the
  // identical LeafTrackState glide at that row) - simpler and more
  // faithful than reconstructing a glide's timing from the distance
  // between two plain `Set` commands would be.
  void recordFaderAutomationIfArmed(Controller & controller, FaderState & fader, int track_id, Command command);

  // Opens the track-picker overlay for `purpose`, shared by every button
  // that can open it (CC49/39/29, and their Pro MK3 left-column twins
  // 30/20, plus CC19 for RECORD_ARM - see handleRawButton()'s own
  // comment). A no-op unless inMixerFamily() already holds. A
  // repeat press of the button
  // already driving the overlay's current purpose closes it instead
  // (matching toggleGridMode()'s own convention); pressing a *different*
  // opener button while it's already open just retargets it to the new
  // purpose, no cancel press needed first - including one of the four
  // fader buttons, which leaves the overlay and enters that GridMode
  // directly.
  void toggleTrackPicker(int device_id, DeviceState::TrackPickerPurpose purpose);

  // Called from both toggleGridMode() and toggleTrackPicker(), before
  // either actually mutates `state`, so it always sees whatever was
  // genuinely showing right before this press - the momentary-hold-to-
  // preview gesture's own "what to revert to" (DeviceState::
  // mixer_hold_pending's own comment). `already_active` is each caller's
  // own pre-computed "is this a repress of the member already showing"
  // check - that case closes the overlay/fader outright and never arms
  // preview tracking, since there is nothing to preview-and-revert about
  // turning the whole radio group off.
  void armMixerHoldPreview(DeviceState & state, bool already_active);

  // True iff this device is already showing something from Live's own
  // mixer-submode radio group - GridMode::LIVE itself, one of the four
  // fader modes, or the track-picker overlay - what toggleGridMode()/
  // toggleTrackPicker() both gate entry on, so pressing a different one
  // of the eight mixer-submode buttons (handleRawButton()'s own comment)
  // can switch straight to it without a separate cancel step first, even
  // crossing between the fader-as-GridMode and picker-as-overlay
  // mechanisms.
  bool inMixerFamily(const DeviceState & state) const;

  // Tempo/Swing views - see handleArrowRelease()'s comment.
  static bool inNumberView(const DeviceState & state);
  void stepNumberView(const DeviceState & state, int delta, Controller & controller);
  void toggleNumberView(DeviceState & state, GridMode view);

  // Live View's own scene-launch action (DeviceState::
  // mixer_mode's own comment, off by default) - launches `row`'s
  // own clip (the same row -> clip_index mapping Live View's own
  // columns use, 7 - row) across every currently selectable track at
  // once, the classic Launchpad right-column convention. Goes through
  // ClipPlayer::launchScene(), so it takes the exact same
  // audition/assign split (Record Arm) a single pad press in Live
  // view already does.
  void triggerSceneRow(Controller & controller, int row);

  // True when this device's right column is the Mini MK3 layout (seven scene
  // buttons plus the Stop/Solo/Mute cycle button).
  bool hasStopSoloMuteCycle(int device_id) const;

  // Advances the Mini MK3's Stop/Solo/Mute cycle: Clips -> Stop -> Solo ->
  // Mute -> Clips.
  void cycleStopSoloMute(int device_id);

  // Record Arm (CC19) is one shared, song-wide flag - Controller::
  // isArrangementRecordArmed() for every track type but SampleTrack (its own
  // isThresholdArmed()/isRecording() cover that one), flipped by the
  // single, track-type-dispatching "toggle-record-arm" command
  // (Controller.cpp) rather than by anything in this file directly, so it
  // stays reachable without a Launchpad connected at all. The pad handlers
  // read it from the Controller, and every connected Launchpad's Record Arm
  // LED shows the same lit/unlit state.
  //
  // This file's own arm/disarm *side effects* (clearing Live-View
  // audition state on arm; stopping an auto-started transport + unmuting
  // on disarm) can no longer run inline in a button handler, since the
  // flag itself can now flip from anywhere - M-x, a keybinding, a
  // Launchpad press alike. refresh() instead reacts to this flag's own
  // rising/falling edge each call, comparing it against
  // was_arrangement_record_armed_ (this frame's own remembered previous value) -
  // the same shape Player.cpp's own was_threshold_armed_ already
  // established for the SampleTrack side of Record Arm.
  bool was_arrangement_record_armed_ = false;

  // Controller::getGlobalOctave(), mirrored here once per refresh() call
  // (a once-per-frame mirror)
  // rather than threading Controller into octave()/resolveNote()/
  // refreshLeds(), none of which otherwise need it. See octave()'s own
  // comment.
  int cached_global_octave_ = 4;
  // Mirrored once per frame from Controller::isMetronomeOn(), for the LED.
  bool cached_metronome_on_ = false;
  // Mirrored once per frame from the Song, for the Tempo/Swing views.
  int cached_tempo_ = 0, cached_swing_ = 50;
  // Mirrored once per frame from Song::getRecordQuantize(), for the LED.
  bool cached_record_quantize_ = false;
  // Mirrored once per frame from Song::canUndo()/canRedo(), for the LEDs.
  bool cached_can_undo_ = false, cached_can_redo_ = false;

  // refresh()'s own LiveWindow parameter, mirrored here (same
  // once-per-frame pattern) so handleLivePadEvent() -
  // called asynchronously between refresh() calls, on a real pad press -
  // can resolve which track a press landed on without
  // needing its own copy threaded through.
  // The device the performer last touched, and the one showing the step
  // view (-1 for none) - see openStepView().
  int last_active_device_ = -1;
  int step_view_device_ = -1;
  LiveWindow live_;
  // "move-row-up"/"move-row-down" (CC91/92) while a device is in
  // GridMode::LIVE move the overview's own bar cursor (via
  // ArrangementGrid::moveCursorBar()) rather than scrolling a pad-grid row
  // window - Live View's rows are a track's own clips, so there's no
  // local row scroll for those buttons to drive; the bar cursor is where
  // an "assign" press made while stopped lands (ClipPlayer::
  // setAssignRow()), so moving it is the meaningful thing left for
  // up/down to do here. +1/-1 is the caller's own delta convention (see
  // handleCommand()).
  std::function<void(int delta)> live_move_bar_callback_;

  // "pad-next-track"/"pad-prev-track" outside GridMode::LIVE move the one
  // shared cursor (via this callback, wired to PatternEditor::
  // setCursorTrack()) rather than giving the pressing device its own
  // independent track assignment - deliberate, not an oversight: an
  // earlier per-device design let one Launchpad detach from the shared
  // cursor and track its own, but that meant a device used to switch
  // tracks stayed pinned to its own choice forever after, never
  // reflecting later navigation from the UI or another Launchpad again -
  // reported as that device silently "going stale"/"disconnecting" from
  // the rest. Every device (and PatternEditor itself) now always follows
  // the identical fallback_track_index every refresh()/handlePadEvent()
  // call already threads through, with no separate per-device state left
  // to diverge.
  std::function<void(int new_track_index)> track_move_callback_;

  // See setEditorNoteInput(). The pads (device, x, y) whose press the editor took, so their release and
  // aftertouch go there too, whatever has changed since.
  EditorNoteInput editor_note_input_;
  std::function<void(int pad_id, int velocity)> editor_pad_pressure_;
  // Sends pressure to what the chord player sounds under a pad's key.
  void chordPadPressure(Controller & controller, int key, int velocity);
  // By pad (device, x, y), from its last press.
  std::map<std::tuple<int, int, int>, PressureFloor> pressure_floors_;
  // An aftertouch event's pressure above that pad's floor.
  int padPressure(const LaunchpadPadEvent & ev);
  std::set<std::tuple<int, int, int>> editor_pads_;
  std::set<std::tuple<int, int, int>> chord_pads_; // pads the chord player holds, until their release
};

#endif
