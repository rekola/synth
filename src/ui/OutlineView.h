#ifndef _OUTLINEVIEW_H_
#define _OUTLINEVIEW_H_

#include <cellui/InfoDialog.h>
#include <cellui/Fade.h>
#include <cellui/InputDispatcher.h>
#include <cellui/InputEvents.h>
#include <functional>
#include <cellui/Signal.h>
#include "UIElement.h"
#include "../model/TrackType.h"

#include <chrono>
#include <set>
#include <memory>
#include <optional>
#include <vector>
#include <string>
#include <utility>

#include "StyleProvider.h"
#include <cellui/Viewport.h>
#include <cellui/WheelAcceleration.h>

// What a row's own default action(s) - Key::Enter/Key::Delete, and what
// renderButtonBar() shows for it - target. SECTION covers every plain
// heading row (Song, Library, Tracks, a group name, ...), which has none.
enum class OutlineRowKind { SECTION, TRACK, POOL_INSTRUMENT, LIBRARY_INSTRUMENT, LIBRARY_RHYTHM };

struct outline_row_s {
  int level = 0;
  TrackType type = TrackType::UNKNOWN;
  OutlineRowKind kind = OutlineRowKind::SECTION;
  std::string label;
  // TRACK: the track's own internal id (Song::removeTrack()'s own
  // argument). POOL_INSTRUMENT: its index into the instrument pool
  // (Song::removeInstrument()'s own argument). -1 for every other kind.
  int ref_id = -1;
  // LIBRARY_INSTRUMENT: the literal/taxonomy name InstrumentProvider::
  // tryGetByLiteralName()/resolvePath() can resolve back to a real
  // Instrument. LIBRARY_RHYTHM: a RhythmPatternLibrary.h entry's own name
  // (findRhythmPattern()). Empty for every other kind.
  std::string ref_name;
  // A heading with rows under it, and whether they are hidden. `key` is the
  // heading's path ("/Library/Instruments"), what a collapse is remembered by.
  bool has_children = false;
  bool collapsed = false;
  std::string key;
};

// What clicking a Details panel line does, if anything - see
// OutlineView::buildDetailsLines()/handleClick().
// TOGGLE_TARGET_PICKER opens/closes a Library > Rhythms row's own
// target-track picker - a real floating ncselector plane (see
// OutlineView::openTargetPicker()), not another Details panel line, so
// picking one of its candidates never reaches here at all.
enum class DetailsAction { DELETE, ADD_TO_SONG, PREVIEW, STOP, TOGGLE_TARGET_PICKER, TOGGLE_INFO };

struct DetailsLine {
  std::string text;
  DetailsAction action;
};

// An indented tree of the active song - Song/Instruments/
// per-instrument rows/Tracks/per-track rows, then Library/Rhythms/
// Instruments - the same "collapsible headings" shape Emacs's own
// outline-mode shows for a text buffer, applied to the song structure
// instead. A heading with rows under it has a chevron (▾ open, ▸ closed) and
// closes with Left, opens with Right, and toggles with Enter or a click;
// Left on any other row goes up to its heading. Names are set in the
// display's proportional face, headings heavier. Shown as a panel on the left of ClipGrid in Live View
// (UI::View; "toggle-outline"/"outline-view", see InteractiveUI::layout()).
//
// A narrow panel: an "Outline" heading, the scrollable tree across the
// whole width, and over its bottom rows (only while the cursor's row has
// any) a bar of that row's action buttons - Delete plus note-key preview for a Track/pool
// Instruments row (Song::removeTrack()/removeInstrument()), Add to Song
// plus preview for a Library row, nothing for a plain section heading.
// The rest of the row's details (its description, hints) open in a popup
// beside the panel ('?', closed by '?', Ctrl-g or Escape), following the
// cursor while open.
//
// Both a Song > Instruments (pool) row and a Library > Instruments row
// are more than just a label: any note-producing keystroke previews the
// row's own instrument directly (PlaybackControlEvent::PREVIEW_NOTE for a
// Library row, PREVIEW_POOL_NOTE for a pool row - the latter resolves the
// exact pool slot, generator overrides/custom Oscillator parameters
// included, rather than re-resolving a name), 'p' loops a Library >
// Rhythms row's own pattern (PREVIEW_RHYTHM/PREVIEW_STOP), 'a' stops
// whichever of these is currently sounding - none of this routed through
// any Track/buffer for a Library row, since nothing being previewed is
// part of the song yet - and Key::Enter commits a Library row for real:
// an instrument joins the active song's own instrument pool
// (Song::addInstrument()), a rhythm becomes a real Clip on whichever
// PercussionTrack its own target picker currently names (see
// openTargetPicker()'s own comment - 't' or a click opens it as a real
// floating plane over this one, a candidate picked by clicking it or
// Enter) - Song::addClip(). Key::Delete/Key::Backspace on a Track or pool
// Instruments row removes it outright - no Clone yet (that wants real
// undo scaffolding first, not a one-off here).
class OutlineView : public UIElement {
 public:
  // The focus level is still easing: the loop keeps drawing frames.
  bool isAnimating() const { return fades_.active() || focus_fade_drawn_; }

