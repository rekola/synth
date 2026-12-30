#ifndef _PATTERNEDITOR_H_
#define _PATTERNEDITOR_H_
#include "../model/Hammer.h"

#include "../model/ChordStack.h"
#include "UIElement.h"
#include "GridPosition.h"
#include "../model/Song.h"
#include "../state/PlaybackInfo.h"
#include <chrono>
#include <map>
#include <optional>
#include "../model/PatternBlockOps.h"
#include "ClipboardEntry.h"
#include "../playback/MidiNoteInput.h"
#include "SelectionBounds.h"
#include "PatternSource.h"
#include "ChordGrouper.h"
#include "ScenePatternSource.h"
#include <cellui/ChoiceList.h>
#include <cellui/InlineEditor.h>
#include "LevelMeter.h"
#include "TrackMeterIntervals.h"
#include "../model/Chords.h"
#include "../playback/KeyboardNotes.h"
#include "../model/Version.h"

#include <cellui/Fade.h>
#include <cellui/WheelAcceleration.h>
#include <cellui/Charts.h>

#include <chrono>
#include <functional>
#include <memory>
#include <vector>
#include <unordered_map>
#include <set>
#include <string>
#include <utility>

class Synth;
#include <cellui/Input.h>
#include <cellui/InputDispatcher.h>
#include <cellui/InputEvents.h>
#include <cellui/Signal.h>
#include "StyleProvider.h"
class Song;
class VisibleTrackInfo;
class Controller;

class PatternEditor : public UIElement {
 public:
  PatternEditor(cellui::Plane & parent);

  // `focused` (whether this widget is UI::active_element_ - it has no way
  // to know that itself) picks the region's highlight: bright while
  // focused, faint (styles.highlight_unfocused_bg_color) otherwise. The
  // playhead-row tint is transport state, not input focus - the same
  // either way.
  bool render(const StyleProvider & styles, bool refresh, bool focused);
  void handleMidiEvent(const MidiEvent & ev);
  // Musical timers and held-note state, independent of presentation.
  void tickControl();
  bool timedControlActive() const {
    return audition_.active || !arpeggio_.values.empty() || hammerBackWaiting();
  }

  // Mirrors StatusLine::isReaderActive(): while this widget's inline editor
  // is open, UI::keyDown() must not let a global keybinding (Space/
  // toggle-playing, C-x C-c/quit, ...) steal a keystroke meant for it.
  bool isReaderActive() const { return inline_editor_.isOpen() || chord_palette_.open; }
  // The chord palette is cancelled by keyboard-quit's key, which is Escape on the desktop keymap only.
  // On the terminal keymap Escape is toggle-edit-arm, so it is wanted at once, unless a panel or
  // the inline editor is open and takes it as its own.
  bool wantsBareEscape() const override {
    bool desktop = keymapProfile() == cellui::KeymapProfile::DESKTOP;
    if (chord_palette_.open) return desktop;
    return !desktop;
  }
  // A key folded into the Escape that toggled edit arm: it was the prefix of a Meta key, so
  // the toggle is taken back.
  void bareEscapeBecameMeta() override;
  void bareEscapeStood() override;
  // Whether notes are written (toggle-edit-arm): from the computer keyboard, a MIDI keyboard and the pads. Off at the
  // start, as in a tracker where entry is a mode: notes then only play. The cursor and the playhead are red while it is on.
  bool isEditArmed() const;
  bool writesNotes() const;
  // A note from a pad controller, entered like a typed note key: at the cursor, then the cursor steps by the
  // edit step. `pad_id` tells the pad's release apart. Returns whether it was taken (not while edit is
  // disarmed or something has the keys; a release only for a press that was taken).
  // The 7-bit pressure on a pad whose press padNoteInput() took: heard in the notes it sounds, and stored after
  // the ones it wrote while the transport runs.
  void padPressure(int pad_id, int velocity);
  bool padNoteInput(int note_value, int velocity, bool press, int pad_id, std::optional<std::size_t> ratio = std::nullopt, bool root = false, chords::Register at = chords::Register::TENOR);
  // The focus level is still easing: the loop keeps drawing frames.
  bool isAnimating() const {
    return fades_.active(uiNow()) || focus_fade_drawn_ || rowsShifted() || flash_decaying_ || chord_entry_.pending || hammerBackWaiting() || palette_drawn_ != chord_palette_.open || (chord_palette_.open && chord_palette_.window.animating()) || audition_.active || !arpeggio_.values.empty();
  }

  // The cursor covers this many note columns of its row, from its own
  // rightward (fewer where the track ends); notes played are completed to a
  // chord that wide.
  // The first column of a cursor wider than one is the bass column; from six columns the two of the Tenor follow it, and
  // the others hold what the chord key writes (chords::cursorColumns()).
  static constexpr int kMaxCursorWidth = chords::kMaxCursorWidth;
  int getCursorWidth() const { return cursorWidth(); }
  // The chord width is the controller's, not the editor's: any source of notes plays chords of it.
  int cursorWidth() const;
  // The width chords are made at on a track (ChordPlayer::widthOf()).
  int widthOn(int track_id) const;
  // The columns the cursor covers: all of a chord stack on its group track.
  int cursorColumnCount() const;
  // The group track the cursor is on, or -1; its stack is then what note keys enter into.
  int cursorGroup() const { return group_id_; }

  // Aborts the locator/track-name editor without committing anything -
  // used by StatusLine so opening M-x takes focus away from it rather than
  // opening on top of it. A no-op if nothing is open.
  void cancelReaderEdit();

  // Plain, source-agnostic cursor/step accessors - PatternEditor has no
  // idea these happen to be used to feed a Launchpad device's own track
  // selection and step-entry advance (see UI::handleLaunchpadButtonEvent
  // and UI::handleLaunchpadPadEvent); it just exposes its own current
  // cursor/step state the same way it always has, and lets the track be
  // moved.
  int getCursorTrackIndex() const { return current_cursor.track; }
  // Commits to current_cursor immediately, not just new_cursor - the
  // normal new_cursor -> current_cursor handoff only happens inside
  // render(), which never runs while a different top-level view
  // (ClipGrid) occupies PatternEditor's own screen slot instead (see
  // UI::renderComponents()'s own exactly-one-of-the-two branch). Without
  // this, getCursorTrackIndex() - what every Launchpad device's own
  // fallback_track_index actually reads - would keep reporting the old
  // track for as long as PatternEditor stays offscreen, silently
  // stranding a caller like ClipGrid's own focus-jump callback (same
  // immediate-commit precedent startLocatorEdit() already sets for
  // .scope, elsewhere in this class).
  // Defined in the .cpp, not inline - needs Song's own full definition
  // (getRootTrackIds()) for the Song::setCurrentTrackId() sync described
  // above, and this header only forward-declares Song.
  void setCursorTrack(int track_index);
  // The stack of the selected group track: its tracks (empty where none is selected), and whether one is among them.
  std::vector<int> selectedStack() const;
  bool holdsInGroup(int track_id) const;
  // Puts the cursor on a group with a chord stack; false for one without.
  bool showGroup(int group_id);
  // Says why a command that needs a track of its own does nothing on a selected group.
  bool refusedOnGroup(const char * why);
  // The edit step is the cursor's height in rows: one value, 1 to a bar.
  int getEditStepSize() const { return edit_step_size; }
  // The bar at the cursor, in rows.
  int maxEditStep() const;

