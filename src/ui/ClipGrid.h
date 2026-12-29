#ifndef _CLIPGRID_H_
#define _CLIPGRID_H_

#include "UIElement.h"
#include <cellui/InlineEditor.h>
#include "ClipLamp.h"
#include "LevelMeter.h"
#include "TrackMeterIntervals.h"
#include "TrackDrag.h"
#include "TrackStatus.h"

#include <cellui/Dial.h>
#include <cellui/DragDrop.h>
#include <cellui/Fade.h>
#include <cellui/Viewport.h>
#include <cellui/WheelAcceleration.h>
#include <cellui/Charts.h>

#include "../launchpad/ClipHighlight.h"
#include "../model/Tuning.h"
#include "../model/Clip.h"
#include "../model/SendLevels.h"

#include <algorithm>
#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include <cellui/Input.h>
#include <cellui/InputDispatcher.h>
#include <cellui/InputEvents.h>
#include <cellui/Signal.h>
#include "StyleProvider.h"

class LeafTrack;
class Song;

// A per-track overview: one column per color-eligible leaf track and per
// group of them (Song::getClipColumnIds(); a group's holds no clips of its
// own, only slots that launch its tracks'), each headed by that track's own ordinal number
// and name (the rename command renames it - see startTrackRename()) plus its Mute/Solo
// state (an "M"/"S" pair at the header row's own right edge - dim when
// off, colored when on; there's no dedicated Mute/Solo row any more, see
// physicalFor()'s own comment), on its own dark grey backdrop
// (styles.window_accent_bg_color) setting the header apart from the
// plain window background below it, followed by its own
// Song::getClips(track_id) as a vertical list of exactly
// clipRowCount() slots (a leading play glyph plus name for a real clip,
// with a further repeat glyph for one that loops, or a leading stop glyph
// for a slot with none - always all of them, not just however many clips
// happen to exist, so every track's own row axis is identical and a
// track can never "run out" mid-column the way a data-sized row count
// would), a track status row (TrackStatus),
// then two further sections - Send levels
// (Main/A/B, in dB) and ambisonic direction (azimuth/elevation/distance)
// - each its own fixed slice of the shared row axis, separated by a plain
// divider row. Every column shares this one row axis so same-numbered
// rows line up between tracks, the same "columns = tracks" shape
// ArrangementGrid already uses.
//
// Unlike ArrangementGrid, a column's own background stays plain/uniform
// (styles.window_bg_color) - a track's identity color
// (SongStructure::getBaselineInfo().getColor()) is reserved for its own
// populated clip cells only, never washed across the whole column.
//
// Shown in Live View (UI::View), above PatternEditor - see
// InteractiveUI::layout().
class ClipGrid : public UIElement {
 public:
  // The body and header are planes of their own (and may hang off the root
  // rather than this plane), so hiding the widget has to hide them too.
  // The widget's plane is opaque, so its body and header go above it again.
  void moveToTop() {
    cellui::Widget::moveToTop();
    if (body_plane_) body_plane_->moveToTop();
    if (header_plane_) header_plane_->moveToTop();
  }
  void setShown(bool shown) {
    setVisible(shown);
    // Layout resizes (and so clears) the planes while hidden.
    if (shown) current_song_version_ = -1;
    if (body_plane_) body_plane_->setVisible(shown);
    if (header_plane_) header_plane_->setVisible(shown);
  }
  ClipGrid(cellui::Plane & parent);

  bool render(const StyleProvider & styles, bool refresh, bool focused);

  // The backend's scopes, which draw the sparklines; unset, no chart is drawn.
  void setCharts(const cellui::Charts * scopes) { charts_ = scopes; }
  void setMeterBudget(bool direct, const TrackMeterIntervals * intervals = nullptr) {
    if (direct_meters_ != direct) {
      current_meter_steps_.clear();
      for (auto & [id, meter] : meters_) {
        meter.ballistics = {};
        meter.peak_hold.update(meter.peak_fraction, 0.0f);
      }
    }
    direct_meters_ = direct;
    meter_intervals_ = intervals;
  }