  // Shows a modal list (title, label and value of each entry, current index) and calls back with the chosen value.
  using Chooser = std::function<void(const std::string &, std::vector<std::pair<std::string, int>>, int, std::function<void(const int &)>)>;
  void setChooser(Chooser choose) { choose_ = std::move(choose); }

  OutlineView(cellui::Plane & parent) : UIElement(parent) {
    connections_.push_back(on<cellui::KeyDown>([this](const cellui::KeyDown & e, cellui::EventContext &) { return keyDown(e) ? cellui::Handled::yes : cellui::Handled::no; }));
    connections_.push_back(on<cellui::KeyUp>([this](const cellui::KeyUp & e, cellui::EventContext &) { return keyUp(e) ? cellui::Handled::yes : cellui::Handled::no; }));
    connections_.push_back(on<cellui::MouseDown>([this](const cellui::MouseDown & e, cellui::EventContext &) { return e.button == 1 && mouseDown(e.row, e.col) ? cellui::Handled::yes : cellui::Handled::no; }));
    connections_.push_back(on<cellui::MouseMove>([this](const cellui::MouseMove & e, cellui::EventContext &) { return (e.buttons & 1) && mouseDown(e.row, e.col) ? cellui::Handled::yes : cellui::Handled::no; }));
    connections_.push_back(on<cellui::MouseUp>([this](const cellui::MouseUp & e, cellui::EventContext &) { return e.button == 1 && mouseUp(e.row, e.col) ? cellui::Handled::yes : cellui::Handled::no; }));
    connections_.push_back(on<cellui::Wheel>([this](const cellui::Wheel & e, cellui::EventContext &) { return wheel(e) ? cellui::Handled::yes : cellui::Handled::no; }));
  }

  // The events, for the modal popup the app routes them to.
  bool keyDown(const cellui::KeyDown & e);
  bool keyUp(const cellui::KeyUp & e);
  bool mouseDown(int row, int col);
  bool mouseUp(int row, int col);
  bool wheel(const cellui::Wheel & e);