  // Arrangement mode (the default) edits the arrangement and placed clips, with
  // the transport as the cursor row; Live mode edits clips directly,
  // one scene at a time (ScenePatternSource).
  void setLiveMode(bool live);
  // The tracks the editor has columns for: every track in Arrangement view,
  // only the playable ones in Live View, where an effect's or the master's
  // commands belong to no clip.
  std::vector<int> trackIds(const Song & song) const;
  bool isLiveMode() const { return source_ == scene_source_.get(); }
  // Live mode: puts `track_id`'s position on `row` of scene `scene` (not while
  // that track plays). A no-op in Arrangement mode.
  void focusLiveRow(int track_id, int scene, int row);
  // The scene (clip) `track_id`'s own live-mode position is in.
  int getLiveScene(int track_id) const { return scene_source_->trackBlock(track_id).value_or(0); }
  // `track_id`'s own live-mode position: its playhead while it plays.
  RowAddress getLivePosition(int track_id) const { return scene_source_->trackAddress(track_id, scene_source_->trackCursor(track_id)); }
  // Where note entry last wrote a note in Live View: the track, or each of a group's chord stack, and the row of its clip.
  struct Entered {
    std::vector<std::pair<int, RowAddress>> at;
    std::optional<std::size_t> degree; // whose key wrote it, as LiveNotes::chordDegree()
    unsigned long long notes = 0; // written so far
    unsigned long long steps = 0; // cursor moves that entry made, which are not the user's
  };
  const Entered & lastEntered() const { return entered_; }
  std::optional<int> selectedLiveScene(int track_id) const {
    return scene_source_->hasClipSelected(track_id) ? scene_source_->trackBlock(track_id) : std::nullopt;
  }
  void clipLengthChanged(int track_id, int scene, int length) {
    scene_source_->clampClipPosition(track_id, scene, length);
    force_full_redraw_ = true;
  }
  // Where each track's launched clip is playing, for Live mode's
  // per-track playhead rows.
  void setLivePlayheads(std::unordered_map<int, ScenePatternSource::Playhead> playheads);


  // Called whenever the UI thread learns of a new playhead position (see
  // UI::handlePlaybackEvent, right after Controller::receivePlaybackSnapshot() -
  // mirrors LaunchpadManager::onRowAdvanced() exactly, see its own
  // comment for the full reasoning) - while a realtime auto-play-while-
  // held recording session is active (see auto_started_playback_),
  // sweeps every row the playhead just passed through and clears each
  // currently-recorded track's notes there, so a live take replaces
  // whatever was previously on that stretch instead of merging with it.
  // A no-op outside such a session.
  void onRowAdvanced(Controller & controller);

  // Which real Clip (by id) this session has created so far, keyed by
  // track_id (Controller::ensureNoteRecordingClip()) - Controller::
  // extendRecordingClipsIfNeeded() (UI::handlePlaybackEvent()) reads/mutates this directly to
  // grow each one's own window as the take continues.
  std::unordered_map<int, std::string> & getAutoRecordClipIds() { return auto_record_clip_ids_; }

  // Every track_id currently receiving live keyboard input - same
  // computation onRowAdvanced() uses for sweepAutoRecordRows(), shared
  // here so Controller::extendRecordingClipsIfNeeded() can grow a track's
  // recording clip only while a note is actually being held on it, not
  // merely while the session is still nominally open.
  std::vector<int> getActiveNoteTrackIds() const;

  // Called via Controller::buffers_changed's UI.cpp fan-out
  // whenever the active buffer changes (switch, kill landing on a
  // different buffer, or a fresh buffer created) - saves the outgoing
  // buffer's own cursor/scroll/selection/live-note/locator-editing
  // state into buffer_states_ (private, below) and restores the incoming
  // buffer's own saved copy (or a fresh default, for a never-before-
  // visited buffer). Unlike Controller's own internal
  // save/loadActiveBufferState() pair (Controller.h), which run in two
  // separate steps immediately before and after the switch itself, this
  // is an external listener that only learns about a switch after it
  // already happened, so it tracks the outgoing buffer's own identity
  // itself rather than being handed it. Also fires on a plain rename
  // (renameActiveBuffer()), which changes getCurrentSongName() without
  // the active Song actually changing - told apart from a real switch by
  // Song identity, not by name (see last_active_song_, below).
  void handleBufferChanged();

protected:
  // See SelectionBounds.h. The rows never span more than the content the
  // selection's anchor row shows on each selected track
  // (PatternSource::sourceRows()) - a clip's notes, or the background's.
  SelectionBounds getEffectiveSelectionBounds(const Song & song, const std::vector<int> & track_ids) const;
  // Where the selection starts: the mark, or the cursor with no mark - what
  // picks which content a block operation acts on (PatternSource::
  // editGrid()'s own anchor).
  RowAddress selectionAnchor() const;

  // The single place selection_active_ is ever written.
  void setSelectionActive(bool active);
  void setMarkAtPoint();

  // scroll_row is a separate parameter (not always current_scroll_.row)
  // because render() below needs to call this with the *new* scroll
  // position it just computed for this same frame, before that becomes
  // current_scroll_ - see render()'s own comment on why.
  std::unordered_map<int, VisibleTrackInfo> getTrackInformation(const Song & song, int scroll_row) const;
  VisibleTrackInfo getTrackInfoFor(const Song & song, int track_id) const;
  // One Tuning per track in [track_lo, track_hi] (track_lo == track_hi for
  // a single-track capture) - kill-region/kill-ring-save/kill-row's own
  // ClipboardEntry::track_tunings capture, see that struct's own comment.
  std::vector<Tuning> tuningsForTrackRange(const Song & song, const std::vector<int> & track_ids, int track_lo, int track_hi) const;
  void renderHeading(const StyleProvider & styles, const std::vector<int> & track_ids, const std::unordered_map<int, VisibleTrackInfo> & track_info, bool focused);
  // Live View's per-column planes (column_planes_), one per track, over the
  // rows' plane and under the headings, each shifted by its own fraction.
  // Called while the drawing helpers are on the rows' plane.
  void syncColumnPlanes(const std::vector<int> & track_ids);
  void renderHeadingOnPlane(const StyleProvider & styles, const std::vector<int> & track_ids, const std::unordered_map<int, VisibleTrackInfo> & track_info, bool focused);
  // The headings (names, meters) are the widget's own plane, over a plane of
  // its own for the rows, so the rows can move without the headings. While
  // render() draws, the drawing helpers are on the rows' plane (see
  // renderHeading(), which goes back to the widget's own).
  std::unique_ptr<cellui::Plane> rows_plane_;
  // The headings, over the rows and the columns: a child made last, since a child is drawn over its parent.
  std::unique_ptr<cellui::Plane> heading_plane_;
  bool drawing_rows_ = false;
  int rows_plane_rows_ = -1, rows_plane_cols_ = -1;
  // Where the display scrolls smoothly, the rows show a view that follows the
  // logical top of the view (current_scroll_) with an animation: row_offset_
  // is how many rows the shown top is from the logical one (0 at rest), the
  // rows are drawn from draw_row0_ and the plane shifts by the fraction.
  double row_offset_ = 0.0;
  int draw_row0_ = 0;
  RowAddress anim_top_{ 0, 0 };
  bool anim_top_valid_ = false;
  std::chrono::steady_clock::time_point row_anim_tick_;
  bool row_anim_drawn_ = false;
  // Live View: every track's column scrolls by itself (its playhead or the
  // view moves it), so each has its own offset and a plane of its own.
  struct ColumnScroll {
    double offset = 0.0;
    long line = 0;
    bool valid = false;
    int delta = 0;
    // Where a playing column's line is between two rows, 0 to 1.
    double band_phase = 0.0;
  };
  std::unordered_map<int, ColumnScroll> column_scroll_;
  std::vector<std::unique_ptr<cellui::Plane>> column_planes_;
  bool columns_shifted_ = false;
  // Whether the columns draw on their planes (Live View, smooth scrolling); else all on the rows' plane.
  bool columns_planes_in_use_ = false;
  // Where each track's column starts on the screen (-1 if not shown), and where the last ends.
  std::vector<int> column_starts_;
  int column_end_ = 0;
  // The cursor and the playheads are translucent bands over planes that hold
  // still while the rows scroll (smooth displays only); the selection stays in
  // the rows.
  void updateCursorBands(const StyleProvider & styles, const std::vector<int> & track_ids, int heading_height, int rows, RowAddress top, bool focused);
  // The first and last of the tracks a group's cursor is drawn over, as indexes; -1 with no group selected.
  std::pair<int, int> cursorTrackSpan(const std::vector<int> & track_ids) const;
  bool smoothCursor() const { return smooth_cursor_; }
  bool smooth_cursor_ = false;
  // Where a playing view's line is between two rows, 0 to 1 (Arrangement view).
  double row_band_phase_ = 0.0;
  // The cursor has two levels: the note with its velocity and delay (or the
  // effect command) bordered on cursor_border_plane_ (tinted where bands cannot be
  // a border), and the field under it: cursor_plane_ inverts what is under it, the
  // plane above gives the result the highlight's hue.
  std::unique_ptr<cellui::Plane> cursor_border_plane_, cursor_plane_, cursor_hue_plane_;
  // The cursor's note column (with its velocity and delay) on the screen, -1 if not drawn.
  int cursor_x0_ = -1, cursor_x1_ = -1;
  // The field the cursor is on (note, velocity, delay, local fx or command).
  int cursor_sub_x0_ = -1, cursor_sub_x1_ = -1;
  // What the bands showed last, to tell when they moved.
  std::vector<double> bands_shown_;
  bool bands_changed_ = false;
  bool rowsShifted() const { return row_offset_ != 0.0 || columns_shifted_; }
  int columnDelta(int track_id) const {
    auto it = column_scroll_.find(track_id);
    return it == column_scroll_.end() ? 0 : it->second.delta;
  }
  static constexpr int kMaxSmoothScrollRows = 12;
  void renderRow(const StyleProvider & styles, int heading_height, const std::vector<int> & track_ids, const std::unordered_map<int, VisibleTrackInfo> & track_info, int row, bool highlight, const SelectionBounds & sel_bounds, bool focused);

