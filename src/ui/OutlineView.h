#ifndef _OUTLINEVIEW_H_
#define _OUTLINEVIEW_H_

#include <cellui/DragDrop.h>
#include <cellui/InfoDialog.h>
#include <cellui/InputDispatcher.h>
#include <cellui/InputEvents.h>
#include <functional>
#include <cellui/Signal.h>
#include "UIElement.h"
#include "../model/TrackType.h"

#include <chrono>
#include <memory>
#include <optional>
#include <vector>
#include <string>
#include <utility>

#include "StyleProvider.h"
#include <cellui/Tree.h>

class SongStructure;
class Track;

// What a row's own default action(s) - Key::Enter/Key::Delete, and what
// renderButtonBar() shows for it - target. SECTION covers every plain
// heading row (Song, Library, Tracks, a group name, ...), which has none.
enum class OutlineRowKind { SECTION,
                            TRACK,
                            POOL_INSTRUMENT,
                            LIBRARY_INSTRUMENT,
                            LIBRARY_RHYTHM,
                            ROUTING };

struct outline_row_s {
  int level = 0;
  TrackType type = TrackType::UNKNOWN;
  OutlineRowKind kind = OutlineRowKind::SECTION;
  std::string label;
  // ROUTING: the internal id of the track it is shown under; route_owner and
  // route_index say which routing it is (Song::getRoutings()).
  // TRACK: the track's own internal id (Song::removeTrack()'s own
  // argument). POOL_INSTRUMENT: its index into the instrument pool
  // (Song::removeInstrument()'s own argument). -1 for every other kind.
  int ref_id = -1;
  // LIBRARY_INSTRUMENT: the literal/taxonomy name InstrumentProvider::
  // tryGetByLiteralName()/resolvePath() can resolve back to a real
  // Instrument. LIBRARY_RHYTHM: a RhythmPatternLibrary.h entry's own name
  // (findRhythmPattern()). Empty for every other kind.
  std::string ref_name;
  int route_owner = -1, route_index = -1;
};

// What clicking a Details panel line does, if anything - see
// OutlineView::buildDetailsLines()/handleClick().
// TOGGLE_TARGET_PICKER opens/closes a Library > Rhythms row's own
// target-track picker - a real floating ncselector plane (see
// OutlineView::openTargetPicker()), not another Details panel line, so
// picking one of its candidates never reaches here at all.
enum class DetailsAction { DELETE,
                           ADD_EFFECT,
                           EFFECT_SETTINGS,
                           MOVE_UP,
                           MOVE_DOWN,
                           PROMOTE,
                           DEMOTE,
                           ADD_TO_SONG,
                           PREVIEW,
                           STOP,
                           TOGGLE_TARGET_PICKER,
                           TOGGLE_INFO,
                           ROUTINGS };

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
// The rest of the row's details (its description, hints) open in a modal
// dialog in the middle of the screen ('?', closed by '?', Ctrl-g, Escape or a
// click).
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
// Instruments row removes it outright, except that an effect is taken away
// from around its tracks, which stay.
//
// A row's actions are in its context menu (openContextMenu()); only the usual
// ones have a key of their own.
//
// Song > Tracks is the whole track tree: a group's or an effect's row has the
// tracks in it under it. "outline-add-effect" puts a chosen effect around the
// row's track (or group, or effect); "outline-move-up"/"-down" move a track or
// a pool instrument among its siblings, "outline-promote"/"-demote" a track
// out of and into a group or effect, with everything in it, as Emacs's org
// mode moves a subtree. The pointer drags the same rows: onto a group or an
// effect puts the track in it, onto any other track takes that one's place,
// onto the Tracks heading puts it last at the top. Each is one undo step.
class OutlineView : public UIElement {
 public:
  // The view or the cursor is still easing: the loop keeps drawing frames.
  bool isAnimating() const { return tree_.view().animating(); }

  // Shows a modal list (title, label and value of each entry, current index) and calls back with the chosen value.
  using Chooser = std::function<void(const std::string &, std::vector<std::pair<std::string, int>>, int, std::function<void(const int &)>)>;
  void setChooser(Chooser choose) { choose_ = std::move(choose); }
  // Opens the settings of the effect with the internal id it is given (UI::showEffectSettings()).
  using SettingsOpener = std::function<void(int)>;
  void setSettingsOpener(SettingsOpener open) { open_settings_ = std::move(open); }
  // Shows the routings of the track with the internal id it is given (UI::showRoutings()).
  void setRoutingsOpener(SettingsOpener open) { open_routings_ = std::move(open); }