  bool render(const StyleProvider & styles, bool refresh, bool focused);
  // Closes the details popup - for when this panel stops being shown
  // (the popup is a separate plane that would otherwise stay up).
  void closeInfoPopup();
  // The screen the details popup is centered on.
  void setScreenSize(int rows, int cols) { screen_rows_ = rows; screen_cols_ = cols; }
  // Escape closes the details popup.
  bool wantsBareEscape() const override { return info_open_; }
  // The Info popup takes all input while it is open.
  bool isModal() const { return info_open_; }
  // Whether the view is still moving toward where it was scrolled to (on a
  // display that scrolls smoothly), so another frame is due.
  bool animating() const {
    return viewport_.animating() || (cursorOnOwnLayer() && new_cursor_row_ >= 0 && cursorInView() && cursor_y_ != cursorTargetY());
  }
  // The tree is a plane of its own (so it can scroll by parts of a row under
  // the heading and the button bar); this shows or hides it with the panel.
  void setShown(bool shown) {
    if (tree_plane_) tree_plane_->setVisible(shown);
  }

protected:
  void renderRow(const StyleProvider & styles, int row, bool cursor, bool focused);
  void renderTree(const StyleProvider & styles, bool focused);
  // Draws one data row on `plane` at `display_row`.
  void drawRow(const StyleProvider & styles, cellui::Plane & plane, int display_row, size_t data_row, bool cursor,
               bool focused);
  // Where the smooth-scrolling display keeps the cursor: a plane of its own
  // over the tree, easing to its row in the view. At an edge of the view the
  // target stays put while the content scrolls, so the cursor stays in place.
  bool cursorOnOwnLayer() const;
  double cursorTargetY() const;
  bool cursorInView() const {
    auto y = cursorTargetY();
    return y >= 0 && y <= std::max(0, treeRows() - 1);
  }
  void tickCursor(double seconds);
  void renderCursor(const StyleProvider & styles, bool focused);
  // The shared one-row title strip at the very top - static text (plus
  // the divider column, drawn here too since neither side of it changes
  // without a full refresh), only ever needs (re)drawing on one.
  void renderHeading(const StyleProvider & styles);
  // The fixed-width column to the right of the divider - see this
  // class's own header comment. Redrawn in full whenever the cursor moves
  // to a new row (not incrementally, unlike renderRow() above) - its
  // content depends on that row's own kind, not on any per-row diff worth
  // tracking.
  void renderButtonBar(const StyleProvider & styles);
  void renderInfoPopup(const StyleProvider & styles);