  // Opens the locator editor for the cursor's current row - called
  // once keyDown() sees Enter pressed while the cursor is parked on
  // the locator slot (Right arrow past the last track's last column).
  // Positions the reader at locator_screen_row_/locator_screen_col_,
  // cached by renderRow() itself (whenever it draws the cursor's own row)
  // rather than recomputed here, so the two can never disagree about
  // where the locator actually sits on screen. A no-op if the editor
  // is already open.
  void startLocatorEdit();

  // Opens the in-place track-name editor for whatever track the cursor's
  // column currently belongs to. A no-op for a track with no name field
  // to edit at all - an Effect's own title bar carries no name (see
  // renderHeading()'s is_color_eligible) - or while the editor is already
  // open. Positions the reader at track_name_screen_col_/
  // track_name_screen_width_, cached by renderHeading() itself, same
  // reasoning as startLocatorEdit()'s own comment.
  void startTrackNameEdit();
  void stepInstrument(int delta);

  // `copy-to-clip` - saves the current selection as a new, unnamed clip.
  // Always whole-track scope (SelectionScope::TRACK), on the cursor's own
  // current track, for whatever row range is marked (or just the
  // cursor's own row if nothing is). No placement - the direct keyboard
  // equivalent of hand-editing a new <clip> into the XML. Naming happens
  // later, from the (not yet built) clip viewer, not here. A no-op if the
  // cursor's track index is somehow out of range (shouldn't happen with
  // any real track list, just defensive).
  void copyToClip();

  // Whether the cursor is parked on the current row's locator "slot"
  // (GridPosition::scope == SelectionScope::LOCATOR - reached by Right
  // arrow past the last track's last column) lives on current_cursor/
  // new_cursor themselves, not a separate flag here - see GridPosition.h's
  // own comment on why that's the field to check instead of a one-off
  // bool, and getEffectiveSelectionBounds()/isHighlighted() for the two
  // places it actually matters. Reaching the slot must not start editing
  // on its own; only Enter (see keyDown()) does that
  // (startLocatorEdit()).
  GridPosition current_cursor, new_cursor;

  struct PendingNibbles {
    bool valid = false;
    int track_id = -1, note_column = 0, value = 0;
    ColumnType type = ColumnType::VELOCITY;
    RowAddress at;
    GridPosition next; // where Enter moves to
    bool matches(int track, int column, ColumnType t, RowAddress a) const;
  };
  PendingNibbles pending_;
  // Asked for by an undo; applied in render(), where the track's columns are known.
  std::optional<Song::EditPlace> focus_cell_;
  const cellui::Charts * charts_ = nullptr;
  bool direct_meters_ = false;
  const TrackMeterIntervals * meter_intervals_ = nullptr;
public:
 // Jump a page when the cursor leaves the rows (a slow link repaints once a page, not once a row).
 void setPageScroll(bool page) { page_scroll_ = page; }
 // Writes a half-typed velocity or delay to the song.
 void commitPendingValue();
 // The backend's scopes, which draw the sparklines; unset, no chart is drawn.
 void setCharts(const cellui::Charts * scopes) { charts_ = scopes; }
  void setMeterBudget(bool direct, const TrackMeterIntervals * intervals = nullptr) {
    if (direct_meters_ != direct)
      for (auto & [id, meter] : meter_smoothing_) meter.ballistics = {};
    direct_meters_ = direct;
    meter_intervals_ = intervals;
  }
 void focusCell(const Song::EditPlace & place) { focus_cell_ = place; }
private:
 bool keyDown(const cellui::KeyDown & e);
 bool keyUp(const cellui::KeyUp & e);
 bool mouseDown(const cellui::MouseDown & e);
 // A right press: the menu of what can be done with the selection, or with the track when it is on its heading.
 bool openContextMenu(const cellui::MouseDown & e);
 bool mouseMove(const cellui::MouseMove & e);
 bool mouseUp(const cellui::MouseUp & e);
 bool wheel(const cellui::Wheel & e);
 std::vector<cellui::Connection> connections_;
 bool updateMeters(const PlaybackInfo & info, const std::vector<int> & track_ids);

 int current_score_playing_row = 0;
 int current_score_pattern = 0;
 int current_score_total_columns = 0;
 // .row/.track is where the grid is scrolled to; .col is only meaningful
 // when .track's own width alone exceeds the screen (see GridPosition.h,
 // PatternScroll.h) - scrolling whole tracks can't keep the cursor's own
 // always-on highlight (its note/velocity/delay group, not just its own
 // column - see VisibleTrackInfo::getNoteColumnRange) in view by itself
 // then, so .col picks which of .track's own columns is the first one
 // actually drawn. Meaningless for any other track, which always renders
 // from its own column 0.
 GridPosition current_scroll_;
 int current_tempo = 0;
 // Last frame's PlaybackInfo::getVoiceCount() - lets the sparkline catch
 // the one extra redraw needed right as the last voice finishes (see
 // render()'s own use of it), not just while it's still sounding.
 int current_voice_count_ = 0;
 // A track's sparkline smoothing, by track id, and whether any meter drawn
 // last was still showing a level (the heading keeps redrawing until they
 // have all fallen back to silent).
 struct MeterSmoothing {
   level_meter::Ballistics ballistics;
   std::chrono::steady_clock::time_point last_update;
   float fraction = 0.0f;      // what the heading draws
   level_meter::StepHold held; // the same in what the sparkline can draw, with a dead band (updateMeters())
   int steps = 0;
   level_meter::ClipHold clip_hold; // the clip lamp stays lit for a while after a clip
   bool clip_lit = false;
  };
  std::unordered_map<int, MeterSmoothing> meter_smoothing_;