  // A clip slot's transport/recording state (LaunchpadManager::
  // clipHighlight()), shown on its row the way a Launchpad pad shows it.
  // Unset, the grid shows no clip states.
  void setClipStateSource(std::function<ClipHighlight(int track_id, int clip_index)> source) { clip_state_source_ = std::move(source); }
  // The clip each track is at (its position in the pattern editor below) -
  // marked, faintly, in that track's own column. Unset, nothing is.
  void setTrackClipSource(std::function<int(int track_id)> source) { track_clip_source_ = std::move(source); }
  // What each track's clip playback is at (ClipPlayer::playheads()), for the track status row.
  void setPlayheads(std::unordered_map<int, ClipPlayer::Playhead> playheads) { playheads_ = std::move(playheads); }
  // Kept for the bare Escape; the same calls as the dispatcher's events.
  // See PatternEditor::isReaderActive()/cancelReaderEdit().
  bool isReaderActive() const { return inline_editor_.isOpen() || isDialEditing(); }
  // A bare Escape closes an open editor at once.
  bool wantsBareEscape() const override { return isReaderActive(); }
  // The focus level is still easing: the loop keeps drawing frames.
  bool isAnimating() const { return fades_.active(uiNow()) || focus_fade_drawn_; }
  // The view is still easing toward where it was scrolled to.
  bool scrolling() const { return row_axis_.animating() || col_axis_.animating(); }
  void cancelReaderEdit() {
    inline_editor_.cancel();
    for (auto & [key, dial] : dials_) dial->cancelEdit();
  }

  // The columns are Song::getClipColumnIds(), then the master's. These move the column cursor to a track's column
  // (nothing for a track with none) and say which track's it is (-1 on the master's).
  void setCursorTrack(int track_id);
  int getCursorTrackId() const;
  // Its clip-list index (Song::getClips(track_id)) when the cursor is on a clip row, -1 on the header and the Sends,
  // Main and Direction rows, which name no clip slot.
  int getCursorClipIndex() const { return rowKindFor(cursor_row_) == RowKind::CLIP ? physicalFor(cursor_row_) : -1; }
  // Moves the cursor onto clip row `clip_index` (the scene), keeping its
  // track.
  void setCursorClipIndex(int clip_index) { cursor_row_ = 1 + std::max(clip_index, 0); }

  // Called on Enter over a clip row (populated or not) with the row's own
  // (track_id, clip_index) - Enter acts exactly like a Launchpad Live
  // view pad press landing on that same cell (ClipPlayer::
  // triggerClip()), never a separate "focus for editing" gesture
  // of its own, the same callback-not-reaching-into-UI pattern
  // ArrangementGrid's own commit_callback_ already uses (this class has
  // no idea LaunchpadManager exists either). Wired in UI::start().
  void setSelectCallback(std::function<void(int track_id, int clip_index)> cb) { select_callback_ = std::move(cb); }
  void setTriggerCallback(std::function<void(int track_id, int clip_index)> cb) { trigger_callback_ = std::move(cb); }
  // The master column (the last one, after every track): Enter on one of
  // its clip rows launches that whole scene, on its Stop row stops every
  // track.
  void setSceneCallback(std::function<void(int clip_index)> cb) { scene_callback_ = std::move(cb); }
  void setStopAllCallback(std::function<void()> cb) { stop_all_callback_ = std::move(cb); }
  // The cursor came to a group's column, or the master's header was clicked.
  void setGroupCallback(std::function<void(int group_id)> cb) { group_callback_ = std::move(cb); }
  // Rows needed to show everything without scrolling (the header plus
  // every row below it).
  int preferredHeight() const { return 1 + physicalRowCount(); }

 private:
  // Clip rows per column: one per scene (ScenePatternSource::
  // sceneCount()) - the same for every column, whether or not that many
  // clips actually exist on the track, so every track's own row axis is
  // identical.
  int clipRowCount() const;