 private:
  // Common tail of Key::Up/DOWN/PGUP/PGDOWN - moves the cursor by
  // `delta` rows (clamped to data_'s own extent) and keeps it scrolled
  // into view.
  void moveCursorBy(int delta);
  // Makes data_ the rows now shown: the song's and the library's, less what a
  // collapsed heading hides.
  void buildRows();
  void applyCollapse();
  // Opens a closed heading or closes an open one (nothing for a row with no children).
  void toggleRow(int index);
  // The row's parent heading, or the row itself at the top.
  int parentOf(int index) const;
  // The scroll-wheel's own tail - moves the viewport by `delta` rows
  // without ever touching new_cursor_row_ (the selection), unlike
  // moveCursorBy() above - scrolling to look at more of the tree shouldn't
  // drag the current selection along with it. Clamped so the view can never
  // scroll past the point where the last row is already fully visible.
  void scrollBy(int delta);
  // States the tree's size to the viewport: its rows, and the widest row's
  // overhang as columns.
  void syncViewport();
  // Scrolls the tree sideways by `delta` columns, so a label wider than
  // the panel can be read; clamped to the widest label.
  void scrollColumnsBy(int delta);
  // The widest row's width.
  int widestRow() const;
  // The Details panel's own content for `row`, line by line - the single
  // source both renderButtonBar()/the details popup (drawing) and handleClick() (hit-
  // testing a click against whichever line it lands on) build from, so
  // the two can never show/dispatch different things for the same row.
  // Only the clickable button lines - the descriptive text is Markdown,
  // see infoMarkdown().
  std::vector<DetailsLine> buildDetailsLines(const outline_row_s & row) const;
  std::string libraryInstrumentName(const std::string & ref_name) const;
  // Key::Button1 - hit-tests the click against whichever of the tree/
  // Details panel it landed in (see this class's own header comment) and
  // either moves the cursor straight to the clicked row (tree side) or
  // runs whatever DetailsAction that Details line carries, if any (panel
  // side). Resolved on RELEASE, matching cellui::SpinBox's own click
  // convention - a press, or a drag while held, only shows what is
  // pressed; the release acts on it.
  bool handleClick(int screen_y, int screen_x, bool release);
  // What a click at the screen position lands on: a tree row (data_
  // index) or a button, or neither.
  struct ClickTarget {
    int data_row = -1;
    std::optional<DetailsAction> action;
    bool operator==(const ClickTarget & o) const { return data_row == o.data_row && action == o.action; }
  };
  ClickTarget hitTest(int screen_y, int screen_x) const;
  // The actual effect behind a DetailsAction - shared by handleClick()
  // above and every keyboard path that already triggers the same thing
  // (Key::Enter/Key::Delete/'p'/'a'/'t' in keyDown()), so a click and its
  // keyboard equivalent can never drift apart.
  void runDetailsAction(DetailsAction action);
  // Key::Enter on a Library > Instruments row - see this class's own
  // header comment. A no-op on any other row (delegates to
  // addSelectedLibraryRhythmToSong() for a Rhythms row instead).
  void addSelectedLibraryInstrumentToPool();
  // Key::Enter on a Library > Rhythms row - see this class's own header
  // comment. Targets resolveTargetTrackId()'s own current choice - an
  // existing PercussionTrack (root tracks only, matching this view's own
  // shallow Tracks listing) picked via the row's own inline target
  // picker, or a freshly created one if that resolves to
  // kNewTrackTargetId (the default with no existing PercussionTrack, or
  // an explicit "New track" pick) - and adds a new Clip there seeded from
  // the template's own hits. A no-op on any other row.
  void addSelectedLibraryRhythmToSong();
  // Every root PercussionTrack currently in data_ (TRACK rows only, not
  // the underlying Song - data_'s own labels are already the exact
  // "T<N> name" text the tree itself shows, so the picker's candidate
  // list reads identically) - resolveTargetTrackId()/openTargetPicker()'s
  // own shared source for "what can a rhythm clip target".
  std::vector<const outline_row_s *> compatibleTargetTrackRows() const;
  // The target-track picker's own current choice, re-resolved every call
  // rather than trusted at face value: selected_target_track_id_ might
  // name a track that's since been deleted (falls back the same way a
  // never-yet-chosen selection does) or kNewTrackTargetId explicitly
  // (passed straight through - always a valid choice). Falls back to the
  // first compatibleTargetTrackRows() entry, else kNewTrackTargetId if
  // there are none.
  int resolveTargetTrackId() const;
  // "New track" for kNewTrackTargetId, else whatever data_'s own TRACK row
  // for that id shows as its label - see compatibleTargetTrackRows()'s own
  // comment on why that's the exact text to reuse here.
  std::string targetTrackLabel(int track_id) const;
  // Asks for the target track in a modal list ("New track" last), made only
  // for the question.
  void openTargetPicker();
  // The chosen track id, kNewTrackTargetId for a fresh track.
  void applyTargetPickerSelection(int track_id);
  // Key::Delete/Key::Backspace on a Track or pool Instruments row - see
  // this class's own header comment. A no-op on any other row, and on a
  // song's own last remaining playable track (Song::removeTrack()'s floor).
  void deleteSelectedRow();

  // The target-track picker's own "create a fresh PercussionTrack instead
  // of using an existing one" choice - 0 is safe to use as a sentinel
  // since real track ids start at 1 (SongObject.cpp's own next_id).
  static constexpr int kNewTrackTargetId = 0;

  // A button in the bar under the tree: its row within the bar, column,
  // action, and "[Key] Label" text.
  struct ButtonPlacement { int row, x; DetailsAction action; std::string text; };
  // The cursor's row's buttons, packed left to right and wrapped; ones past
  // the bar's last row are dropped. A row with details text gets an extra
  // "[?] Info" button.
  std::vector<ButtonPlacement> placeButtons(const outline_row_s & row) const;
  // The details popup's Markdown for `row` - empty if it has none.
  std::string infoMarkdown(const outline_row_s & row) const;