  int edit_step_size = 1;
  bool row_edited = false;
  int current_song_version = 0;
  std::vector<int> current_taken_over_;

  // What render() last drew the cursor/selection highlight with - not
  // buffer-local state (unlike everything in EditingState below), just a
  // dirty-check cache, so it lives here rather than there: a focus change
  // needs to force a redraw the same way a cursor move already does, or
  // the highlight would stay stuck on/off-screen until some unrelated
  // change happened to repaint this row.
  bool current_focused_ = true;

  MidiNoteInput midi_input_;

  // Keys typed together on a terminal that reports no key release.
  ChordGrouper chord_;

  // Which pattern column/row/track a currently-held computer-keyboard note
  // key landed on (keyed by InputEvent::getId(), the physical key - a key
  // can't be pressed twice without an intervening release, so this is a
  // safe key, the same reasoning midi_input_ above already relies
  // on for MIDI note numbers). Populated on a fresh note-on press, erased
  // and used to target the right STOP_NOTE on that same key's eventual
  // Kitty-protocol release - see keyDown()'s raw note-entry code.
  // `note_column` is where the key's voice sounds. A key of a chord entry
  // (`chord`) is written by the entry, not necessarily in that column.
  struct ActiveKeyboardNote {
    int note_column, row, track_id;
    int cleared_to = -1;
    int value = -1;
    bool chord = false;
    int order = 0;
    bool root = false;                // a root key's note: a chord key played with it joins it
    std::vector<int> mid_columns;     // a bass key's Tenor: the columns it writes and sounds in
    std::vector<int> mid_values;      // the note sounding in each of them, -1 for none
    std::vector<std::optional<std::size_t>> mid_ratios; // tuning of the sounding Tenor slots
    NoteOwner owner = 0;              // of the note columns it wrote; 0 once another entry has taken its place
    bool pad = false;                 // a Launchpad pad: no key hammers from it
    int off_column = -1;              // a bass key: the bass column its release ends (-2: it wrote none), else the sounding column
    std::optional<std::size_t> ratio; // the root's gamut note
    bool shifted = false;             // pressed with Shift (a bass key's Tenor, a chord key's Soprano)
    bool body_key = false;            // a chord key of an entry
    bool silent_bass = false;         // a bass key with Shift: it writes and sounds its Tenor, not the Bass
    bool hammer = false;              // pressed while a key of its kind was held: it writes no notes of its own, its notes are the line's
  };
  std::unordered_map<int, ActiveKeyboardNote> active_keyboard_notes_;
  static constexpr int kPadKeyBase = 0x7000000; // pad keys, above every key id a display reports

  // A note of a held key: the columns (of its track, or of the group's stack) it sounds and is written in, -1 for neither.
  struct HeldCell {
    int track_id, live, written, value;
  };
  std::vector<HeldCell> heldCells(int key);
  // The (track, column) cells pressure was stored for, by key, until its release.
  std::map<int, std::set<std::pair<int, int>>> pressed_cells_;
  void endPressure(int key);
  // Empties the rows the transport has passed in a held note's column.
  void clearPassedRows(ActiveKeyboardNote & held, int up_to);

  // True iff some other currently-held key already occupies (track_id,
  // note_column) - mirrors LaunchpadManager::isColumnLiveHeld (see its
  // own comment). Without this, every non-Shift keystroke lands on the
  // exact same fixed cursor column (new_cursor.col never moves between
  // keystrokes), so a genuine chord - multiple keys held down together,
  // the same physical gesture Launchpad's simultaneous pad presses
  // already support - would have each key's PLAY_NOTE steal the
  // previous one's voice via Player.cpp's stopVoices(column), instead of
  // sounding together.
  bool isKeyColumnLiveHeld(int track_id, int note_column) const {
    for (auto & [ id, note ] : active_keyboard_notes_) {
      if (note.track_id == track_id && note.note_column == note_column && !note.silent_bass) return true;
    }
    return false;
  }

  // Whether this code (not the user manually pressing Space) was the one
  // that started the transport for the realtime-advance-while-held
  // feature - mirrors LaunchpadManager::auto_started_playback_ exactly
  // (see its own comment for the reasoning); only consulted/cleared when
  // active_keyboard_notes_ goes back to empty, so a manually-started
  // session is never stopped just because a held note key was released.
  bool auto_started_playback_ = false;

  void clearAtCursor(bool whole, bool backward);
  void shiftAtCursor(bool insert, bool column);
  void anchorWideCursor(const VisibleTrackInfo & info);
  // The note a cursor's chords start at: column 0 where it is wide, else the one under the sub-cursor.
  int anchorNote(const VisibleTrackInfo & info, int column) const;
  int wideCursorEnd(const VisibleTrackInfo & info) const;
  // The track the cursor is in: its empty note columns at the right end go
  // when the cursor leaves it.
  int columns_track_id_ = -1;
  // A group track has no column: the cursor's track is then its first child's, and this names the group.
  int group_id_ = -1;
  int seen_current_ = -1; // the current track as last drawn
  int shown_group_ = -1;
  // The stack groups whose first track is `index`, outermost first: the cursor stops on each just before it.
  std::vector<int> groupsBefore(const Song & song, const std::vector<int> & track_ids, int index) const;
  void selectGroup(int group_id);
  // In Live View the master has no column either: `group_id_` names it, with the cursor's track the last one.
  bool onMaster() const;
  bool refusedOnMaster();
  void toggleOnCommandTracks(const std::function<bool(const Track &)> & is_on, const std::function<void(int)> & toggle);
  void copyStackToClipboard(const PatternGrid & grid, const ChordStack & stack, const std::vector<int> & track_ids, int row_lo, int row_hi);
  // The track the cursor is on: the selected group, else the column's.
  int cursorTrackId(const std::vector<int> & track_ids, int index) const;
  // A note cell by a track's column; on a group track the column is one of its stack's, in a child.
  struct NoteCell {
    EditTarget target;
    int column;
  };
  NoteCell noteCell(int track_id, RowAddress row, int column);
  Note noteAt(int track_id, RowAddress row, int column);
  void setNoteAt(int track_id, RowAddress row, int column, const Note & note);
  void noteEntered(int track_id, RowAddress row);
  // The notes just written are the chord of this key.
  void chordEntered(int track_id, int note, std::optional<std::size_t> ratio);
  // Moves the cursor on from what was entered.
  void stepFromEntry(int rows);
  Entered entered_;
  // Gives a track the note columns up to `columns`, or each child of a stack those of its columns that have notes.
  void ensureColumns(int track_id, int columns);
  void syncNoteColumns(const Song & song);

  // One entry with a cursor wider than a column: a body key, completed at once to a chord of
  // the song's scale (over the root held, if any) and written after the roots played before it.
  struct ChordEntry {
    bool open = false;
    bool hold = false;    // the display reports key releases
    bool pending = false; // the completion is still to come
    bool applied = false; // a completion is written
    NoteOwner owner = 0;  // of the columns it wrote
    int track_id = -1;
    RowAddress row;
    int column = 0;           // the first column the chord key writes (after the bass key's)
    int bass_column = 0;      // the cursor's first note column: the bass's
    int width = 1;            // the columns the chord key writes: the cursor's, less the bass key's
    bool has_chord = false;
    int delay = 0;
    int written = 0; // note columns written, from `column`
    std::vector<int> replaced; // the columns on its row of the notes it ended
    int next_order = 0;
    bool shifted = false;          // the key was pressed with Shift: a bass key adds its Tenor, a chord key the Soprano
    int bass = -1;                 // a root key held under the chord: the chord is voiced over it
    std::vector<int> given;        // the notes played, in the order played
    std::map<int, std::size_t> ratios; // the gamut note a played key gave, by note value
    std::map<int, int> voice_of;       // the column a played key's note sounds on, by note value
    int first_abs = 0;                 // the note column of the first column of the register the key wrote
    std::vector<std::optional<int>> slot_values; // the note written in each column of it, empty where the scale lacks it
    std::vector<int> voices;       // columns sounding with no release to end them
    std::vector<int> added_voices; // columns where added notes sound with the held keys
    std::chrono::steady_clock::time_point deadline;
    std::chrono::steady_clock::time_point start; // the first key
  };
  ChordEntry chord_entry_;