  // Content width of one track's own column; one divider column follows
  // each. Shared between render() and startClipRename() so the reader's
  // own placement always lines up with what render() just drew.
  static constexpr int kColWidth = 16;
  // A dial's slot: kDialWidth cells by kDialRows rows. A and B
  // stand side by side, A at kDialX in the column and B kDialStride cells
  // further on; Main is centred, at kMainX. The column's last cell is the
  // meter's.
  static constexpr int kDialX = 1, kDialStride = 8, kDialWidth = 5, kDialRows = 3;
  static constexpr int kMainX = (kColWidth - 1 - kDialWidth) / 2;
  // The level meter: a vertical bar in a column's last cell, beside the Main
  // and Direction rows (kMainTop through kDirectionValue); the Sends rows
  // above leave that cell free.
  static constexpr int kMeterRows = 6;
  // The Direction row's fields, side by side before the meter's cell.
  static constexpr int kDirectionFields = 3, kDirectionFieldWidth = (kColWidth - 1) / kDirectionFields;

  // The row-axis kind a given *logical* row is - physicalFor() maps
  // between this and the actual on-screen row, which also includes
  // non-addressable divider/label rows in between. Mute/Solo aren't part
  // of this row axis at all - they're shown inline on the header row
  // instead (see this class's own header comment). The header row is
  // logical row 0 but never holds the cursor; rename away from a clip renames
  // the track instead (see keyDown()).
  enum class RowKind { HEADER,
                       CLIP,
                       SENDS,
                       MAIN,
                       DIRECTION };
  // logical row index -> physical row offset (0 = the row right after the
  // header; -1 is the header row itself, always drawn at screen row 0
  // regardless of scroll_row_ - see ensureCursorVisible()'s own handling
  // of a negative cursor_physical) - the layout this class always draws:
  // the header, clipRowCount() clip rows, then (as offsets from there,
  // SendsDirectionRow) the track status and the four rows of the Sends group (the
  // A dial on its first three, the B dial on its last three, one row lower,
  // the caption above B), a divider, the three rows of the Main dial, a
  // divider, and the Direction label and value. A group is one cursor stop, standing on its
  // last row (physicalFor()); the dividers and the Direction label are
  // decorative. The track status is no cursor stop either: its stop button is
  // the mouse's, the stop-track-clips command the keyboard's.
  enum SendsDirectionRow {
    kTrackStatus,
    kSendsTop,
    kSendsBTop,
    kSendsMiddle,
    kSendsBottom,
    kMainDivider,
    kMainTop,
    kMainMiddle,
    kMainBottom,
    kDirectionDivider,
    kDirectionLabel,
    kDirectionValue,
    kSendsDirectionRows
  };
  int physicalFor(int logical_row) const;
  int logicalRowCount() const { return clipRowCount() + 4; }
  int physicalRowCount() const { return clipRowCount() + kSendsDirectionRows; } // every row below the header
  RowKind rowKindFor(int logical_row) const;

  int cursor_track_index_ = 0;
  // Which of the Sends row's dials the cursor is on (0: A, 1: B).
  int cursor_send_ = 0;
  // Which field of the Direction row it is on (0: azimuth, 1: elevation, 2: distance).
  int cursor_direction_ = 0;
  int cursor_row_ = 1; // logical row index - see physicalFor()'s own comment; starts on the first clip row, not the header
  static constexpr int kWheelCells = 4; // cells one sideways notch scrolls, before acceleration
  cellui::WheelAcceleration wheel_acceleration_x_;
  static constexpr int kWheelRows = 2; // rows one wheel notch scrolls, before acceleration
  cellui::WheelAcceleration wheel_acceleration_;
  int scroll_x_ = 0, scroll_row_ = 0; // scroll_x_ is in cells, scroll_row_ in *physical* rows, like the on-screen content itself