  OutlineView(cellui::Plane & parent) : UIElement(parent), tree_(cellui::ChildOf{*this}) {
    tree_.setFocusable(false); // this element holds the focus and passes the keys on
    setCapsLockKey(true); // note-off in the preview
    defineCommands();
    tree_.setClosedByDefault({kCollapsedByDefault});
    connections_.push_back(tree_.activated.connect([this](int) {
      auto row = cursorRow();
      runDetailsAction(row && row->kind == OutlineRowKind::ROUTING ? DetailsAction::ROUTINGS : DetailsAction::ADD_TO_SONG);
    }));
    connections_.push_back(on<cellui::KeyDown>([this](const cellui::KeyDown & e, cellui::EventContext &) { return keyDown(e) ? cellui::Handled::yes : cellui::Handled::no; }));
    connections_.push_back(on<cellui::KeyUp>([this](const cellui::KeyUp & e, cellui::EventContext &) { return keyUp(e) ? cellui::Handled::yes : cellui::Handled::no; }));
    connections_.push_back(on<cellui::MouseDown>([this](const cellui::MouseDown & e, cellui::EventContext &) { return e.button == 1 && mouseDown(e.row, e.col) ? cellui::Handled::yes : cellui::Handled::no; }));
    connections_.push_back(on<cellui::MouseMove>([this](const cellui::MouseMove & e, cellui::EventContext &) { return (e.buttons & 1) && mouseDown(e.row, e.col) ? cellui::Handled::yes : cellui::Handled::no; }));
    connections_.push_back(on<cellui::MouseUp>([this](const cellui::MouseUp & e, cellui::EventContext &) { return e.button == 1 && mouseUp(e.row, e.col) ? cellui::Handled::yes : cellui::Handled::no; }));
    connectDragging();
    connections_.push_back(on<cellui::Wheel>([this](const cellui::Wheel & e, cellui::EventContext &) { return wheel(e) ? cellui::Handled::yes : cellui::Handled::no; }));
  }

  // The events, for the modal details dialog the app routes them to.
  bool keyDown(const cellui::KeyDown & e);
  bool keyUp(const cellui::KeyUp & e);
  bool mouseDown(int row, int col);
  bool mouseUp(int row, int col);
  bool wheel(const cellui::Wheel & e);

  bool render(const StyleProvider & styles, bool refresh, bool focused);
  // Closes the details dialog - for when this panel stops being shown
  // (the dialog is a separate plane that would otherwise stay up).
  void closeInfoDialog();
  // The screen the details dialog is centered on.
  void setScreenSize(int rows, int cols) { screen_rows_ = rows; screen_cols_ = cols; }
  // Escape closes the details dialog.
  bool wantsBareEscape() const override { return info_open_; }
  // The details dialog takes all input while it is open.
  bool isModal() const { return info_open_; }
  // Whether the view is still moving toward where it was scrolled to (on a
  // display that scrolls smoothly), so another frame is due.
  bool animating() const { return tree_.view().animating(); }
  // The tree is a plane of its own (so it can scroll by parts of a row under
  // the heading and the button bar); this shows or hides it with the panel.
  void setShown(bool shown) {
    tree_.setVisible(shown);
    if (overlay_) overlay_->setVisible(shown);
    if (bar_) bar_->setVisible(shown && buttonBarRows() > 0);
  }

 protected:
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
  void renderInfoDialog(const StyleProvider & styles);

 private:
  // Makes all_ the song's rows and the library's, and hands them to the tree.
  void buildRows();
  // The Details panel's own content for `row`, line by line - the single
  // source both renderButtonBar()/the details dialog (drawing) and handleClick() (hit-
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
  // side). Resolved on RELEASE, matching cellui::Spinner's own click
  // convention - a press, or a drag while held, only shows what is
  // pressed; the release acts on it.
  bool handleClick(int screen_y, int screen_x, bool release);
  // What a click at the screen position lands on: a tree row (data_
  // index) or a button, or neither.
  struct ClickTarget {
    std::optional<DetailsAction> action;
    bool operator==(const ClickTarget & o) const { return action == o.action; }
  };
  ClickTarget hitTest(int screen_y, int screen_x) const;
  // The actual effect behind a DetailsAction - shared by handleClick()
  // above and every keyboard path that already triggers the same thing
  // (Key::Enter/Key::Delete/'p'/'a'/'t' in keyDown()), so a click and its
  // keyboard equivalent can never drift apart.
  void runDetailsAction(DetailsAction action);
  // The outline's own commands and their keys; each one runs runDetailsAction().
  void defineCommands();
  // The key text of a button chip: the command's binding, or `fallback` where it has none.
  std::string keyChip(const std::string & command, const std::string & fallback) const;
  // Whether a key bound to a command is the command's here: p and t are note keys on instrument rows.
  bool commandKeyApplies(const cellui::KeyDown & e) const;
  // Key::Enter on a Library > Instruments row - see this class's own
  // header comment. A no-op on any other row (delegates to
  // addSelectedLibraryRhythmToSong() for a Rhythms row instead).
  void addSelectedLibraryInstrumentToPool();
  // Key::Enter on a Library > Rhythms row - see this class's own header
  // comment. Targets resolveTargetTrackId()'s own current choice - an
  // existing PercussionTrack picked via the row's own inline target
  // picker, or a freshly created one if that resolves to
  // kNewTrackTargetId (the default with no existing PercussionTrack, or
  // an explicit "New track" pick) - and adds a new Clip there seeded from
  // the template's own hits. A no-op on any other row.
  void addSelectedLibraryRhythmToSong();
  // Every PercussionTrack currently in data_ (TRACK rows only, not
  // the underlying Song - all_'s own labels are already the exact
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
  // "New track" for kNewTrackTargetId, else whatever all_'s own TRACK row
  // for that id shows as its label - see compatibleTargetTrackRows()'s own
  // comment on why that's the exact text to reuse here.
  std::string targetTrackLabel(int track_id) const;
  // Asks for an effect and puts it around the cursor's row's track.
  void openEffectPicker();
  // Asks the root for the menu of the cursor's row at a screen cell; false for a row with none.
  bool openContextMenu(int screen_y, int screen_x);
  void openContextMenuAtCursor();
  // The tree's text for a track, empty for no such row.
  std::string rowLabel(int track_id) const;
  // Moves the cursor's row's object by one place among its siblings.
  void moveSelectedRow(int delta);
  // A track out of its parent, to the place after it / into the group or effect just before it.
  void promoteSelectedRow();
  void demoteSelectedRow();
  // Puts the cursor on the row of `kind` with `ref_id`, opening what it is under.
  void selectRow(OutlineRowKind kind, int ref_id);
  void appendTrackRows(const Track & parent, const SongStructure & structure, int level);