  // Hammering. A key pressed while one of its kind is held (a bass key under a bass key, a chord key under a chord key) does not
  // strike its notes: the ones sounding glide to its chord, written on a new row with the glide command; releasing the newest
  // moves them back to the one before. A line of keys is made at the first hammer-on, from the key that was held.
  struct HammerSlot {
    std::optional<int> value; // the note sounding in it
    int written = -1;         // the note column it is written in
    int live = -1;            // the column it sounds in
    std::optional<std::size_t> ratio; // of the value
    std::optional<hammer::PitchMotion> motion = std::nullopt;
  };
  struct HammerKey {
    int key;
    int note;
    std::optional<std::size_t> ratio;
  };
  struct HammerLine {
    int track_id = -1;
    bool shifted = false;
    NoteOwner owner = 0;         // its first key's
    std::optional<int> root;     // the note the notes are moved from, once one has been hammered
    RowAddress first_row;        // where the first key wrote
    int rows = 1;                // rows written, the first included
    int last_position = -1;      // the transport's row at the last write
    int moved = 0;               // steps the cursor has gone down for the rows written
    std::optional<bool> motion_transport; // reset estimates when changing the time basis
    std::optional<HammerKey> back; // the key the notes go back to once the release is known not to be a release of all
    std::chrono::steady_clock::time_point back_due;
    bool back_transport = false;
    std::vector<HammerKey> keys; // in the order pressed
    std::vector<HammerSlot> slots;
    bool active() const { return !keys.empty(); }
  };
  HammerLine hammer_bass_, hammer_chord_;
  // What a new entry ended: the column written, and by whom from which row.
  struct Ended {
    int column, row;
    NoteOwner owner;
  };
  bool hammerOn(int key, int track_id, int note, std::optional<std::size_t> ratio, bool bass, bool shifted, bool transport_owns_row);
  bool startHammerLine(HammerLine & line, bool bass, int track_id, bool shifted);
  // `raised`: a Tenor raiseHeldKeys() had put over the line's Bass, which ends on the row written.
  void hammerTo(HammerLine & line, bool bass, const HammerKey & target, bool transport_owns_row, const std::vector<Ended> & raised = {});
  // Makes the hammer-off that waited for the other keys' release.
  // The width a chord key writes at: its Tenor without Shift, with Shift the Alto, each as far as the cursor reaches.
  int chordKeyWidth(int track_id, bool shifted) const;
  void writeReleaseOff(int row, int track_id, int column, int delay, NoteOwner owner);
  // Controller::claimNoteColumn() for a column of the track, or of the group's stack.
  void claimColumn(int track_id, int column, NoteOwner owner);
  // The notes the held keys struck, by (track, note column): where they were written, and when.
  struct Strike {
    RowAddress row;
    std::chrono::steady_clock::time_point time;
  };
  std::map<std::pair<int, int>, Strike> strikes_;
  bool transportRuns() const; // and gives the rows of what is entered
  void noteStruck(int track_id, RowAddress row, int column);
  // Whether the note there is one of them, and not what the row held before, also a lap ago.
  bool struckHere(int track_id, RowAddress row, int column) const;
  // Takes a glide duration left on a row off the tracks of these columns whose notes are all new strikes.
  void dropStaleGlides(int track_id, RowAddress row, const std::vector<int> & columns);
  bool ownsColumn(int track_id, int column, NoteOwner owner) const;
  // A chord key whose notes another entry has taken the place of: down as a key, it owns nothing.
  void supersedeChordKeys();
  // Ends a hammer line of chord keys, whose keys are still down, for a pad's chord to be struck.
  void endChordHammer();
  void hammerBackDue(std::chrono::steady_clock::time_point now, bool force);
  bool hammerBackWaiting() const { return hammer_bass_.back || hammer_chord_.back; }
  // A release of a key of a line: true where it was one and the line has dealt with it.
  bool releaseHammer(int key, bool transport_owns_row);
  int next_root_order_ = 0;
  // A chord played with the cursor wider than a column while disarmed: the notes sound and the completion
  // is played for a moment, nothing is written.
  // A chord written after its keys were released, sounding for a moment.
  struct Audition {
    bool active = false;
    int track_id = -1;
    std::vector<int> columns;
    std::chrono::steady_clock::time_point until;
  };
  Audition audition_;
  static constexpr std::chrono::milliseconds kAuditionTime{600};
  // The gap between the notes of a completion: just enough to break their phases.
  static constexpr std::chrono::milliseconds kArpeggioStep{6};
  // The notes a completion added, sounding one after another from the lowest.
  // The first comes with the key and each gap after that is kArpeggioStep; the same gaps are
  // written as the notes' delays.
  struct Arpeggio {
    int track_id = -1;
    int from_column = 0;
    bool audition = false;    // after the keys were released: the audition ends the notes
    std::vector<int> values;  // still to sound, rising
    std::map<int, double> corrections; // captured with the notes, not the next key's chord
    std::vector<int> columns; // on a stack, the column each one is written in
    std::vector<int> velocities; // each one's, where they are spread (with `times`)
    std::chrono::steady_clock::time_point next;
    std::chrono::steady_clock::duration interval{}; // the gap before the note last played
    // With a cursor of more rows: when each value sounds, one row apart as in playback .
    std::vector<std::chrono::steady_clock::time_point> times;
  };
  Arpeggio arpeggio_;
  // Sounds what is due; `ahead`: all of it, the audio thread waiting for each note's time.
  void playArpeggio(std::chrono::steady_clock::time_point now, bool ahead = false);
  bool enterChordKey(const cellui::KeyDown & e, int key, bool shifted, int track_id, int midi_note, std::optional<std::size_t> ratio, int note_column, RowAddress point, int delay, bool transport_owns_row);
  // Writes the completion of the entry's notes, if there is one. `released`:
  // no key is held, so the chord is played for a moment.
  void applyChordCompletion(bool released);
  void finishChordEntry();
  void endAudition();
  // Applies a completion whose time has come and ends an audition.
  void tickChordEntry();
  int freeVoiceColumn(int track_id, int from) const;
  Note chordNote(const Song & song, int value) const;
  // A note of a level, with the correction of its ratio.
  Note levelNote(const Song & song, int track_id, const chords::Placed & placed, int delay) const;
  // The lowest bass key held on the track.
  ActiveKeyboardNote * lowestBass(int track_id);
  // Writes the Tenor in the columns after a bass column (an empty column where the scale lacks the note), in an open
  // Song::Edit, and sounds it with `held`.
  void writeBassMid(ActiveKeyboardNote * held, int track_id, RowAddress row, int bass_column, const chords::Levels & levels, bool closing, int delay, int velocity);
  // An Alto written on a row: the Tenor goes, less the notes of the same entry (`own`, absolute columns); the Bass stays. Entered
  // over several rows it clears them all, its arpeggio's rectangle.
  void clearForAlto(int track_id, RowAddress row, int first_column, const std::vector<int> & own);
  // The note of a column in the first of `rows` rows that has one: an arpeggio has its notes on different rows.
  std::optional<int> valueIn(int track_id, RowAddress row, int rows, int column);
  // The Alto's columns that stay under a note alone in the Tenor, which has no closing note to be their anchor: all of an Alto,
  // less the columns `replaced`; none where the row has only the closing note of the Tenor the note replaces.
  std::vector<int> altoUnderLoneNote(int track_id, RowAddress row, int rows, int first_column, const std::vector<int> & replaced);
  // Clears what a Tenor replaces: the Tenor and the whole Alto, whose anchor its closing note is, in `rows` rows, and the Alto's
  // own closing note after it. The Bass and any other note after the Alto stay.
  void clearForTenor(int track_id, RowAddress row, int rows, int first_column, const std::vector<int> & own = {});
  // The columns of an Alto held on the row, which a bass key's Tenor leaves where the Alto supplies its closing note.
  std::vector<int> heldAlto(int track_id, RowAddress row) const;
  // Whether the Alto held on the track has this very note, value and ratio, in its first column.
  bool altoSupplies(int track_id, const chords::Column & closing) const;
  // One Tenor sounds on a track, whichever way it was entered: a new one ends the one before it, its notes still to sound
  // included, and its key, still down, owns nothing more.
  std::vector<Ended> endBassTenors(int track_id);
  // Shift went down after its keys: as ChordPlayer::raise(), and what is written goes on the cursor's row, as a key pressed now
  // would write it. The chord key's Alto takes the place of its Tenor; a bass key's Tenor is written beside its Bass.
  bool raiseHeldKeys(const cellui::KeyDown & e);
  // Shift went up: as ChordPlayer::lower().
  bool lowerHeldKeys();
  void lowerChordDue(bool force);
  // Enters the newest held chord key's chord again, in the Alto with `shifted` and in the Tenor without. In step entry it goes on a
  // row of its own, as a hammer-on does.
  bool moveHeldChord(const cellui::KeyDown & e, bool shifted);
  struct RaisedTenor {
    int key = -1; // the bass key held, -1 for none
    ActiveKeyboardNote note{};
  };
  RaisedTenor raised_;
  int raised_chord_ = -1; // the chord key raiseHeldKeys() moved to its Alto, -1 for none
  std::optional<std::chrono::steady_clock::time_point> lower_due_; // when it moves back, once Shift is up
  std::vector<Ended> endRaisedTenor();
  // The same for the chord entry the chord keys hold, hammered or not.
  std::vector<Ended> endHeldChord(int track_id);
  // The offs of what was ended on an earlier row, once the new notes are written: in the columns they leave empty.
  void writeEnds(int track_id, int row, int delay, const std::vector<Ended> & ended);
  // What a bass key with Shift enters.
  chords::Levels bassTenorLevels(int track_id, int bass_value, std::optional<std::size_t> ratio);
  // Deletes the notes of a column in `rows` rows from `row`; note-offs stay.
  void clearColumn(int track_id, RowAddress row, int rows, int column);
  void logBassName(int track_id, int bass_value, std::optional<std::size_t> ratio);
  void writeStack(int track_id, RowAddress row, int first_column, const std::vector<chords::Column> & columns, const std::vector<chords::Spread> & spreads, int delay, int velocity, ActiveKeyboardNote * held);