  int current_song_version_ = -1;
  int current_cursor_track_index_ = -1, current_cursor_row_ = -1, current_cursor_send_ = -1, current_cursor_direction_ = -1;
  double current_shown_row_ = -1, current_shown_col_ = -1;
  // Set by the mouse wheel, which scrolls the view without the cursor;
  // cleared when the cursor next moves.
  bool view_detached_ = false;
  bool current_focused_ = false;
  std::string current_focused_clip_id_;
  // clip recording arms/disarms with no song version bump of its own
  // (nothing about the song's own data changes until a take actually
  // produces something) - tracked here so render()'s own dirty-check
  // still notices the record indicator (see its own drawing code) needing
  // to appear or disappear.
  std::function<ClipHighlight(int track_id, int clip_index)> clip_state_source_;
  // The last clip killed or copied, and the kind of track it came from -
  // a yank only lands on a track of the same kind (note values mean
  // different things under different tunings, audio only fits audio).
  std::optional<Clip> clip_clipboard_;
  int clip_clipboard_track_type_ = -1;
  Tuning clip_clipboard_tuning_ = Tuning::EDO31;
  std::function<int(int track_id)> track_clip_source_;
  // Each track's clip (track_clip_source_) at the last redraw - a change
  // redraws.
  std::vector<int> current_track_clips_;
  // The visible clip slots' states at the last redraw - a change redraws.
  // How focused the grid is, 0..1, eased over a few frames.
  float focus_ = 0.0f;
  cellui::Fades fades_;
  bool focus_fade_drawn_ = false;
  std::vector<ClipHighlight> current_clip_states_;
  std::unordered_map<int, ClipPlayer::Playhead> playheads_;
  // The visible track status at the last redraw - a change redraws.
  std::vector<TrackStatus> current_track_status_;

  std::function<void(int track_id, int clip_index)> select_callback_;
  std::function<void(int track_id, int clip_index)> trigger_callback_;
  std::function<void(int clip_index)> scene_callback_;
  std::function<void()> stop_all_callback_;
  std::function<void(int group_id)> group_callback_;
  // Makes a column's track the current one.
  void selectColumn(int track_id);
  // All of a column's tracks muted, or soloed: on for all unless all are.
  void toggleColumn(int track_id, bool solo);
  // Says so where a command needs a track that holds clips.
  bool refusedOnGroup(int track_id);
  // The visible meters' levels and peak markers at the last redraw, in
  // 1/256ths of the meter (two entries per column) - a change redraws.
  std::vector<int> current_meter_steps_;
  // What a column's meter shows now, and the smoothing behind it, by track
  // id (the master's included).
  struct MeterDisplay {
    level_meter::Ballistics ballistics;
    level_meter::PeakHold peak_hold;
    ClipLamp clip_lamp;
    float fraction = 0.0f;
    float peak_fraction = 0.0f;
    level_meter::StepHold level_steps, peak_steps; // what is drawn, with a dead band
  };
  std::unordered_map<int, MeterDisplay> meters_;
  const cellui::Charts * charts_ = nullptr;
  bool direct_meters_ = false;
  const TrackMeterIntervals * meter_intervals_ = nullptr;
  std::chrono::steady_clock::time_point last_meter_update_;

  // The rows below the header are a plane of their own, so that only they
  // shift by parts of a row. row_axis_ follows scroll_row_ with an animation
  // where the display scrolls smoothly; first_row_ is the first row drawn.
  std::unique_ptr<cellui::Plane> body_plane_;
  cellui::Plane & body();
  // The header row is one too, and scrolls sideways with the columns, whose
  // position is in cells: col_axis_ follows scroll_x_,
  // first_col_ is the first column drawn and col_shift_ how many cells of it
  // are cut off at the left.
  std::unique_ptr<cellui::Plane> header_plane_;
  cellui::Plane & header();
  cellui::ScrollAxis col_axis_;
  int first_col_ = 0, col_shift_ = 0;
  // The cell of the grid's content shown `x` cells from the left edge.
  int contentCell(int x) const {
    return (col_axis_.smooth() ? static_cast<int>(std::floor(col_axis_.shown() + 0.5)) : scroll_x_) + x;
  }
  cellui::ScrollAxis row_axis_;
  std::chrono::steady_clock::time_point last_scroll_tick_;
  int first_row_ = 0;
  double scroll_dt_ = 0;
  // The physical row shown `cell` cells below the header.
  int rowAtCell(int cell) const { return row_axis_.smooth() ? row_axis_.indexAt(cell) : scroll_row_ + cell; }