  // The tree takes its own pointer events, so these see them first (capture) and turn a press that moves into a drag.
  void connectDragging();
  // The row in all_ at a screen position, or -1.
  int sourceRowAt(int screen_y, int screen_x) const;
  bool startRowDrag(const cellui::MouseMove & e);
  // Where in the track tree a drop on a row puts a track.
  struct TrackPlace {
    int parent_id, index;
  };
  std::optional<TrackPlace> trackDropPlace(int track_id, int source_row) const;
  bool acceptsDrop(const cellui::DragPayload & payload, int source_row) const;
  bool dragOver(const cellui::DragOver & e);
  bool drop(const cellui::Drop & e);
  void showDropTarget(int shown_row);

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
  // The details dialog's Markdown for `row` - empty if it has none.
  std::string infoMarkdown(const outline_row_s & row) const;

  static constexpr int kButtonBarRows = 3;
  static constexpr int kBarPadding = 1; // columns between the panel's border and its text
  static constexpr double kBarCornerRadius = 7.0, kBarBorderWidth = 1.0; // pixels at 96 dpi
  // The one heading that starts closed: the library's instruments are hundreds.
  static constexpr const char * kCollapsedByDefault = "/Library/Instruments";
  static constexpr int kInfoDialogWidth = 40;
  static constexpr int kMenuIndent = 4; // columns from the panel's edge to a menu opened from the keyboard
  // How many rows the scrollable tree gets, between the heading above and
  // the button bar below. Never negative.
  int treeRows() const;
  static constexpr int kTreeTop = 1; // the tree's first row, right below the heading
  // The rows the current row's buttons occupy (0 when it has none), and
  // the first of them: the bar sits over the tree's last rows.
  int buttonBarRows() const;
  int buttonBarTop() const { return getDim().first - buttonBarRows(); }

  // Every row, hidden or not; the tree's `sourceIndex()` says which one a shown row is.
  std::vector<struct outline_row_s> all_;
  // The cursor's row, or null before it is put anywhere.
  const outline_row_s * cursorRow() const {
    auto source = tree_.view().sourceIndex(tree_.cursor());
    return source >= 0 ? &all_[static_cast<size_t>(source)] : nullptr;
  }
  int current_song_version_ = 0;
  bool current_focused_ = false;
  bool panel_ready_ = false;
  // The tree: its rows, collapse state, cursor, scrolling and drawing.
  cellui::Tree tree_;
  // The heading and the button bar, a plane made after the tree's so it is drawn over it.
  std::unique_ptr<cellui::Plane> overlay_;
  std::unique_ptr<cellui::Plane> bar_; // the key-hint panel
  // The cursor row the last draw showed.
  int current_cursor_row_ = -1;
  int tree_area_rows_ = -1;
  bool click_pending_ = false; // a click pressed here, not yet released
  ClickTarget pressed_;        // the button that click is holding down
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
  cellui::InfoDialog info_dialog_;
  int screen_rows_ = 24, screen_cols_ = 80;
  // A press on a row that can be dragged, until it moves enough or is released.
  struct DragCandidate {
    int source_row;
    float y, x;
  };
  std::optional<DragCandidate> drag_candidate_;
  std::unique_ptr<cellui::DragGhost> ghost_;
  std::vector<cellui::Connection> connections_;
  Chooser choose_;
  SettingsOpener open_settings_;
  SettingsOpener open_routings_;
  bool info_open_ = false;
};

#endif