  // The last note entry: what the chord palette acts on while nothing has
  // been edited or moved since. `given` are the notes played, not the ones a
  // completion added.
  struct LastEntry {
    bool valid = false;
    bool fresh = false; // the cursor has yet to step on from it
    int track_id = -1;
    RowAddress row;
    int column = 0;
    int register_column = 0; // the first column of the register the entry wrote, from the Bass column; 0 for a note
    std::vector<int> given;
    std::map<int, std::size_t> ratios; // the gamut note of a given note, where known
    Version version;
    RowAddress cursor;
    int cursor_track = 0, cursor_col = 0;
  };
  LastEntry last_entry_;
  void recordEntryNote(int track_id, RowAddress row, int column, int value, std::optional<std::size_t> ratio = std::nullopt);
  // Notes where the song and the cursor are once the entry's step is made.
  void settleLastEntry();
  std::string chordEntryStatus();

  // The chord palette: the completions of some given notes at a size, one a
  // line; moving the selection writes the selected chord and plays it.
  struct ChordPalette {
    bool open = false;
    int track_id = -1;
    RowAddress row;
    int column = 0;
    std::vector<int> given;
    std::map<int, std::size_t> ratios; // the gamut note of a given note, where known
    int bass = -1;                     // the note in the bass column, which the palette leaves alone and names the chord over
    int size = 4;
    bool tenor = false; // on the Tenor's columns, whose chords are the note's power chords
    // The fewest notes a chord may have: an Alto is a triad or more, and a cursor of one column has no registers.
    static int leastSize(int width) { return width > 1 ? chords::kTriadColumns : chords::kTenorColumns; }
    int span = 0; // note columns the session rewrites, from `column`
    std::vector<Note> original;
    std::vector<Note> original_prefix; // preceding registers, saved for multi-row palette cancellation
    std::vector<Note> original_below; // the cursor's other rows, kPaletteSaved each, for a cursor of more rows
    std::vector<chords::Completion> lines;
    std::vector<std::string> spelled; // each line's notes by name
    int selected = 0;
    cellui::ChoiceList window; // the scroll window over `lines`, following `selected` until the wheel scrolls it
    // Where the panel is on the screen as last drawn, and the left button held down on a line (shown pressed).
    int top = 0, left = 0, panel_rows = 0, list_rows = 0, panel_cols = 0;
    bool pressing = false, press_on_line = false;
    std::chrono::steady_clock::time_point last_tick; // the list eases where the display scrolls smoothly
    bool unrecognised = false; // opened on a row that is no chord of the list: nothing is offered as the current one
  };
  ChordPalette chord_palette_;
  static constexpr int kPaletteColumns = chords::kMaxSize;
  static constexpr int kPaletteSaved = chords::kMaxUpperColumns; // the columns a session gives back when it is cancelled: the Alto and the Soprano with its closing note
  int palette_size_ = 4; // the size last used with a cursor of one column
  bool palette_drawn_ = false;
  std::unique_ptr<cellui::Plane> palette_plane_;
  std::unique_ptr<cellui::Plane> palette_list_plane_; // the chords' rows over the panel's, so the display can shift them
  // Moves the open palette's selection on (1) or back (-1); opens a closed one, `direction` lines from the chord in the pattern.
  void stepChordPalette(int direction);
  void readBass(int track_id, RowAddress row, int column, ChordPalette & palette);
  std::vector<chords::Column> paletteSoprano(const chords::Completion & chord);
  // Moves the selection by a page of lines, stopping at the ends (the paging keys).
  void pageChordPalette(int direction);
  // The line shown under a screen cell of the open palette (-1 for none), and whether the cell is on the panel.
  int chordPaletteLineAt(int row, int col) const;
  bool inChordPalette(int row, int col) const;
  // The mouse over the open palette; true when it took the event.
  bool chordPaletteMouseDown(const cellui::MouseDown & e);
  bool chordPaletteMouseMove(const cellui::MouseMove & e);
  bool chordPaletteMouseUp(const cellui::MouseUp & e);
  bool chordPaletteWheel(const cellui::Wheel & e);
  void fillChordPalette();
  void writePaletteChord();
  void resizeChordPalette(int delta);
  void closeChordPalette(bool accept);
  bool chordPaletteKey(const cellui::KeyDown & e);
  void renderChordPalette();
  // The pitched notes side by side from a note column, at most kPaletteColumns.
  // The notes of the chord at the cursor; with `ratios`, the gamut note each one stands for (by its correction). `tenor`: of a Tenor.
  std::vector<int> chordAt(int track_id, RowAddress row, int column, std::map<int, std::size_t> * ratios = nullptr, bool tenor = false);
  // Writes a chord's notes (in column order) from `column`, each in its own column: on the cursor's first row, or
  // with a cursor of more rows as an arpeggio, note i in row i (the last row takes the notes beyond it).
  // Everything else under the cursor (`columns` columns, at least its width, in every row it covers) is
  // emptied. In an open Song::Edit.
  void writeChordCells(int track_id, RowAddress row, int column, int columns, const std::vector<Note> & notes);