  // Clip and track rename share one editor; only one can be open at a time.
  cellui::InlineEditor inline_editor_{getPlane()};
  // The track whose name the editor is open on: its header shows the number alone, so the
  // proportional label is not squeezed (and ellipsized) into what the field leaves.
  std::optional<int> renaming_track_id_;

  void ensureCursorVisible(int visible_rows, int visible_cols, int view_cols, int num_tracks);
  // Where a column starts on screen, in cells (negative: cut off at the left).
  int columnX(int column) const { return column * (kColWidth + 1) - scroll_x_; }
  void renderMasterColumn(const StyleProvider & styles, int x, int rows, bool focused, int num_tracks,
                          const std::function<ClipHighlight(int clip_row)> & scene_state);
  // A column's Sends and Main dials, from the track's (or the master's) send
  // levels.
  void renderDials(const StyleProvider & styles, int x, int rows, int column, int track_id, const SendLevels & sends);
  // One row of the Sends or Main group (`offset` rows below the clip rows):
  // its background, and the Sends caption.
  std::string dividerLine(int offset) const;
  TrackStatus trackStatus(int track_id) const;
  // The track status row: the track's stop button, the input it monitors and how far its clip has played (a pie for
  // one that loops, a bar for a one-shot).
  void putTrackStatus(const StyleProvider & styles, int y, int x, const TrackStatus & status, bool pressed);
  // The Direction labels, or with `leaf` its values; `cursor_field` and `pressed_field` are -1 for none.
  void putDirectionRow(const StyleProvider & styles, int y, int x, const LeafTrack * leaf, int cursor_field, int pressed_field);
  void putDialGroupRow(const StyleProvider & styles, int y, int x, int offset);
  // A column's level meter and peak marker in its last cell, over
  // whichever of its kMeterRows rows are on screen.
  void renderMeter(const StyleProvider & styles, int x, int rows, int track_id);
  // Edits the send of the column under the cursor - 0: Main, 1: A, 2: B - a
  // track's, or the master's (the dry mix and the send bus's returns).
  void putDivider(cellui::Plane & plane, const StyleProvider & styles, int y, int x);
  // What Enter or a click does on the
  // cell under the cursor.
  void activateCell(const Song & song, const std::vector<int> & track_ids);
  // A left-button press or release: picks the cell under it, and a clip
  // slot (or the master's scene/stop-all slots) acts as a button.
  bool handleMouse(int row, int col, float y, bool shift, bool release);
  bool keyDown(const cellui::KeyDown & e);
  bool keyUp(const cellui::KeyUp & e);
  bool mouseDown(const cellui::MouseDown & e);
  // A right press: the cursor goes to the cell, and the menu of what can be done there opens.
  bool openContextMenu(const cellui::MouseDown & e);
  bool mouseMove(const cellui::MouseMove & e);