  static constexpr int kButtonBarRows = 3;
  static constexpr int kInfoPopupWidth = 40;
  static constexpr int kColumnScrollStep = 2;
  static constexpr int kIndentPerLevel = 2;
  static constexpr int kChevronWidth = 2; // the chevron and the space after it
  // The one heading that starts closed: the library's instruments are hundreds.
  static constexpr const char * kCollapsedByDefault = "/Library/Instruments";
  // How many rows the scrollable tree gets, between the heading above and
  // the button bar below. Never negative.
  int treeRows() const;
  // How many tree rows the cursor is kept within, leaving room for the
  // bar overlaid on the bottom.
  int cursorRows() const;
  static constexpr int kTreeTop = 1; // the tree's first row, right below the heading
  // The rows the current row's buttons occupy (0 when it has none), and
  // the first of them: the bar sits over the tree's last rows.
  int buttonBarRows() const;
  int buttonBarTop() const { return getDim().first - buttonBarRows(); }

  // The headings opened or closed from how they start, by `outline_row_s::key`.
  std::set<std::string> toggled_;
  std::vector<struct outline_row_s> data_;
  int current_song_version_ = 0;
  bool current_focused_ = false;
  float focus_ = 0.0f;
  cellui::Fades fades_;
  bool focus_fade_drawn_ = false;
  // The tree's rows and columns: its offsets are the "new" scroll positions,
  // and what the last render drew is kept beside them.
  cellui::Viewport viewport_;
  static constexpr int kWheelRows = 1; // rows one wheel notch scrolls, before acceleration
  cellui::WheelAcceleration wheel_acceleration_;
  double current_shown_row_ = -1;
  int current_first_row_ = 0;  // the first data row the tree plane was drawn from
  int current_column_scroll_ = 0;
  double current_column_shown_ = 0;
  std::unique_ptr<cellui::Plane> tree_plane_;
  // The cursor's row in the view, a whole number except while it eases.
  double cursor_y_ = 0;
  // The cursor appears at its row instead of easing there (after a click).
  bool snap_cursor_ = false;
  double current_cursor_y_ = -1;
  std::chrono::steady_clock::time_point last_tick_ = std::chrono::steady_clock::now();
  // -1 until the panel is first focused or clicked: no row is
  // highlighted and no buttons show before that.
  int new_cursor_row_ = -1, current_cursor_row_ = -1;
  bool click_pending_ = false; // a click pressed here, not yet released
  ClickTarget pressed_; // what that click is holding down
  // The physical key id currently sounding a Library-instrument preview
  // note (see PlaybackControlEvent::PREVIEW_NOTE/PREVIEW_STOP's own
  // comment), or -1 when nothing is held - mirrors PatternEditor's own
  // active_keyboard_notes_, just monophonic (a browser previewing one
  // instrument at a time has no need for that map's real per-key
  // polyphony) and keyed by nothing but the key id, since there's no
  // note-column/track identity to remember alongside it here.
  int held_preview_key_ = -1;
  // The Library > Rhythms target-track picker's own choice (see
  // openTargetPicker()) - a single global preference, not per-rhythm:
  // "which track should Add to Song use" is one ongoing choice, not
  // something worth remembering separately per template. -1 means "never
  // explicitly chosen yet" (resolveTargetTrackId() then defaults to the
  // first compatibleTargetTrackRows() entry, or kNewTrackTargetId with
  // none); kNewTrackTargetId is itself a real, sticky choice once picked,
  // same as any other track id.
  int selected_target_track_id_ = -1;
  // Set whenever the Details panel's own content needs redrawing despite
  // neither render_all's own triggers nor the cursor moving - the target-
  // track picker committing a new choice, the one case of that today
  // (applyTargetPickerSelection()). Checked/cleared in render() the same
  // as cursor_changed.
  bool details_dirty_ = false;
  cellui::InfoDialog info_popup_;
  int screen_rows_ = 24, screen_cols_ = 80;
  std::vector<cellui::Connection> connections_;
  Chooser choose_;
  bool info_open_ = false;
};

#endif