  // Rows the cursor still owes the notes entered while keys were held: a
  // chord's keys all land on one row, and the cursor steps once the last
  // one is released.
  int pending_step_ = 0;
  bool seen_armed_ = false; // the arm last drawn
  // The Escape key's own toggle, which a Meta key that follows takes back.
  bool last_key_was_escape_ = false;
  bool arm_toggled_by_escape_ = false;
  // The note of a pad being entered through keyDown()'s note path in place of a key's.
  struct PadNote {
    int value;
    int velocity;
    std::optional<std::size_t> ratio; // the pad's gamut note, where the scale has one
    bool root = false;                // a root device's pad: never completed to a chord
    chords::Register at = chords::Register::TENOR; // where its chord is played otherwise
  };
  std::optional<PadNote> pad_note_;
  void setEditArmed(bool armed, bool announce = true);
  void announceEditArm();
  // The gamut note a note key or a pad enters, if it gives one.
  std::optional<std::size_t> entryRatio(const std::optional<KeyboardNote> & key_note) const;
  // The cursor row's tint: the recording red while armed.
  Color rowTintColor(const StyleProvider & styles) const;
  // The cursor's colour, the band and the field it holds alike: the recording red while armed.
  const Color & cursorColor(const StyleProvider & styles) const;
  Color rowTint(const StyleProvider & styles, Color base) const;
  // Keys played while disarmed: the track and column of the voice to stop at the key's release.

  // Whole-row-replace bookkeeping for a realtime-recording session -
  // mirrors LaunchpadManager's own auto_record_cleared_rows_/
  // last_cleared_row_ exactly (see its comment
  // for the full reasoning): the actual clear-once-per-session logic is
  // centralized on Controller::ensureRowCleared() (this set is just the
  // per-session bookkeeping it's called with - see that method's own
  // comment for why it stays here rather than also moving onto
  // Controller), so it's safe to call from every write site during an
  // active session, and onRowAdvanced() sweeps whatever rows the
  // playhead just passed through.
  std::set<std::pair<int, int>> auto_record_cleared_rows_;
  int last_cleared_row_ = -1;

  // Which real Clip this session has recorded into, per track (see
  // getAutoRecordClipIds()'s own comment) - reset the same moments
  // auto_record_cleared_rows_ above is, so a finished session never
  // leaves a stale entry for a later, unrelated one to stumble over.
  std::unordered_map<int, std::string> auto_record_clip_ids_;

  // Emacs-style mark/point selection: the mark is recorded here at C-SPC
  // time, the point is always "wherever the cursor/row currently is" (see
  // getController().getPlaybackInfo() and current_cursor.track), so normal
  // cursor movement extends the selection without any extra bookkeeping.
  // selection_start_col_ narrows this the same way within a single track:
  // the raw column index (not just a voice-slot number) the mark was set
  // on, so getEffectiveSelectionBounds() can tell whether the span ends up
  // touching the effect column at all, not just which note number it
  // started on. selection_start_scope_ mirrors current_cursor.scope at
  // mark time the same way (see GridPosition.h) - the only value that
  // ever actually differs from the default is LOCATOR, and comparing
  // it against current_cursor.scope is what lets
  // getEffectiveSelectionBounds() tell "the mark and point are on
  // opposite sides of the grid/locator boundary" apart from "both are
  // on the same side" - see its own comment on SelectionScope::EVERYTHING.
  bool selection_active_ = false;
  // The whole song is selected (mark-whole-buffer): no mark, and it ends as
  // soon as the cursor moves off where it was when the command ran.
  bool whole_song_ = false;
  struct WholeSongAnchor {
    int track = 0, col = 0, row = 0;
    SelectionScope scope = SelectionScope::NOTE_COLUMN;
    bool operator==(const WholeSongAnchor & o) const { return track == o.track && col == o.col && row == o.row && scope == o.scope; }
  };
  WholeSongAnchor whole_song_anchor_;
  WholeSongAnchor wholeSongAnchorNow() const;
  int selection_start_pattern_ = 0, selection_start_row_ = 0, selection_start_track_ = 0;
  int selection_start_col_ = 0;
  SelectionScope selection_start_scope_ = SelectionScope::NOTE_COLUMN;
  int selection_start_group_ = -1; // the group the mark was set on, -1 for a track

  // Last frame's effective selection (see getEffectiveSelectionBounds()) -
  // compared against this frame's via SelectionBounds::operator== to
  // decide when render() needs a full repaint (render_all), standing in
  // for a hand-rolled diff of every piece of state that feeds into it
  // (the mark fields above, the playhead row, the cursor's own position).
  SelectionBounds current_sel_bounds_;

  // See ClipboardEntry.h - a future kill-ring is just
  // std::vector<ClipboardEntry> plus a rotation index in place of this
  // single entry, not a restructuring of how one entry stores itself.
  ClipboardEntry clipboard_;


  // The on-screen (row, col) renderRow()'s own (display-only) locator
  // code draws at for the cursor/playhead's current row - cached there
  // (set whenever its `highlight` parameter is true, which is exactly
  // when it's rendering that row, in every call site - see render()) for
  // startLocatorEdit() to read rather than re-deriving the same
  // current_pos accumulation independently. -1 until the first render.
  int locator_screen_row_ = -1, locator_screen_col_ = -1;

  // The on-screen col/width renderHeading()'s own level-0 branch draws
  // the cursor's current track's name field at - row isn't cached since
  // it's deterministic (a color-eligible track's own title bar is
  // always level 0, i.e. row heading_height - 2 - see
  // startTrackNameEdit()). Set whenever that track is color-eligible and
  // has room to show a name; left at -1/-1 otherwise (including every
  // other track type), same "always recomputed by rendering, never
  // re-derived independently" reasoning as locator_screen_row_/
  // locator_screen_col_ above.
  int track_name_screen_col_ = -1, track_name_screen_width_ = -1;

  // Shared by the locator and track-name editors; only one is ever open.
  cellui::InlineEditor inline_editor_{getPlane()};
  // The track whose name the editor is open on (its heading shows the number alone).
  std::optional<int> renaming_track_id_;

  // Where each column of a drawn row starts on screen (renderRow()), by
  // row below the heading - what a mouse click is resolved against.
  // `x` is where the column claims clicks from (its track's row number
  // included), `content_x` where its own text starts.
  struct ColumnSpan { int x, content_x, track, col; };
  struct RowSpans {
    std::vector<ColumnSpan> columns;
    int locator_x = -1; // -1 where the row has no locator slot
  };
  std::vector<RowSpans> row_spans_;
  // Where the heading puts each track: what a click goes by where a row draws nothing of one.
  std::vector<ColumnSpan> heading_spans_;
  // The boxes of the heading as last drawn: the track, effect, group or master each one names.
  struct HeadingBox {
    int y, rows, x, cols, track_id;
  };
  std::vector<HeadingBox> heading_boxes_;
  // The one at a screen position that a click can select, or -1. An effect has a column, and so can be selected, in
  // the arrangement only.
  int headingAt(int screen_y, int screen_x) const;
  bool inHeading(int screen_y, int screen_x) const;
  void selectHeading(int track_id);
  void setHoveredHeading(int track_id);
  // The left button went down on the heading: the box it is held on looks pressed while the pointer is over it, and is
  // selected by the release there. The whole gesture stays the heading's.
  struct HeadingPress {
    int track_id = -1;
    bool over = false;
  };
  std::optional<HeadingPress> heading_press_;
  int hovered_heading_ = -1;
  // A left-button press picks a cell, dragging from it selects a region;
  // `drag`: the pointer moving with the button held, not a fresh press.
  bool handleMouse(int screen_y, int screen_x, bool release, bool drag);