  // --- Dragging a clip (window only, cellui/DragDrop.h). A press on a clip
  // slot is a candidate; moving on with the button held starts the drag. The
  // slot shows empty while its clip is in the air, and the cell it would land
  // on shows marked. A drop moves the clip (Ctrl copies it) under the rules of
  // yank: only onto a track of the same kind.
  struct ClipDrag {
    int track_id = 0, clip_index = 0, track_type = -1;
    Clip clip;
  };
  struct DragCandidate {
    int track_index = 0, clip_index = 0; // clip_index -1: the track's header
    float y = 0, x = 0;
  };
  // A track picked up by its header: its column and the one it would take the place of.
  void startTrackDrag(const DragCandidate & candidate, const cellui::MouseMove & e);
  bool trackDragOver(const cellui::DragOver & e);
  bool trackDrop(const cellui::Drop & e);
  std::string trackLabel(int track_id, bool editing = false) const;
  std::optional<int> track_drag_source_, track_drop_target_;
  // A launch or stop glyph centred in the two cells after a slot's marker.
  static void putButtonGlyph(cellui::Plane & plane, int y, int x, const char * glyph);
  static void putClipSlot(cellui::Plane & plane, int y, int x, const std::string & text, const std::string & label, int label_cols,
                          bool looping, bool edited, Color fg, Color bg);
  // The (track column, clip index) of the clip slot at a cell, on a real track.
  std::optional<std::pair<int, int>> clipSlotAt(int row, int col) const;
  // Whether `track_id` can hold a clip from a track of `track_type`.
  bool canHold(int track_id, int track_type) const;
  void startClipDrag(const cellui::MouseMove & e);
  bool dragOver(const cellui::DragOver & e);
  bool drop(const cellui::Drop & e);
  std::optional<DragCandidate> drag_candidate_;
  // The slot being dragged from and the one it would land on, (column, clip index).
  std::optional<std::pair<int, int>> drag_source_, drop_target_;
  std::unique_ptr<cellui::DragGhost> ghost_;
  // Counts changes to the above, for the redraw.
  unsigned drag_version_ = 0, current_drag_version_ = 0;
  // The dragged clip's label and loop icon, for the preview in the target slot,
  // and whether Ctrl is held (the drop copies, and the source slot stays filled).
  std::string drag_label_;
  bool drag_looping_ = false, drag_copy_ = false;
  bool mouseUp(const cellui::MouseUp & e);
  bool wheel(const cellui::Wheel & e);
  std::vector<cellui::Connection> connections_;
  // The cell a held button is on, shown pressed: the release picks it. `column`
  // is -1 when nothing is pressed, `physical` -1 for the header row and -2 for a
  // row that only picks the track (a label, a divider).
  struct Pressed {
    int column = -1, logical_row = 0, physical = -2, send = -1; // send: the dial on a Sends row, the field on a Direction row
    bool launch = false;
    bool operator==(const Pressed & o) const {
      return column == o.column && logical_row == o.logical_row && send == o.send && launch == o.launch;
    }
    bool operator!=(const Pressed & o) const { return !(*this == o); }
  };
  Pressed pressed_, current_pressed_;
  // The dials of every column, by track id and send (0 Main, 1 A, 2 B): each a
  // cellui::Dial that turns, types and draws itself; the grid places them, gives
  // them their values and passes on the mouse and keys.
  std::unordered_map<uint64_t, std::unique_ptr<cellui::Dial>> dials_;
  uint64_t current_dials_state_ = 0;
  cellui::Dial & dialAt(int track_id, int send);
  void selectDial(int track_id, int send);
  cellui::Dial * cursorDial();
  bool isDialEditing() const;
  // A dial being dragged gets all of the mouse; any other takes a press or the wheel over it.
  bool dialPress(float y, int row, int col, bool shift);
  bool dialRelease();
  bool dialWheel(int row, int col, bool up, bool shift);
  // What is under the screen position, if it is a column.
  Pressed hitTest(int screen_y, int screen_x, int num_tracks) const;
  bool isStopButton(const Pressed & hit) const { return hit.launch && hit.physical == clipRowCount() + kTrackStatus; }
  bool isPressed(int column, int physical) const { return pressed_.column == column && pressed_.physical == physical; }
  // The "rename" command: the scene, clip or track under the cursor.
  void startRename();
  void startClipRename(const Song & song, const std::vector<int> & track_ids);
  // "rename" on the master column's scene slot edits the scene's name.
  void startSceneRename();
  // Opens an editor on the Direction field under the cursor.
  void startDirectionEdit(int track_id);
  // "rename" on any row but a populated clip slot renames the track itself
  // instead (see startRename()) - the header row has no
  // cursor-addressable slot of its own to trigger this from directly.
  void startTrackRename(const Song & song, const std::vector<int> & track_ids);
};

#endif