 protected:
  struct MouseAnchor {
    int block = 0, row = 0, track = 0, col = 0;
    SelectionScope scope = SelectionScope::NOTE_COLUMN;
  };
  MouseAnchor mouse_anchor_;
  int mouse_last_row_ = 0;
  // The pointer chose the cursor row, so the view holds still until a key
  // moves it; a drag past an edge scrolls at this pace.
  bool pointer_scroll_ = false;
  static constexpr std::chrono::milliseconds kDragScrollInterval{ 120 };
  std::chrono::steady_clock::time_point drag_scroll_time_;

  // Where rows, cells and edits come from - see PatternSource.h. Points at
  // one of the two sources below, per setLiveMode().
  PatternSource * source_ = nullptr;
  std::unique_ptr<PatternSource> arrangement_source_;
  std::unique_ptr<ScenePatternSource> scene_source_;
  // Tells the source which track the cursor is on (PatternSource::
  // setCursorTrack()), once per change.
  void syncCursorTrack(const Song & song);
  int synced_cursor_track_id_ = -1;
  // The row-number gutter: " 1f │" in Arrangement view, as many hex
  // digits as its rows need (row_digits_); none in Live View, where each
  // track shows its own row numbers (VisibleTrackInfo::row_number_width_).
  int gutterWidth() const { return isLiveMode() ? 0 : row_digits_ + 3; }
  // Hex digits the arrangement's row numbers take - at least 2, enough
  // for its content and the cursor. Updated once per render().
  int row_digits_ = 2;
  static constexpr int kTrackRowNumberWidth = 3;
  // How close the highlighted row gets to the top or bottom before the
  // whole view scrolls.
  static constexpr int kScrollMargin = 3;
  bool page_scroll_ = false;
  // Says so on the status line when the cursor can't move - it follows a
  // playing track's playhead. True then.
  void changeEditStep(int delta);
  void setEditStep(int step);
  // The rows the cursor at `point` covers: its height, cut off where the pattern ends.
  int cursorRows(RowAddress point) const;
  // Reduces the edit step to the bar the cursor is in.
  void fitEditStep();
  bool reportLockedCursor();
  // `delta_rows` cut short at the edge of the pattern an open selection was
  // marked in (0, with a status message, when already there).
  int limitToSelectionPattern(int delta_rows);
  // Set when what's shown changed in a way render()'s own dirty checks
  // don't see (the source switching, per-track playheads moving).
  bool force_full_redraw_ = false;
  std::unordered_map<int, ScenePatternSource::Playhead> live_playheads_;
  // The note flash goes on fading while the transport is stopped, from the playheads
  // as they were when it stopped (a moved cursor doesn't change them).
  struct StoppedPlayhead {
    RowAddress at;
    double phase;
  };
  std::unordered_map<int, StoppedPlayhead> last_playheads_;
  double flash_row_seconds_ = 0.0;
  std::optional<std::chrono::steady_clock::time_point> stopped_since_;
  double stopped_seconds_ = 0.0;
  bool was_playing_ = false;
  bool flash_decaying_ = false;
  bool fading_drawn_ = false;
  float focus_ = 0.0f;
  cellui::Fades fades_;
  bool focus_fade_drawn_ = false;

  // The block at the top of the view - current_scroll_.row counts from
  // its start. Follows the cursor's own block, scrolled just far enough to
  // keep the cursor on screen, until the mouse wheel detaches the view
  // (scrollView()/scrollViewTracks()); the next cursor move reattaches it.
  int view_block_ = 0;
  bool view_detached_ = false;
  // Tracks scrolled sideways by hand; survives the playhead reattaching the
  // rows (Live View), ends when the cursor moves to another cell.
  bool tracks_detached_ = false;
  // Scroll the view (not the cursor) by rows, or by whole tracks sideways.
  static constexpr int kWheelRows = 3; // rows one wheel notch scrolls, before acceleration
  cellui::WheelAcceleration wheel_acceleration_;
  void scrollView(int delta_rows);
  void scrollViewTracks(int delta_tracks);

  // The StyleProvider render() was last called with - stashed there
  // purely so startTrackNameEdit() can force an immediate renderHeading()
  // pass after correcting the scroll position (see that method's own
  // comment), so the name field's cached position is current, without needing a
  // StyleProvider of its own to pass in; commands run from a keybinding/
  // menu item have no such thing handed to them the way render() does.
  // Raw pointer, not a copy: UI::styles_ (what render() is actually
  // always called with) outlives every PatternEditor call by construction,
  // and re-pointing here each render() call is cheaper than copying
  // StyleProvider's several Color fields every frame for a pointer that's
  // read only in this one rare, keyboard-driven path.
  const StyleProvider * last_styles_ = nullptr;

 private:
  // Snapshot of every field above (current_score_playing_row/pattern/
  // total_columns deliberately excluded - see the header comment in
  // handleBufferChanged()'s caller-facing declaration above; they're
  // derived from playback_info fresh every render() call, so they need no
  // explicit save/restore of their own) - one struct rather than one
  // std::map per field (contrast Controller.h's own per-buffer scalars)
  // since none of these are read anywhere except through PatternEditor's
  // own methods, so there's no existing wide set of call sites forcing
  // the live-scalar-plus-parallel-map shape Controller needs.
  struct EditingState {
    GridPosition current_cursor, new_cursor, current_scroll;
    int edit_step_size = 1;
    int current_song_version = 0;
    MidiNoteInput midi_input;
    std::unordered_map<int, ActiveKeyboardNote> active_keyboard_notes;
    bool auto_started_playback = false;
    std::set<std::pair<int, int>> auto_record_cleared_rows;
    int last_cleared_row = -1;
    bool selection_active = false;
    int selection_start_pattern = 0, selection_start_row = 0, selection_start_track = 0;
    int selection_start_col = 0;
    SelectionScope selection_start_scope = SelectionScope::NOTE_COLUMN;
    int selection_start_group = -1;
    SelectionBounds current_sel_bounds;
    int locator_screen_row = -1, locator_screen_col = -1;
    int track_name_screen_col = -1, track_name_screen_width = -1;
  };

  void saveEditingState(const std::string & name);
  void loadEditingState(const std::string & name);

  // unordered_map, unlike Controller::songs_ (std::map) - nothing here
  // ever needs buffer_states_'s own iteration order (there's no analogue
  // of the Buffers menu reading from it), it's a pure name->snapshot
  // lookup, so there's no reason to pay std::map's ordering cost.
  std::unordered_map<std::string, EditingState> buffer_states_;
  // Identity (not name) of the buffer handleBufferChanged() last saw as
  // active - a rename (renameActiveBuffer()) fires the same listener
  // without the active Song object actually changing, so that has to be
  // told apart from a real switch by Song identity, the same reasoning as
  // UI.cpp's own launchpad_last_song_. last_active_buffer_name_ tracks the
  // *name* to save/drop buffer_states_ entries under, kept in sync with
  // last_active_song_ but distinct from it because a rename does change
  // the name without changing the Song.
  const Song * last_active_song_ = nullptr;
  std::string last_active_buffer_name_;
};

#endif
