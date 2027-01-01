#include "model/PitchGlideDuration.h"
#include "Glyphs.h"
#include "../playback/KeyboardNotes.h"
#include "PatternEditor.h"

#include "../model/ChordStack.h"
#include "../model/Hammer.h"
#include "NoteText.h"
#include "ContextMenu.h"
#include "LevelMeter.h"
#include "TrackNameEdit.h"

#include "../playback/InputEvent.h"
#include "../state/SongState.h"
#include "../Controller.h"
#include "../model/Tuning.h"
#include "../model/LeafTrack.h"
#include "../model/PatternGrid.h"
#include "../model/InstrumentTrack.h"
#include "../model/SampleTrack.h"
#include "../model/PercussionTrack.h"
#include "../model/Group.h"
#include "../playback/MidiEvent.h"
#include "../playback/MidiNoteInput.h"
#include "../playback/PlaybackControlEvent.h"
#include "../model/ArrangementOps.h"
#include "../model/Chords.h"
#include "../model/Clip.h"
#include "../util/Utf8.h"

#include "StyleProvider.h"
#include "ArrangementPatternSource.h"
#include <cellui/Scrollbar.h>
#include <cellui/KeyStroke.h>
#include "PatternScroll.h"

#include <string>
#include <random>
#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>
#include <fmt/core.h>
#include <fmt/format.h>

#include <iostream>

using namespace std;
using namespace fmt;

static SongScope songScopeOf(SelectionScope scope) {
  return scope == SelectionScope::SCENES ? SongScope::SCENES : SongScope::ARRANGEMENT;
}
// Track flattening moved to Song::getRootTrackIds() - shared with the
// Launchpad command-dispatch path (UI::handleLaunchpadButtonEvent), which
// needs the exact same addressable-track list/order to resolve a device's
// assigned track to a track_id, without PatternEditor being involved.

// The rows of a chord stack as one block of note columns, the children's side by side.
static PatternBlock copyStackBlock(const PatternGrid & grid, const ChordStack & stack, int row_lo, int row_hi) {
  PatternBlock block;
  for (int row = row_lo; row <= row_hi; row++) {
    PatternBlockCell cell;
    cell.notes.resize(static_cast<size_t>(stack.columns()));
    for (auto child : stack.children()) {
      auto part = copyPatternBlockNotes(grid, row, row, child, 0, stack.columnsOf(child) - 1);
      std::copy(part[0][0].notes.begin(), part[0][0].notes.end(), cell.notes.begin() + stack.firstColumn(child));
    }
    block.push_back({std::move(cell)});
  }
  return block;
}

static void clearStackBlock(PatternGrid & grid, const ChordStack & stack, int row_lo, int row_hi) {
  for (auto child : stack.children()) clearPatternBlockNotes(grid, row_lo, row_hi, child, 0, stack.columnsOf(child) - 1);
}

// A block of note columns written over a stack's columns; what reaches past them is left out.
static void pasteStackBlock(PatternGrid & grid, const ChordStack & stack, const PatternBlock & block, int num_rows, int target_row) {
  for (auto child : stack.children()) {
    const auto first = static_cast<size_t>(stack.firstColumn(child));
    PatternBlock part;
    for (auto & row : block) {
      PatternBlockCell cell;
      if (!row.empty() && row[0].notes.size() > first) {
        const auto last = std::min(row[0].notes.size(), first + static_cast<size_t>(stack.columnsOf(child)));
        cell.notes.assign(row[0].notes.begin() + static_cast<std::ptrdiff_t>(first), row[0].notes.begin() + static_cast<std::ptrdiff_t>(last));
      }
      part.push_back({std::move(cell)});
    }
    pastePatternBlockNotes(grid, part, num_rows, target_row, child, 0);
  }
}

PatternEditor::PatternEditor(cellui::Plane & parent)
    : UIElement(parent),
      arrangement_source_(std::make_unique<ArrangementPatternSource>(getController())),
      scene_source_(std::make_unique<ScenePatternSource>(getController())) {
  scene_source_->setClock([this] { return uiNow(); });
  source_ = arrangement_source_.get();
  setCapsLockKey(true); // note-off
  auto handled = [](bool taken) { return taken ? cellui::Handled::yes : cellui::Handled::no; };
  connections_.push_back(on<cellui::KeyDown>([this, handled](const cellui::KeyDown & e, cellui::EventContext &) { return handled(keyDown(e)); }));
  connections_.push_back(on<cellui::KeyUp>([this, handled](const cellui::KeyUp & e, cellui::EventContext &) { return handled(keyUp(e)); }));
  connections_.push_back(on<cellui::MouseDown>([this, handled](const cellui::MouseDown & e, cellui::EventContext &) { return handled(mouseDown(e)); }));
  connections_.push_back(on<cellui::MouseMove>([this, handled](const cellui::MouseMove & e, cellui::EventContext &) { return handled(mouseMove(e)); }));
  connections_.push_back(on<cellui::MouseUp>([this, handled](const cellui::MouseUp & e, cellui::EventContext &) { return handled(mouseUp(e)); }));
  connections_.push_back(on<cellui::Leave>([this](const cellui::Leave &, cellui::EventContext &) {
    setHoveredHeading(-1);
    return cellui::Handled::no;
  }));
  connections_.push_back(on<cellui::Wheel>([this, handled](const cellui::Wheel & e, cellui::EventContext &) { return handled(wheel(e)); }));
  // Whichever buffer is already active by construction time (main.cpp
  // always opens/creates one before the UI itself exists) - without this,
  // handleBufferChanged()'s first real call would have nothing to compare
  // against and would skip saving this buffer's own accumulated state
  // (see that method's own comment) the first time the user ever switches
  // away from it.
  last_active_song_ = &getController().getSong();
  last_active_buffer_name_ = getController().getCurrentSongName();

  // getPlane().setScrolling(true);

  // Emacs-style commands, dispatched centrally via UIElement::dispatchCommand
  // (see keyDown() below). Each lambda re-fetches song/info/track_ids
  // itself, exactly like the code that used to run inline here did on every
  // call - none of this is cached across calls, so there's no staleness risk
  // from moving it into a constructor-time closure.

  commands_.define(cellui::Command{"set-mark"}, [this]() {
    if (refusedOnMaster()) return;
    setMarkAtPoint();
    getController().log("Mark set");
  });

  // Emacs's own C-x C-x: swaps mark and point, keeping the region's two
  // endpoints exactly the same (just relabeled) and the mark active, so a
  // second press swaps right back. Requires a real mark, unlike kill-region/
  // transpose-region-*'s degenerate no-mark fallback (getEffectiveSelectionBounds) -
  // there's no point exchanging point with itself. selection_start_pattern_
  // is left untouched: render() already clears the mark the instant it and
  // the cursor land in different patterns (see its own pattern-boundary
  // check), so a live mark and point are always in the same pattern already.
  // Bound from UI, not here (see UI.cpp's own "exchange-point-and-mark"
  // definition) - the C-x prefix itself is recognized at that level.
  commands_.define(cellui::Command{"exchange-point-and-mark"}, [this]() {
    if (!selection_active_) {
      getController().log("No mark set");
      return;
    }
    auto old_point_row = source_->cursor().row;
    auto old_point_track = current_cursor.track;
    auto old_point_col = current_cursor.col;
    auto old_point_scope = current_cursor.scope;

    source_->moveCursor(selection_start_row_ - old_point_row);
    new_cursor.track = selection_start_track_;
    new_cursor.col = selection_start_col_;
    new_cursor.subcol = 0;
    new_cursor.scope = selection_start_scope_;

    selection_start_row_ = old_point_row;
    selection_start_track_ = old_point_track;
    selection_start_col_ = old_point_col;
    selection_start_scope_ = old_point_scope;
    const int old_point_group = group_id_;
    selectGroup(selection_start_group_);
    selection_start_group_ = old_point_group;

    getController().log("Mark and point exchanged");
  });

  // Both commands below always have a region to act on, even with no mark
  // active: it degenerates to the single note the cursor is currently on
  // (see getEffectiveSelectionBounds) - there's no "No selection" case.
  commands_.define(cellui::Command{"kill-region"}, [this]() {
    if (refusedOnMaster()) return;
    if (whole_song_) {
      getController().log("Not supported for the whole song");
      return;
    }
    auto & song = getController().getSong();
    Song::Edit edit(song, "kill region");
    auto point = source_->cursor();
    auto track_ids = trackIds(song);
    auto grid = source_->editGrid(selectionAnchor(), false);
    auto locator_base = source_->locatorRow({ point.block, 0 });

    auto b = getEffectiveSelectionBounds(song, track_ids);
    clipboard_.scope = b.scope;
    if (b.scope == SelectionScope::STACK) {
      if (auto stack = ChordStack::of(song, group_id_)) {
        copyStackToClipboard(*grid, *stack, track_ids, b.row_lo, b.row_hi);
        clearStackBlock(*grid, *stack, b.row_lo, b.row_hi);
      }
    } else if (b.scope == SelectionScope::TRACK) {
      clipboard_.cells = copyPatternBlock(*grid, b.row_lo, b.row_hi, track_ids, b.track_lo, b.track_hi);
      clipboard_.commands.clear();
      clipboard_.locators.clear();
      clipboard_.track_tunings = tuningsForTrackRange(song, track_ids, b.track_lo, b.track_hi);
      clearPatternBlock(*grid, b.row_lo, b.row_hi, track_ids, b.track_lo, b.track_hi);
    } else if (b.scope == SelectionScope::NOTE_COLUMN) {
      auto track_id = track_ids[static_cast<size_t>(b.track_lo)];
      clipboard_.cells = copyPatternBlockNotes(*grid, b.row_lo, b.row_hi, track_id, b.note_lo, b.note_hi);
      clipboard_.commands.clear();
      clipboard_.locators.clear();
      clipboard_.track_tunings = tuningsForTrackRange(song, track_ids, b.track_lo, b.track_lo);
      clearPatternBlockNotes(*grid, b.row_lo, b.row_hi, track_id, b.note_lo, b.note_hi);
    } else if (b.scope == SelectionScope::COMMAND) {
      auto track_id = track_ids[static_cast<size_t>(b.track_lo)];
      clipboard_.commands = copyPatternBlockCommand(*grid, b.row_lo, b.row_hi, track_id);
      clipboard_.cells.clear();
      clipboard_.locators.clear();
      clipboard_.track_tunings.clear(); // Command has no tuning-dependent semantics
      clearPatternBlockCommand(*grid, b.row_lo, b.row_hi, track_id);
    } else if (b.scope == SelectionScope::LOCATOR) {
      clipboard_.locators = locator_base ? copyPatternBlockLocators(song, *locator_base, b.row_lo, b.row_hi) : std::vector<std::string>();
      clipboard_.cells.clear();
      clipboard_.commands.clear();
      clipboard_.track_tunings.clear(); // not track-scoped at all
      if (locator_base) clearPatternBlockLocators(song, *locator_base, b.row_lo, b.row_hi);
    } else { // EVERYTHING - every track (TRACK's own PatternBlock capture)
      // plus the locator (LOCATOR's own capture), both at once - see
      // ClipboardEntry.h's own comment.
      clipboard_.cells = copyPatternBlock(*grid, b.row_lo, b.row_hi, track_ids, b.track_lo, b.track_hi);
      clipboard_.commands.clear();
      clipboard_.locators = locator_base ? copyPatternBlockLocators(song, *locator_base, b.row_lo, b.row_hi) : std::vector<std::string>();
      clipboard_.track_tunings = tuningsForTrackRange(song, track_ids, b.track_lo, b.track_hi);
      clearPatternBlock(*grid, b.row_lo, b.row_hi, track_ids, b.track_lo, b.track_hi);
      if (locator_base) clearPatternBlockLocators(song, *locator_base, b.row_lo, b.row_hi);
    }
    setSelectionActive(false);
    // move point to the start of the killed region, matching Emacs
    // kill-region, so an immediate yank restores it exactly in place
    source_->moveCursor(b.row_lo - point.row);
    if (b.scope != SelectionScope::STACK) new_cursor.track = b.track_lo; // a group keeps its place
    if (b.scope == SelectionScope::TRACK || b.scope == SelectionScope::EVERYTHING) {
      // Only reset to the first column for a whole-track (or whole-row)
      // kill; a narrower kill (one or more note columns, or just the
      // command) should leave the cursor on the column it was already on,
      // not jump back to 0. EVERYTHING also needs its scope reset off
      // LOCATOR explicitly - point may have been sitting on the
      // locator slot (track/col pinned to the last track's last column
      // regardless - see GridPosition::scope's own comment), and the kill
      // just cleared it - landing back at (track 0, col 0) on the grid,
      // like TRACK, reads as the more useful "start of the killed region"
      // than staying parked on the now-empty locator.
      new_cursor.col = new_cursor.subcol = 0;
      new_cursor.scope = SelectionScope::NOTE_COLUMN;
    } else if (b.scope == SelectionScope::NOTE_COLUMN) {
      // Killing the track's last remaining voice can shrink its note-column
      // count (num_subtracks_ is derived from the widest row left in the
      // pattern). A raw index-bounds check isn't enough here: the old
      // index can still be "in range" of the narrower layout while meaning
      // something entirely different now (getNoteNumber() mechanically
      // extrapolates past the end the same way it does for the effect
      // column, so a stale index can silently resolve to the effect
      // column instead of clamping) - check via note number instead, and
      // snap to the corresponding sub-column of the last remaining voice.
      auto new_track_info = getTrackInfoFor(song, track_ids[static_cast<size_t>(b.track_lo)]);
      auto new_max_note = max(new_track_info.num_subtracks_ - 1, 0);
      if (new_track_info.getNoteNumber(new_cursor.col) > new_max_note) {
        auto n = (new_track_info.has_note_column_ ? 1 : 0) + new_track_info.num_velocity_columns_ +
          (new_track_info.has_delay_column_ ? 1 : 0) + (new_track_info.has_local_fx_column_ ? 1 : 0);
        new_cursor.col = new_max_note * n;
        new_cursor.subcol = 0;
      }
    }
    // SelectionScope::COMMAND: clearing a Command never changes note-column
    // layout, so the cursor (already on the effect column) needs no snap.
    // LOCATOR: same reasoning - clearing locator text never touches
    // track/note-column layout at all, and the cursor is already parked on
    // the locator slot (track/col pinned to the last track's last
    // column - see GridPosition::scope's own comment).
    getController().log("Region killed");
  });

  commands_.define(cellui::Command{"kill-ring-save"}, [this]() {
    if (refusedOnMaster()) return;
    if (whole_song_) {
      getController().log("Not supported for the whole song");
      return;
    }
    auto & song = getController().getSong();
    auto point = source_->cursor();
    auto track_ids = trackIds(song);
    auto grid = source_->readGrid(selectionAnchor());
    auto locator_base = source_->locatorRow({ point.block, 0 });

    auto b = getEffectiveSelectionBounds(song, track_ids);
    clipboard_.scope = b.scope;
    if (b.scope == SelectionScope::STACK) {
      if (auto stack = ChordStack::of(song, group_id_)) copyStackToClipboard(*grid, *stack, track_ids, b.row_lo, b.row_hi);
    } else if (b.scope == SelectionScope::TRACK) {
      clipboard_.cells = copyPatternBlock(*grid, b.row_lo, b.row_hi, track_ids, b.track_lo, b.track_hi);
      clipboard_.commands.clear();
      clipboard_.locators.clear();
      clipboard_.track_tunings = tuningsForTrackRange(song, track_ids, b.track_lo, b.track_hi);
    } else if (b.scope == SelectionScope::NOTE_COLUMN) {
      clipboard_.cells = copyPatternBlockNotes(*grid, b.row_lo, b.row_hi, track_ids[static_cast<size_t>(b.track_lo)], b.note_lo, b.note_hi);
      clipboard_.commands.clear();
      clipboard_.locators.clear();
      clipboard_.track_tunings = tuningsForTrackRange(song, track_ids, b.track_lo, b.track_lo);
    } else if (b.scope == SelectionScope::COMMAND) {
      clipboard_.commands = copyPatternBlockCommand(*grid, b.row_lo, b.row_hi, track_ids[static_cast<size_t>(b.track_lo)]);
      clipboard_.cells.clear();
      clipboard_.locators.clear();
      clipboard_.track_tunings.clear();
    } else if (b.scope == SelectionScope::LOCATOR) {
      clipboard_.locators = locator_base ? copyPatternBlockLocators(song, *locator_base, b.row_lo, b.row_hi) : std::vector<std::string>();
      clipboard_.cells.clear();
      clipboard_.commands.clear();
      clipboard_.track_tunings.clear();
    } else { // EVERYTHING - see kill-region's own comment.
      clipboard_.cells = copyPatternBlock(*grid, b.row_lo, b.row_hi, track_ids, b.track_lo, b.track_hi);
      clipboard_.commands.clear();
      clipboard_.locators = locator_base ? copyPatternBlockLocators(song, *locator_base, b.row_lo, b.row_hi) : std::vector<std::string>();
      clipboard_.track_tunings = tuningsForTrackRange(song, track_ids, b.track_lo, b.track_hi);
    }
    setSelectionActive(false);
    getController().log("Region copied");
  });

  // Named after Emacs's own register commands (copy-to-register/
  // insert-register) rather than the kill-ring/yank family above - a
  // clip is persistent, repeatedly-retrievable stored content, unlike
  // the kill ring's single transient slot. No keybinding yet (M-x only)
  // - candidate shortcut still TBD.
  commands_.define(cellui::Command{"copy-to-clip"}, [this]() { copyToClip(); });

  commands_.define(cellui::Command{"yank"}, [this]() {
    if (refusedOnMaster()) return;
    bool clipboard_empty = clipboard_.scope == SelectionScope::COMMAND ? clipboard_.commands.empty() :
      clipboard_.scope == SelectionScope::LOCATOR ? clipboard_.locators.empty() :
      clipboard_.cells.empty();
    if (!clipboard_empty) {
      auto & song = getController().getSong();
      auto point = source_->cursor();
      auto track_ids = trackIds(song);

      // A note value means a different pitch under another tuning: notes
      // copied from a track in another pitched tuning (another song's) move
      // to the nearest step by pitch (convertBlockTuning()). A percussion
      // note has no pitch, so a paste mixing percussion and pitched tracks
      // is refused whole rather than reinterpreted. COMMAND/LOCATOR carry
      // no notes (track_tunings is empty for them).
      // EVERYTHING always targets track 0 (see its own paste branch
      // below); every other scope targets current_cursor.track.
      auto stack = ChordStack::of(song, group_id_);
      if (stack && (clipboard_.scope == SelectionScope::TRACK || clipboard_.scope == SelectionScope::COMMAND)) {
        getController().log("A group takes the notes of a chord stack only: yank this in a track");
        return;
      }
      auto target_track_start = clipboard_.scope == SelectionScope::EVERYTHING ? 0 : current_cursor.track;
      if (stack && clipboard_.scope == SelectionScope::NOTE_COLUMN) {
        auto lead = std::find(track_ids.begin(), track_ids.end(), stack->children().front());
        target_track_start = static_cast<int>(lead - track_ids.begin());
      }
      auto cells = clipboard_.cells;
      int converted_tracks = 0;
      for (size_t offset = 0; offset < clipboard_.track_tunings.size(); offset++) {
        auto dest_index = target_track_start + static_cast<int>(offset);
        if (dest_index < 0 || dest_index >= static_cast<int>(track_ids.size())) continue; // pastePatternBlock() clips this away too
        auto * dest_track = song.getMasterTrack().getChildByInternalId(track_ids[static_cast<size_t>(dest_index)]);
        auto dest_tuning = dest_track ? song.getTuningForTrack(*dest_track) : song.getTuning();
        auto source_tuning = clipboard_.track_tunings[offset];
        if (dest_tuning == source_tuning) continue;
        if (dest_tuning == Tuning::PERCUSSION || source_tuning == Tuning::PERCUSSION) {
          getController().log("Cannot paste: incompatible tuning");
          return;
        }
        convertBlockTuning(cells, offset, source_tuning, dest_tuning);
        converted_tracks++;
      }

      // yank writes, so it may create the block's storage.
      Song::Edit edit(song, "yank");
      auto grid = source_->editGrid(point, true);
      auto locator_base = source_->locatorRow({ point.block, 0 });
      auto context_length = source_->blockLength(point.block);
      if (clipboard_.scope == SelectionScope::TRACK) {
        pastePatternBlock(*grid, cells, context_length, point.row, track_ids, current_cursor.track);
      } else if (stack && clipboard_.scope == SelectionScope::NOTE_COLUMN) {
        pasteStackBlock(*grid, *stack, cells, context_length, point.row);
        ensureColumns(group_id_, 0);
      } else if (clipboard_.scope == SelectionScope::NOTE_COLUMN) {
        auto track_id = track_ids[static_cast<size_t>(current_cursor.track)];
        auto track_info = getTrackInfoFor(song, track_id);
        auto target_note = clamp(anchorNote(track_info, current_cursor.col), 0, max(track_info.num_subtracks_ - 1, 0));
        pastePatternBlockNotes(*grid, cells, context_length, point.row, track_id, target_note);
      } else if (clipboard_.scope == SelectionScope::COMMAND) {
        auto track_id = track_ids[static_cast<size_t>(current_cursor.track)];
        pastePatternBlockCommand(*grid, clipboard_.commands, context_length, point.row, track_id);
      } else if (clipboard_.scope == SelectionScope::LOCATOR) {
        // Row-keyed only, no track involved at all.
        if (locator_base) pastePatternBlockLocators(song, *locator_base, clipboard_.locators, context_length, point.row);
      } else { // EVERYTHING - cells always cover every track (that's what
        // "every track, and the locator" means - see
        // getEffectiveSelectionBounds()), so unlike TRACK's own paste this
        // always targets track 0 rather than current_cursor.track: there's
        // no sense in which a whole-row block gets "shifted" to start at a
        // different track, only the row can move.
        pastePatternBlock(*grid, cells, context_length, point.row, track_ids, 0);
        if (locator_base) pastePatternBlockLocators(song, *locator_base, clipboard_.locators, context_length, point.row);
      }
      getController().log(converted_tracks > 0 ? fmt::format("Yanked, converted to {}-EDO", edoStepsFor(song.getTuning())) : "Yanked");
    } else {
      getController().log("Clipboard empty");
    }
  });

  commands_.define(cellui::Command{"clear-cell"}, [this]() { clearAtCursor(false, false); });
  commands_.define(cellui::Command{"clear-cursor"}, [this]() { clearAtCursor(true, false); });
  commands_.define(cellui::Command{"clear-cell-backward"}, [this]() { clearAtCursor(false, true); });
  commands_.define(cellui::Command{"clear-cursor-backward"}, [this]() { clearAtCursor(true, true); });
  commands_.define(cellui::Command{"insert-row"}, [this]() { shiftAtCursor(true, false); });
  commands_.define(cellui::Command{"remove-row"}, [this]() { shiftAtCursor(false, false); });
  commands_.define(cellui::Command{"insert-column-cell"}, [this]() { shiftAtCursor(true, true); });
  commands_.define(cellui::Command{"remove-column-cell"}, [this]() { shiftAtCursor(false, true); });

  // Cut the current track's row in place, keeping a clipboard copy.
  commands_.define(cellui::Command{"kill-row"}, [this]() {
    if (refusedOnMaster()) return;
    auto & song = getController().getSong();
    auto track_ids = trackIds(song);
    if (current_cursor.track < 0 || current_cursor.track >= static_cast<int>(track_ids.size())) return;
    auto point = source_->cursor();
    int row = point.row;

    Song::Edit edit(song, "cut row");
    if (auto stack = ChordStack::of(song, group_id_)) {
      bool stopped = false;
      for (auto child : stack->children()) stopped = source_->stopInstance(child, point) || stopped;
      if (stopped) {
        getController().log("Clip stopped");
        return;
      }
      auto grid = source_->editGrid(point, false);
      copyStackToClipboard(*grid, *stack, track_ids, row, row);
      clearStackBlock(*grid, *stack, row, row);
      getController().log("Row killed");
      return;
    }
    // A placed clip's row is stopped, never cut from the pattern its instances share.
    if (source_->stopInstance(track_ids[static_cast<size_t>(current_cursor.track)], point)) {
      getController().log("Clip stopped");
      return;
    }
    auto grid = source_->editGrid(point, false);
    clipboard_.scope = SelectionScope::TRACK;
    clipboard_.cells = copyPatternBlock(*grid, row, row, track_ids, current_cursor.track, current_cursor.track);
    clipboard_.commands.clear();
    clipboard_.locators.clear();
    clipboard_.track_tunings = tuningsForTrackRange(song, track_ids, current_cursor.track, current_cursor.track);

    clearPatternBlock(*grid, row, row, track_ids, current_cursor.track, current_cursor.track);
    getController().log("Row killed");
  });

  commands_.define(cellui::Command{"toggle-edit-arm"}, [this]() {
    // On the terminal an Escape's own toggle is said once the Escape is known to stand alone.
    arm_toggled_by_escape_ = last_key_was_escape_ && keymapProfile() == cellui::KeymapProfile::TERMINAL;
    setEditArmed(!isEditArmed(), !arm_toggled_by_escape_);
  });
  commands_.define(cellui::Command{"keyboard-quit"}, [this]() {
    if (whole_song_) {
      whole_song_ = false;
      getController().log("Selection cancelled");
    } else if (selection_active_) {
      setSelectionActive(false);
      getController().log("Mark deactivated");
    } else if (last_key_was_escape_) {
      // Escape with nothing to cancel arms (the desktop keymap's key for it).
      commands_.execute("toggle-edit-arm");
    }
  });

  // Unlike kill-region/kill-ring-save, transpose isn't destructive, so it
  // never clears the mark - repeated presses keep transposing the same
  // region. With no mark active, the region degenerates to the single
  // note under the cursor (see getEffectiveSelectionBounds) - to transpose
  // the whole pattern, select all of it first.
  commands_.define(cellui::Command{"transpose-region-up"}, [this]() {
    if (refusedOnMaster()) return;
    auto & song = getController().getSong();
    Song::Edit edit(song, "transpose region up");
    auto grid = source_->editGrid(selectionAnchor(), false);
    auto track_ids = trackIds(song);

    // A percussion or drum-machine track's Note::getValue() selects which
    // drum sound plays (a MIDI key), not a pitch - transposing it would
    // silently swap to a different, unrelated drum instead of
    // "transposing" anything, so it's excluded rather than shifted.
    auto is_percussion = [&song](int track_id) {
      auto * track = song.getMasterTrack().getChildByInternalId(track_id);
      return track && song.getTuningForTrack(*track) == Tuning::PERCUSSION;
    };

    auto b = getEffectiveSelectionBounds(song, track_ids);
    if (isWholeSong(b.scope)) {
      transposeSong(song, songScopeOf(b.scope), true);
    } else if (b.scope == SelectionScope::STACK) {
      if (auto stack = ChordStack::of(song, group_id_)) {
        for (auto child : stack->children()) transposePatternBlockNotes(*grid, b.row_lo, b.row_hi, child, 0, stack->columnsOf(child) - 1, true, is_percussion(child));
      }
    } else if (b.scope == SelectionScope::TRACK) {
      transposePatternBlock(*grid, b.row_lo, b.row_hi, track_ids, b.track_lo, b.track_hi, true, is_percussion);
    } else if (b.scope == SelectionScope::NOTE_COLUMN) {
      auto track_id = track_ids[static_cast<size_t>(b.track_lo)];
      transposePatternBlockNotes(*grid, b.row_lo, b.row_hi, track_id, b.note_lo, b.note_hi, true, is_percussion(track_id));
    }
    // SelectionScope::COMMAND/LOCATOR: nothing to transpose - Command.h
    // and a locator's name both have no numeric/transposable
    // semantics. EVERYTHING: deliberately left alone too, even though its
    // PatternBlock half does have transposable notes - see
    // SelectionScope.h's own comment on why.
  });

  commands_.define(cellui::Command{"transpose-region-down"}, [this]() {
    if (refusedOnMaster()) return;
    auto & song = getController().getSong();
    Song::Edit edit(song, "transpose region down");
    auto grid = source_->editGrid(selectionAnchor(), false);
    auto track_ids = trackIds(song);

    // See transpose-region-up's own comment.
    auto is_percussion = [&song](int track_id) {
      auto * track = song.getMasterTrack().getChildByInternalId(track_id);
      return track && song.getTuningForTrack(*track) == Tuning::PERCUSSION;
    };

    auto b = getEffectiveSelectionBounds(song, track_ids);
    if (isWholeSong(b.scope)) {
      transposeSong(song, songScopeOf(b.scope), false);
    } else if (b.scope == SelectionScope::STACK) {
      if (auto stack = ChordStack::of(song, group_id_)) {
        for (auto child : stack->children()) transposePatternBlockNotes(*grid, b.row_lo, b.row_hi, child, 0, stack->columnsOf(child) - 1, false, is_percussion(child));
      }
    } else if (b.scope == SelectionScope::TRACK) {
      transposePatternBlock(*grid, b.row_lo, b.row_hi, track_ids, b.track_lo, b.track_hi, false, is_percussion);
    } else if (b.scope == SelectionScope::NOTE_COLUMN) {
      auto track_id = track_ids[static_cast<size_t>(b.track_lo)];
      transposePatternBlockNotes(*grid, b.row_lo, b.row_hi, track_id, b.note_lo, b.note_hi, false, is_percussion(track_id));
    }
    // SelectionScope::COMMAND: nothing to transpose - Command.h has no
    // numeric/transposable semantics. LOCATOR/EVERYTHING: same - no
    // transposable content once the locator is involved at all.
  });

  // Randomizes velocity and delay of the effective region's notes, so
  // like transpose it never clears the mark. Every press draws fresh
  // values, so there's nothing to keep reproducible.
  commands_.define(cellui::Command{"humanize-region"}, [this]() {
    if (refusedOnMaster()) return;
    auto & song = getController().getSong();
    Song::Edit edit(song, "humanize region");
    auto grid = source_->editGrid(selectionAnchor(), false);
    auto track_ids = trackIds(song);
    static NoiseGenerator rng{std::random_device{}()};

    auto b = getEffectiveSelectionBounds(song, track_ids);
    if (isWholeSong(b.scope)) {
      humanizeSong(song, songScopeOf(b.scope), HumanizeAmount(), rng);
    } else if (b.scope == SelectionScope::STACK) {
      if (auto stack = ChordStack::of(song, group_id_)) {
        for (auto child : stack->children()) humanizePatternBlockNotes(*grid, b.row_lo, b.row_hi, child, 0, stack->columnsOf(child) - 1, HumanizeAmount(), rng);
      }
    } else if (b.scope == SelectionScope::TRACK) {
      humanizePatternBlock(*grid, b.row_lo, b.row_hi, track_ids, b.track_lo, b.track_hi, HumanizeAmount(), rng);
    } else if (b.scope == SelectionScope::NOTE_COLUMN) {
      auto track_id = track_ids[static_cast<size_t>(b.track_lo)];
      humanizePatternBlockNotes(*grid, b.row_lo, b.row_hi, track_id, b.note_lo, b.note_hi, HumanizeAmount(), rng);
    }
    // COMMAND/LOCATOR/EVERYTHING: no notes to humanize, same as transpose.
  });

  // The whole song at once: no mark involved, and it ends as soon as the
  // cursor moves (render()). Emacs's own mark-whole-buffer - a buffer is a
  // song here.
  commands_.define(cellui::Command{"mark-whole-buffer"}, [this]() {
    setSelectionActive(false);
    whole_song_ = true;
    whole_song_anchor_ = wholeSongAnchorNow();
    getController().log(isLiveMode() ? "All scenes selected" : "Whole arrangement selected");
  });

  // Gives every pitched note in the region its just-intonation correction
  // (JustIntonation.h), measured from the song's key. Like transpose it
  // never clears the mark, and it can be run again at any time: each run
  // replaces the earlier corrections. A note's other fx is replaced.
  commands_.define(cellui::Command{"apply-just-intonation-region"}, [this]() {
    if (refusedOnMaster()) return;
    auto & song = getController().getSong();
    if (intonationContextOf(song).scale.empty()) {
      getController().log(song.getScale() == Scale::NONE ? "No scale, so no gamut: nothing tuned"
                                                         : "The " + scaleLabel(song.getScale()) + " scale has no gamut here: nothing tuned");
      return;
    }
    Song::Edit edit(song, "apply just intonation");
    auto grid = source_->editGrid(selectionAnchor(), false);
    auto track_ids = trackIds(song);
    auto is_percussion = [&song](int track_id) {
      auto * track = song.getMasterTrack().getChildByInternalId(track_id);
      return track && song.getTuningForTrack(*track) == Tuning::PERCUSSION;
    };
    auto intonation = intonationContextOf(song);

    TuningSummary summary;
    auto b = getEffectiveSelectionBounds(song, track_ids);
    if (isWholeSong(b.scope)) {
      summary = applyJustIntonationToSong(song, songScopeOf(b.scope));
    } else if (b.scope == SelectionScope::STACK) {
      if (auto stack = ChordStack::of(song, group_id_)) {
        for (auto child : stack->children()) {
          auto part = applyJustIntonationBlockNotes(*grid, b.row_lo, b.row_hi, child, 0, stack->columnsOf(child) - 1, intonation, is_percussion(child));
          summary.notes += part.notes;
          summary.replaced += part.replaced;
          summary.untuned += part.untuned;
        }
      }
    } else if (b.scope == SelectionScope::TRACK) {
      summary = applyJustIntonationBlock(*grid, b.row_lo, b.row_hi, track_ids, b.track_lo, b.track_hi, intonation, is_percussion);
    } else if (b.scope == SelectionScope::NOTE_COLUMN) {
      auto track_id = track_ids[static_cast<size_t>(b.track_lo)];
      summary = applyJustIntonationBlockNotes(*grid, b.row_lo, b.row_hi, track_id, b.note_lo, b.note_hi, intonation, is_percussion(track_id));
    }
    // COMMAND/LOCATOR/EVERYTHING: no notes to tune, same as transpose.
    auto text = "Tuned " + std::to_string(summary.notes) + (summary.notes == 1 ? " note" : " notes");
    if (summary.replaced > 0) text += ", replaced the fx of " + std::to_string(summary.replaced);
    if (summary.untuned > 0) text += ", left " + std::to_string(summary.untuned) + (summary.untuned == 1 ? " note" : " notes") + " untuned (correction over 255 cents)";
    getController().log(text);
  });

  // Takes the tuning correction off every note in the region, whatever put
  // it there.
  commands_.define(cellui::Command{"clear-tuning-correction-region"}, [this]() {
    if (refusedOnMaster()) return;
    auto & song = getController().getSong();
    Song::Edit edit(song, "clear tuning corrections");
    auto grid = source_->editGrid(selectionAnchor(), false);
    auto track_ids = trackIds(song);

    int cleared = 0;
    auto b = getEffectiveSelectionBounds(song, track_ids);
    if (isWholeSong(b.scope)) {
      cleared = clearTuningCorrectionsInSong(song, songScopeOf(b.scope));
    } else if (b.scope == SelectionScope::STACK) {
      if (auto stack = ChordStack::of(song, group_id_)) {
        for (auto child : stack->children()) cleared += clearTuningCorrectionBlockNotes(*grid, b.row_lo, b.row_hi, child, 0, stack->columnsOf(child) - 1);
      }
    } else if (b.scope == SelectionScope::TRACK) {
      cleared = clearTuningCorrectionBlock(*grid, b.row_lo, b.row_hi, track_ids, b.track_lo, b.track_hi);
    } else if (b.scope == SelectionScope::NOTE_COLUMN) {
      cleared = clearTuningCorrectionBlockNotes(*grid, b.row_lo, b.row_hi, track_ids[static_cast<size_t>(b.track_lo)], b.note_lo, b.note_hi);
    }
    getController().log("Cleared " + std::to_string(cleared) + (cleared == 1 ? " tuning correction" : " tuning corrections"));
  });

  // Row navigation while stopped (playback owns the row while playing -
  // see the isPlaying() guard) - same MOVE_POSITION event the mouse
  // scroll-wheel and Page Up/Down already push. Named as a command (not
  // left inline the way it used to be) so a Launchpad's up/down-arrow
  // buttons can trigger the exact same code, not a re-implementation of
  // it - see LaunchpadProtocol's CC91/92 mapping and LaunchpadManager::
  // handleCommand.
  // Rows the cursor advances after a note is entered, which is its height.
  commands_.define(cellui::Command{"edit-step-increase"}, [this]() { changeEditStep(1); });
  commands_.define(cellui::Command{"edit-step-decrease"}, [this]() { changeEditStep(-1); });
  // set-edit-step-1 .. set-edit-step-9.
  for (int n = 1; n <= 9; n++) {
    cellui::Command command{"set-edit-step-" + std::to_string(n)};
    commands_.define(command, [this, n]() { setEditStep(n); });
    int digit = '0' + n;
    keymap_.bind(cellui::KeyStroke::pack(digit, true, false, false, false), command);
  }

  commands_.define(cellui::Command{"move-row-up"}, [this]() {
    auto & info = getController().getPlaybackInfo();
    if (info.isPlaying() && source_->cursorFollowsTransport()) return;
    if (reportLockedCursor()) return;
    source_->moveCursor(limitToSelectionPattern(-1));
    new_cursor.subcol = 0;
  });

  commands_.define(cellui::Command{"move-row-down"}, [this]() {
    auto & info = getController().getPlaybackInfo();
    if (info.isPlaying() && source_->cursorFollowsTransport()) return;
    if (reportLockedCursor()) return;
    source_->moveCursor(limitToSelectionPattern(1));
    new_cursor.subcol = 0;
  });

  // Named once here (PatternEditor is where "the current track" - the
  // shared cursor - already lives), reached identically whether from the
  // keybinding below, an M-x invocation, or a Launchpad button press (via
  // UI::handleLaunchpadButtonEvent's generic executeCommand() fallback,
  // once LaunchpadManager::handleCommand has declined the name). The
  // actual mutation (+ keeping the running SongState in sync) lives in
  // Controller, shared by any caller - consumePendingCommandTrack reads
  // (and clears) the Emacs-prefix-argument-style transient a Launchpad
  // dispatch stashes ahead of time (see Controller.h), falling back to the
  // shared cursor's own track when nothing set it.
  commands_.define(cellui::Command{"toggle-mute"}, [this]() {
    auto & song = getController().getSong();
    Song::Edit edit(song, "toggle mute", Song::Edit::Kind::STRUCTURE, Song::Edit::Origin::SYNC);
    toggleOnCommandTracks([](const Track & track) {
      auto leaf = dynamic_cast<const LeafTrack *>(&track);
      return leaf && leaf->isMuted(); }, [this](int id) { getController().toggleTrackMuted(id); });
  });

  commands_.define(cellui::Command{"toggle-solo"}, [this]() {
    auto & song = getController().getSong();
    Song::Edit edit(song, "toggle solo", Song::Edit::Kind::STRUCTURE, Song::Edit::Origin::SYNC);
    toggleOnCommandTracks([](const Track & track) {
      auto leaf = dynamic_cast<const LeafTrack *>(&track);
      return leaf && leaf->isSolo(); }, [this](int id) { getController().toggleTrackSolo(id); });
  });

  // Unlike toggle-mute/toggle-solo above, applies to whatever track the
  // cursor's column actually belongs to - track_ids here is
  // getRootTrackIds()'s full SongStructure-ordered list, so this already
  // reaches a nested effect track exactly as well as a top-level one, no
  // extra resolution needed (see Controller::toggleTrackCollapsed()'s own
  // comment on why it's generic over TrackType). Also reachable by pressing
  // Enter while the cursor sits on a collapsed track - see keyDown().
  commands_.define(cellui::Command{"toggle-track-collapse"}, [this]() {
    auto & song = getController().getSong();
    Song::Edit edit(song, "toggle collapsed");
    toggleOnCommandTracks([](const Track & track) { return track.isCollapsed(); }, [this](int id) { getController().toggleTrackCollapsed(id); });
  });

  // Opens the in-place editor for whatever track the cursor's column
  // belongs to - see startTrackNameEdit()'s own comment for why it's a
  // no-op on a track with no name field at all.
  commands_.define(cellui::Command{"rename"}, [this]() { startTrackNameEdit(); });
  commands_.define(cellui::Command{"rename-track"}, [this]() { startTrackNameEdit(); });

  commands_.define(cellui::Command{"previous-instrument"}, [this]() { stepInstrument(-1); });
  commands_.define(cellui::Command{"next-instrument"}, [this]() { stepInstrument(1); });

  // Manual note-column add/remove (see Controller::addNoteColumn/
  // removeNoteColumn and LeafTrack::getMinNoteColumns).
  commands_.define(cellui::Command{"add-note-column"}, [this]() {
    auto & song = getController().getSong();
    auto track_ids = trackIds(song);
    if (track_ids.empty()) return;
    const int named = getController().consumePendingCommandTrack(-1);
    if (named < 0 && refusedOnGroup("A group has no note columns")) return;
    getController().addNoteColumn(named >= 0 ? named : track_ids[static_cast<size_t>(current_cursor.track)]);
  });

  commands_.define(cellui::Command{"remove-note-column"}, [this]() {
    auto & song = getController().getSong();
    auto track_ids = trackIds(song);
    if (track_ids.empty()) return;
    const int named = getController().consumePendingCommandTrack(-1);
    if (named < 0 && refusedOnGroup("A group has no note columns")) return;
    getController().removeNoteColumn(named >= 0 ? named : track_ids[static_cast<size_t>(current_cursor.track)]);
  });

  // With the chord palette open they change the size of its chords instead.
  commands_.define(cellui::Command{"widen-cursor"}, [this]() { if (chord_palette_.open) resizeChordPalette(1); });
  commands_.define(cellui::Command{"narrow-cursor"}, [this]() { if (chord_palette_.open) resizeChordPalette(-1); });
  // Opens the palette; again, accepts what it shows.
  commands_.define(cellui::Command{"chord-palette"}, [this]() {
    if (refusedOnMaster()) return;
    chord_palette_.open ? closeChordPalette(true) : stepChordPalette(0);
  });

  // "send-a-mode"/"send-b-mode" are NOT defined here (or anywhere in
  // commands_) - they mutate nothing outside a single Launchpad device's
  // own transient UI state (which grid mode it's showing), never Song/
  // Track data, and have no keyboard/M-x equivalent that would make sense
  // ("open the Send A fader" - for which device?). LaunchpadManager::
  // handleCommand handles them directly, synchronously, with the
  // device_id it's already given - see UI::handleLaunchpadButtonEvent.

  keymap_.bind(cellui::KeyStroke::pack('+', true, false, false, false), cellui::Command{"edit-step-increase"});
  keymap_.bind(cellui::KeyStroke::pack('-', true, false, false, false), cellui::Command{"edit-step-decrease"});
  // The desktop keymap selects with Shift+arrows (see keyDown()).
  keymap_.bind(cellui::KeymapProfile::TERMINAL, cellui::KeyStroke::pack(' ', true, false, false, false), cellui::Command{"set-mark"}); // Ctrl-Space
  // Cut, copy and paste: the terminal keymap's shortcuts, the usual
  // desktop ones elsewhere.
  keymap_.bind(cellui::KeymapProfile::TERMINAL, cellui::KeyStroke::pack('w', true, false, false, false), cellui::Command{"kill-region"});
  keymap_.bind(cellui::KeymapProfile::TERMINAL, cellui::KeyStroke::pack('w', false, true, false, false), cellui::Command{"kill-ring-save"}); // Alt-W
  keymap_.bind(cellui::KeymapProfile::TERMINAL, cellui::KeyStroke::pack('y', true, false, false, false), cellui::Command{"yank"});
  keymap_.bind(cellui::KeymapProfile::DESKTOP, cellui::KeyStroke::pack('x', true, false, false, false), cellui::Command{"kill-region"});
  keymap_.bind(cellui::KeymapProfile::DESKTOP, cellui::KeyStroke::pack('c', true, false, false, false), cellui::Command{"kill-ring-save"});
  keymap_.bind(cellui::KeymapProfile::DESKTOP, cellui::KeyStroke::pack('v', true, false, false, false), cellui::Command{"yank"});
  using Profile = cellui::KeymapProfile;
  keymap_.bind(Profile::TERMINAL, cellui::KeyStroke::pack('k', true, false, false, false), cellui::Command{"kill-row"});
  keymap_.bind(Profile::DESKTOP, cellui::KeyStroke::pack(Key::Delete, false, true, false, false), cellui::Command{"kill-row"});
  keymap_.bind(cellui::KeyStroke::pack(Key::Delete, false, false, false, false), cellui::Command{"clear-cell"});
  keymap_.bind(cellui::KeyStroke::pack(Key::Backspace, false, false, false, false), cellui::Command{"clear-cell-backward"});
  keymap_.bind(Profile::TERMINAL, cellui::KeyStroke::pack('d', false, true, false, false), cellui::Command{"clear-cursor"});
  keymap_.bind(Profile::DESKTOP, cellui::KeyStroke::pack(Key::Delete, false, false, true, false), cellui::Command{"clear-cursor"});
  keymap_.bind(Profile::TERMINAL, cellui::KeyStroke::pack(Key::Backspace, false, true, false, false), cellui::Command{"clear-cursor-backward"});
  keymap_.bind(Profile::DESKTOP, cellui::KeyStroke::pack(Key::Backspace, false, false, true, false), cellui::Command{"clear-cursor-backward"});
  keymap_.bind(cellui::KeyStroke::pack(Key::Insert, false, false, false, false), cellui::Command{"insert-row"});
  keymap_.bind(Profile::TERMINAL, cellui::KeyStroke::pack(Key::Delete, false, true, false, false), cellui::Command{"remove-row"});
  keymap_.bind(Profile::DESKTOP, cellui::KeyStroke::pack(Key::Delete, true, false, false, false), cellui::Command{"remove-row"});
  keymap_.bind(Profile::TERMINAL, cellui::KeyStroke::pack(Key::Insert, true, false, false, false), cellui::Command{"insert-column-cell"});
  keymap_.bind(Profile::TERMINAL, cellui::KeyStroke::pack(Key::Delete, true, false, false, false), cellui::Command{"remove-column-cell"});
  keymap_.bind(Profile::DESKTOP, cellui::KeyStroke::pack(Key::Insert, true, false, true, false), cellui::Command{"insert-column-cell"});
  keymap_.bind(Profile::DESKTOP, cellui::KeyStroke::pack(Key::Delete, true, false, true, false), cellui::Command{"remove-column-cell"});
  // Ctrl+G is Group Tracks on the desktop, so cancelling is Escape there.
  keymap_.bind(cellui::KeymapProfile::TERMINAL, cellui::KeyStroke::pack('g', true, false, false, false), cellui::Command{"keyboard-quit"});
  keymap_.bind(cellui::KeymapProfile::DESKTOP, cellui::KeyStroke::pack(Key::Escape, false, false, false, false), cellui::Command{"keyboard-quit"});
  // Escape is Meta's prefix on the terminal, so the toggle is made at once and taken back if a key folds into it.
  keymap_.bind(cellui::KeymapProfile::TERMINAL, cellui::KeyStroke::pack(Key::Escape, false, false, false, false), cellui::Command{"toggle-edit-arm"});
  keymap_.bind(cellui::KeyStroke::pack(Key::Up, true, false, true, false), cellui::Command{"transpose-region-up"});     // Ctrl+Shift+Up
  keymap_.bind(cellui::KeyStroke::pack(Key::Down, true, false, true, false), cellui::Command{"transpose-region-down"}); // Ctrl+Shift+Down
  keymap_.bind(cellui::KeyStroke::pack('\\', true, false, false, false), cellui::Command{"toggle-solo"});               // Ctrl-\ (was Ctrl-only inline handling)
  keymap_.bind(cellui::KeyStroke::pack('\\', false, false, false, false), cellui::Command{"toggle-mute"});              // backslash key
  // Ctrl+Shift+C is Capture MIDI on the desktop keymap.
  keymap_.bind(cellui::KeymapProfile::TERMINAL, cellui::KeyStroke::pack('c', true, false, true, false), cellui::Command{"toggle-track-collapse"}); // Ctrl+Shift+C ("Collapse")
  keymap_.bind(cellui::KeymapProfile::DESKTOP, cellui::KeyStroke::pack('r', true, false, false, false), cellui::Command{"rename"});
  keymap_.bind(cellui::KeyStroke::pack(Key::Up, false, false, false, false), cellui::Command{"move-row-up"});     // plain Up (was inline handling)
  keymap_.bind(cellui::KeyStroke::pack(Key::Down, false, false, false, false), cellui::Command{"move-row-down"}); // plain Down
  keymap_.bind(cellui::KeyStroke::pack(Key::Right, true, false, true, false), cellui::Command{"widen-cursor"});   // Ctrl+Shift+Right
  keymap_.bind(cellui::KeyStroke::pack(Key::Left, true, false, true, false), cellui::Command{"narrow-cursor"});   // Ctrl+Shift+Left
  // Where each keymap asks for completions: Emacs's dabbrev-expand key, and the desktop's.
  keymap_.bind(cellui::KeymapProfile::TERMINAL, cellui::KeyStroke::pack('/', false, true, false, false), cellui::Command{"chord-palette"}); // M-/
  keymap_.bind(cellui::KeymapProfile::DESKTOP, cellui::KeyStroke::pack(' ', true, false, false, false), cellui::Command{"chord-palette"});  // Ctrl+Space

  assertCommandBindingsValid();
}

// Applies the SongStructure's precomputed baseline column shape
// (TrackType/own-settings-derived - note/velocity/delay/effect column
// presence, and a SampleTrack's own wider placeholder column) onto
// whatever PatternSource::collectTrackInfo()'s dynamic pass
// already put in `track_info` - field-by-field, not a whole-struct
// assignment, so a track's already-widened num_subtracks_ (real note data
// in the currently visible rows) is only ever widened further
// (updateNumSubtracks(), never shrunk) rather than clobbered. Every
// qualifying track_id (structure.getOrderedTrackIds() - the same list
// Song::getRootTrackIds() returns) gets an entry here even if it had no
// pattern data at all in the visible range, so every downstream per-track
// width/bounds computation (scroll included) has a real one to read
// instead of silently treating an absent id as zero width.
static void apply_baseline_track_info(const SongStructure & structure, std::unordered_map<int, VisibleTrackInfo> & track_info) {
  for (auto id : structure.getOrderedTrackIds()) {
    auto & info = track_info[id];
    auto & baseline = structure.getBaselineInfo(id);
    info.has_note_column_ = baseline.has_note_column_;
    info.num_velocity_columns_ = baseline.num_velocity_columns_;
    info.has_delay_column_ = baseline.has_delay_column_;
    info.has_local_fx_column_ = baseline.has_local_fx_column_;
    info.has_track_fx_column_ = baseline.has_track_fx_column_;
    info.sample_placeholder_width_ = baseline.sample_placeholder_width_;
    info.collapsed_ = baseline.collapsed_;
    info.collapsed_content_width_ = baseline.collapsed_content_width_;
    info.color_ordinal_ = baseline.color_ordinal_;
    info.updateNumSubtracks(baseline.num_subtracks_);
  }
}

static void get_track_parents(const Track & track, const Track * parent, std::unordered_map<int, const Track *> & parents) {
  parents[track.getInternalId()] = parent;
  for (auto & child : track.getChildren()) {
    get_track_parents(*child, &track, parents);
  }
}

std::unordered_map<int, VisibleTrackInfo>
PatternEditor::getTrackInformation(const Song & song, int scroll_row) const {
  auto rows = getDim().first;
  auto heading_height = song.getMasterTrack().getDepth() + 1;

  std::unordered_map<int, VisibleTrackInfo> track_info;
  source_->collectTrackInfo({ view_block_, scroll_row }, rows - heading_height, track_info);
  apply_baseline_track_info(SongStructure(song), track_info);
  // Where each track is at its own row, each shows its own row numbers.
  if (isLiveMode()) {
    for (auto & [track_id, info] : track_info) info.row_number_width_ = std::max(info.row_number_width_, kTrackRowNumberWidth);
  }

  return track_info;
}

VisibleTrackInfo
PatternEditor::getTrackInfoFor(const Song & song, int track_id) const {
  auto all_track_info = getTrackInformation(song, current_scroll_.row);
  auto it = all_track_info.find(track_id);
  return it != all_track_info.end() ? it->second : VisibleTrackInfo();
}

vector<Tuning>
PatternEditor::tuningsForTrackRange(const Song & song, const vector<int> & track_ids, int track_lo, int track_hi) const {
  vector<Tuning> tunings;
  for (int i = track_lo; i <= track_hi; i++) {
    auto * track = song.getMasterTrack().getChildByInternalId(track_ids[static_cast<size_t>(i)]);
    tunings.push_back(track ? song.getTuningForTrack(*track) : song.getTuning());
  }
  return tunings;
}

void PatternEditor::setMarkAtPoint() {
  if (onMaster()) return;
  auto point = source_->cursor();
  selection_start_pattern_ = point.block;
  selection_start_row_ = point.row;
  selection_start_track_ = current_cursor.track;
  // A fresh mark starts scoped to just the column it's set on; moving
  // sideways afterward widens/narrows the touched range (see
  // getEffectiveSelectionBounds) - to select the whole track, widen past
  // every note column (and the effect column, if reached too), and past
  // the locator to select the whole row.
  selection_start_col_ = current_cursor.col;
  selection_start_scope_ = current_cursor.scope;
  selection_start_group_ = group_id_;
  setSelectionActive(true);
}

void
PatternEditor::setSelectionActive(bool active) {
  selection_active_ = active;
  if (active) whole_song_ = false;
}

PatternEditor::WholeSongAnchor
PatternEditor::wholeSongAnchorNow() const {
  // A row that follows the transport moves on its own, so it can't count as
  // the user leaving the selection.
  auto point = source_->cursor();
  return {current_cursor.track, current_cursor.col, source_->cursorFollowsTransport() ? 0 : point.row, current_cursor.scope};
}

void
PatternEditor::setCursorTrack(int track_index) {
  selectGroup(-1);
  new_cursor.track = current_cursor.track = track_index;
  new_cursor.col = new_cursor.subcol = 0;

  auto & song = getController().getSong();
  auto track_ids = trackIds(song);
  if (track_index >= 0 && track_index < static_cast<int>(track_ids.size())) song.setCurrentTrackId(track_ids[static_cast<size_t>(track_index)]);
}

void
PatternEditor::focusLiveRow(int track_id, int scene, int row) {
  int length = 0;
  if (row < 0) {
    auto clip = getController().getSong().getClips(track_id)[static_cast<size_t>(scene)];
    length = std::max(1, clip.getLength());
    clipLengthChanged(track_id, scene, length);
  }
  if (!isLiveMode()) return;
  if (holdsInGroup(track_id)) {
    for (auto child : selectedStack()) scene_source_->setTrackPosition(child, {scene, std::max(row, 0)});
    return;
  }
  scene_source_->setCursorTrack(track_id);
  if (row < 0) {
    auto current = scene_source_->cursor();
    row = current.block == scene ? std::min(current.row, length - 1) : 0;
  }
  scene_source_->setTrackPosition(track_id, { scene, row });
}

void
PatternEditor::changeEditStep(int delta) {
  setEditStep(edit_step_size + delta);
}

void
PatternEditor::setEditStep(int step) {
  int bar = maxEditStep();
  if (step < 1 && edit_step_size == 1) {
    getController().log("The cursor is one row high");
    return;
  }
  if (step > bar && edit_step_size == bar) {
    getController().log(fmt::format("The cursor is at its highest (one bar, {} rows)", bar));
    return;
  }
  edit_step_size = std::clamp(step, 1, bar);
  force_full_redraw_ = true;
  getController().log("Edit step: " + std::to_string(edit_step_size));
}

int PatternEditor::maxEditStep() const {
  return std::max(source_->barRows(source_->cursor()), 1);
}

int PatternEditor::cursorRows(RowAddress point) const {
  return std::clamp(source_->blockLength(point.block) - point.row, 1, edit_step_size);
}

void PatternEditor::fitEditStep() {
  int fitted = std::clamp(edit_step_size, 1, maxEditStep());
  if (fitted == edit_step_size) return;
  edit_step_size = fitted;
  force_full_redraw_ = true;
}

int PatternEditor::limitToSelectionPattern(int delta_rows) {
  if (!selection_active_ || delta_rows == 0) return delta_rows;
  auto block = selection_start_pattern_;
  auto here = source_->cursor();
  if (block < 0 || block >= source_->blockCount() || here.block != block) return delta_rows;
  auto target = source_->advance(here, delta_rows);
  if (target.row >= 0 && target.block == block) return delta_rows;
  // Moves past the first or last block clamp to it anyway.
  if (target.row < 0 && block == 0) return delta_rows;
  if (target.block >= source_->blockCount() && block == source_->blockCount() - 1) return delta_rows;
  RowAddress edge = delta_rows < 0 ? RowAddress{block, 0} : RowAddress{block, source_->blockLength(block) - 1};
  auto limited = source_->rowsBetween(here, edge);
  if (limited == 0) getController().log("Selection can't cross a pattern boundary");
  return limited;
}

bool
PatternEditor::reportLockedCursor() {
  if (!source_->cursorLocked()) return false;
  getController().log("This track is playing - its row follows the playhead");
  return true;
}

void
PatternEditor::syncCursorTrack(const Song & song) {
  auto track_ids = trackIds(song);
  if (track_ids.empty()) return;
  auto track_id = track_ids[static_cast<size_t>(std::clamp(new_cursor.track, 0, static_cast<int>(track_ids.size()) - 1))];
  if (track_id == synced_cursor_track_id_) return;
  // A selection stays within the pattern it was marked in: a track whose
  // position is in another is refused, the cursor staying where it was.
  if (selection_active_ && synced_cursor_track_id_ >= 0 && source_->trackCursor(track_id).block != selection_start_pattern_) {
    new_cursor = current_cursor;
    getController().log("Selection can't cross a pattern boundary");
    return;
  }
  // The cursor row moves to where the new track's position is already
  // shown, so nothing on screen moves.
  RowAddress top{ view_block_, current_scroll_.row };
  auto line = source_->rowsBetween(top, source_->trackCursor(track_id));
  source_->setCursorTrack(track_id);
  if (synced_cursor_track_id_ >= 0 && !view_detached_) {
    top = source_->advance(source_->cursor(), -line);
    view_block_ = top.block;
    current_scroll_.row = top.row;
  }
  synced_cursor_track_id_ = track_id;
}

std::vector<int>
PatternEditor::trackIds(const Song & song) const {
  return isLiveMode() ? song.getPlayableTrackIds() : song.getRootTrackIds();
}

void
PatternEditor::setLiveMode(bool live) {
  PatternSource * source = live ? static_cast<PatternSource *>(scene_source_.get()) : arrangement_source_.get();
  if (source == source_) return;
  // The cursor is an index into the track list, which differs between the
  // two modes, so it follows its track.
  auto & song = getController().getSong();
  auto before = trackIds(song);
  auto at = new_cursor.track;
  const int master_id = song.getMasterTrack().getInternalId();
  const Track * group = ChordStack::of(song, group_id_) ? song.getMasterTrack().getChildByInternalId(group_id_) : nullptr;
  auto track_id = onMaster() ? master_id : at >= 0 && at < static_cast<int>(before.size()) ? before[static_cast<size_t>(at)]
                                                                                           : -1;
  source_ = source;
  const bool after_empty = trackIds(song).empty();
  if (track_id >= 0) {
    auto after = trackIds(song);
    auto it = std::find(after.begin(), after.end(), track_id);
    if (it != after.end()) new_cursor.track = current_cursor.track = static_cast<int>(it - after.begin());
    else if (!after.empty()) new_cursor.track = current_cursor.track = std::min(new_cursor.track, static_cast<int>(after.size()) - 1);
  }
  selectGroup(-1);
  if (live && track_id == master_id && !after_empty) {
    selectGroup(master_id);
  } else if (group) {
    // The group's first track can be another in the other view, which has columns for its effects too.
    const auto after = trackIds(song);
    auto first = std::find_if(after.begin(), after.end(), [&](int id) { return group->getChildByInternalId(id) != nullptr; });
    if (first != after.end()) {
      new_cursor.track = current_cursor.track = static_cast<int>(first - after.begin());
      selectGroup(group->getInternalId());
    }
  }
  synced_cursor_track_id_ = -1;
  view_block_ = 0;
  // A mark's block and a scroll position mean nothing in the other
  // source's row space.
  setSelectionActive(false);
  current_scroll_ = GridPosition();
  view_detached_ = false;
  tracks_detached_ = false;
  if (!source_->hasLocators() && new_cursor.isOnLocator()) new_cursor.scope = current_cursor.scope = SelectionScope::NOTE_COLUMN;
  force_full_redraw_ = true;
}

void
PatternEditor::scrollView(int delta_rows) {
  auto block = view_block_, row = current_scroll_.row + delta_rows;
  while (row < 0 && block > 0) {
    block--;
    row += source_->blockLength(block);
  }
  auto top = source_->normalize(block, std::max(row, 0));
  auto last = source_->blockCount() - 1;
  if (top.block > last) top = { last, source_->blockLength(last) - 1 };
  view_block_ = top.block;
  current_scroll_.row = top.row;
  view_detached_ = true;
  force_full_redraw_ = true;
}

void
PatternEditor::scrollViewTracks(int delta_tracks) {
  auto num_tracks = static_cast<int>(trackIds(getController().getSong()).size());
  current_scroll_.track = std::clamp(current_scroll_.track + delta_tracks, 0, std::max(num_tracks - 1, 0));
  current_scroll_.col = 0;
  view_detached_ = true;
  tracks_detached_ = true;
  force_full_redraw_ = true;
}

void
PatternEditor::setLivePlayheads(std::unordered_map<int, ScenePatternSource::Playhead> playheads) {
  // Only redraw when a playhead actually moved.
  bool changed = playheads.size() != live_playheads_.size();
  for (auto & [ track_id, playhead ] : playheads) {
    auto it = live_playheads_.find(track_id);
    if (it == live_playheads_.end() || it->second.scene != playhead.scene || it->second.row != playhead.row) changed = true;
  }
  if (!changed) return;
  live_playheads_ = playheads;
  scene_source_->setPlayheads(std::move(playheads));
  // The cursor track's position wrapping with its loop moves the view with
  // it, so the line carries on down the screen instead of jumping.
  if (auto jump = scene_source_->takeCursorJump(); jump != 0 && !view_detached_) {
    auto top = source_->advance({ view_block_, current_scroll_.row }, jump);
    view_block_ = top.block;
    current_scroll_.row = top.row;
  }
  if (isLiveMode()) force_full_redraw_ = true;
}

void
PatternEditor::cancelReaderEdit() {
  inline_editor_.cancel();
}

void
PatternEditor::startLocatorEdit() {
  if (inline_editor_.isOpen()) return;

  auto point = source_->cursor();
  auto locator_row = source_->locatorRow(point);
  if (!locator_row) return;

  // Already true in practice (the only caller is keyDown()'s Enter
  // check, gated on new_cursor.isOnLocator() already) - set directly
  // anyway so this stays correct regardless of what calls it, matching
  // GridPosition::scope's own "single source of truth" point.
  new_cursor.scope = current_cursor.scope = SelectionScope::LOCATOR;

  auto cols = getDim().second;
  // Fall back to the top-left corner if this is somehow reached before
  // renderRow() has ever cached a real position (there's always at least
  // one render before input can reach here in practice) - a wrong
  // position is a cosmetic nuisance, not a correctness problem.
  auto row = locator_screen_row_ >= 0 ? locator_screen_row_ : 0;
  auto col = locator_screen_col_ >= 0 ? locator_screen_col_ : 0;
  auto width = max(cols - col, 1);

  cellui::InlineEditor::Field field;
  field.row = row;
  field.col = col;
  field.width = width;
  auto & song = getController().getSong();
  field.initial_text = song.getLocator(*locator_row);
  renaming_track_id_.reset();
  inline_editor_.open(field, [this, locator_row](std::string text) {
    auto & target = getController().getSong();
    Song::Edit edit(target, "set locator");
    target.setLocator(*locator_row, std::move(text));
  });
}

void
PatternEditor::startTrackNameEdit() {
  if (inline_editor_.isOpen()) return;
  if (onMaster()) {
    getController().log("The master has no name to edit");
    return;
  }
  if (group_id_ >= 0) {
    getController().log("A group has no name to edit here: move into one of its tracks");
    return;
  }

  auto & song = getController().getSong();
  auto track_ids = trackIds(song);
  if (current_cursor.track >= static_cast<int>(track_ids.size())) return;

  // Prefer showing the *whole* track (heading included) for the reader,
  // even if the cursor previously scrolled rightward into some of this
  // same track's own note columns and never moved back since -
  // computeScrollPosition() is a pure function of the cursor's *current*
  // position (see PatternScroll.h), so asking it again with this track's
  // own column reset to 0 as the trial starting point yields the
  // objectively best-fitting column for right now, independent of
  // whatever a wider past cursor position on this same track required.
  // Only reached when the cursor's own track is already the scroll
  // anchor (current_scroll_.track == current_cursor.track) - if some
  // earlier track is still the anchor instead, the cursor's own track
  // always renders from its own column 0 regardless (every track but
  // the anchor does), so there's nothing to correct.
  bool scroll_corrected = false;
  if (current_scroll_.track == current_cursor.track && current_scroll_.col > 0) {
    auto probe = current_scroll_;
    probe.col = 0;
    auto scroll_track_info = getTrackInformation(song, current_scroll_.row);
    auto corrected = computeScrollPosition(probe, current_scroll_.row, current_cursor.track, current_cursor.col,
					    track_ids, scroll_track_info, getDim().second, gutterWidth());
    if (corrected != current_scroll_) {
      current_scroll_ = corrected;
      scroll_corrected = true;
    }
  }

  auto track_id = getController().consumePendingCommandTrack(track_ids[static_cast<size_t>(current_cursor.track)]);
  auto track = song.getMasterTrack().getChildByInternalId(track_id);
  if (!track) return;

  // The scroll correction above only takes effect on screen once
  // renderHeading() actually runs again under it - re-run it right here
  // rather than waiting for the next regular render() pass, so
  // track_name_screen_col_/track_name_screen_width_ (read just below)
  // reflect *this* position instead of whatever the last regular render()
  // pass cached under the old, pre-correction scroll.
  if (scroll_corrected && last_styles_) {
    auto all_track_info = getTrackInformation(song, current_scroll_.row);
    renderHeading(*last_styles_, track_ids, all_track_info, current_focused_);
  }

  // No name field to edit at all under the cursor's current column (an
  // Effect's own title bar, or no render has happened yet) - see
  // renderHeading()'s own caching comment.
  if (track_name_screen_col_ < 0 || track_name_screen_width_ <= 0) return;

  // A color-eligible track's own title bar is always level 0 (its box
  // never merges into a taller ancestor row - see renderHeading()'s own
  // per-level loop), so the row is deterministic from the tree's depth
  // alone, unlike the column/width above which depend on scroll position
  // and neighboring columns too.
  auto row = song.getMasterTrack().getDepth() - 1;
  auto col = track_name_screen_col_;
  auto width = track_name_screen_width_;

  // The field covers the name in the heading's label, after the "T<N> "
  // prefix, which renderHeading() keeps drawing (the number alone while the
  // name is edited).
  auto track_info = getTrackInfoFor(song, track_id);
  auto field = track_name_edit::field(*last_styles_, track_info, track->getName(), row, col, width);
  renaming_track_id_ = track_id;
  inline_editor_.open(field, [this, track_id](std::string text) {
    auto & target_song = getController().getSong();
    if (target_song.getMasterTrack().getChildByInternalId(track_id)) {
      Song::Edit edit(target_song, "rename track");
      target_song.editTrack(track_id, [&](Track & target) { target.setName(std::move(text)); });
    }
  });
}

// The one track a button named, the cursor's, or every track of a selected group's stack: they end up alike, on unless all were.
void PatternEditor::toggleOnCommandTracks(const std::function<bool(const Track &)> & is_on, const std::function<void(int)> & toggle) {
  auto & song = getController().getSong();
  auto track_ids = trackIds(song);
  const int named = getController().consumePendingCommandTrack(-1);
  auto stack = ChordStack::of(song, group_id_);
  if (named >= 0 || !stack) {
    if (named >= 0)
      toggle(named);
    else if (!track_ids.empty())
      toggle(onMaster() ? group_id_ : track_ids[static_cast<size_t>(current_cursor.track)]);
    return;
  }
  auto on = [&](int id) {
    auto track = song.getMasterTrack().getChildByInternalId(id);
    return track && is_on(*track);
  };
  const bool all = std::all_of(stack->children().begin(), stack->children().end(), on);
  for (auto id : stack->children()) {
    if (on(id) == all) toggle(id);
  }
}

void PatternEditor::copyStackToClipboard(const PatternGrid & grid, const ChordStack & stack, const std::vector<int> & track_ids, int row_lo, int row_hi) {
  auto & song = getController().getSong();
  auto lead = static_cast<int>(std::find(track_ids.begin(), track_ids.end(), stack.children().front()) - track_ids.begin());
  clipboard_.scope = SelectionScope::NOTE_COLUMN;
  clipboard_.cells = copyStackBlock(grid, stack, row_lo, row_hi);
  clipboard_.commands.clear();
  clipboard_.locators.clear();
  clipboard_.track_tunings = tuningsForTrackRange(song, track_ids, lead, lead);
}

bool PatternEditor::onMaster() const { return group_id_ >= 0 && group_id_ == getController().getSong().getMasterTrack().getInternalId(); }

bool PatternEditor::refusedOnMaster() {
  if (!onMaster() || whole_song_) return false;
  getController().log("The master has no notes in Live View: move into a track");
  return true;
}

bool PatternEditor::refusedOnGroup(const char * why) {
  if (group_id_ < 0) return false;
  if (onMaster()) {
    refusedOnMaster();
    return true;
  }
  getController().log(std::string(why) + ": move into one of its tracks");
  return true;
}

bool PatternEditor::holdsInGroup(int track_id) const { return ChordStack::holds(getController().getSong(), group_id_, track_id); }

bool PatternEditor::showGroup(int group_id) {
  auto & song = getController().getSong();
  if (isLiveMode() && group_id == song.getMasterTrack().getInternalId()) {
    const auto ids = trackIds(song);
    if (ids.empty() || getController().refusesSelection(group_id)) return false;
    setCursorTrack(static_cast<int>(ids.size()) - 1);
    selectGroup(group_id);
    song.setCurrentTrackId(group_id);
    return true;
  }
  auto stack = ChordStack::of(song, group_id);
  if (!stack || getController().refusesSelection(group_id)) return false;
  auto track_ids = trackIds(song);
  auto group = song.getMasterTrack().getChildByInternalId(group_id);
  auto first = std::find_if(track_ids.begin(), track_ids.end(), [&](int id) { return group->getChildByInternalId(id) != nullptr; });
  if (first == track_ids.end()) return false;
  setCursorTrack(static_cast<int>(first - track_ids.begin()));
  selectGroup(group_id);
  return true;
}

std::vector<int> PatternEditor::selectedStack() const {
  auto stack = ChordStack::of(getController().getSong(), group_id_);
  return stack ? stack->children() : std::vector<int>();
}

void
PatternEditor::copyToClip() {
  if (refusedOnGroup("A group holds no clips")) return;
  if (whole_song_) {
    getController().log("Not supported for the whole song");
    return;
  }
  auto & song = getController().getSong();
  auto track_ids = trackIds(song);
  if (current_cursor.track < 0 || current_cursor.track >= static_cast<int>(track_ids.size())) return;
  auto track_id = track_ids[static_cast<size_t>(current_cursor.track)];

  // Whole-track scope always (SelectionScope::TRACK - see this method's
  // own doc comment), and always the cursor's own track, not
  // b.track_lo/track_hi - a clip is a single-track thing, so a selection
  // spanning several tracks just uses whichever one the cursor is
  // actually on rather than refusing or picking an arbitrary side of it.
  // Starts unnamed - naming happens later, from the clip viewer, not
  // here.
  auto b = getEffectiveSelectionBounds(song, track_ids);
  auto grid = source_->readGrid(selectionAnchor());
  // Whole bars of the signature the rows are counted in: the song's, or
  // the scene's own.
  BarGrid bars = song.getArrangementBars().gridAt(b.row_lo);
  if (isLiveMode()) {
    auto signature = song.getSceneTimeSignature(selectionAnchor().block);
    bars = {signature.isSet() ? signature : song.getRunningTimeSignature(), 0};
  }
  auto clip = extractClip(*grid, track_id, b.row_lo, b.row_hi, bars);
  song.addClip(std::move(clip));
  setSelectionActive(false);
  getController().log("Copied to clip");
}

RowAddress
PatternEditor::selectionAnchor() const {
  auto point = source_->cursor();
  bool has_mark = selection_active_ && selection_start_pattern_ == point.block;
  return { point.block, has_mark ? selection_start_row_ : point.row };
}

SelectionBounds
PatternEditor::getEffectiveSelectionBounds(const Song & song, const vector<int> & track_ids) const {
  auto point = source_->cursor();
  bool has_mark = selection_active_ && selection_start_pattern_ == point.block;

  SelectionBounds b;
  if (whole_song_) {
    // Every track and every row; the operations walk the song themselves.
    b.row_lo = 0;
    b.row_hi = std::numeric_limits<int>::max();
    b.track_lo = 0;
    b.track_hi = max(static_cast<int>(track_ids.size()) - 1, 0);
    b.scope = isLiveMode() ? SelectionScope::SCENES : SelectionScope::ARRANGEMENT;
    return b;
  }
  auto start_row = has_mark ? selection_start_row_ : point.row;
  auto start_track = has_mark ? selection_start_track_ : current_cursor.track;
  b.row_lo = min(start_row, point.row);
  b.row_hi = max(start_row, point.row);
  // With no mark the region is the cursor, as high as it is (its width is handled below).
  if (!has_mark) b.row_hi += cursorRows(point) - 1;
  b.track_lo = min(start_track, current_cursor.track);
  b.track_hi = max(start_track, current_cursor.track);

  // Notes come from one content only - a clip's, or the background's - so
  // the rows stop where another takes over on any selected track, rather
  // than a kill/copy spilling from what's shown into what isn't.
  auto clampToSources = [&](SelectionBounds & bounds) {
    auto anchor = selectionAnchor();
    for (int t = bounds.track_lo; t <= bounds.track_hi && t < static_cast<int>(track_ids.size()); t++) {
      auto [ first, last ] = source_->sourceRows(track_ids[static_cast<size_t>(t)], anchor);
      bounds.row_lo = max(bounds.row_lo, first);
      bounds.row_hi = min(bounds.row_hi, last);
    }
  };

  bool point_on_locator = current_cursor.isOnLocator();
  bool mark_on_locator = has_mark && selection_start_scope_ == SelectionScope::LOCATOR;

  if (has_mark && mark_on_locator != point_on_locator) {
    // One end is on the row's locator, the other on a real track -
    // there's no such thing as selecting "some tracks plus the
    // locator," so this covers the whole row instead: every track,
    // and the locator too (see renderRow()'s own EVERYTHING handling).
    b.track_lo = 0;
    b.track_hi = max(static_cast<int>(track_ids.size()) - 1, 0);
    b.scope = SelectionScope::EVERYTHING;
    clampToSources(b);
    return b;
  }

  if (point_on_locator) {
    // Both ends (or the only end, with no mark) are on the locator -
    // nothing on the grid is selected, just a row range of locator
    // text (see kill-region/kill-ring-save/yank's own LOCATOR handling).
    b.scope = SelectionScope::LOCATOR;
    if (!has_mark) b.row_hi = b.row_lo; // a locator is one row
    return b;
  }

  // Mark and point both on the selected group: the stack's own columns over those rows.
  if (group_id_ >= 0 && (!has_mark || selection_start_group_ == group_id_)) {
    if (auto stack = ChordStack::of(song, group_id_)) {
      const auto anchor = selectionAnchor();
      b.track_lo = static_cast<int>(track_ids.size()) - 1;
      b.track_hi = 0;
      for (auto child : stack->children()) {
        auto it = std::find(track_ids.begin(), track_ids.end(), child);
        if (it == track_ids.end()) continue;
        b.track_lo = std::min(b.track_lo, static_cast<int>(it - track_ids.begin()));
        b.track_hi = std::max(b.track_hi, static_cast<int>(it - track_ids.begin()));
        auto [first, last] = source_->sourceRows(child, anchor);
        b.row_lo = max(b.row_lo, first);
        b.row_hi = min(b.row_hi, last);
      }
      b.scope = SelectionScope::STACK;
      return b;
    }
  }

  if (b.track_lo != b.track_hi) {
    // Crossing tracks is always whole-cell, the same way it always has been.
    b.scope = SelectionScope::TRACK;
    clampToSources(b);
    return b;
  }

  auto track_info = getTrackInfoFor(song, track_ids[static_cast<size_t>(b.track_lo)]);
  auto column_count = track_info.getColumnCount();
  // selection_start_col_ is the raw column the mark was set on - clamped
  // here the same way note_lo/note_hi used to be, since the track's own
  // column count can shrink out from under an active mark (e.g. removing a
  // note column). current_cursor.col is always kept valid by cursor
  // movement itself, so it isn't reclamped.
  auto start_col = has_mark ? clamp(selection_start_col_, 0, max(column_count - 1, 0)) : current_cursor.col;
  auto k_lo = min(start_col, current_cursor.col);
  auto k_hi = max(start_col, current_cursor.col);

  auto effect_k = column_count - 1; // only meaningful when has_track_fx_column_
  bool touches_command = track_info.has_track_fx_column_ && k_hi == effect_k;
  // At least one non-effect column falls within [k_lo, k_hi].
  bool touches_notes = k_lo < (track_info.has_track_fx_column_ ? effect_k : column_count);

  if (touches_command && touches_notes) {
    // Mixing a note column with the effect column - the command applies to
    // the whole row, so this escalates to a whole-track operation rather
    // than staying note-scoped.
    b.scope = SelectionScope::TRACK;
  } else if (touches_command) {
    b.scope = SelectionScope::COMMAND;
  } else {
    b.scope = SelectionScope::NOTE_COLUMN;
    auto max_note = max(track_info.num_subtracks_ - 1, 0);
    b.note_lo = clamp(track_info.getNoteNumber(k_lo), 0, max_note);
    b.note_hi = clamp(track_info.getNoteNumber(k_hi), 0, max_note);
    // With no mark the region is the cursor, as wide as it is.
    if (!has_mark) {
      b.note_lo = clamp(anchorNote(track_info, current_cursor.col), 0, max_note);
      b.note_hi = min(b.note_lo + cursorWidth() - 1, max_note);
    }
  }
  if (b.scope != SelectionScope::COMMAND) clampToSources(b); // commands live on the background, whatever supplies the notes

  return b;
}

// How far into its row the playhead is, 0 up to 1.
static double playPhase(const PlaybackInfo & info) {
  return std::min(info.getCurrentDelay() / 256.0, 0.999);
}

bool
PatternEditor::render(const StyleProvider & styles, bool refresh, bool focused) {
  last_styles_ = &styles; // see its own comment - startTrackNameEdit()'s only source of one
  bool render_all = refresh;
  // The rows' plane is under the headings' plane, both children of the widget's own.
  if (!rows_plane_) {
    rows_plane_ = getPlane().createChild();
    heading_plane_ = getPlane().createChild();
    heading_plane_->makeTransparent();
    getPlane().makeTransparent();
    getPlane().moveToTop();
  }
  {
    auto [plane_rows, plane_cols] = getDim();
    placeChild(*rows_plane_, 0, 0);
    placeChild(*heading_plane_, 0, 0);
    if (plane_rows != rows_plane_rows_ || plane_cols != rows_plane_cols_) {
      rows_plane_->resize(plane_rows, plane_cols);
      heading_plane_->resize(plane_rows, plane_cols);
      rows_plane_rows_ = plane_rows;
      rows_plane_cols_ = plane_cols;
      render_all = true;
    }
  }
  struct RowsPlane {
    PatternEditor & editor;
    explicit RowsPlane(PatternEditor & e) : editor(e) {
      editor.swapPlane(editor.rows_plane_);
      editor.drawing_rows_ = true;
    }
    ~RowsPlane() {
      editor.swapPlane(editor.rows_plane_);
      editor.drawing_rows_ = false;
    }
  } rows_guard(*this);
  auto & info = getController().getPlaybackInfo();
  auto & song = getController().getSong();
  // Something else changed the current track: the cursor goes to a group's stack, and a group shown here gives way to a track.
  if (const int current = song.getCurrentTrackId(); current != seen_current_ && current != group_id_ && !showGroup(current) && group_id_ >= 0) {
    const auto ids = trackIds(song);
    if (auto at = std::find(ids.begin(), ids.end(), current); at != ids.end()) setCursorTrack(static_cast<int>(at - ids.begin()));
  }
  syncNoteColumns(song);
  syncCursorTrack(song);
  auto point = source_->cursor();
  fitEditStep();
  {
    auto last_row = std::max(song.getArrangementLength(), point.row + 1) - 1;
    int digits = 2;
    while (digits < 4 && (last_row >> (4 * digits)) > 0) digits++;
    if (digits != row_digits_) render_all = true;
    row_digits_ = digits;
  }
  auto score_pattern = point.block;
  auto score_playing_row = point.row;

  // Playback's own playhead crosses pattern boundaries freely regardless
  // of any selection (real playback never goes through moveEditPosition()/
  // setEditPosition() at all - see Controller::moveEditPosition()'s own
  // comment on when those two clamp to the current pattern) - ending the
  // selection the instant playback starts (rather than waiting for the
  // boundary-cross check below to eventually notice) keeps that
  // unambiguous: an open selection never has a chance to look like it's
  // constraining where the playhead goes.
  if (selection_active_ && info.isPlaying() && source_->cursorFollowsTransport()) {
    setSelectionActive(false);
    getController().log("Selection cleared: playback started");
  } else if (selection_active_ && selection_start_pattern_ != score_pattern) {
    setSelectionActive(false);
    getController().log("Selection cleared: crossed pattern boundary");
  }

  auto [rows, cols] = getDim();
  auto heading_height = song.getMasterTrack().getDepth() + 1;

  // Computed before getTrackInformation() below, not after (as this used
  // to be ordered) - a real, confirmed bug: getTrackInformation() only
  // scans whatever's within the *current* scroll window (deliberately -
  // see its own doc comment), so if this frame is the one where playback
  // crosses a pattern boundary and the scroll window needs to jump to
  // follow it, computing track_info against the stale pre-jump window
  // could miss a note just written into the row that's about to scroll
  // into view (e.g. a Launchpad chord landing exactly on that transition),
  // silently failing to grow that track's note-column width this frame.
  // A moved cursor (the playhead, while playing in arrangement mode)
  // reattaches a view the mouse wheel detached (see view_block_).
  // A playhead moving on its own doesn't: a wheel-scrolled view stays where it
  // was put while playing, until the cursor is moved by hand or playback
  // starts or stops.
  bool playhead_moved = info.isPlaying() && was_playing_ && (source_->cursorFollowsTransport() || source_->cursorLocked());
  bool cursor_moved_by_hand = new_cursor.track != current_cursor.track || new_cursor.col != current_cursor.col ||
                              new_cursor.scope != current_cursor.scope || info.isPlaying() != was_playing_;
  bool reattach = playhead_moved ? cursor_moved_by_hand : (score_pattern != current_score_pattern || score_playing_row != current_score_playing_row);
  if (view_detached_ && reattach) {
    view_detached_ = false;
    force_full_redraw_ = true;
  }
  auto new_row = current_scroll_.row;
  // A cursor locked to a playhead can't be pointed anywhere, so a click keeps its margin.
  bool pointing = pointer_scroll_ && !source_->cursorLocked() && !(info.isPlaying() && source_->cursorFollowsTransport());
  if (!view_detached_) {
    // The highlighted row moves freely - with the cursor, or the playhead
    // it follows - until it comes within kScrollMargin rows of an edge, and
    // only then does the whole view scroll - across block boundaries.
    // Live View can start before the first block, on rows that don't
    // exist (negative), blank for the cursor track; Arrangement view has
    // nothing before its first row.
    auto visible = std::max(rows - heading_height, 1);
    // Pointing at a row never scrolls: the margin applies again at the next key.
    auto margin = pointing ? 0 : std::min(kScrollMargin, (visible - 1) / 2);
    RowAddress top{ view_block_, current_scroll_.row };
    auto line = source_->rowsBetween(top, point);
    // By page, the cursor comes to the far margin so the view stays still for a page of rows.
    // The rows of the cursor below its first are kept in view too, as far as they
    // fit; not under a playhead, which holds its own line.
    bool playhead = source_->cursorLocked() || (info.isPlaying() && source_->cursorFollowsTransport());
    auto below = pointing || playhead ? 0 : std::clamp(edit_step_size - 1, 0, std::max(visible - 1 - 2 * margin, 0));
    if (line < margin) {
      top = source_->advance(point, page_scroll_ ? -(visible - 1 - margin) : -margin);
    } else if (line + below > visible - 1 - margin) {
      top = source_->advance(point, page_scroll_ ? -margin : below - (visible - 1 - margin));
    }
    if (!isLiveMode() && top.row < 0) top = { 0, 0 };
    if (isLiveMode()) {
      // The view following a playhead doesn't carry the other tracks' lines along.
      if (scene_source_->cursorLocked()) scene_source_->holdTrackLines(source_->rowsBetween({view_block_, current_scroll_.row}, top));
      // Only the cursor's own row is exempt from the margin when pointed at: a
      // playhead's line keeps it, or a click would park every one at the edge.
      auto line_margin = std::min(kScrollMargin, (visible - 1) / 2);
      if (scene_source_->keepTrackLinesVisible(top, visible, line_margin, page_scroll_)) force_full_redraw_ = true;
    }
    view_block_ = top.block;
    new_row = top.row;
  } else if (info.isPlaying() && (source_->cursorFollowsTransport() || source_->cursorLocked())) {
    // The wheel can't take the playhead's row off the screen: the view stops
    // at the edge and the playhead carries it along from there.
    auto visible = std::max(rows - heading_height, 1);
    RowAddress top{view_block_, current_scroll_.row};
    auto line = source_->rowsBetween(top, point);
    if (line < 0)
      top = point;
    else if (line > visible - 1)
      top = source_->advance(point, -(visible - 1));
    if (!isLiveMode() && top.row < 0) top = {0, 0};
    if (top.block != view_block_ || top.row != current_scroll_.row) {
      view_block_ = top.block;
      new_row = top.row;
    }
  }

  auto track_info = getTrackInformation(song, new_row);

  auto track_ids = trackIds(song);

  // Where each playhead is while the transport rolls, kept for the note flash to go on
  // fading from when it stops.
  auto has_playhead = [&](int id) { return isLiveMode() ? source_->trackHasPlayhead(id) : source_->cursorFollowsTransport(); };
  bool flash_rows_needed = false;
  {
    bool playing = info.isPlaying();
    bool decaying = false;
    if (playing) {
      last_playheads_.clear();
      for (int id : track_ids) {
        if (has_playhead(id)) last_playheads_[id] = StoppedPlayhead{source_->trackCursor(id), playPhase(info)};
      }
      flash_row_seconds_ = info.getRowSeconds();
      stopped_since_.reset();
    } else {
      auto now = uiNow();
      if (was_playing_) stopped_since_ = now;
      if (stopped_since_) {
        stopped_seconds_ = std::chrono::duration<double>(now - *stopped_since_).count();
        decaying = !last_playheads_.empty() && stopped_seconds_ < StyleProvider::kNoteFlashSeconds;
      }
    }
    was_playing_ = playing;
    // One more pass once it is over, to draw the rows without it.
    flash_rows_needed = playing || decaying || flash_decaying_;
    flash_decaying_ = decaying;
  }

  // Tracks can be deleted from anywhere (delete-track is a global command),
  // so keep the cursor on a real track and column.
  auto num_tracks = static_cast<int>(track_ids.size());
  if (new_cursor.track >= num_tracks) {
    new_cursor.track = max(num_tracks - 1, 0);
    new_cursor.col = new_cursor.subcol = 0;
  }
  if (!track_ids.empty()) {
    auto it = track_info.find(track_ids[static_cast<size_t>(new_cursor.track)]);
    if (it != track_info.end() && new_cursor.col >= it->second.getColumnCount()) new_cursor.col = new_cursor.subcol = 0;
  }

  if (focus_cell_) {
    auto place = *focus_cell_;
    focus_cell_.reset();
    auto at = std::find(track_ids.begin(), track_ids.end(), place.track_id);
    auto cell_info = at == track_ids.end() ? track_info.end() : track_info.find(place.track_id);
    // A change in the selected group's own stack leaves the cursor on the group.
    if (holdsInGroup(place.track_id)) cell_info = track_info.end();
    if (cell_info != track_info.end()) {
      auto want = place.field == Song::Field::VELOCITY ? ColumnType::VELOCITY : place.field == Song::Field::DELAY ? ColumnType::DELAY
                : place.field == Song::Field::COMMAND ? ColumnType::TRACK_FX : ColumnType::NOTE;
      for (int k = 0; k < cell_info->second.getColumnCount(); k++) {
	if (cell_info->second.getColumnType(k) != want) continue;
	if (want != ColumnType::TRACK_FX && cell_info->second.getNoteNumber(k) != place.column) continue;
	new_cursor.track = static_cast<int>(at - track_ids.begin());
	new_cursor.col = k;
	new_cursor.subcol = 0;
	break;
      }
    }
  }

  if (cursorWidth() > 1 && !new_cursor.isOnLocator() && !track_ids.empty()) {
    auto it = track_info.find(track_ids[static_cast<size_t>(new_cursor.track)]);
    if (it != track_info.end()) anchorWideCursor(it->second);
  }

  auto score_total_columns = 0;
  for (auto wd : track_info) score_total_columns += wd.second.getColumnCount();

  // computeScrollPosition() has no notion of the locator slot itself -
  // track_ids.size(), one past every real track, is the target it treats
  // as "reveal the last track in full" (see its own comment), which is
  // what actually needs to happen for the locator area right after it
  // to become visible too. new_cursor.track/col stay exactly where they
  // already are either way (see GridPosition::scope's own comment).
  auto scroll_target_track = new_cursor.isOnLocator() ? static_cast<int>(track_ids.size()) : new_cursor.track;
  auto scroll_target_col = new_cursor.isOnLocator() ? 0 : new_cursor.col;
  auto new_scroll = current_scroll_;
  new_scroll.row = new_row;
  if (tracks_detached_ && (new_cursor.track != current_cursor.track || new_cursor.col != current_cursor.col || new_cursor.scope != current_cursor.scope))
    tracks_detached_ = false;
  if (!view_detached_ && !tracks_detached_) {
    new_scroll = computeScrollPosition(current_scroll_, new_row, scroll_target_track, scroll_target_col, track_ids, track_info, cols, gutterWidth());
  }
  // Otherwise rows follow the playhead and the sideways position stays put.

  // Smooth scrolling: the shown top trails the logical one by an offset
  // that eases to zero; a jump too far to follow just lands.
  {
    // Live View's columns each scroll by themselves, below.
    const bool animate = getPlane().smoothScroll() && !styles.reducedMotion();
    bool smooth = animate && !isLiveMode();
    auto now = uiNow();
    double seconds = std::min(0.1, std::chrono::duration<double>(now - row_anim_tick_).count());
    row_anim_tick_ = now;
    RowAddress top{ view_block_, new_row };
    if (smooth && anim_top_valid_) {
      int moved = source_->rowsBetween(anim_top_, top);
      if (std::abs(moved) <= kMaxSmoothScrollRows) row_offset_ -= moved;
      else row_offset_ = 0.0;
    } else {
      row_offset_ = 0.0;
    }
    anim_top_ = top;
    anim_top_valid_ = true;
    if (row_offset_ != 0.0) {
      row_offset_ -= row_offset_ * (1.0 - std::exp(-seconds / 0.06));
      if (std::abs(row_offset_) < 0.02) row_offset_ = 0.0;
    }
    smooth_cursor_ = getPlane().smoothScroll();
    row_band_phase_ = 0.0;
    if (smooth && !isLiveMode() && !view_detached_ && !track_ids.empty() && source_->trackScrollRate(track_ids.front()) > 0.0) {
      // A playing view keeps up with the playhead exactly: the line moves down
      // the screen until it reaches the margin, then holds still while the
      // rows scroll under it.
      auto top_line = source_->rowsBetween(top, point);
      bool pinned = top_line >= rows - heading_height - 1 - (pointing ? 0 : std::min(kScrollMargin, (std::max(rows - heading_height, 1) - 1) / 2));
      row_offset_ = pinned ? playPhase(info) : 0.0;
      row_band_phase_ = pinned ? 0.0 : playPhase(info);
    }
    int delta = static_cast<int>(std::floor(row_offset_));
    if (delta != draw_row0_ - new_row) force_full_redraw_ = true;
    draw_row0_ = new_row + delta;

    columns_shifted_ = false;
    bool columns = getPlane().smoothScroll() && isLiveMode();
    columns_planes_in_use_ = columns;
    auto top_address = source_->normalize(view_block_, new_row);
    for (auto id : track_ids) {
      auto & column = column_scroll_[id];
      if (!columns) {
        column = ColumnScroll();
        continue;
      }
      long line = source_->trackLine(id, top_address);
      if (animate && column.valid && std::labs(line - column.line) <= kMaxSmoothScrollRows)
        column.offset -= static_cast<double>(line - column.line);
      else
        column.offset = 0.0;
      column.line = line;
      column.valid = true;
      column.band_phase = 0.0;
      if (animate && source_->trackScrollRate(id) > 0.0 && !view_detached_) {
        // A playing column keeps up with its playhead exactly: its line moves
        // down the screen until it reaches the margin, then holds still while
        // the column scrolls under it.
        int visible = std::max(rows - heading_height, 1);
        int margin = std::min(kScrollMargin, (visible - 1) / 2);
        bool pinned = source_->rowsBetween(RowAddress{view_block_, new_row}, source_->trackCursor(id)) >= visible - 1 - margin;
        column.offset = pinned ? playPhase(info) : 0.0;
        column.band_phase = pinned ? 0.0 : playPhase(info);
      } else if (column.offset != 0.0) {
        column.offset -= column.offset * (1.0 - std::exp(-seconds / 0.06));
        if (std::abs(column.offset) < 0.02) column.offset = 0.0;
      }
      int column_delta = static_cast<int>(std::floor(column.offset));
      if (column_delta != column.delta) force_full_redraw_ = true;
      column.delta = column_delta;
      if (column.offset != 0.0) columns_shifted_ = true;
    }
  }

  // GridPosition::operator!= already covers track/col/subcol/scope (.row
  // is never set on a cursor, only current_scroll_) - one comparison
  // instead of a field-by-field list that has to be remembered and kept
  // in sync by hand whenever GridPosition itself gains a new field.
  // A group that is gone, or whose stack the cursor no longer stands on, is no longer selected.
  if (group_id_ >= 0) {
    auto stops = groupsBefore(song, track_ids, new_cursor.track);
    const bool stands = onMaster() ? isLiveMode() && new_cursor.track + 1 == static_cast<int>(track_ids.size())
                                   : std::find(stops.begin(), stops.end(), group_id_) != stops.end();
    if (!stands || new_cursor.col != 0 || new_cursor.isOnLocator()) selectGroup(-1);
  }
  bool cursor_changed = new_cursor != current_cursor || group_id_ != shown_group_;
  shown_group_ = group_id_;
  if (!focused) commitPendingValue();

  current_cursor = new_cursor;

  // Song::getCurrentTrackId() is the one shared "current track" every
  // buffer viewing this Song, and every command that needs a target track
  // regardless of which widget has focus, reads - set it when this cursor
  // moves, this widget gains focus, or there's no valid current track yet
  // (startup, or it was deleted), never unconditionally every frame, or it
  // would overwrite whatever another widget just selected.
  // track.isOnLocator() still leaves .track at a real, valid index
  // (GridPosition.h's own comment), so no special-casing needed for it.
  bool current_track_valid = std::find(track_ids.begin(), track_ids.end(), song.getCurrentTrackId()) != track_ids.end() ||
                             (group_id_ >= 0 && song.getCurrentTrackId() == group_id_);
  bool takes_current_track = cursor_changed || (focused && !current_focused_) || !current_track_valid;
  if (takes_current_track && !track_ids.empty() && current_cursor.track >= 0 && current_cursor.track < static_cast<int>(track_ids.size())) {
    const int wanted = cursorTrackId(track_ids, current_cursor.track);
    getController().refusesSelection(wanted);
    song.setCurrentTrackId(wanted);
    if (group_id_ >= 0 && song.getCurrentTrackId() != wanted) selectGroup(-1); // a running take pins the selection
    // The arm follows the cursor; a running take pins the selection, so the cursor goes back to it.
    auto selected = std::find(track_ids.begin(), track_ids.end(), song.getCurrentTrackId());
    if (selected != track_ids.end() && static_cast<int>(selected - track_ids.begin()) != current_cursor.track) {
      current_cursor.track = static_cast<int>(selected - track_ids.begin());
      force_full_redraw_ = true;
    } else if (getController().hasAnyTrackArmed() && getController().getArmedTrack() != song.getCurrentTrackId()) {
      getController().armTrack(song.getCurrentTrackId());
    }
  }
  seen_current_ = song.getCurrentTrackId();
  if (isEditArmed() != seen_armed_) {
    seen_armed_ = isEditArmed();
    force_full_redraw_ = true;
  }

  // Always something to highlight - degenerates to just the note under the
  // cursor when no mark is set (see getEffectiveSelectionBounds). Computed
  // after current_cursor is updated above, so it reflects where the cursor
  // just moved *to* this frame, not where it was before.
  if (whole_song_ && !(wholeSongAnchorNow() == whole_song_anchor_)) whole_song_ = false;
  auto sel_bounds = getEffectiveSelectionBounds(song, track_ids);
  bool editor_redraw = inline_editor_.consumeRedrawRequest();

  // sel_bounds already reflects every piece of state that can change the
  // effective selection (mark set/cleared/moved, point moved, playhead
  // row moved, scope flipped, ...) via getEffectiveSelectionBounds()'s own
  // inputs, so a single comparison against last frame's bounds stands in
  // for what used to be a hand-rolled diff of each of those pieces
  // separately (see SelectionBounds::operator==).
  // A pass fading in or out keeps redrawing, once more after it ends.
  if (scene_source_) scene_source_->setReducedMotion(styles.reducedMotion());
  bool fading = isLiveMode() && scene_source_->isFading();
  // How focused the widget is, eased: its cursor fades between the focused and unfocused look.
  focus_ = fades_.value(0, focused ? 1.0f : 0.0f, !styles.reducedMotion(), uiNow());
  // One more frame after it ends draws the final state.
  bool focus_fading = fades_.active(uiNow()) || focus_fade_drawn_;
  focus_fade_drawn_ = fades_.active(uiNow());
  fades_.sweep();
  if (focus_fading) force_full_redraw_ = true;
  if (fading || fading_drawn_) force_full_redraw_ = true;
  // The rows move: every frame of the animation, and one more at its end.
  if (rowsShifted() || row_anim_drawn_) force_full_redraw_ = true;
  row_anim_drawn_ = rowsShifted();
  fading_drawn_ = fading;
  // Tracks Live View has taken over show faded in the arrangement.
  std::vector<int> taken_over;
  if (!isLiveMode())
    for (int id : track_ids)
      if (getController().getClipPlayer().isTakenOver(id)) taken_over.push_back(id);
  if (taken_over != current_taken_over_) force_full_redraw_ = true;
  current_taken_over_ = taken_over;
  if (score_pattern != current_score_pattern ||
      song.getMajorVersion() != current_song_version ||
      score_total_columns != current_score_total_columns ||
      new_scroll != current_scroll_ ||
      sel_bounds != current_sel_bounds_ ||
      focused != current_focused_ ||
      editor_redraw ||
      force_full_redraw_ ||
      // The single-row repaints below assume the view starts in the
      // cursor's own block, which Live View's - or one scrolled back
      // into the block before - doesn't.
      ((isLiveMode() || view_block_ != score_pattern) && (cursor_changed || row_edited || score_playing_row != current_score_playing_row)) ||
      // A short Pattern repeats (Pattern::getEffectiveRow()), so an edit
      // can be visible at other screen rows too, not just the cursor's -
      // the single-row repaint below can't know which, so fall back to a
      // full redraw.
      row_edited) {
    render_all = true;
    force_full_redraw_ = false;
  }

  bool meters_changed = updateMeters(info, track_ids);
  bool need_redraw = false;
  if (render_all) {
    current_scroll_ = new_scroll;

    erase();
    setFgColor(styles.window_border_color);
    setBgColor(styles.window_bg_color);
    fill();
    getPlane().setScrollOffset(row_offset_ == 0.0 ? 0.0 : row_offset_ - std::floor(row_offset_), 0);
    syncColumnPlanes(track_ids);

    renderHeading(styles, track_ids, track_info, focused);
    // One row more than fits while the rows are between two positions.
    column_starts_.assign(track_ids.size(), -1);
    cursor_x0_ = cursor_x1_ = cursor_sub_x0_ = cursor_sub_x1_ = -1;
    int drawn_rows = rows - heading_height + (rowsShifted() ? 1 : 0);
    for (auto row = 0; row < drawn_rows; row++) {
      auto address = source_->normalize(view_block_, row + draw_row0_);
      renderRow(styles, heading_height, track_ids, track_info, row, address.block == score_pattern && address.row == score_playing_row, sel_bounds, focused);
    }
    need_redraw = true;
  } else if (current_score_playing_row != score_playing_row) {
    renderHeading(styles, track_ids, track_info, focused);
    renderRow(styles, heading_height, track_ids, track_info, current_score_playing_row - current_scroll_.row, false, sel_bounds, focused);
    renderRow(styles, heading_height, track_ids, track_info, score_playing_row - current_scroll_.row, true, sel_bounds, focused);
    need_redraw = true;
  } else if (cursor_changed || row_edited) {
    renderRow(styles, heading_height, track_ids, track_info, score_playing_row - current_scroll_.row, true, sel_bounds, focused);
    need_redraw = true;
  } else if (info.getVoiceCount() != current_voice_count_ || meters_changed) {
    // The per-track sparkline lives in the heading row and needs to keep
    // animating every block a voice is actually sounding - including a
    // manually-auditioned note or its note-off release tail, with the
    // sequencer stopped, not just while the transport is playing (the
    // other branches above only catch that case). current_voice_count_
    // covers the one extra redraw needed right as the last voice
    // finishes, and a meter's own change (in steps it can draw) the ones after it while the
    // smoothed level falls back, so the meter drops to silent instead of freezing.
    renderHeading(styles, track_ids, track_info, focused);
    need_redraw = true;
  }

  // A note that has just started fades out frame by frame: redraw the rows around each
  // playhead that can still hold a lit one.
  if (!render_all && flash_rows_needed) {
    double row_seconds = info.isPlaying() ? info.getRowSeconds() : flash_row_seconds_;
    int lit_rows = row_seconds > 0.0 ? std::clamp(static_cast<int>(std::ceil(StyleProvider::kNoteFlashSeconds / row_seconds)), 1, 32) : 1;
    std::vector<int> lines;
    for (int id : track_ids) {
      RowAddress at;
      if (info.isPlaying()) {
        if (!has_playhead(id)) continue;
        at = source_->trackCursor(id);
      } else {
        auto stopped = last_playheads_.find(id);
        if (stopped == last_playheads_.end()) continue;
        at = stopped->second.at;
      }
      int line = source_->rowsBetween(RowAddress{view_block_, current_scroll_.row}, at);
      for (int back = 0; back <= lit_rows; back++) lines.push_back(line - back);
    }
    std::sort(lines.begin(), lines.end());
    lines.erase(std::unique(lines.begin(), lines.end()), lines.end());
    for (int line : lines) {
      if (line < 0 || line >= rows - heading_height + (rowsShifted() ? 1 : 0)) continue;
      auto address = source_->normalize(view_block_, line + draw_row0_);
      renderRow(styles, heading_height, track_ids, track_info, line, address.block == score_pattern && address.row == score_playing_row, sel_bounds, focused);
      need_redraw = true;
    }
  }

  updateCursorBands(styles, track_ids, heading_height, rows, RowAddress{view_block_, new_row}, focused);
  if (bands_changed_) need_redraw = true;

  int new_tempo = song.getTempo();
  
  if (render_all || new_tempo != current_tempo || cursor_changed) {    
    current_tempo = new_tempo;
    
    need_redraw = true;
  }
  
  current_score_pattern = score_pattern;
  current_score_playing_row = score_playing_row;
  current_score_total_columns = score_total_columns;
  current_song_version = song.getMajorVersion();
  current_voice_count_ = info.getVoiceCount();
  row_edited = false;

  current_sel_bounds_ = sel_bounds;
  current_focused_ = focused;

  // Row/heading repaints above may have drawn over the open editor's field.
  inline_editor_.paintBackdrop();

  if (chord_palette_.open || palette_drawn_) {
    renderChordPalette();
    need_redraw = true;
  }

  return need_redraw;
}

// Smooths each track's meter and says whether any moved by a step the renderer can show.
bool PatternEditor::updateMeters(const PlaybackInfo & info, const std::vector<int> & track_ids) {
  const int levels = charts_ ? charts_->sparklineSteps(getPlane(), 1) : 1;
  bool changed = false;
  auto now = uiNow();
  for (auto track_id : track_ids) {
    auto & smoothing = meter_smoothing_[track_id];
    auto elapsed = std::chrono::duration<float>(now - smoothing.last_update).count();
    auto dt = std::min(elapsed, 0.25f);
    smoothing.last_update = now;
    const auto & track = info.getTrackInfo(track_id);
    bool sampled = meter_intervals_ && meter_intervals_->hasReading(track_id);
    float latest = level_meter::fraction(track.getMeterValue());
    auto reading = sampled ? meter_intervals_->reading(track_id) : level_meter::IntervalReading{latest, latest, track.isClipping()};
    // The tiny one-cell meter has no separate peak marker.
    auto fraction = direct_meters_ ? reading.peak : level_meter::fraction(smoothing.ballistics.update(info.getTrackInfo(track_id).getMeterValue(), dt));
    smoothing.fraction = fraction;
    auto steps = smoothing.held.update(fraction, levels);
    if (steps != smoothing.steps) changed = true;
    smoothing.steps = steps;
    bool lit = smoothing.clip_hold.update(reading.clipped, direct_meters_ ? elapsed : dt);
    if (lit != smoothing.clip_lit) changed = true;
    smoothing.clip_lit = lit;
  }
  return changed;
}

void PatternEditor::handleMidiEvent(const MidiEvent & ev) {
  auto track_ids = trackIds(getController().getSong());
  int track_id = track_ids[static_cast<size_t>(new_cursor.track)];

  MidiNoteInput::Options options;
  options.write = writesNotes();
  // A key on a group track plays its stack; written, MidiNoteInput gives it to the stack's first track.
  if (group_id_ >= 0) track_id = group_id_;
  options.pressure_follows_transport = source_->cursorFollowsTransport();
  // A cursor that neither follows the transport nor a playing clip's
  // playhead isn't on the transport's row, so its sub-row position says
  // nothing about where a note belongs.
  options.delay = source_->cursorFollowsTransport() || source_->cursorLocked() ? getController().getPlaybackInfo().getCurrentDelay() : 0;
  // Writes into whatever's actually active at the cursor's row - see
  // keyDown()'s own raw-key note entry for the same resolution.
  if (midi_input_.handle(ev, getController(), track_id, options, [this](int id) { return source_->edit(id, source_->cursor()); })) {
    row_edited = true;
    if (ev.getType() == MidiEvent::NOTE_ON && ev.getVelocity() > 0) noteEntered(track_id, source_->cursor());
  }
}

void PatternEditor::writeReleaseOff(int row, int track_id, int column, int delay, NoteOwner owner) {
  const auto cell = noteColumnOf(getController().getSong(), track_id, column);
  getController().writeReleaseOff(auto_record_cleared_rows_, auto_started_playback_, row, cell.first, cell.second, delay, owner);
}

void PatternEditor::claimColumn(int track_id, int column, NoteOwner owner) {
  const auto cell = noteColumnOf(getController().getSong(), track_id, column);
  getController().claimNoteColumn(cell.first, cell.second, owner);
}

bool PatternEditor::transportRuns() const { return getController().getPlaybackInfo().isPlaying() && source_->cursorFollowsTransport(); }

void PatternEditor::noteStruck(int track_id, RowAddress row, int column) {
  strikes_[noteColumnOf(getController().getSong(), track_id, column)] = {row, getController().now()};
}

bool PatternEditor::struckHere(int track_id, RowAddress row, int column) const {
  const auto & song = getController().getSong();
  const auto it = strikes_.find(noteColumnOf(song, track_id, column));
  if (it == strikes_.end() || it->second.row != row) return false;
  if (!transportRuns()) return true;
  // A loop comes back to the row: no row lasts as long as two, swing included.
  return getController().now() - it->second.time < std::chrono::duration<double>(2 * 15.0 / std::max<int>(song.getTempo(), 1));
}

void PatternEditor::dropStaleGlides(int track_id, RowAddress row, const std::vector<int> & columns) {
  std::set<int> leaves;
  for (int column : columns) leaves.insert(noteColumnOf(getController().getSong(), track_id, column).first);
  // Beside a placed clip's notes the arrangement has a command of its own.
  auto grid = source_->editGrid(row, true);
  for (int leaf : leaves) {
    int note_row = 0, command_row = 0;
    auto notes = grid->find(leaf, row.row, note_row);
    if (!notes || !pitch_glide::onlyStrikes(notes, note_row, [&](int column) { return struckHere(leaf, row, column); })) continue;
    pitch_glide::eraseRow(notes, note_row);
    if (auto commands = grid->findCommands(leaf, row.row, command_row)) pitch_glide::eraseRow(commands, command_row);
  }
}

bool PatternEditor::ownsColumn(int track_id, int column, NoteOwner owner) const {
  const auto cell = noteColumnOf(getController().getSong(), track_id, column);
  return getController().ownsNoteColumn(cell.first, cell.second, owner);
}

void
PatternEditor::onRowAdvanced(Controller & controller) {
  auto & info = controller.getPlaybackInfo();
  if (!info.isPlaying() || !source_->cursorFollowsTransport()) return;
  // A held note owns its column until its release: whatever the take
  // passes there (an old note-off included) would otherwise cut it short.
  // A key another entry has taken the column from clears nothing.
  for (auto & [key, held] : active_keyboard_notes_) clearPassedRows(held, info.getAbsolutePosition());
  if (raised_.key >= 0) clearPassedRows(raised_.note, info.getAbsolutePosition());
}

void PatternEditor::clearPassedRows(ActiveKeyboardNote & held, int up_to) {
  auto & controller = getController();
  // A chord's key sounds in the entry's columns, not in the one kept for it. A Tenor holds both of its own; the closing note's is the Alto's.
  std::vector<int> columns{held.note_column};
  if (held.silent_bass) columns = held.mid_columns;
  if (held.body_key && chord_entry_.open) {
    columns = {chord_entry_.first_abs};
    if (!chord_entry_.shifted) columns.push_back(chord_entry_.first_abs + 1);
  }
  if (held.silent_bass && columns.size() > static_cast<size_t>(chords::kTenorColumns)) columns.resize(chords::kTenorColumns);
  for (int row = std::max(held.row, held.cleared_to) + 1; row <= up_to; row++) {
    for (int column : columns) {
      if (!ownsColumn(held.track_id, column, held.owner)) continue;
      const auto cell = noteColumnOf(controller.getSong(), held.track_id, column);
      controller.clearNoteCell(row, cell.first, cell.second);
    }
  }
  held.cleared_to = std::max(held.cleared_to, up_to);
}

std::vector<PatternEditor::HeldCell> PatternEditor::heldCells(int key) {
  std::vector<HeldCell> cells;
  auto it = active_keyboard_notes_.find(key);
  if (it == active_keyboard_notes_.end()) return cells;
  const auto & held = it->second;
  // The keys of a hammer line share the line's notes.
  for (const HammerLine * line : {&hammer_bass_, &hammer_chord_}) {
    if (std::none_of(line->keys.begin(), line->keys.end(), [&](const HammerKey & k) { return k.key == key; })) continue;
    for (auto & slot : line->slots) {
      if (slot.value) cells.push_back({line->track_id, slot.live, slot.written, *slot.value});
    }
    return cells;
  }
  if (held.hammer) return cells;
  if (held.body_key) {
    auto & s = chord_entry_;
    if (!held.chord || !s.open) return cells; // another body took its place
    std::vector<size_t> order;
    for (size_t i = 0; i < s.slot_values.size(); i++) {
      if (s.slot_values[i]) order.push_back(i);
    }
    // The body sounds lowest first, in the columns the arpeggio found; on a stack, each note where it is written.
    if (cursorRows(s.row) <= 1) std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return s.slot_values[a].value_or(0) < s.slot_values[b].value_or(0); });
    const bool stack = getController().chordPlayer().isStack(s.track_id);
    for (size_t rank = 0; rank < order.size(); rank++) {
      const int written = s.first_abs + static_cast<int>(order[rank]);
      const int live = rank >= s.added_voices.size() ? -1 : stack ? written
                                                                  : s.added_voices[rank];
      cells.push_back({s.track_id, live, written, s.slot_values[order[rank]].value_or(0)});
    }
    return cells;
  }
  if (!held.silent_bass) {
    const int written = held.off_column == -2 ? -1 : held.off_column >= 0 ? held.off_column
                                                                          : held.note_column;
    cells.push_back({held.track_id, held.note_column, written, held.value});
  }
  for (size_t i = 0; i < held.mid_columns.size(); i++) {
    if (held.mid_values[i] >= 0) cells.push_back({held.track_id, held.mid_columns[i], held.mid_columns[i], held.mid_values[i]});
  }
  return cells;
}

void PatternEditor::padPressure(int pad_id, int velocity) {
  const int key = kPadKeyBase + pad_id;
  auto & controller = getController();
  auto & song = controller.getSong();
  auto & info = controller.getPlaybackInfo();
  const auto pressure = static_cast<short>(velocity::from7(velocity));
  auto play = [&](std::pair<int, int> cell, int value, short level) {
    controller.getPlaybackEventQueue().push(std::make_unique<PlaybackControlEvent>(PlaybackControlEvent::NOTE_PRESSURE, controller.getCurrentSongName(), cell.first, cell.second, value, level));
  };
  if (controller.chordPlayer().holds(key)) {
    for (auto cell : controller.chordPlayer().soundingCells(key)) play(cell, 0, pressure);
    return;
  }
  const auto cells = heldCells(key);
  if (cells.empty()) return;
  // Stored only where the transport gives it rows of its own: the note's row holds the note.
  const bool write = writesNotes() && info.isPlaying() && source_->cursorFollowsTransport();
  std::optional<Song::Edit> edit;
  if (write) edit.emplace(song, "note pressure", Song::Edit::Kind::CONTENT);
  for (auto & cell : cells) {
    short level = pressure;
    if (write && cell.written >= 0 && ownsColumn(cell.track_id, cell.written, active_keyboard_notes_[key].owner)) {
      const auto at = noteColumnOf(song, cell.track_id, cell.written);
      auto write_row = [this, key, at](int row, short value) {
        auto held = active_keyboard_notes_.find(key);
        if (held == active_keyboard_notes_.end()) return;
        clearPassedRows(held->second, row);
        getController().applyNotePressure(row, at.first, at.second, value, 0);
      };
      auto current_row = [this]() {
        auto & playback = getController().getPlaybackInfo();
        return playback.isPlaying() ? playback.getAbsolutePosition() : -1;
      };
      level = controller.notePressure(info.getAbsolutePosition(), at.first, at.second, pressure, info.getCurrentDelay(), write_row, current_row);
      pressed_cells_[key].insert(at);
    }
    if (cell.live >= 0) play(noteColumnOf(song, cell.track_id, cell.live), cell.value, level);
  }
}

void PatternEditor::endPressure(int key) {
  auto it = pressed_cells_.find(key);
  if (it == pressed_cells_.end()) return;
  for (auto [track_id, column] : it->second) getController().endNotePressure(track_id, column);
  pressed_cells_.erase(it);
}

vector<int>
PatternEditor::getActiveNoteTrackIds() const {
  // Almost always just one (the cursor's own track at press time), but
  // each active note stores its own track_id, the same union-of-tracks
  // approach LaunchpadManager::getActiveNoteTrackIds() uses, so this stays
  // correct even in the edge case of the cursor moving to a different
  // track mid-hold.
  vector<int> track_ids;
  for (auto & [ id, note ] : active_keyboard_notes_) {
    if (find(track_ids.begin(), track_ids.end(), note.track_id) == track_ids.end()) {
      track_ids.push_back(note.track_id);
    }
  }
  return track_ids;
}

void
PatternEditor::saveEditingState(const string & name) {
  if (name.empty()) return; // startup - nothing has been active under this name yet
  auto & state = buffer_states_[name];
  state.current_cursor = current_cursor;
  state.new_cursor = new_cursor;
  state.current_scroll = current_scroll_;
  state.edit_step_size = edit_step_size;
  state.current_song_version = current_song_version;
  state.midi_input = midi_input_;
  state.active_keyboard_notes = active_keyboard_notes_;
  state.auto_started_playback = auto_started_playback_;
  state.auto_record_cleared_rows = auto_record_cleared_rows_;
  state.last_cleared_row = last_cleared_row_;
  state.selection_active = selection_active_;
  state.selection_start_pattern = selection_start_pattern_;
  state.selection_start_row = selection_start_row_;
  state.selection_start_track = selection_start_track_;
  state.selection_start_col = selection_start_col_;
  state.selection_start_scope = selection_start_scope_;
  state.selection_start_group = selection_start_group_;
  state.current_sel_bounds = current_sel_bounds_;
  state.locator_screen_row = locator_screen_row_;
  state.locator_screen_col = locator_screen_col_;
  state.track_name_screen_col = track_name_screen_col_;
  state.track_name_screen_width = track_name_screen_width_;
}

void
PatternEditor::loadEditingState(const string & name) {
  whole_song_ = false;
  auto & state = buffer_states_[name]; // default-constructs a fresh slot for a never-before-visited buffer
  current_cursor = state.current_cursor;
  new_cursor = state.new_cursor;
  current_scroll_ = state.current_scroll;
  view_detached_ = false;
  edit_step_size = std::max(state.edit_step_size, 1);
  current_song_version = state.current_song_version;
  midi_input_ = state.midi_input;
  active_keyboard_notes_ = state.active_keyboard_notes;
  auto_started_playback_ = state.auto_started_playback;
  auto_record_cleared_rows_ = state.auto_record_cleared_rows;
  last_cleared_row_ = state.last_cleared_row;
  selection_start_pattern_ = state.selection_start_pattern;
  selection_start_row_ = state.selection_start_row;
  selection_start_track_ = state.selection_start_track;
  selection_start_col_ = state.selection_start_col;
  selection_start_scope_ = state.selection_start_scope;
  selection_start_group_ = state.selection_start_group;
  current_sel_bounds_ = state.current_sel_bounds;
  locator_screen_row_ = state.locator_screen_row;
  locator_screen_col_ = state.locator_screen_col;
  track_name_screen_col_ = state.track_name_screen_col;
  track_name_screen_width_ = state.track_name_screen_width;
  setSelectionActive(state.selection_active);
}

void
PatternEditor::handleBufferChanged() {
  // Track ids and an open entry belong to the song that was left.
  columns_track_id_ = -1;
  last_entry_ = LastEntry();
  if (chord_palette_.open) {
    chord_palette_ = ChordPalette();
    getController().setNoteHeld(false);
  }
  audition_ = Audition();
  arpeggio_ = Arpeggio();
  raised_ = RaisedTenor();
  raised_chord_ = -1;
  lower_due_.reset();
  if (chord_entry_.open) {
    chord_entry_ = ChordEntry();
    getController().setNoteHeld(false);
  }
  // Prune any buffer_states_ entry for a name that isn't actually open any
  // more - reached whenever a buffer gets killed, or renamed (its old key
  // stops being open the moment Controller::renameActiveBuffer() renames
  // songs_'s own entry, which happens before this listener ever fires).
  // This listener isn't told *why* it fired, only that the active buffer
  // changed, so there's no single name to drop the way Controller's own
  // dropBufferState() calls each know exactly which one to target - a full
  // sweep instead, cheap since buffer counts stay small in practice (the
  // same reasoning the per-buffer editing-state plan gives elsewhere).
  auto live_names = getController().getBufferNames();
  std::set<std::string> live(live_names.begin(), live_names.end());
  for (auto it = buffer_states_.begin(); it != buffer_states_.end(); ) {
    if (live.count(it->first) == 0) it = buffer_states_.erase(it);
    else ++it;
  }

  auto & song = getController().getSong();
  auto new_name = getController().getCurrentSongName();
  if (&song == last_active_song_) {
    // Same Song object as before - a rename, not a real switch (see this
    // method's own header comment) - nothing to save/restore.
    last_active_buffer_name_ = new_name;
    return;
  }
  saveEditingState(last_active_buffer_name_);
  loadEditingState(new_name);
  last_active_song_ = &song;
  last_active_buffer_name_ = new_name;
}

bool PatternEditor::inHeading(int screen_y, int screen_x) const {
  auto [pos_y, pos_x] = screenPosition();
  auto cols = getDim().second;
  const int y = screen_y - pos_y, x = screen_x - pos_x;
  return y >= 0 && y < getController().getSong().getMasterTrack().getDepth() + 1 && x >= 0 && x < cols;
}

int PatternEditor::headingAt(int screen_y, int screen_x) const {
  if (!inHeading(screen_y, screen_x)) return -1;
  auto [pos_y, pos_x] = screenPosition();
  const int y = screen_y - pos_y, x = screen_x - pos_x;
  const Song & song = getController().getSong();
  for (auto & box : heading_boxes_) {
    if (y < box.y || y >= box.y + box.rows || x < box.x || x >= box.x + box.cols) continue;
    const auto ids = trackIds(song);
    const bool has_column = std::find(ids.begin(), ids.end(), box.track_id) != ids.end();
    const bool live_master = isLiveMode() && !ids.empty() && box.track_id == song.getMasterTrack().getInternalId();
    return has_column || live_master || ChordStack::of(song, box.track_id) ? box.track_id : -1;
  }
  return -1;
}

void PatternEditor::setHoveredHeading(int track_id) {
  if (track_id == hovered_heading_) return;
  hovered_heading_ = track_id;
  force_full_redraw_ = true;
}

void PatternEditor::selectHeading(int track_id) {
  auto & song = getController().getSong();
  if (getController().refusesSelection(track_id)) return;
  const auto ids = trackIds(song);
  if (isLiveMode() && track_id == song.getMasterTrack().getInternalId()) {
    setSelectionActive(false);
    showGroup(track_id);
    return;
  }
  auto group = ChordStack::of(song, track_id) ? song.getMasterTrack().getChildByInternalId(track_id) : nullptr;
  // A group has no column: the cursor stands on its first track's.
  auto at = std::find_if(ids.begin(), ids.end(), [&](int id) { return id == track_id || (group && group->getChildByInternalId(id)); });
  if (at == ids.end()) return;
  setSelectionActive(false);
  selectGroup(-1);
  new_cursor.track = static_cast<int>(at - ids.begin());
  new_cursor.col = new_cursor.subcol = 0;
  new_cursor.scope = SelectionScope::NOTE_COLUMN;
  syncCursorTrack(song);
  if (group) selectGroup(track_id);
}

bool PatternEditor::handleMouse(int screen_y, int screen_x, bool release, bool drag) {
  if (release) return true;
  auto & song = getController().getSong();
  auto track_ids = trackIds(song);
  auto [pos_y, pos_x] = screenPosition();
  auto [ rows, cols ] = getDim();
  auto y = screen_y - pos_y, x = screen_x - pos_x;
  auto heading_height = song.getMasterTrack().getDepth() + 1;
  // A drag that reaches past the top or bottom of the rows scrolls the view
  // along, one row per kDragScrollInterval.
  // With a clip playing, each track's playhead moves on its own, so a region
  // can't be dragged: a click only picks a track and a column.
  if (drag && isLiveMode() && scene_source_->anyPlaying()) return true;
  bool past_edge = drag && x >= 0 && x < cols && (y < heading_height || y >= rows);
  if (past_edge) {
    auto now = uiNow();
    if (now - drag_scroll_time_ < kDragScrollInterval) return true;
    drag_scroll_time_ = now;
    auto & info = getController().getPlaybackInfo();
    bool transport_owns_row = info.isPlaying() && source_->cursorFollowsTransport();
    if (!transport_owns_row && !source_->cursorLocked()) source_->moveCursor(y < heading_height ? -1 : 1);
    return true;
  }
  if (y < 0 || y >= rows || x < 0 || x >= cols) return false;
  if (track_ids.empty()) return true;

  bool fresh_press = !drag;
  pointer_scroll_ = true;

  auto row_index = static_cast<size_t>(std::max(0, y - heading_height));
  if (row_index >= row_spans_.size()) return true;
  RowSpans spans = row_spans_[row_index];
  for (auto & heading : heading_spans_) {
    if (std::none_of(spans.columns.begin(), spans.columns.end(), [&](const ColumnSpan & s) { return s.track == heading.track; }))
      spans.columns.push_back(heading);
  }
  std::stable_sort(spans.columns.begin(), spans.columns.end(), [](const ColumnSpan & a, const ColumnSpan & b) { return a.x < b.x; });

  // What the pointer is over: the last column starting at or left of it.
  const ColumnSpan * hit = nullptr;
  for (auto & span : spans.columns) {
    if (span.x <= x) hit = &span;
  }
  bool on_locator = spans.locator_x >= 0 && x >= spans.locator_x;
  if (isLiveMode() && !fresh_press) {
    // A drag in Live View stays in the track it started in: the pointer
    // picks the nearest of that track's columns instead.
    hit = nullptr;
    const ColumnSpan * first = nullptr;
    for (auto & span : spans.columns) {
      if (span.track != mouse_anchor_.track) continue;
      if (!first) first = &span;
      if (span.x <= x) hit = &span;
    }
    if (!hit) hit = first;
    if (!hit) return true;
    on_locator = false;
  }
  if (fresh_press) selectGroup(-1);

  GridPosition target = new_cursor;
  if (on_locator) {
    target.scope = SelectionScope::LOCATOR;
  } else if (hit) {
    target.scope = SelectionScope::NOTE_COLUMN;
    target.track = hit->track;
    target.col = hit->col;
    target.subcol = 0;
    auto all_track_info = getTrackInformation(song, current_scroll_.row);
    auto it = all_track_info.find(track_ids[static_cast<size_t>(hit->track)]);
    if (it != all_track_info.end() && !it->second.collapsed_) {
      // A hex-digit column's cell under the pointer is what a nibble edit touches.
      auto width = 0;
      switch (it->second.getColumnType(hit->col)) {
      case ColumnType::TRACK_FX: width = 4; break;
      case ColumnType::LOCAL_FX: width = 3; break;
      case ColumnType::VELOCITY: case ColumnType::DELAY: width = 2; break;
      default: break;
      }
      if (width > 0) target.subcol = std::clamp(x - hit->content_x, 0, width - 1);
    } else if (it != all_track_info.end() && it->second.collapsed_) {
      target.col = 0;
    }
  }
  // Left of every column (the row-number gutter): only the row is picked.

  bool moved_track = target.track != new_cursor.track;
  if (fresh_press) setSelectionActive(false);
  auto previous = new_cursor;
  new_cursor = target;
  if (moved_track) syncCursorTrack(song); // the new track's own position is where the cursor row goes

  // The row under the pointer, as a move from the cursor's own line.
  // Playback owns it where the cursor is the transport's position.
  auto & info = getController().getPlaybackInfo();
  bool transport_owns_row = info.isPlaying() && source_->cursorFollowsTransport();
  if (transport_owns_row) {
    // nothing to move
  } else if (source_->cursorLocked()) {
    if (fresh_press) reportLockedCursor();
  } else {
    auto line = source_->rowsBetween({view_block_, draw_row0_}, source_->cursor());
    auto delta = (y - heading_height) - line;
    if (delta != 0) source_->moveCursor(limitToSelectionPattern(delta));
  }

  auto point = source_->cursor();
  GridPosition here = new_cursor;
  if (fresh_press) {
    mouse_anchor_ = { point.block, point.row, here.track, here.col, here.scope };
  } else if (!selection_active_ && (here != previous || point.row != mouse_last_row_)) {
    // The first movement of a drag: the press cell becomes the mark.
    selection_start_pattern_ = mouse_anchor_.block;
    selection_start_row_ = mouse_anchor_.row;
    selection_start_track_ = mouse_anchor_.track;
    selection_start_col_ = mouse_anchor_.col;
    selection_start_scope_ = mouse_anchor_.scope;
    selection_start_group_ = -1;
    setSelectionActive(true);
  }
  mouse_last_row_ = point.row;
  return true;
}

// A velocity or delay is one integer: its hex digits are held here, not in
// the song, until the cursor leaves the cell, so playback never hears a
// half-typed value.
bool
PatternEditor::PendingNibbles::matches(int track, int column, ColumnType t, RowAddress a) const {
  return valid && track_id == track && note_column == column && type == t && at == a;
}

void
PatternEditor::commitPendingValue() {
  if (!pending_.valid) return;
  auto p = pending_;
  pending_ = PendingNibbles();
  auto & song = getController().getSong();
  auto edit_target = source_->edit(p.track_id, p.at);
  if (!edit_target.pattern) return;
  auto notes = edit_target.pattern->getNotes(edit_target.effective_row);
  Note note;
  if (p.note_column < static_cast<int>(notes.size())) note = notes[static_cast<size_t>(p.note_column)];
  if (p.type == ColumnType::VELOCITY) {
    // A velocity on an empty cell is aftertouch (pressure 0 there is nothing).
    if (note.isDefined())
      note.setVelocity(p.value);
    else if (p.value > 0)
      note = Note::aftertouch(static_cast<short>(p.value));
  } else {
    note.setDelay(p.value);
  }
  Song::Edit edit(song, "edit velocity or delay", Song::Edit::Kind::CONTENT, Song::Edit::Origin::USER, true);
  edit_target.pattern->setNote(edit_target.effective_row, p.note_column, note);
  row_edited = true;
}

// A left press, the pointer moving with it held, or its release.
bool PatternEditor::openContextMenu(const cellui::MouseDown & e) {
  getController().getSong().breakTypingRun();
  if (inline_editor_.isOpen()) return true;
  closeChordPalette(true);
  auto [pos_y, pos_x] = screenPosition();
  auto [rows, cols] = getDim();
  const int y = e.row - pos_y, x = e.col - pos_x;
  if (y < 0 || y >= rows || x < 0 || x >= cols) return false;
  const bool heading = inHeading(e.row, e.col);
  // A click goes to the cell, unless a selection is there to act on: a menu of the heading is about the track.
  if (heading) {
    const int track_id = headingAt(e.row, e.col);
    if (track_id < 0) return false;
    selectHeading(track_id);
  } else if (!selection_active_) {
    handleMouse(e.row, e.col, false, false);
  }
  OpenContextMenu menu;
  menu.row = e.row;
  menu.col = e.col;
  if (heading) {
    menu.items = {ContextMenuItem::named("Monitor", "cycle-monitor"), ContextMenuItem::named("Mute", "toggle-mute"), ContextMenuItem::named("Solo", "toggle-solo"), ContextMenuItem::named("Arm for Recording", "toggle-record-arm"),
                  ContextMenuItem::line(), ContextMenuItem::named("Collapse Track", "toggle-track-collapse")};
  } else {
    menu.items = {ContextMenuItem::named("Cut", "kill-region"),
                  ContextMenuItem::named("Copy", "kill-ring-save"),
                  ContextMenuItem::named("Paste", "yank"),
                  ContextMenuItem::line(),
                  ContextMenuItem::named("Transpose Up", "transpose-region-up"),
                  ContextMenuItem::named("Transpose Down", "transpose-region-down")};
  }
  postToRoot(std::move(menu));
  return true;
}

bool PatternEditor::mouseDown(const cellui::MouseDown & e) {
  if (e.button == 3) return openContextMenu(e);
  if (e.button != 1) return false;
  getController().getSong().breakTypingRun();
  if (inline_editor_.isOpen()) return true;
  if (chordPaletteMouseDown(e)) return true;
  closeChordPalette(true);
  heading_press_.reset();
  if (inHeading(e.row, e.col)) {
    const int track_id = headingAt(e.row, e.col);
    heading_press_ = HeadingPress{track_id, track_id >= 0};
    force_full_redraw_ = true;
    return true;
  }
  return handleMouse(e.row, e.col, false, false);
}

bool PatternEditor::mouseMove(const cellui::MouseMove & e) {
  if (chordPaletteMouseMove(e)) return true;
  if (!e.buttons) setHoveredHeading(headingAt(e.row, e.col));
  if (!(e.buttons & 1)) return false;
  if (heading_press_) {
    const bool over = heading_press_->track_id >= 0 && headingAt(e.row, e.col) == heading_press_->track_id;
    if (over != heading_press_->over) force_full_redraw_ = true;
    heading_press_->over = over;
    return true;
  }
  if (inline_editor_.isOpen()) return true;
  return handleMouse(e.row, e.col, false, true);
}

bool PatternEditor::mouseUp(const cellui::MouseUp & e) {
  if (e.button != 1) return false;
  if (auto press = std::exchange(heading_press_, std::nullopt)) {
    force_full_redraw_ = true;
    if (press->track_id >= 0 && headingAt(e.row, e.col) == press->track_id) selectHeading(press->track_id);
    return true;
  }
  if (inline_editor_.isOpen()) return true;
  if (chordPaletteMouseUp(e)) return true;
  return handleMouse(e.row, e.col, true, false);
}

// The mouse wheel scrolls the view, never the cursor (which in arrangement
// mode is the transport); Shift or a sideways wheel scrolls tracks.
bool PatternEditor::wheel(const cellui::Wheel & e) {
  getController().getSong().breakTypingRun();
  if (inline_editor_.isOpen()) return true;
  if (chordPaletteWheel(e)) return true;
  pointer_scroll_ = false;
  bool sideways = e.dx != 0;
  int direction = sideways ? (e.dx > 0 ? 1 : -1) : (e.dy > 0 ? -1 : 1);
  if (sideways || e.mods.shift)
    scrollViewTracks(direction);
  else
    scrollView(direction * wheel_acceleration_.step(kWheelRows, e, uiNow()));
  return true;
}

bool PatternEditor::keyUp(const cellui::KeyUp & e) {
  // The release of the key that opened the editor must not reach the notes; a held note key's release stops its note.
  if (inline_editor_.keyUp()) return true;
  if (cellui::isShiftKey(e.key)) return lowerHeldKeys();
  auto & song = getController().getSong();
  auto & info = getController().getPlaybackInfo();
  bool transport_owns_row = info.isPlaying() && source_->cursorFollowsTransport();
  (void)song;
  const int note_key = e.base_key > 0 ? e.base_key : e.key; // a key moved up with Shift is released as the key it is
  endPressure(note_key);
  if (getController().chordPlayer().holds(note_key)) {
    getController().chordPlayer().release(note_key);
    return true;
  }
  auto it = active_keyboard_notes_.find(note_key);
  if (it == active_keyboard_notes_.end()) return false;
  auto held = it->second;
  active_keyboard_notes_.erase(it);
  if (note_key == raised_chord_) {
    raised_chord_ = -1;
    lower_due_.reset();
  }
  if (note_key == raised_.key) {
    for (auto & end : endRaisedTenor()) {
      if (transport_owns_row && info.getAbsolutePosition() != end.row) writeReleaseOff(info.getAbsolutePosition(), held.track_id, end.column, info.getCurrentDelay(), end.owner);
    }
  }

  // A key of a hammer line has no voice of its own: the line's notes move or end.
  if (!releaseHammer(note_key, transport_owns_row)) {
    // A chord's notes end with its entry, or did when another took its place.
    if (!held.silent_bass && !held.body_key && held.note_column >= 0) getController().chordPlayer().stopNote(held.track_id, held.note_column);
    // A bass key's Tenor ends with it.
    for (size_t i = 0; i < held.mid_columns.size(); i++) {
      if (held.mid_values[i] >= 0) getController().chordPlayer().stopNote(held.track_id, held.mid_columns[i]);
    }

    // Mirrors LaunchpadManager's own RELEASE handling: while playing,
    // write an explicit off at the row the transport has since reached
    // - unless that's still the note's own row, which would erase the
    // note it belongs to instead of ending it.
    if (held.chord) {
      // A chord entry ends with its last key: the completion still owed is
      // written now, and the offs go in all its columns together.
      bool chord_keys_down = std::any_of(active_keyboard_notes_.begin(), active_keyboard_notes_.end(), [](const auto & kv) { return kv.second.chord; });
      if (!chord_keys_down && chord_entry_.open) {
        if (chord_entry_.pending) applyChordCompletion(true);
        auto release_row = info.getAbsolutePosition();
        if (transport_owns_row && release_row != held.row) {
          for (int i = 0; i < chord_entry_.written; i++) {
            writeReleaseOff(release_row, held.track_id, chord_entry_.first_abs + i, info.getCurrentDelay(), chord_entry_.owner);
          }
        }
        finishChordEntry();
      }
    } else if (transport_owns_row) {
      auto release_row = info.getAbsolutePosition();
      if (release_row != held.row && held.off_column != -2 && held.owner != 0) {
        if (!held.silent_bass) writeReleaseOff(release_row, held.track_id, held.off_column >= 0 ? held.off_column : held.note_column, info.getCurrentDelay(), held.owner);
        for (size_t i = 0; i < held.mid_columns.size(); i++) {
          if (held.mid_values[i] >= 0) writeReleaseOff(release_row, held.track_id, held.mid_columns[i], info.getCurrentDelay(), held.owner);
        }
      }
    }
  }

  // Realtime auto-play-while-held (mirrors LaunchpadManager's own -
  // see its RELEASE branch for the identical reasoning): stop exactly
  // when the last held note key releases, but only if this code
  // started the transport itself - stopAutoRecordSession() itself
  // handles only actually stopping if it's still genuinely playing
  // (the user may have manually stopped it in the meantime).
  if (active_keyboard_notes_.empty() && pending_step_ != 0) {
    stepFromEntry(pending_step_);
    pending_step_ = 0;
  }
  if (auto_started_playback_ && active_keyboard_notes_.empty()) {
    getController().stopAutoRecordSession(auto_started_playback_, auto_record_cleared_rows_, info, auto_record_clip_ids_);
  }
  if (active_keyboard_notes_.empty()) {
    getController().setNoteHeld(false);
    settleLastEntry();
  }
  return true;
}

// Moves the current instrument track to the previous or next instrument of
// the pool; other track types have no instrument of their own to change.
void PatternEditor::stepInstrument(int delta) {
  if (group_id_ >= 0) return;
  auto & song = getController().getSong();
  auto track_ids = trackIds(song);
  if (track_ids.empty()) return;
  auto track = song.getMasterTrack().getChildByInternalId(track_ids[static_cast<size_t>(current_cursor.track)]);
  if (!track || track->getType() != TrackType::INSTRUMENT_CONTROL) return;
  auto & instrument_track = dynamic_cast<const InstrumentTrack &>(*track);
  auto track_internal_id = instrument_track.getInternalId();
  int target = instrument_track.getInstrumentId() + delta;
  if (target < 0 || target >= static_cast<int>(song.getInstrumentPool().getInstruments().size())) return;
  {
    Song::Edit edit(song, "change instrument");
    song.editTrack(track_internal_id, [&](Track & edited) { static_cast<InstrumentTrack &>(edited).setInstrumentId(target); });
  }
  // After the edit has published: the audio thread rebuilds the cleared
  // track's state from the content it holds, which must be the new one.
  getController().getPlaybackEventQueue().push(make_unique<PlaybackControlEvent>(PlaybackControlEvent::CLEAR_VOICES, getController().getCurrentSongName(), track_internal_id));
}

const Color & PatternEditor::cursorColor(const StyleProvider & styles) const {
  return isEditArmed() ? styles.clip_recording_color : styles.highlight_bg_color;
}

Color PatternEditor::rowTintColor(const StyleProvider & styles) const {
  return isEditArmed() ? styles.clip_recording_color : styles.cursor_row_tint_color;
}

Color PatternEditor::rowTint(const StyleProvider & styles, Color base) const {
  return base.blend(StyleProvider::kRowTintAlpha, rowTintColor(styles));
}

bool PatternEditor::isEditArmed() const {
  return getController().hasAnyTrackArmed();
}

// Keys and pads step notes in while armed, except during a take on a group, which records what they play.
bool PatternEditor::writesNotes() const {
  return isEditArmed() && !getController().getTakeGroup() && !onMaster();
}

void PatternEditor::setEditArmed(bool armed, bool announce) {
  auto & controller = getController();
  if (armed == isEditArmed()) return;
  if (armed) {
    auto track_id = controller.getSong().getCurrentTrackId();
    if (track_id < 0) return;
    controller.armTrack(track_id);
  } else {
    if (auto armed_track = controller.getArmedTrack()) controller.disarmTrack(*armed_track);
  }
  seen_armed_ = armed;
  force_full_redraw_ = true; // the cursor and the playhead change colour now
  if (announce) announceEditArm();
}

void PatternEditor::announceEditArm() {
  getController().log(isEditArmed() ? "Edit armed: notes are written" : "Edit disarmed: notes only play");
}

// The Escape's toggle waits to say so: the "ESC-" echo would cover it until the wait is over.
void PatternEditor::bareEscapeBecameMeta() {
  if (!arm_toggled_by_escape_) return;
  arm_toggled_by_escape_ = false;
  setEditArmed(!isEditArmed(), false);
}

void PatternEditor::bareEscapeStood() {
  if (!arm_toggled_by_escape_) return;
  arm_toggled_by_escape_ = false;
  announceEditArm();
}

int PatternEditor::chordKeyWidth(int track_id, bool shifted) const {
  return getController().chordPlayer().keyWidth(track_id, shifted);
}

int PatternEditor::widthOn(int track_id) const {
  return getController().chordPlayer().widthOf(track_id);
}

int PatternEditor::cursorTrackId(const std::vector<int> & track_ids, int index) const {
  if (group_id_ >= 0) return group_id_;
  return index >= 0 && index < static_cast<int>(track_ids.size()) ? track_ids[static_cast<size_t>(index)] : -1;
}

int PatternEditor::cursorWidth() const {
  return widthOn(cursorTrackId(trackIds(getController().getSong()), new_cursor.track));
}

int PatternEditor::cursorColumnCount() const {
  if (auto stack = ChordStack::of(getController().getSong(), group_id_)) return stack->columns();
  return cursorWidth();
}

std::vector<int> PatternEditor::groupsBefore(const Song & song, const std::vector<int> & track_ids, int index) const {
  std::vector<int> out;
  if (index < 0 || index >= static_cast<int>(track_ids.size())) return out;
  std::function<void(const Track &)> visit = [&](const Track & track) {
    if (track.getType() == TrackType::GROUP) {
      // The first column the editor shows of the group's tracks.
      auto first = std::find_if(track_ids.begin(), track_ids.end(), [&](int id) { return track.getChildByInternalId(id) != nullptr; });
      if (first != track_ids.end() && first - track_ids.begin() == index && ChordStack::of(song, track.getInternalId())) out.push_back(track.getInternalId());
    }
    for (auto & child : track.getChildren()) visit(*child);
  };
  visit(song.getMasterTrack());
  return out;
}

void PatternEditor::selectGroup(int group_id) {
  if (group_id == group_id_) return;
  group_id_ = group_id;
  force_full_redraw_ = true;
  if (group_id < 0) return;
  new_cursor.col = new_cursor.subcol = 0;
  new_cursor.scope = SelectionScope::NOTE_COLUMN;
  if (isLiveMode()) {
    if (auto stack = ChordStack::of(getController().getSong(), group_id)) {
      for (auto child : stack->children()) scene_source_->selectClip(child);
    }
  }
}

void PatternEditor::ensureColumns(int track_id, int columns) {
  auto & controller = getController();
  if (auto stack = ChordStack::of(controller.getSong(), track_id)) {
    // A register gets its columns with its first notes: one that is never played takes no room.
    for (auto child : stack->children()) controller.ensureNoteColumns(child, std::min(stack->columnsOf(child), usedNoteColumns(controller.getSong(), child)));
  } else {
    controller.ensureNoteColumns(track_id, columns);
  }
}

PatternEditor::NoteCell PatternEditor::noteCell(int track_id, RowAddress row, int column) {
  const auto cell = noteColumnOf(getController().getSong(), track_id, column);
  return {source_->edit(cell.first, row), cell.second};
}

Note PatternEditor::noteAt(int track_id, RowAddress row, int column) {
  auto cell = noteCell(track_id, row, column);
  return cell.target.pattern->getNote(cell.target.effective_row, cell.column);
}

void PatternEditor::setNoteAt(int track_id, RowAddress row, int column, const Note & note) {
  auto cell = noteCell(track_id, row, column);
  cell.target.pattern->setNote(cell.target.effective_row, cell.column, note);
  if (note.isNoteOn()) noteEntered(track_id, row);
}

void PatternEditor::noteEntered(int track_id, RowAddress row) {
  if (!isLiveMode()) return;
  const auto stack = ChordStack::of(getController().getSong(), track_id);
  entered_.at.clear();
  for (int id : stack ? stack->children() : std::vector<int>{track_id}) entered_.at.emplace_back(id, source_->trackAddress(id, row));
  entered_.degree.reset();
  entered_.notes++;
}

void PatternEditor::chordEntered(int track_id, int note, std::optional<std::size_t> ratio) {
  entered_.degree.reset();
  if (const auto * bass = lowestBass(track_id)) {
    if (!bass->shifted) return; // a Bass is no part of the key's chord
    note = bass->value;
    ratio = bass->ratio;
  }
  auto & song = getController().getSong();
  const auto * track = song.getMasterTrack().getChildByInternalId(track_id);
  if (!track) return;
  entered_.degree = ratio ? ratio : chords::ScaleChords(song.getScale(), song.getTuningForTrack(*track), song.getKey()).noteAt(note);
}

void PatternEditor::stepFromEntry(int rows) {
  source_->moveCursor(limitToSelectionPattern(rows));
  entered_.steps++;
}

bool PatternEditor::padNoteInput(int note_value, int velocity, bool press, int pad_id, std::optional<std::size_t> ratio, bool root, chords::Register at) {
  auto key = kPadKeyBase + pad_id;
  if (!press) {
    if (active_keyboard_notes_.find(key) == active_keyboard_notes_.end() && !getController().chordPlayer().holds(key)) return false;
    return keyUp(cellui::KeyUp{key, {}});
  }
  if (!writesNotes() || isReaderActive() || pending_.valid) return false; // disarmed, the pad only plays, which is not the editor's
  cellui::KeyDown e;
  e.key = key;
  e.release_reported = true; // a pad reports its release
  e.timestamp = getController().now();
  pad_note_ = PadNote{note_value, velocity, ratio, root, at};
  bool taken = keyDown(e);
  pad_note_.reset();
  return taken;
}

std::optional<std::size_t> PatternEditor::entryRatio(const std::optional<KeyboardNote> & key_note) const {
  if (key_note) return key_note->gamut_index;
  return pad_note_ ? pad_note_->ratio : std::nullopt;
}

bool PatternEditor::keyDown(const cellui::KeyDown & e) {
  // A modifier on its own is no key of the editor's, except Shift with note keys held.
  if (cellui::isModifierKey(e.key)) return cellui::isShiftKey(e.key) && !e.repeat && !e.mods.ctrl && !e.mods.alt && !e.mods.meta && !chord_palette_.open && raiseHeldKeys(e);
  // Escape toggles edit arm once per press, not for as long as it is held.
  if (e.key == Key::Escape && e.repeat) return true;
  if (e.key != Key::Escape) arm_toggled_by_escape_ = false;
  // The open chord palette has its keys; any other key accepts the chord and acts as usual.
  if (chord_palette_.open) {
    if (chordPaletteKey(e)) return true;
    closeChordPalette(true);
  }
  // Only consecutive hex digits extend a pending value; any other key
  // (a move, a click, undo, ...) commits it first.
  if (pending_.valid && e.key == Key::Enter) {
    auto next = pending_.next;
    commitPendingValue();
    new_cursor = next;
    return true;
  }
  if (pending_.valid) {
    bool hex = !e.mods.ctrl && !e.mods.alt && e.key >= '0' && e.key <= 'f' && (isxdigit(static_cast<int>(e.key)) != 0);
    if (!hex) commitPendingValue();
  }

  // Anything but typing ends the run of typed characters that undoes as one
  // step (Song::breakTypingRun()).
  {
    auto id = e.key;
    bool typing_key = !e.mods.ctrl && !e.mods.alt && ((id >= 32 && id < 127) || id == Key::Delete || id == Key::Backspace);
    if (!typing_key) getController().getSong().breakTypingRun();
  }

  // While the locator or track-name editor is open it owns every key.
  if (inline_editor_.key(e)) return true;

  // A chord entry whose time is up is completed before the next key acts.
  tickChordEntry();
  fitEditStep();

  pointer_scroll_ = false;

  // Cursor parked on the locator slot (Right arrow past the last
  // track's last column - see GridPosition::scope's own comment) but not
  // editing it yet: Enter is the explicit "start editing" trigger -
  // reaching the slot on its own must never start editing by itself.
  // The release (or repeat) of the Enter that just committed an edit
  // arrives after the field has closed and must not reopen it.
  if (new_cursor.isOnLocator() && e.key == Key::Enter) {
    if (!e.repeat) startLocatorEdit();
    return true;
  }

  // Enter also expands whatever track the cursor's column currently
  // belongs to, if it's collapsed - the same "drill into it" affordance
  // as the locator slot's own Enter-to-edit just above, just for
  // VisibleTrackInfo::collapsed_ instead. One-directional deliberately:
  // toggle-track-collapse (Ctrl+Shift+C) is still the only way to
  // collapse a track, so Enter never surprises the user by hiding
  // something they just landed on.
  if (!new_cursor.isOnLocator() && !onMaster() && e.key == Key::Enter && !e.repeat) {
    auto & song = getController().getSong();
    auto track_ids = trackIds(song);
    if (current_cursor.track < static_cast<int>(track_ids.size())) {
      auto track_id = track_ids[static_cast<size_t>(current_cursor.track)];
      auto track = song.getMasterTrack().getChildByInternalId(track_id);
      if (track && track->isCollapsed()) {
        getController().toggleTrackCollapsed(track_id);
        return true;
      }
    }
  }

  last_key_was_escape_ = e.key == Key::Escape && !e.mods.ctrl && !e.mods.alt && !e.mods.shift;
  bool dispatched = dispatchCommand(e.key, e.mods);
  last_key_was_escape_ = false;
  if (dispatched) return true;

  // Desktop selection: Shift+arrow sets the mark where the cursor is, then
  // moves like the plain arrow, extending the region.
  if (keymapProfile() == cellui::KeymapProfile::DESKTOP && e.mods.shift && !e.mods.ctrl && !e.mods.alt && !e.mods.meta &&
      (e.key == Key::Up || e.key == Key::Down || e.key == Key::Left || e.key == Key::Right)) {
    if (!selection_active_) setMarkAtPoint();
    if (e.key == Key::Up) return commands_.execute("move-row-up");
    if (e.key == Key::Down) return commands_.execute("move-row-down");
    // Left and Right move through the plain branch below.
  }

  auto & song = getController().getSong();
  auto & info = getController().getPlaybackInfo();
  // Playback owns the cursor row only where the cursor is the transport's
  // position (arrangement mode) - see PatternSource::cursorFollowsTransport().
  bool transport_owns_row = info.isPlaying() && source_->cursorFollowsTransport();

  auto all_track_info = getTrackInformation(song, current_scroll_.row);

  auto track_ids = trackIds(song);
  auto num_tracks = static_cast<int>(track_ids.size());

  auto current_track = song.getMasterTrack().getChildByInternalId(track_ids[static_cast<size_t>(current_cursor.track)]);

  auto input_hex_value = digit(e.key, 16);

  VisibleTrackInfo track_info;
  if (current_track) {
    auto it0 = all_track_info.find(current_track->getInternalId());
    if (it0 != all_track_info.end()) track_info = it0->second;
  }

  // In Live View the master is the last stop, after every track's columns.
  const bool sideways = (e.key == Key::Left || e.key == Key::Right) && !e.mods.alt && !e.mods.meta;
  if (onMaster()) {
    if (sideways) {
      if (e.key == Key::Left) {
        selectGroup(-1);
        if (!e.mods.ctrl) new_cursor.col = std::max(track_info.getColumnCount() - 1, 0);
      }
      return true;
    }
    if (e.mods.ctrl && (e.key == 'a' || e.key == 'e')) selectGroup(-1);
    const bool moves_rows = e.key == Key::PageUp || e.key == Key::PageDown;
    if (!e.mods.ctrl && !e.mods.alt && !e.mods.meta && !moves_rows) return e.key >= 32 && e.key < 127 && refusedOnMaster();
  } else if (sideways && e.key == Key::Right && isLiveMode() && !selection_active_ && group_id_ < 0 && new_cursor.track + 1 == num_tracks &&
             (e.mods.ctrl || new_cursor.col + 1 >= track_info.getColumnCount())) {
    selectGroup(song.getMasterTrack().getInternalId());
    return true;
  }

  if (e.mods.ctrl && !e.mods.meta) {
    if (e.key == 'a') {
      new_cursor.track = new_cursor.col = new_cursor.subcol = 0;
      return true;
    } else if (e.key == 'e') {
      new_cursor.track = num_tracks > 1 ? num_tracks - 1 : 0;
      new_cursor.subcol = 0;

      auto it = all_track_info.find(track_ids[static_cast<size_t>(new_cursor.track)]);
      new_cursor.col = it != all_track_info.end() ? it->second.getColumnCount() - 1: 0;
      return true;
    } else if (e.key == 'd') {
      // duplicate track
      return true;
    } else if (e.key == Key::KpDivide || e.key == Key::KpMultiply) {
      // Instrument selection - moved here from Ctrl+Left/Right (now "move
      // cursor to the neighboring track", see below) to free that shortcut
      // up. Numpad Divide/Multiply rather than a modifier combo on
      // ordinary keys since every other candidate (Ctrl+Up/Down,
      // Alt+PageUp/PageDown, ...) either collided with something else or
      // risked terminal/WM interception - see InteractiveUI::readInput()'s
      // own comment for why these two specifically need their own
      // escape-sequence recognizer to even arrive as a single key event.
      // INSTRUMENT_CONTROL only - PercussionTrack has no instrument_id_ of
      // its own to cycle (it plays through the song's one pool-wide drum
      // kit instead - see
      // InstrumentPool::getDefaultKitInstrument()).
      stepInstrument(e.key == Key::KpDivide ? -1 : 1);
      return true;
    } else if (e.key == Key::Left || e.key == Key::Right) {
      // Emacs-style word motion, one level up from plain Left/Right's
      // note-column navigation (see the !e.mods.meta branch below):
      // jumps straight to the neighboring track rather than stepping
      // through its columns, landing on its first column the same way
      // crossing a track boundary during plain-Right navigation already
      // does. Mirrors plain Left/Right's own locator-slot handling at
      // the two ends too (see that branch's own comments): Ctrl+Right
      // past the last track parks on the locator slot instead of
      // doing nothing, and Ctrl+Left backs out of it the same way plain
      // Left does, rather than also stepping a track left in the same
      // keypress.
      // A stack group is a stop just before its first track.
      auto stops = groupsBefore(song, track_ids, new_cursor.track);
      auto at = std::find(stops.begin(), stops.end(), group_id_);
      auto to_track = [&](int track) {
        new_cursor.track = track;
        new_cursor.col = new_cursor.subcol = 0;
      };
      if (e.key == Key::Left) {
        if (new_cursor.isOnLocator()) {
          new_cursor.scope = SelectionScope::NOTE_COLUMN;
        } else if (at != stops.end() && at != stops.begin()) {
          selectGroup(*(at - 1));
        } else if (at == stops.end() && !stops.empty()) {
          to_track(new_cursor.track);
          selectGroup(stops.back());
        } else if (new_cursor.track > 0) {
          selectGroup(-1);
          to_track(new_cursor.track - 1);
        }
      } else if (at != stops.end()) {
        selectGroup(at + 1 != stops.end() ? *(at + 1) : -1);
      } else if (new_cursor.track + 1 < num_tracks && !new_cursor.isOnLocator()) {
        to_track(new_cursor.track + 1);
        auto next = groupsBefore(song, track_ids, new_cursor.track);
        if (!next.empty()) selectGroup(next.front());
      } else if (!new_cursor.isOnLocator() && source_->hasLocators()) {
        new_cursor.scope = SelectionScope::LOCATOR;
      }
      return true;
    } else if (e.key == 'i') {
      // create new instrument
    } else {
      return false;
    }
  } else if (e.mods.alt) {
    if (e.key == Key::Left) {
      // move selected track to left
      return true;
    } else if (e.key == Key::Right) {
      // move selected track to right
      return true;
    }
  } else if (!e.mods.meta) {
    if (group_id_ >= 0 && (e.key == Key::Left || e.key == Key::Right)) {
      // Left goes to the group around this one, else the column before it; Right to a group inside it, else into its first track.
      const auto stops = groupsBefore(song, track_ids, new_cursor.track);
      const auto at = std::find(stops.begin(), stops.end(), group_id_);
      if (at != stops.end() && (e.key == Key::Left ? at != stops.begin() : at + 1 != stops.end())) {
        selectGroup(e.key == Key::Left ? *(at - 1) : *(at + 1));
        return true;
      }
      if (e.key == Key::Left && new_cursor.track == 0) return true;
      if (e.key == Key::Left) {
        new_cursor.track--;
        auto it = all_track_info.find(track_ids[static_cast<size_t>(new_cursor.track)]);
        new_cursor.col = it != all_track_info.end() ? it->second.getColumnCount() - 1 : 0;
        new_cursor.subcol = 0;
      }
      selectGroup(-1);
      return true;
    }
    if (e.key == Key::Left) {
      if (new_cursor.isOnLocator()) {
	// Back out of the locator slot without touching track/col -
	// they're already sitting on the last track's last column, exactly
	// where Left should land.
	new_cursor.scope = SelectionScope::NOTE_COLUMN;
      } else if (auto stops = new_cursor.col == 0 && !selection_active_ ? groupsBefore(song, track_ids, new_cursor.track) : std::vector<int>(); !stops.empty()) {
        // A group is a stop just before its first track; a region being widened passes it by.
        new_cursor.subcol = 0;
        selectGroup(stops.back());
      } else if (new_cursor.col > 0) {
        if (cursorWidth() > 1 && track_info.has_note_column_ && track_info.isTrackFxColumn(new_cursor.col))
          new_cursor.col = wideCursorEnd(track_info);
        else new_cursor.col--;
        new_cursor.subcol = 0;
      } else if (new_cursor.track > 0) {
        new_cursor.track--;
	new_cursor.subcol = 0;

	auto it = all_track_info.find(track_ids[static_cast<size_t>(new_cursor.track)]);
	new_cursor.col = it != all_track_info.end() ? it->second.getColumnCount() - 1 : 0;
      }
      return true;
    } else if (e.key == Key::Right) {
      int next_col = new_cursor.col + 1;
      if (cursorWidth() > 1 && track_info.has_note_column_ && !track_info.isTrackFxColumn(new_cursor.col) &&
          next_col > wideCursorEnd(track_info))
        next_col = track_info.getColumnCount() - (track_info.has_track_fx_column_ ? 1 : 0);
      if (next_col < track_info.getColumnCount()) {
        new_cursor.col = next_col;
	new_cursor.subcol = 0;
      } else if (new_cursor.track + 1 < num_tracks) {
	new_cursor.track++;
	new_cursor.col = 0;
	new_cursor.subcol = 0;
        if (auto stops = groupsBefore(song, track_ids, new_cursor.track); !selection_active_ && !stops.empty()) selectGroup(stops.front());
      } else {
	// Right at the last column of the last track used to do nothing -
	// now it parks the cursor on the row's locator slot, the same
	// "one more column" mental model as everything else this key does -
	// but doesn't start editing it (see GridPosition::scope's own
	// comment): Enter is the explicit trigger for that. track/col are
	// left untouched, so they're still exactly the last track's last
	// column underneath. Only where there are locators at all.
	if (source_->hasLocators()) new_cursor.scope = SelectionScope::LOCATOR;
      }
      return true;
    } else if (e.key == Key::PageUp) {
      if (!transport_owns_row) {
        source_->moveCursor(limitToSelectionPattern(-16));
        new_cursor.subcol = 0;
      }
      return true;
    } else if (e.key == Key::PageDown) { // scrollwheel down
      if (!transport_owns_row) {
        source_->moveCursor(limitToSelectionPattern(16));
        new_cursor.subcol = 0;
      }
      return true;
    } else {
      int track_id = cursorTrackId(track_ids, new_cursor.track); // a group's notes go to its stack
      auto point = source_->cursor();
      // Writes into whatever's actually active at the cursor's row - in the
      // arrangement, an active clip instance's own (live-linked) Pattern,
      // or this track's own background Pattern otherwise (ArrangementOps.h's
      // own resolveEditTarget()) - and, either way, at that Pattern's own
      // resolved row, not the raw playhead one, the same "a Pattern
      // shorter than its context repeats" transparency getEffectiveRow()
      // already gave the background-only case.
      if (isLiveMode() && group_id_ < 0) scene_source_->selectClip(track_id);
      auto edit_target = source_->edit(noteColumnOf(song, track_id, 0).first, point);
      auto column_type = track_info.getColumnType(new_cursor.col);

      if (column_type == ColumnType::TRACK_FX) {
	// A Command lives in the block's grid, not necessarily where this
	// row's notes come from - in the arrangement always the track's
	// background, never an active Clip's own Pattern (SongState.h's own
	// playback masking-fix), the one row/track address a Command
	// recorded here is actually going to play back from. Written with
	// obtain() only when it actually changes, so merely typing an
	// invalid character creates nothing.
	auto command_grid = source_->editGrid(point, true);
	auto set_command = [&](const Command & c) {
	  int command_row;
	  if (auto pattern = command_grid->obtainCommands(track_id, point.row, command_row)) pattern->setCommand(command_row, c);
	};
        // In effect command, column 0/1 (mnemonic) accepts [A-Za-z0-9-] and
        // column 2/3 (hex argument) accepts [A-Fa-f0-9-] - Command::
        // updateData() (see its own comment) validates and reports
        // success/failure itself, so this call site doesn't need to
        // pre-classify e.key at all before attempting it - without
        // updateData()'s own validation, every unbound non-printable key
        // (arrows/F-keys/Insert/PageUp/... not already intercepted by an
        // earlier else-if branch above, or Ctrl/Alt shortcuts with no keymap
        // entry) is a synthesized key code far outside any printable range,
        // and would otherwise get silently written into the command as if
        // it were a typed character.
        int command_row;
	auto existing = command_grid->findCommands(track_id, point.row, command_row);
	auto command = existing ? existing->getCommand(command_row) : Command();
        if (command.updateData(new_cursor.subcol, e.key)) {
          Song::Edit edit(song, "edit command", Song::Edit::Kind::CONTENT, Song::Edit::Origin::USER, true);
	  set_command(command);
	  row_edited = true;

	  if (new_cursor.subcol + 1 < 4) {
	    new_cursor.subcol++;
	  } else if (new_cursor.track + 1 < num_tracks) {
	    new_cursor.track++;
	    new_cursor.col = 0;
	    new_cursor.subcol = 0;
	  }
	  return true;
        }
      } else if (column_type == ColumnType::LOCAL_FX) {
	auto notes = edit_target.pattern->getNotes(edit_target.effective_row);
	auto note_column = track_info.getNoteNumber(new_cursor.col);
	Note note;
	if (note_column < static_cast<int>(notes.size())) note = notes[static_cast<size_t>(note_column)];
        if (note.setFxChar(new_cursor.subcol, e.key)) {
          Song::Edit edit(song, "edit note fx", Song::Edit::Kind::CONTENT, Song::Edit::Origin::USER, true);
	  edit_target.pattern->setNote(edit_target.effective_row, note_column, note);
	  row_edited = true;
	  if (new_cursor.subcol + 1 < 3) {
	    new_cursor.subcol++;
	  } else if (new_cursor.col + 1 < track_info.getColumnCount()) {
	    new_cursor.col++;
	    new_cursor.subcol = 0;
	  } else if (new_cursor.track + 1 < num_tracks) {
	    new_cursor.track++;
	    new_cursor.col = 0;
	    new_cursor.subcol = 0;
	  }
	  return true;
        }
      } else if (column_type == ColumnType::VELOCITY || column_type == ColumnType::DELAY) {
	if (input_hex_value != -1) {
	  auto note_column = track_info.getNoteNumber(new_cursor.col);
	  if (!pending_.matches(track_id, note_column, column_type, point)) {
	    commitPendingValue();
	    auto notes = edit_target.pattern->getNotes(edit_target.effective_row);
	    Note note;
	    if (note_column < static_cast<int>(notes.size())) note = notes[static_cast<size_t>(note_column)];
	    // A delay or velocity needs a note (or aftertouch) to belong to: a
	    // delay alone would be stored but never shown or heard.
	    if (column_type == ColumnType::DELAY && !note.isDefined()) {
              getController().log("No note here - enter a velocity first");
              return true;
	    }
            if (note.isDefined() && !note.hasVelocityAndDelay()) {
              getController().log("A lost note or a lacuna has no velocity or delay");
              return true;
            }
            pending_ = PendingNibbles();
	    pending_.valid = true;
	    pending_.next = new_cursor;
	    pending_.next.subcol = 0;
	    if (new_cursor.col + 1 < track_info.getColumnCount()) pending_.next.col++;
	    else if (new_cursor.track + 1 < num_tracks) { pending_.next.track++; pending_.next.col = 0; }
	    pending_.track_id = track_id;
	    pending_.note_column = note_column;
	    pending_.type = column_type;
	    pending_.at = point;
	    pending_.value = column_type == ColumnType::VELOCITY ? note.getVelocity() : note.getDelay();
	  }
	  if (new_cursor.subcol == 0) pending_.value = (input_hex_value << 4) | (pending_.value & 0x0f);
	  else pending_.value = (pending_.value & 0xf0) | input_hex_value;
	  // The second digit completes the value; the cursor leaves the cell.
	  if (new_cursor.subcol != 0) commitPendingValue();
	  if (new_cursor.subcol == 0) {
	    new_cursor.subcol++;
	  } else if (new_cursor.col + 1 < track_info.getColumnCount()) {
	    new_cursor.col++;
	    new_cursor.subcol = 0;
	  } else if (new_cursor.track + 1 < num_tracks) {
	    new_cursor.track++;
	    new_cursor.col = 0;
	    new_cursor.subcol = 0;
	  }
	  return true;
	}
      } else {
	// SAMPLE tracks render this column as a placeholder block (see
	// renderRow's own branch), never real note data - without this
	// exclusion, typing here would still silently write into Pattern via
	// setNote()/pushNote() below, just with nothing on screen to show it
	// happened.
	auto entry_track = song.getMasterTrack().getChildByInternalId(track_id);
	if (entry_track && entry_track->getType() == TrackType::SAMPLE) {
	  return true;
	}

        // Shift moves a note key up a register, on any layout: the key is the one without Shift where the display says which.
        // A pad has no Shift: its controller says the register.
        const bool shifted = pad_note_ ? !pad_note_->root && pad_note_->at == chords::Register::ALTO : e.mods.shift && !e.mods.ctrl && !e.mods.alt && !e.mods.meta;
        const int note_key = shifted && e.base_key > 0 ? e.base_key : e.key;
        bool is_off = e.key == Key::CapsLock || e.key == '`' || e.key == 0xA7; // backtick or §, left of 1: where a terminal sends no Caps Lock
        bool is_lost = e.key == '?'; // a note whose pitch is gone
        bool is_lacuna = e.key == '~'; // a span of missing notes
        auto note_column = anchorNote(track_info, new_cursor.col);
        const bool stack = group_id_ >= 0;
        // A cursor that neither follows the transport nor a playing clip's
        // playhead isn't on the transport's row, so its sub-row position says
        // nothing about where a note belongs.
        auto current_delay = source_->cursorFollowsTransport() || source_->cursorLocked() ? info.getCurrentDelay() : 0;

        // A held note key's terminal-generated auto-repeat must not retrigger
        // a fresh note-on (holding a key should sustain one note, not restart
        // its envelope over and over) - RELEASE itself is handled once, up
        // front in this function (see keyDown()'s own top-of-function
        // comment), so only REPEAT needs handling here.
        bool is_repeat = e.repeat;

        int midi_note = -1;
        std::optional<KeyboardNote> key_note; // set where the key gives a ratio of the gamut
        bool root_only = false; // a root key: never completed to a chord
        NoteRoute route{track_id, false, getController().getGlobalOctave()}; // where the key plays, and in which octave
        if (pad_note_) {
          midi_note = pad_note_->value;
          root_only = pad_note_->root;
        } else if (!is_off && !is_lost && !is_lacuna) {
          // The bottom and home rows play roots, which sound in the root octave.
          root_only = isRootKey(note_key, song.getScale());
          route = routeKey(track_id, root_only, getController().getGlobalOctave());
          auto track = song.getMasterTrack().getChildByInternalId(route.track_id);
	  auto tuning = track ? song.getTuningForTrack(*track) : song.getTuning();
          key_note = keyToNote(note_key, tuning, song.getScale(), song.getKey(), route.octave);
          if (key_note) {
            midi_note = key_note->value;
          } else if (auto input_note = keyToMidiNote(note_key, tuning, song.getScale()); !input_note.empty()) {
            midi_note = Note(input_note, tuning, 0x28, 0, route.octave).getValue();
          }
          // A note below octave 0 has no name: not played, not written, as for a note the scale lacks.
          if (midi_note >= 0 && Note::belowOctaveZero(tuning, midi_note)) {
            midi_note = -1;
            key_note.reset();
          }
        }

        // Already entered: nothing to redo. A note key held as Shift goes down may repeat as a mark's key.
        if (is_repeat && (midi_note >= 0 || is_off || is_lost || is_lacuna)) return true;

        if (stack && (midi_note >= 0 || is_off) && !chords::hasChords(song.getScale())) {
          getController().log("A chord stack plays in an otonal, utonal or diamond scale");
          return true;
        }

        // Disarmed, a note key only plays (a chord on a group): nothing is written and the cursor stays.
        if (!writesNotes() && (midi_note >= 0 || is_off || is_lost || is_lacuna)) {
          if (pad_note_) return false; // a pad is the Launchpad's own to play
          if (midi_note >= 0) {
            getController().chordPlayer().press(note_key, route.track_id, note_column, midi_note, entryRatio(key_note), e.release_reported, root_only, shifted);
          }
          return true;
        }

        if (midi_note >= 0 && active_keyboard_notes_.empty()) strikes_.clear();

        // A key pressed while one of its kind is held bends the notes sounding to its own.
        if (midi_note >= 0 && !pad_note_ && e.release_reported && cursorWidth() > 1 && entry_track && song.getTuningForTrack(*entry_track) != Tuning::PERCUSSION) {
          if (hammerOn(note_key, track_id, midi_note, entryRatio(key_note), root_only, shifted && cursorWidth() >= chords::kTenorWidth, transport_owns_row)) return true;
        }

        // A bass key of a cursor wider than a column writes in its first column, the bass column, and nowhere else.
        const bool bass_key = root_only && midi_note >= 0 && cursorWidth() > 1 && entry_track && song.getTuningForTrack(*entry_track) != Tuning::PERCUSSION;

        // A cursor wider than a column takes the keys played together as one chord entry.
        if (midi_note >= 0 && !root_only && cursorWidth() > 1 && entry_track && song.getTuningForTrack(*entry_track) != Tuning::PERCUSSION) {
          return enterChordKey(e, note_key, shifted, track_id, midi_note, entryRatio(key_note), note_column, point, current_delay, transport_owns_row);
        }

        // Shift with a bass key enters a Tenor: it ends the one that sounds, before the step of its own notes opens.
        const auto bass_tenor = bass_key && shifted && cursorWidth() >= chords::kTenorWidth ? bassTenorLevels(track_id, midi_note, entryRatio(key_note)) : chords::Levels();
        const bool shifted_bass = bass_tenor.status == chords::Status::OK && !bass_tenor.upper.empty();
        const bool alto_supplies = shifted_bass && altoSupplies(track_id, bass_tenor.upper.back());
        std::vector<Ended> ended;
        if (shifted_bass) {
          ended = endBassTenors(track_id);
          if (!alto_supplies) {
            for (auto & end : endHeldChord(track_id)) ended.push_back(end);
          }
        }
        if (bass_key) {
          for (auto & end : endRaisedTenor()) ended.push_back(end);
        }

        // Without key releases a chord can't be told from quick taps by hold
	// state, but its keys arrive together: one that does goes onto the
	// chord's row, in the next note column, and leaves the cursor where the
	// chord's first key put it.
        bool chord_follower = false;
        RowAddress entry_row = point;
        bool legacy_note_key = midi_note >= 0 && !is_off && !e.release_reported && !bass_key;
        if (legacy_note_key) {
          if (auto slot = chord_.join(e.timestamp, track_id, midi_note)) {
            entry_row = slot->row;
            edit_target = source_->edit(noteColumnOf(song, track_id, 0).first, slot->row);
            note_column = slot->column;
            chord_follower = true;
          } else {
            chord_.begin(e.timestamp, track_id, point, note_column, midi_note);
          }
        }

        // Whether this key's usual one-row step is left to someone else: an
        // auto-started session lets the playing transport advance the rows, and a
        // held key defers the step to the last release, so the rest of a chord
        // lands on the same row.
        bool hold_tracked_note = false;

	// The group of a chord opens before the first write, not inside it.
        if (midi_note >= 0 && !is_off && e.release_reported && (active_keyboard_notes_.empty() || !ended.empty())) getController().setNoteHeld(true);

        if (midi_note >= 0 || is_off || is_lost || is_lacuna) {
          // Typed notes, offs and deletes undo as a run, like typed digits; the keys of a chord are
	  // already one group, which joins the run when it ends.
	  Song::Edit edit(song, "enter note", Song::Edit::Kind::CONTENT, Song::Edit::Origin::USER, !song.document().inGroup());
          if (is_lacuna || is_lost) {
            // The mark of one note: in the cursor's first column, however wide it is.
            setNoteAt(track_id, entry_row, note_column, is_lost ? Note::lost() : Note::lacuna());
          } else if (is_off) {
            // Every column under the cursor, in its first row only.
            for (int c = note_column; c < note_column + cursorColumnCount(); c++) {
              setNoteAt(track_id, entry_row, c, Note::off(constants::NEUTRAL_VELOCITY, current_delay));
              getController().chordPlayer().stopNote(track_id, c);
            }
          } else {
            Note note(midi_note, pad_note_ ? static_cast<short>(velocity::from7(pad_note_->velocity)) : static_cast<short>(constants::DEFAULT_NOTE_ON_VELOCITY), current_delay);
            if (bass_key && !shifted_bass) note.setVelocity(note.getVelocity() * chords::humanize({chords::StackRole::FIRST}).front().percent / 100);
            if (key_note) {
              note.setTuningCorrection(key_note->correction_cents); // the key's own ratio
            } else {
              tuneNewNote(song, track_id, note);
            }

            // A terminal that never negotiated the Kitty keyboard protocol
            // reports every keystroke as InputEvent::Kind::UNKNOWN (see its
            // own doc comment) - there is no way to ever learn such a key was
            // released, so none of the hold-tracking machinery below
            // (auto-play-while-held, whole-row replace, the live-column
            // collision check, active_keyboard_notes_ itself) can safely run:
            // an entry added for an UNKNOWN key would never be removed,
            // permanently occupying "a note is held" state and (among other
            // things) engaging auto-play exactly once, on the very first
            // note, then never letting go - which is the bug this guard
            // fixes. Falls back to the simple, immediate, one-shot-per-
            // keystroke behavior this codebase always had before Kitty
            // support existed.
            bool has_hold_info = e.release_reported;

            // Both views treat held keys alike: the row stays put and the cursor
	    // steps once when the last key lifts (pending_step_). Nothing starts
	    // the transport; only a transport that already runs moves the row.
	    bool was_first_held_note = has_hold_info && active_keyboard_notes_.empty();

            int off_column = -1;
            bool bass_mid_pending = false; // a bass key of a cursor with a Tenor: the Tenor follows the bass
            int bass_column_written = note_column;
            NoteOwner note_owner = 0;
            {
              // A lone key still lands exactly on the cursor's own column,
	      // unchanged - only steps off it when another currently-held key
	      // already claims that column (a genuine chord), so it sounds
	      // alongside the others instead of stealing the voice already
	      // there. See isKeyColumnLiveHeld()'s own comment. Meaningless
	      // (and always false, since active_keyboard_notes_ never gets an
	      // entry) without hold info anyway - simultaneous polyphony
	      // isn't distinguishable from quick sequential taps on a
	      // terminal with no hold tracking at all.
	      const int bass_column = note_column;
              while (isKeyColumnLiveHeld(track_id, note_column)) note_column += getController().chordPlayer().voiceStep(track_id);
              // The lowest bass held is the bass: another one above it sounds and is not written. A Tenor's key is none.
              bool write_bass = true;
              if (bass_key && !shifted_bass) {
                for (auto & [id, held] : active_keyboard_notes_) {
                  if (held.root && !held.shifted && held.track_id == track_id && held.value <= midi_note) write_bass = false;
                }
              }
              // A live take overdubs: it steps past columns already holding
	      // something rather than replacing it - except the note that
	      // starts the take, which replaces the cell the cursor is on.
	      if (!bass_key && auto_started_playback_ && !(was_first_held_note && !transport_owns_row)) {
		while (edit_target.pattern->getNote(edit_target.effective_row, note_column).isDefined()) note_column++;
	      }
              const auto owner = getController().newNoteOwner();
              // A Bass takes the place of the Bass alone.
              if (shifted_bass) clearForTenor(track_id, entry_row, 1, bass_column, alto_supplies ? heldAlto(track_id, entry_row) : std::vector<int>());
              if (!bass_key || (write_bass && !shifted_bass)) {
                setNoteAt(track_id, entry_row, bass_key ? bass_column : note_column, note);
                const int written = bass_key ? bass_column : note_column;
                claimColumn(track_id, written, owner);
                noteStruck(track_id, entry_row, written);
                // A key that could have hammered means a strike; another may be giving a typed glide its note.
                if (transport_owns_row || (bass_key && has_hold_info)) dropStaleGlides(track_id, entry_row, {written});
              }
              note_owner = owner;
              if (bass_key) off_column = write_bass ? bass_column : -2;
              bass_mid_pending = shifted_bass;
              if (bass_key && write_bass && !bass_mid_pending) logBassName(track_id, midi_note, entryRatio(key_note));
              bass_column_written = bass_column;
            }

            if (getController().isMonitoring(track_id) && !(bass_mid_pending)) {
              getController().chordPlayer().sendNote(track_id, note_column, note.getValue(), note.getVelocity(), true, note.hasTuningCorrection() ? std::optional<double>(note.getTuningCorrectionCents()) : std::nullopt);
            }
            if (has_hold_info) {
              active_keyboard_notes_[note_key] = {note_column, info.getAbsolutePosition(), track_id};
              active_keyboard_notes_[note_key].value = midi_note;
              active_keyboard_notes_[note_key].owner = note_owner;
              active_keyboard_notes_[note_key].pad = pad_note_.has_value();
              if (root_only) {
                auto & held_root = active_keyboard_notes_[note_key];
                held_root.value = midi_note;
                held_root.order = next_root_order_++;
                held_root.root = true;
                held_root.ratio = entryRatio(key_note);
                held_root.shifted = bass_mid_pending;
                held_root.silent_bass = bass_mid_pending;
                held_root.off_column = off_column;
                if (bass_mid_pending) writeBassMid(&held_root, track_id, entry_row, bass_column_written, bass_tenor, !alto_supplies, current_delay, note.getVelocity());
              }
            } else if (bass_mid_pending) {
              writeBassMid(nullptr, track_id, entry_row, bass_column_written, bass_tenor, !alto_supplies, current_delay, note.getVelocity());
            }
            if (transport_owns_row) writeEnds(track_id, entry_row.row, current_delay, ended);
            if (!bass_key) recordEntryNote(track_id, entry_row, note_column, midi_note, entryRatio(key_note));
            hold_tracked_note = has_hold_info;
          }

          row_edited = true;

	  if (!transport_owns_row) {
	    int n = 0;
            if (!chord_follower) n = 1;
            if (n && hold_tracked_note) {
	      // The transport moves the row itself once a session auto-started by
	      // this chord is playing; otherwise the step waits for the last
	      // key to be released.
	      if (!auto_started_playback_) pending_step_ = n * edit_step_size; // one step per chord, not per key
	    } else if (n) {
              stepFromEntry(n * edit_step_size);
            }
	  }
          if (!hold_tracked_note) settleLastEntry();

          return true;
        }
      }
    }
  }

  return false;
}

std::pair<int, int> PatternEditor::cursorTrackSpan(const std::vector<int> & track_ids) const {
  int first = -1, last = -1;
  if (auto stack = ChordStack::of(getController().getSong(), group_id_)) {
    for (int i = 0; i < static_cast<int>(track_ids.size()); i++) {
      if (stack->columnsOf(track_ids[static_cast<size_t>(i)]) == 0) continue;
      if (first < 0) first = i;
      last = i;
    }
  }
  return {first, last};
}

void PatternEditor::updateCursorBands(const StyleProvider & styles, const std::vector<int> & track_ids, int heading_height, int rows, RowAddress top, bool focused) {
  // The cursor and the playheads are translucent strips over planes that hold
  // still while the rows scroll under them.
  int visible = rows - heading_height;
  std::vector<double> shown;
  auto strip = [&](cellui::Plane & plane, double line, double col, double cols, const Color & color, float alpha, cellui::BlendMode blend = cellui::BlendMode::NORMAL, double border_px = 0.0, double skip_col = 0.0, double skip_cols = 0.0, double lines = 1.0) {
    double first = heading_height + line;
    double height = std::min(lines, static_cast<double>(rows) - first);
    if (height <= 0.0 || cols <= 0.0) {
      plane.clearBand();
      return;
    }
    cellui::Band band{first, height, col, cols, color, alpha, blend, styles.theme.elevation.card, color, 1.0f, border_px, skip_col, skip_cols};
    band.border_skip_rows = lines > 1.0 ? 1.0 : 0.0; // the skipped field is in the first row
    plane.setBand(band);
    for (double v : {first, height, col, cols, static_cast<double>(alpha), static_cast<double>(blend), border_px, skip_col, skip_cols}) shown.push_back(v);
  };
  auto cursor_track = current_cursor.track >= 0 && current_cursor.track < static_cast<int>(track_ids.size()) ? track_ids[static_cast<size_t>(current_cursor.track)] : -1;
  std::optional<double> cursor_line;
  double cursor_phase = 0.0;
  if (smooth_cursor_ && columns_planes_in_use_) {
    auto [span_first, span_last] = cursorTrackSpan(track_ids);
    // Where a column's line is on the screen, if it shows one. A view the wheel scrolled carries the lines with its rows.
    auto lineOf = [&](size_t i) -> std::optional<std::pair<int, double>> {
      int id = track_ids[i];
      if (!((styles.window_focused && focused) || source_->trackHasPlayhead(id))) return std::nullopt;
      return std::pair{source_->rowsBetween(top, source_->trackCursor(id)), view_detached_ ? -column_scroll_[id].offset : column_scroll_[id].band_phase};
    };
    for (size_t i = 0; i < column_planes_.size(); i++) {
      auto & plane = column_planes_[i];
      if (i >= track_ids.size() || i >= column_starts_.size() || column_starts_[i] < 0) {
        plane->clearBand();
        continue;
      }
      int start = column_starts_[i], end = column_end_;
      for (size_t j = i + 1; j < column_starts_.size(); j++) {
        if (column_starts_[j] >= 0) {
          end = column_starts_[j];
          break;
        }
      }
      int line = source_->rowsBetween(top, source_->trackCursor(track_ids[i]));
      // A view the wheel scrolled carries the lines with its rows.
      double phase = view_detached_ ? -column_scroll_[track_ids[i]].offset : column_scroll_[track_ids[i]].band_phase;
      bool on_screen = line + phase > -1.0 && line + phase < visible;
      if (track_ids[i] == cursor_track && on_screen) {
        cursor_line = line;
        cursor_phase = phase;
      }
      if (!on_screen || end - 1 <= start || !((styles.window_focused && focused) || source_->trackHasPlayhead(track_ids[i]))) {
        plane->clearBand();
        continue;
      }
      // The line goes on over the divider between two tracks of the cursor's group that are on the same line.
      bool joined = static_cast<int>(i) >= span_first && static_cast<int>(i) < span_last && lineOf(i) == lineOf(i + 1);
      strip(*plane, line + phase, start, end - (joined ? 0 : 1) - start, rowTintColor(styles), StyleProvider::kRowTintAlpha);
    }
    getPlane().clearBand();
  } else if (smooth_cursor_) {
    int line = source_->rowsBetween(top, source_->cursor());
    double phase = view_detached_ ? -row_offset_ : row_band_phase_;
    if (line + phase > -1.0 && line + phase < visible && !track_ids.empty()) {
      cursor_line = line;
      cursor_phase = phase;
    }
    // Under the overview, an editor that is not the focus shows no cursor, only a playhead.
    bool cursor_shown = styles.window_focused && focused;
    if (cursor_line && !track_ids.empty() && (cursor_shown || source_->trackHasPlayhead(track_ids.front())))
      strip(getPlane(), *cursor_line + cursor_phase, 0.0, getDim().second, rowTintColor(styles), StyleProvider::kRowTintAlpha);
    else
      getPlane().clearBand();
  } else {
    // Cells here move by whole rows: the cursor is where its row is drawn.
    getPlane().clearBand();
    if (!track_ids.empty()) {
      int line = source_->rowsBetween(top, isLiveMode() && cursor_track >= 0 ? source_->trackCursor(cursor_track) : source_->cursor());
      if (line >= 0 && line < visible) cursor_line = line;
    }
  }
  if (cursor_border_plane_ && cursor_plane_ && cursor_hue_plane_) {
    bool cell = cursor_line && styles.window_focused && focused && cursor_x0_ >= 0 && cursor_x1_ > cursor_x0_ && !current_cursor.isOnLocator();
    if (cell) {
      double at = *cursor_line + cursor_phase;
      bool sub = cursor_sub_x0_ >= 0 && cursor_sub_x1_ > cursor_sub_x0_;
      double sub_cols = cursor_sub_x1_ - cursor_sub_x0_;
      // The note gets a border where the display can draw one, else a tint. The field under
      // it inverts what is under it, text and all, like a cell drawn in reversed
      // colours; the selection under it is drawn in the rows. White inverts the
      // brightness, then the highlight's own hue is put back over it (inverting
      // colours alone turns the hue round).
      // The border leaves out the field, which stands alone as the inverted block.
      // It is as many rows high as the edit step, where the pattern has them; a
      // playhead is one row.
      // Armed for pads, the cursor is drawn in the recording red.
      const Color & cursor_color = cursorColor(styles);
      auto & play = getController().getPlaybackInfo();
      bool playhead = source_->cursorLocked() || (play.isPlaying() && source_->cursorFollowsTransport());
      double lines = playhead ? 1.0 : cursorRows(source_->cursor());
      if (getPlane().cellBorders())
        strip(*cursor_border_plane_, at, cursor_x0_, cursor_x1_ - cursor_x0_, cursor_color, 0.0f, cellui::BlendMode::NORMAL, 1.0, sub ? cursor_sub_x0_ : 0.0, sub ? sub_cols : 0.0, lines);
      else
        strip(*cursor_border_plane_, at, cursor_x0_, cursor_x1_ - cursor_x0_, cursor_color, 0.25f, cellui::BlendMode::NORMAL, 0.0, 0.0, 0.0, lines);
      if (sub && focus_ > 0.01f) {
        // The inversion fades in with the focus.
        if (isEditArmed()) {
          // The inversion keeps the backdrop's brightness, so a red hue over it never matches the band: armed, the field is the band's red itself.
          cursor_plane_->clearBand();
          strip(*cursor_hue_plane_, at, cursor_sub_x0_, sub_cols, cursor_color, 0.6f * focus_, cellui::BlendMode::NORMAL);
        } else {
          strip(*cursor_plane_, at, cursor_sub_x0_, sub_cols, Color(255, 255, 255), focus_, cellui::BlendMode::DIFFERENCE);
          strip(*cursor_hue_plane_, at, cursor_sub_x0_, sub_cols, cursor_color, focus_, cellui::BlendMode::COLOR);
        }
      } else {
        cursor_plane_->clearBand();
        cursor_hue_plane_->clearBand();
      }
    } else {
      cursor_border_plane_->clearBand();
      cursor_plane_->clearBand();
      cursor_hue_plane_->clearBand();
    }
  }
  bands_changed_ = shown != bands_shown_;
  bands_shown_ = std::move(shown);
}

void PatternEditor::syncColumnPlanes(const std::vector<int> & track_ids) {
  bool live = isLiveMode() && getPlane().smoothScroll();
  columns_planes_in_use_ = live;
  auto [plane_rows, plane_cols] = getDim();
  if (live) {
    bool created = false;
    while (column_planes_.size() < track_ids.size()) {
      column_planes_.push_back(getPlane().createChild());
      column_planes_.back()->makeTransparent(); // a column shows the columns below it around its own cells
      created = true;
    }
    // The cursor's plane is above the columns, the headings' above all.
    if (created && cursor_border_plane_) cursor_border_plane_->moveToTop();
    if (created && cursor_plane_) cursor_plane_->moveToTop();
    if (created && cursor_hue_plane_) cursor_hue_plane_->moveToTop();
    if (created && heading_plane_) heading_plane_->moveToTop();
  }
  for (auto * cursor : {&cursor_border_plane_, &cursor_plane_, &cursor_hue_plane_}) {
    if (!*cursor) {
      *cursor = getPlane().createChild();
      (*cursor)->makeTransparent();
      if (heading_plane_) heading_plane_->moveToTop();
    }
    (*cursor)->setVisible(true);
    placeChild(**cursor, 0, 0);
    if ((*cursor)->getDim() != std::make_pair(plane_rows, plane_cols)) (*cursor)->resize(plane_rows, plane_cols);
  }
  for (size_t i = 0; i < column_planes_.size(); i++) {
    auto & plane = column_planes_[i];
    plane->erase();
    bool used = live && i < track_ids.size();
    plane->setVisible(used);
    if (!used) {
      plane->clearBand();
      plane->setScrollOffset(0.0, 0);
      continue;
    }
    placeChild(*plane, 0, 0);
    if (plane->getDim() != std::make_pair(plane_rows, plane_cols)) plane->resize(plane_rows, plane_cols);
    double offset = column_scroll_[track_ids[i]].offset;
    plane->setScrollOffset(offset == 0.0 ? 0.0 : offset - std::floor(offset), 0);
  }
}

void
PatternEditor::renderHeading(const StyleProvider & styles, const std::vector<int> & track_ids, const std::unordered_map<int, VisibleTrackInfo> & all_track_info, bool focused) {
  // On the headings' plane, over everything else the editor draws.
  swapPlane(heading_plane_);
  erase();
  renderHeadingOnPlane(styles, track_ids, all_track_info, focused);
  swapPlane(heading_plane_);
}

void
PatternEditor::renderHeadingOnPlane(const StyleProvider & styles, const std::vector<int> & track_ids, const std::unordered_map<int, VisibleTrackInfo> & all_track_info, bool focused) {
  auto & song = getController().getSong();
  auto & info = getController().getPlaybackInfo();

  auto [rows, cols] = getDim();

  // Rooted at the master track, not its children - so it's the parent on
  // record for every top-level track too, not just their descendants.
  unordered_map<int, const Track *> track_parents;
  get_track_parents(song.getMasterTrack(), nullptr, track_parents);

  auto heading_height = song.getMasterTrack().getDepth() + 1;

  string padding(static_cast<size_t>(cols), ' ');

  setLift(0);
  setBgColor(styles.window_bg_color);
  for (auto i = 0; i < heading_height; i++) {
    putstr(i, 0, padding);
  }
  
  auto & instruments = song.getInstrumentPool().getInstruments();

  // Reset every render pass rather than only ever being set - a track
  // with no name field at all (or the cursor moving off a color-eligible
  // track entirely) must not leave startTrackNameEdit() reading a stale
  // position left over from whichever track was last selected while one
  // was visible.
  track_name_screen_col_ = track_name_screen_width_ = -1;

  // The cursor's own current track id (see the Selection highlight
  // comment on segment_color below) - purely structural, computed once
  // here rather than inside the per-level loop. -1 while on the
  // locator slot - current_cursor.track stays pinned to the last real
  // track's own index there (see GridPosition.h), which would otherwise
  // keep that track looking selected even after the cursor has actually
  // moved past it.
  auto selected_id = (!current_cursor.isOnLocator() && current_cursor.track < static_cast<int>(track_ids.size())) ? cursorTrackId(track_ids, current_cursor.track) : -1;
  // Each track's own color (VisibleTrackInfo::getColor(), driven by
  // color_ordinal_) comes from SongStructure via all_track_info - not
  // recomputed here - so this heading and any future consumer of the
  // same SongStructure (e.g. a Pattern Matrix) necessarily agree on
  // every track's color without sharing anything beyond that.
  auto get_track_info = [&](const Track * t) -> const VisibleTrackInfo * {
    if (!t) return nullptr;
    auto it = all_track_info.find(t->getInternalId());
    return it != all_track_info.end() ? &it->second : nullptr;
  };

  heading_spans_.clear();
  heading_boxes_.clear();
  int heading_x = gutterWidth();
  for (auto level = 0; level < heading_height - 1; level++) {
    vector<const Track *> tracks;
    vector<int> track_widths;

    for (auto i = 0; i < static_cast<int>(track_ids.size()); i++) {
      // Tracks scrolled fully off the left edge don't exist here at
      // all, not even merged into some group that then gets skipped by
      // index below - the render loop's own tracks.size() only ever
      // sees what's actually visible, so its own index space stays a
      // straightforward 0-based count of *visible* segments regardless
      // of how many original tracks got merged into each one (merging
      // can make tracks[] considerably shorter than track_ids itself,
      // so comparing an index into one against a count meant for the
      // other - what used to happen in the render loop further down -
      // skipped the wrong entries entirely once anything was merged).
      if (i < current_scroll_.track) continue;
      int track_id = track_ids[static_cast<size_t>(i)];
      auto track = song.getMasterTrack().getChildByInternalId(track_id);
      auto own_leaf = track; // see the "still unclimbed past my own row" check below
      // A column's own leaf can itself own a subtree (an effect track
      // wrapping others still gets its own trailing column alongside
      // them - SongStructure::visit()'s EFFECT branch), and a wrapping
      // node's own children can themselves be unevenly deep (e.g. one
      // child chain three levels deep, a sibling chain only two - a real
      // shape, not hypothetical: a Compressor wrapping both a
      // Distortion-then-instrument chain and a plain instrument, say).
      // Climbing strictly "one hop per level" from this column's own
      // starting depth doesn't account for that - a shallower sibling
      // branch can reach the shared ancestor before that ancestor's own
      // natural row (getDepth() - 1) actually arrives, showing its color
      // one row early as an isolated, prematurely-promoted segment
      // instead of merging with the rest of the subtree on the row they
      // all actually complete on together. Climbing to a candidate
      // parent only once that parent's own natural row has arrived (not
      // just "one more hop") keeps every branch converging on the same
      // row regardless of how unevenly deep the tree beneath a shared
      // ancestor is.
      while (track) {
	auto it = track_parents.find(track->getInternalId());
	auto parent = it != track_parents.end() ? it->second : nullptr;
	if (!parent) {
	  // Climbed to this column's own root. Its whole subtree has fully
	  // merged into one span by the level exactly matching its own
	  // depth (getDepth() - 1) - any row past that point has nothing
	  // left to add (this root has no real parent to advance to), so
	  // it goes blank instead of repeating the exact same already-
	  // complete span again.
	  if (level > track->getDepth() - 1) track = nullptr;
	  break;
	}
	// The parent's own row hasn't arrived yet - stay put rather than
	// overshoot it (see this loop's own comment above).
	if (parent->getDepth() - 1 > level) break;
	track = parent;
      }
      // A genuine leaf (no children of its own - not a wrapping node's
      // own trailing column, which is correctly still itself for its
      // entire real span, however far above its own row that reaches)
      // still sitting on its own starting identity, past its own row,
      // with nothing above it having actually merged in yet (every real
      // ancestor above it has a taller natural depth than this level).
      // Two different reasons that can happen, two different fills: if
      // this leaf's own direct parent (not some further-climbed
      // ancestor - its immediate one) is the master itself, nothing real
      // is ever going to appear in this gap - it's master's own reach
      // the whole way up, so fill it with master's color right away
      // rather than leaving a disconnected blank band between the
      // leaf's own row and master's. Otherwise a real intermediate
      // wrapper just hasn't reached its own row yet (the Compressor-
      // with-uneven-branches case the row-arrival check above exists
      // for) - that one genuinely has nothing to show here yet, so it
      // stays blank.
      if (track == own_leaf && own_leaf->getChildren().empty() && level > own_leaf->getDepth() - 1) {
	auto pit = track_parents.find(own_leaf->getInternalId());
	auto direct_parent = pit != track_parents.end() ? pit->second : nullptr;
	// The new look carries any wrapper's box down to its content.
	track = (direct_parent && true) ? direct_parent : nullptr;
      }
      auto it = all_track_info.find(track_id);
      auto w = it != all_track_info.end() ? it->second.getTrackWidth() : 0;
      // current_scroll_.col skips this many of the leftmost visible
      // track's own leading columns (see render()'s own comment) - shrink
      // its contribution here so the heading stays aligned with what
      // renderRow() actually draws for it.
      if (i == current_scroll_.track && current_scroll_.col > 0 && it != all_track_info.end()) {
	for (auto k = 0; k < current_scroll_.col; k++) w -= it->second.getColumnWidth(k);
      }
      if (level == 0) {
        heading_spans_.push_back({heading_x, heading_x, i, 0});
        heading_x += w;
      }

      if (!tracks.empty() && tracks.back() == track) {
	track_widths.back() += w;
      } else {
	tracks.push_back(track);
	track_widths.push_back(w);
      }
    }

    // `t`'s own heading segment background, *not* accounting for
    // selection (see segment_color() below, which wraps this) - `t`'s
    // own color (VisibleTrackInfo::getColor(), which SongStructure has
    // already keyed to a stable ordinal) for a color-eligible leaf-track's
    // title bar (level 0 only), a grey shaded by nesting depth for
    // anything else that owns an ancestor row (an effect's own level-0
    // column, a non-color-eligible leaf, or wherever it's the resolved
    // ancestor for a level>0 row). Also what Mute/Solo's own OFF color
    // (below) darkens - the track's plain base color, never the
    // brightened-when-selected one.
    const int master_depth = song.getMasterTrack().getDepth();
    auto track_base_color = [&](const Track * t) -> Color {
      auto vis_info = get_track_info(t);
      if (level == 0 && vis_info && vis_info->color_ordinal_ >= 0) return styles.heading_bg_color;
      // Non-leaf tracks are flat, not raised: the master stays the window's own colour and each level
      // inside it is a step brighter, toward the leaves.
      return styles.window_bg_color.blend(0.02f * static_cast<float>(std::min(master_depth - t->getDepth(), 6)), styles.theme.text_primary);
    };
    // The background color renderHeading() actually draws for `t`'s own
    // heading segment - track_base_color() above, the selected row's
    // colour when `t` is the cursor's own current track (selected_id
    // above; the unfocused cursor's while another widget has the focus),
    // the pressed row's while the button is held on it, a step lighter under
    // the pointer, or the plain window background when there's no
    // track at all (a blank, "nothing resolved here" segment). Colouring
    // here rather than in track_base_color() itself means the whole box a
    // track owns (every row of a multi-level effect ancestor box
    // included, not just the row its name happens to draw on) reads as
    // selected consistently, while Mute/Solo's OFF color can still reach
    // the plain, non-brightened base. Shared by a segment's own fill and
    // the divider drawn at its trailing edge (draw_divider below), so
    // the two always agree exactly.
    auto segment_color = [&](const Track * t) -> Color {
      if (!t) return styles.window_bg_color;
      const int id = t->getInternalId();
      if (heading_press_ && heading_press_->over && heading_press_->track_id == id) return styles.row_pressed_bg_color;
      auto base = id == selected_id ? styles.highlight_unfocused_bg_color.blend(focus_, styles.row_selected_bg_color) : track_base_color(t);
      return id == hovered_heading_ && !heading_press_ ? base.blend(0.12f, styles.theme.text_primary) : base;
    };
    // What is off or idle: the disabled text colour, which would be lost on the selection's.
    auto quiet_color = [&](const Track * t) { return t->getInternalId() == selected_id ? styles.theme.text_secondary : styles.theme.text_disabled; };
    auto is_flat_cell = [&](const Track * t) {
      auto t_info = get_track_info(t);
      return !t_info || (t_info->color_ordinal_ < 0 && t_info->getTrackWidth() <= 1);
    };
    auto draw_divider = [&](int row, int col, const Track * left) {
      // A one-cell column of a flat box (a wrapper's own column beside its
      // content) has no room for a groove: it is just more of the box.
      if (left && level == 0 && is_flat_cell(left)) {
        setBgColor(segment_color(left));
        putstr(row, col, " ");
        putstr(row + 1, col, " ");
        return;
      }
      // The groove between boxes is a whole cell of the window, carrying the body's divider line up through the heading.
      setFgColor(styles.window_border_color);
      setBgColor(styles.window_bg_color);
      putstr(row, col, glyph::kVerticalLine);
    };
    // The per-track sparkline next to a leaf's instrument name - a single
    // vertical cell, filling bottom-up in the right part of the cell (flush
    // with the row's own right edge), in whichever version the backend's
    // scopes draw. meter_fraction() gives a track's smoothed, dB-mapped
    // level as a fraction of the meter.
    auto meter_fraction = [&](int track_id, const TrackInfo &) { return meter_smoothing_[track_id].fraction; };
    auto draw_vu_meter = [&](int row, int col, float fraction, const Color & background, int track_id) {
      cellui::SparklineReading reading{fraction, 0.0f};
      cellui::SparklineLook look{background, styles.level_active_color};
      if (charts_) charts_->drawSparkline(getPlane(), row, col, 1, reading, look, row, row + 1, static_cast<uint64_t>(track_id) + 2);
    };

    // Whether the left-edge marker (below) has been drawn yet for this
    // row - drawn once, for tracks[0] (the first actually-visible
    // segment - see the loop building tracks[] above), not once per
    // iteration.

    auto current_pos = gutterWidth();
    for (auto i = 0; i < static_cast<int>(tracks.size()); i++) {
      if (current_pos >= cols) break;

      auto track = tracks[static_cast<size_t>(i)];
      auto actual_width = track_widths[static_cast<size_t>(i)];


      if (track) {
        // A track's own box has its instrument's line too.
        heading_boxes_.push_back({heading_height - 2 - level, level == 0 ? 2 : 1, current_pos, actual_width, track->getInternalId()});
        if (level == 0) {
	  // Whether `track` gets a color at all - a LeafTrack
	  // (VisibleTrackInfo::color_ordinal_ >= 0, assigned by SongStructure),
	  // which today means every leaf-track type except Effect. The single
	  // rule this whole branch uses to decide both coloring and whether to
	  // render Mute/Solo - Effect is the only track type with no
	  // LeafTrack in its ancestry, so the two questions ("does it
	  // get a color" and "does it have mute/solo") have always had the
	  // same answer, and sharing one boolean keeps that from silently
	  // drifting apart.
	  auto vis_info = get_track_info(track);
	  bool is_color_eligible = vis_info && vis_info->color_ordinal_ >= 0;
	  bool is_collapsed = track->isCollapsed();

	  // The heading text: the theme's text on the raised surface, the track's colour only a slice.
	  const bool chip = is_color_eligible;
	  const Color heading_fg = styles.window_accent_fg_color;
	  const int chip_width = chip ? 1 : 0;
	  setFgColor(heading_fg);
	  setBgColor(segment_color(track));

	  // A track with no color (Effect) has no mute/solo either - skip
	  // the "MS" glyphs entirely for it. A collapsed track hides them
	  // too - the title bar shrinks to a single placeholder column while
	  // collapsed (see VisibleTrackInfo::getColumnCount()), with no room
	  // for glyphs that would never fit either way.
	  bool has_mute_solo = is_color_eligible && !is_collapsed;
	  // Likewise, an Effect's own level-0 column carries no collapse
	  // toggle of its own - its blank name (below) already defers its
	  // whole identity, toggle included, to its ancestor-row box (see
	  // the level>0 branch further down).
	  bool has_collapse_toggle = is_color_eligible;
	  // Collapsed: just the arrow, no trailing space - there's no name
	  // following it to separate from (the title bar shrinks to a
	  // single placeholder column while collapsed, see
	  // VisibleTrackInfo::getColumnCount()). Expanded: arrow plus a
	  // trailing space, separating it from the name drawn right after.
	  auto toggle_width = !has_collapse_toggle ? 0 : is_collapsed ? 1 : 2;

	  if (has_collapse_toggle && actual_width <= 1) {
	    // No room for the toggle glyph itself - a collapsed track's own
	    // title bar is 2 characters wide (see VisibleTrackInfo::
	    // getColumnWidth()), so this is only reached via horizontal
	    // scroll truncating an otherwise-wider column down to a sliver
	    // at the screen edge. Nothing to draw but its own trailing
	    // divider, same "no room" fallback as the ancestor-row branch
	    // further down.
	    draw_divider(heading_height - 2 - level, current_pos, track);
	  } else {
            // std::max(0, ...): a narrow enough column (actual_width < 3) would
            // otherwise make text_width negative, and it's used below both as a
            // display-width budget and as a putstr() column offset.
            // A track's header stands on the editor.
            if (is_color_eligible) setLift(styles.theme.elevation.raised);
            auto text_width = std::max(0, actual_width - (has_mute_solo ? 3 : 1) - toggle_width - chip_width);
	    auto name_pos = current_pos + chip_width + toggle_width;
	    // M, S and the divider sit at the segment's right edge, wherever the
	    // name ends: when the segment is narrower than its parts (scrolled
	    // at the screen edge) a name that doesn't fit is cut, not the flags.
	    const auto flags_pos = current_pos + actual_width - (has_mute_solo ? 3 : 1);

	    // The display label is still type-specific (a raw sample/step
	    // sequencer has nothing resembling an "instrument" to resolve),
	    // but solo/mute themselves are read uniformly from whatever
	    // LeafTrack this is - real state on every color-eligible
	    // track now, not just InstrumentControl/PercussionControl.
	    string instrument_name;
	    if (track->getType() == TrackType::SAMPLE) {
	      instrument_name = "Sample";
	    } else if (track->getType() == TrackType::PERCUSSION_CONTROL) {
	      // A fixed, type-level label regardless of lane count - it has no
	      // per-track instrument to name (it plays through the pool's one
	      // default kit - see InstrumentPool.h), and its own individual
	      // keys are meant to be overridable independently of that kit
	      // later (not built yet), so even naming the kit here would
	      // misleadingly imply a fixed 1:1 relationship. Dimmed (below) for
	      // the same reason - a visual cue that, unlike every other
	      // instrument_name here, this isn't something the track has its
	      // own setting for.
	      instrument_name = "(percussion)";
	    } else if (track->getType() == TrackType::INSTRUMENT_CONTROL) {
	      auto & instrument_track = dynamic_cast<const InstrumentTrack&>(*track);
	      if (instrument_track.getInstrumentId() >= 0 && instrument_track.getInstrumentId() < static_cast<int>(instruments.size())) {
		instrument_name = instruments[static_cast<size_t>(instrument_track.getInstrumentId())]->getDisplayName();
	      }
	    }
	    bool is_solo = false, is_muted = false;
	    if (auto leaf_track = dynamic_cast<const LeafTrack *>(track)) {
	      is_solo = leaf_track->isSolo();
	      is_muted = leaf_track->isMuted();
	    }
	    // An Effect's own column carries no label of its own - the
	    // ancestor row above it already names it (spanning this column
	    // too, see the merge logic further up) - so it's left blank.
	    // Every color-eligible track instead always starts with its own
	    // "T<N>" (N = color_ordinal_, the same 0-based count that picks
	    // its heading color - stable across horizontal scroll and
	    // unaffected by any Effect/Group tracks interleaved between
	    // leaves, unlike getInternalId()'s raw process-wide counter),
	    // followed by the artist's own name if one is set. Deliberately
	    // not the track's own textual id as a further fallback - that's
	    // almost always an auto-generated "track3"-style cross-reference
	    // id (generateUniqueTrackId(), Song.h), not a real name, and
	    // showing it next to an unrelated T<N> number reads as confusing
	    // noise more often than it reads as useful; a hand-authored,
	    // genuinely meaningful id is the rare exception, not the case to
	    // design this fallback around.
            auto name = !is_color_eligible ? string()
                                           : track_name_edit::label(vis_info->color_ordinal_, track->getName(), renaming_track_id_ == track->getInternalId() && inline_editor_.isOpen());
            if (has_collapse_toggle) {
	      // White, matching the heading text - a heading control, not a
	      // status indicator (contrast the faint Mute/Solo OFF glyphs
	      // just below, or the ancestor row's own activity dot).
	      setFgColor(heading_fg);
	      putstr(heading_height - 2 - level, current_pos + chip_width, is_collapsed ? std::string(glyph::kCollapsed) : std::string(glyph::kExpanded) + " ");
	    }
            // In the display's own face where it has one, cut with an ellipsis.
            putText(heading_height - 2 - level, name_pos, text_width, name, cellui::TextStyle{cellui::TextFont::PROPORTIONAL, cellui::TextOverflow::ELLIPSIS});
            // Cache this track's own name-field position for
	    // startTrackNameEdit() - only when it's both the one the cursor
	    // is actually on and one that has a name field to begin with
	    // (is_color_eligible; see the reset just above renderHeading()'s
	    // own selected_id computation for the "no field here" case).
	    if (is_color_eligible && track->getInternalId() == selected_id) {
	      track_name_screen_col_ = name_pos;
	      track_name_screen_width_ = text_width;
	    }
	    if (has_mute_solo) {
              auto off_color = quiet_color(track);
              if (is_muted) setFgColor(styles.mute_color);
	      else setFgColor(off_color);
	      putstr(heading_height - 2 - level, flags_pos, "M");
	      if (is_solo) setFgColor(styles.solo_color);
	      else setFgColor(off_color);
	      putstr(heading_height - 2 - level, flags_pos + 1, "S");
	    }
            // Drawn last - draw_divider() changes the current fg/bg colors as
            // a side effect, and nothing else in this branch relies on them
            // afterward. The divider is the groove between headers.
            setLift(0);
            draw_divider(heading_height - 2 - level, flags_pos + (has_mute_solo ? 2 : 0), track);

	    // The track's colour as a half-cell slice at the left of both heading
	    // lines; the other half of its cell is a margin before the text.
	    if (chip) {
	      setFgColor(styles.trackChipColor(vis_info->color_ordinal_));
	      setBgColor(segment_color(track));
              setLift(styles.theme.elevation.raised);
              putstr(heading_height - 2 - level, current_pos, glyph::kLeftHalfBlock);
              setLift(styles.theme.elevation.raised, true);
              putstr(heading_height - 2 - level + 1, current_pos, glyph::kLeftHalfBlock);
	    }

	    // Half brightness for PercussionTrack's fixed "(percussion)" label -
	    // not a real per-track instrument setting (see above), so it reads
	    // as visibly less prominent than every other track's own actual
	    // instrument name.
	    bool is_fixed_percussion_label = track->getType() == TrackType::PERCUSSION_CONTROL;
            setFgColor(is_fixed_percussion_label ? quiet_color(track) : styles.window_accent_fg_color);
            setBgColor(segment_color(track));
            // The line's blanks (the selection tint included), so the surface runs
	    // across it up to the divider.
            putstr(heading_height - 2 - level + 1, current_pos + chip_width, std::string(static_cast<size_t>(std::max(0, actual_width - 1 - chip_width)), ' '));

            auto instrument_name_width = std::max(0, actual_width - 1 - chip_width);
	    // Reserve exactly 1 column at the right for the single-cell
	    // vertical sparkline, but never shrinking the name below
	    // kMinNameWidth - a narrow column just goes without a meter
	    // rather than leaving no room to read the name at all. Reserved
	    // by track type (has_meter), not by whether TrackInfo actually
	    // has a reading yet, so the name's own width stays stable across
	    // the moment playback starts instead of jumping once a first
	    // meter value arrives. Every leaf track type gets one now -
	    // SampleTrackState inherits InstrumentTrackState::render()
	    // unchanged, which already populates TrackInfo's RMS/clipping
	    // fields the same way any other leaf track's does.
	    bool has_meter = true;
	    constexpr int kMinNameWidth = 3;
	    int meter_width = has_meter && instrument_name_width > kMinNameWidth ? 1 : 0;
	    instrument_name_width -= meter_width;
	    // Where each track is in a different clip, which one leads the
	    // line (1-based, as the clip grid numbers them).
	    if (auto block = source_->trackBlock(track->getInternalId())) instrument_name = std::to_string(*block + 1) + " " + instrument_name;
            putText(heading_height - 2 - level + 1, current_pos + chip_width, instrument_name_width, instrument_name,
                    cellui::TextStyle{cellui::TextFont::PROPORTIONAL, cellui::TextOverflow::ELLIPSIS});

	    if (meter_width > 0) {
	      auto & track_info = info.getTrackInfo(track->getInternalId());
              draw_vu_meter(heading_height - 2 - level + 1, current_pos + chip_width + instrument_name_width, meter_fraction(track->getInternalId(), track_info),
                            segment_color(track), track->getInternalId());
            }
	    // The divider on the instrument line too, so the line is closed.
            setLift(0);
            if (!is_flat_cell(track)) draw_divider(heading_height - 2 - level + 1, current_pos + actual_width - 1, track);
          }
	} else if (actual_width <= 1) {
	  // No room for even the "▸"/"◂" collapse toggle, let alone the
	  // activity dot or name text - a lone collapsed leaf column is 2
	  // wide (see VisibleTrackInfo::getColumnWidth()), so this is only
	  // reached via horizontal scroll truncating the segment down to a
	  // sliver at the screen edge. Nothing to draw but its own trailing
	  // divider, at its one and only column.
	  draw_divider(heading_height - 2 - level, current_pos, track);
	} else {
	  std::string name = track->getElementName();
	  auto & track_info = info.getTrackInfo(track->getInternalId());
	  // The toggle (2 cells, front) and the trailing "│" are always
	  // reserved (the actual_width <= 1 branch above covers when even
	  // that can't be met); whatever's left goes to the name, with the
	  // activity dot claiming the last cell of it first - so a
	  // narrow segment drops the dot before it drops the toggle.
	  // A flat box gets a blank column in front, so its toggle doesn't touch
	  // the neighbour's edge.
	  const int margin = 1;
	  auto remaining = actual_width - 3 - margin;
	  // The dot reports whether a per-track effect is currently doing
	  // anything - only ever meaningful for an actual Effect (a Group's
	  // own box, or the master's, has no such per-instance on/off state).
	  bool show_dot = remaining >= 1 && track->getType() == TrackType::EFFECT;
	  auto element_name_width = std::max(0, remaining - (show_dot ? 1 : 0));

          setBgColor(segment_color(track));

          // A track's own row shows up at every level from where its
	  // subtree first starts merging up through getDepth() - 1, where
	  // its whole subtree finally merges into one span (see the
	  // hop-walk above) - drawing the toggle/name/dot at each of those
	  // intermediate, still-partial levels too would show the same
	  // label repeated on several rows. Only the last one, where the
	  // span is actually complete, draws it; the rest stay blank.
	  if (level == track->getDepth() - 1) {
	    name = Utf8::truncateToWidth(name, element_name_width);
	    name = Utf8::padToWidth(name, element_name_width);

	    // Plain text, a heading control and not a status indicator (contrast the dot below, or the level-0 title
	    // bar's own M/S glyphs).
	    setFgColor(styles.theme.text_primary);
	    putstr(heading_height - 2 - level, current_pos, std::string(static_cast<size_t>(margin), ' '));
            putstr(heading_height - 2 - level, current_pos + margin, std::string(track->isCollapsed() && track->getType() != TrackType::GROUP ? glyph::kCollapsed : glyph::kExpanded) + " ");
            putstr(heading_height - 2 - level, current_pos + margin + 2, name);

	    if (show_dot) {
	      // Always draw the dot - faint when idle, full clip/active color
	      // otherwise - rather than only appearing (amid blank padding) once
	      // active, so it reads as a real status indicator, not padding.
	      // At the segment's trailing end (right before the divider),
	      // matching where the level-0 title bar's own M/S glyphs sit,
	      // rather than up front where the collapse toggle now is.
              if (meter_smoothing_[track->getInternalId()].clip_lit) {
                setFgColor(styles.level_full_color);
              } else if (track_info.isActive()) {
                setFgColor(styles.level_active_color);
              } else {
                setFgColor(quiet_color(track));
              }
              putstr(heading_height - 2 - level, current_pos + margin + 2 + element_name_width, "•");
	    }
	  } else {
	    setFgColor(segment_color(track));
	    putstr(heading_height - 2 - level, current_pos, string(static_cast<size_t>(actual_width - 1), ' '));
	  }
          // Drawn last for both branches - see the level 0 branch's own
          // comment on why. At the segment's own last column regardless of
          // how the budget above split up the rest of it.
          draw_divider(heading_height - 2 - level, current_pos + actual_width - 1, track);
	}
      }
      
      current_pos += actual_width;
    }
  }
}

// How far a row fades toward black when it's outside its block (a clip, in
// Live View) or repeats a pattern shorter than the block.
static constexpr float kFadedRowDim = 0.5f;

void
PatternEditor::renderRow(const StyleProvider & styles, int heading_height, const std::vector<int> & track_ids, const std::unordered_map<int, VisibleTrackInfo> & all_track_info, int display_row, bool highlight, const SelectionBounds & sel_bounds, bool focused) {
  auto [rows, cols] = getDim();

  if (display_row >= rows - heading_height + (rowsShifted() ? 1 : 0)) {
    return;
  }

  auto & song = getController().getSong();
  const auto cursor_stack = ChordStack::of(song, group_id_);
  const int cursor_width = cursorWidth();
  const auto cursor_span = cursorTrackSpan(track_ids);
  auto point = source_->cursor();
  auto address = source_->normalize(view_block_, display_row + draw_row0_);
  auto pattern_idx = address.block, pattern_row = address.row;
  bool is_neighboring_pattern = point.block != pattern_idx || pattern_row < 0;
  auto grid = source_->readGrid(address);
  // Each Live View column may show a row of its own: see the track loop.
  const auto base_address = address;
  const bool base_highlight = highlight;
  // The cursor shows only while the window has the focus; a playhead always.
  // An editor that is not the focus shows no cursor, only the playheads.
  const bool show_cursor = styles.window_focused && focused;
  // The cursor is a band over the rows (updateCursorBands()), so only a real
  // selection is drawn in them: it scrolls with the content.
  const bool cursor_only = !whole_song_ && !(selection_active_ && selection_start_pattern_ == point.block);
  const bool playing_now = getController().getPlaybackInfo().isPlaying();
  const int unshifted_row = display_row;
  bool row_shifted = false;

  // Where this row's columns land, for mouse clicks (handleMouse()).
  auto row_index = static_cast<size_t>(std::max(display_row, 0));
  if (row_spans_.size() <= row_index) row_spans_.resize(row_index + 1);
  auto & spans = row_spans_[row_index];
  spans = RowSpans();

  display_row += heading_height;

  string padding(static_cast<size_t>(cols), ' ');

  setBgColor(styles.window_bg_color);
  putstr(display_row, 0, padding);

  // Bar boundary (a stronger accent than the plain beat one below); each
  // block counts its own bars and beats (the arrangement's time signature
  // markers, a scene's own signature).

  // A row's ambient base colors (bar/beat accent, else plain), dimmed
  // outside its block. The playhead's own row highlight is deliberately
  // not part of this - see tintForPlayhead() below.
  // `dim`: how much of kFadedRowDim applies. A dimmed row loses its bar/beat
  // accent in proportion.
  auto baseColors = [&](int row, float dim, Color & base_fg, Color & base_bg, int block = -1) {
    base_fg = styles.window_fg_color;
    base_bg = styles.window_bg_color;
    Color accent_fg = base_fg, accent_bg = base_bg;
    if (block >= 0 && source_->startsBar(block, row)) {
      accent_fg = styles.window_bar_accent_fg_color;
      accent_bg = styles.window_bar_accent_bg_color;
    } else if (block >= 0 && source_->startsBeat(block, row)) {
      accent_fg = styles.window_beat_accent_fg_color;
      accent_bg = styles.window_beat_accent_bg_color;
    }
    base_fg = accent_fg.blend(dim, base_fg);
    base_bg = accent_bg.blend(dim, base_bg);
    if (dim > 0.0f) {
      Color black;
      base_bg = base_bg.blend(kFadedRowDim * dim, black);
      base_fg = base_fg.blend(kFadedRowDim * dim, black);
    }
  };
  // The editor row's own - the row numbers', and each track's where every
  // track shares one position. Where each track keeps its own, a column
  // is accented by its own row instead, and the dividers between columns,
  // belonging to neither, stay plain.
  Color row_base_fg, row_base_bg;
  baseColors(pattern_row, is_neighboring_pattern ? 1.0f : 0.0f, row_base_fg, row_base_bg, pattern_idx);
  bool per_track_rows = !track_ids.empty() && source_->trackBlock(track_ids.front()).has_value();
  Color divider_base_bg = row_base_bg;
  if (per_track_rows) {
    Color unused;
    baseColors(-1, 0.0f, unused, divider_base_bg);
  }

  // The playhead's own row highlight - a translucent overlay on
  // top of whatever a cell's own ordinary color already is (ambient row
  // tinting, a track's own identity color, ...), not a solid replacement
  // - so it reads as "this row is playing" without erasing the rest of
  // what the row would otherwise show. One shared alpha for every column
  // type, applied through this one helper, rather than each column type
  // inventing its own ratio (or replacing outright, the way this used to
  // work). A real selection is still a stronger, fully-replacing cue
  // (cur_fg/cur_bg, computed per column further down) - callers check
  // for that themselves and skip this entirely when it applies.
  // The cursor row (in arrangement mode also the transport's row), or -
  // where each track has a line of its own (Live mode) - only that
  // track's own position row (track_marked, set per track below).
  std::optional<bool> track_marked;
  // How dimmed the column being drawn is (0 to 1); a dimmed area carries no
  // row highlight, except a track's own position row, which is always in the
  // pass being played - its dimming is only the fade into that pass.
  float track_dim = 0.0f;
  auto tintForPlayhead = [&](Color base) -> Color {
    if (track_marked.has_value()) return *track_marked ? rowTint(styles, base) : base;
    return track_dim <= 0.0f && highlight && !smooth_cursor_ && (show_cursor || playing_now) ? rowTint(styles, base) : base;
  };
  // The divider between two tracks belongs to neither, so it takes only
  // the row's own tint, never one track's playhead. In session mode, where
  // tracks mark their own rows, that is only between two tracks of the
  // cursor's group that both mark this one (divider_marked, set per track).
  bool divider_marked = false;
  auto tintForRow = [&](Color base) -> Color {
    if (divider_marked) return rowTint(styles, base);
    return highlight && !isLiveMode() && !smooth_cursor_ && (show_cursor || playing_now) ? rowTint(styles, base) : base;
  };

  // A clip instance's own identifier digit (below) - superscript, not a
  // plain digit, so it visually reads as a locator sitting on top of
  // the note content next to it rather than more of the content itself.
  // Hex (mod 16), matching ArrangementGrid's own indexing - superscript
  // has no standard a-f, so 10-15 use the closest Unicode superscript
  // Latin letters instead.
  static constexpr const char * kSuperscriptHexDigits[16] = {
    "⁰", "¹", "²", "³", "⁴", "⁵", "⁶", "⁷", "⁸", "⁹", "ᵃ", "ᵇ", "ᶜ", "ᵈ", "ᵉ", "ᶠ"
  };
  auto clip_digit = [&](int clip_index) { return string(kSuperscriptHexDigits[clip_index % 16]); };

  // How lit a note is by its attack (0 to 1): from when the track's playhead reached it,
  // its delay included, until kNoteFlashSeconds later. Not for a track that isn't playing.
  const auto & play_info = getController().getPlaybackInfo();
  auto noteFlashOf = [&](int track_id, int delay) -> float {
    double row_seconds, rows_since, extra = 0.0;
    if (playing_now) {
      if (isLiveMode() ? !source_->trackHasPlayhead(track_id) : !source_->cursorFollowsTransport()) return 0.0f;
      row_seconds = play_info.getRowSeconds();
      rows_since = source_->rowsBetween(address, source_->trackCursor(track_id)) + playPhase(play_info) - delay / 256.0;
    } else {
      // Stopped: the playhead stays where it was and the time since goes on.
      auto stopped = last_playheads_.find(track_id);
      if (!flash_decaying_ || stopped == last_playheads_.end()) return 0.0f;
      row_seconds = flash_row_seconds_;
      rows_since = source_->rowsBetween(address, stopped->second.at) + stopped->second.phase - delay / 256.0;
      if (rows_since < 0.0) return 0.0f; // not yet played when it stopped
      extra = stopped_seconds_;
    }
    if (row_seconds <= 0.0) return 0.0f;
    // A dimmed pass (a loop's previous one, fading out) takes the flash down with it, not at once.
    return StyleProvider::noteFlash(rows_since * row_seconds + extra, styles.reducedMotion()) * (1.0f - track_dim);
  };

  // One pattern row's slice of a sample clip's waveform, drawn by the
  // display's scopes across `width` cells from start_col: each time slice of
  // the row (WaveformPeaks, cellui::kWaveformSlices to a row) is a bar
  // centred across the width, a small bar-graph reading like a horizontal
  // sparkline's. Not read as a sub-timeline left to right.
  auto renderWaveformRow = [&](const WaveformPeaks & peaks, int row, int width, Color fg_color, Color bg_color, int start_col) {
    if (width <= 0) return;
    std::vector<float> slices(static_cast<size_t>(cellui::kWaveformSlices));
    for (int i = 0; i < cellui::kWaveformSlices; i++) slices[static_cast<size_t>(i)] = peaks.at(row, i);
    if (charts_) charts_->drawWaveformRow(getPlane(), display_row, start_col, width, slices, cellui::WaveformLook{fg_color, bg_color, styles.window_border_color});
  };

  auto current_pos = 0;
  for (int i = -1; i < static_cast<int>(track_ids.size()); i++) {
    if (i >= 0 && i < current_scroll_.track) continue;
    if (i >= 0 && static_cast<size_t>(i) < column_starts_.size()) column_starts_[static_cast<size_t>(i)] = current_pos;
    if (current_pos >= cols) break;

    // A column that scrolls shows the rows its own offset has it at, on its
    // own plane.
    int column_delta = i >= 0 && isLiveMode() ? columnDelta(track_ids[static_cast<size_t>(i)]) : 0;
    if (column_delta != 0 || row_shifted) {
      row_shifted = column_delta != 0;
      address = row_shifted ? source_->normalize(view_block_, unshifted_row + draw_row0_ + column_delta) : base_address;
      pattern_idx = address.block, pattern_row = address.row;
      grid = source_->readGrid(address);
      highlight = row_shifted ? address.block == point.block && address.row == point.row : base_highlight;
    }
    // The column's own line, at the row it shows here.
    track_marked.reset();
    divider_marked = false;
    if (isLiveMode()) {
      auto marksRow = [&](int track) {
        auto id = track_ids[static_cast<size_t>(track)];
        auto own_row = source_->positionRow(id, pattern_idx);
        return own_row && *own_row == pattern_row && (show_cursor || source_->trackHasPlayhead(id));
      };
      // The columns' own lines are bands over their planes, not tints in the rows.
      track_marked = !columns_planes_in_use_ && i >= 0 && marksRow(i);
      divider_marked = *track_marked && i >= cursor_span.first && i < cursor_span.second && marksRow(i + 1);
    }
    struct ColumnPlane {
      PatternEditor & editor;
      std::unique_ptr<cellui::Plane> * plane;
      ColumnPlane(PatternEditor & e, std::unique_ptr<cellui::Plane> * p) : editor(e), plane(p) {
        if (plane) editor.swapPlane(*plane);
      }
      ~ColumnPlane() {
        if (plane) editor.swapPlane(*plane);
      }
    } column_plane(*this, columns_planes_in_use_ && i >= 0 && static_cast<size_t>(i) < column_planes_.size() && column_planes_[static_cast<size_t>(i)] ? &column_planes_[static_cast<size_t>(i)] : nullptr);

    Color track_base_fg = row_base_fg, track_base_bg = row_base_bg;
    // Whether this column's own row is outside its current block - the
    // editor row's where every track shares one position, else its own.
    track_dim = is_neighboring_pattern ? 1.0f : 0.0f;
    if (per_track_rows && i >= 0) {
      auto track_id = track_ids[static_cast<size_t>(i)];
      auto own = source_->trackAddress(track_id, address);
      auto own_row = own.block < 0 ? -1 : own.row;
      bool outside = own_row < 0 || own.block != source_->trackBlock(track_id);
      track_dim = outside ? 1.0f : source_->loopPassDim(track_id, address);
      baseColors(own_row, track_dim, track_base_fg, track_base_bg, own.block);
    }
    // Live View has taken the track over: the arrangement doesn't play on it, so its notes show faded and don't flash.
    if (i >= 0 && !isLiveMode() && !per_track_rows && getController().getClipPlayer().isTakenOver(track_ids[static_cast<size_t>(i)])) {
      track_dim = 1.0f;
      baseColors(pattern_row, track_dim, track_base_fg, track_base_bg, pattern_idx);
    }
    Color fg = track_base_fg, bg = track_base_bg, cell_fg, cell_bg;

    // There's always an effective region to highlight, even with no mark
    // set - it degenerates to just the note under the cursor (see
    // getEffectiveSelectionBounds, computed once per render() call).
    bool row_track_in_selection = show_cursor && !cursor_only && (!onMaster() || whole_song_) && pattern_idx == point.block &&
                                  i >= sel_bounds.track_lo && i <= sel_bounds.track_hi &&
                                  pattern_row >= sel_bounds.row_lo && pattern_row <= sel_bounds.row_hi;
    // A single-track NOTE_COLUMN/COMMAND-scoped region is scoped to
    // specific columns (see set-mark/kill-region) - highlight per-column
    // inside the loop below instead of the whole track uniformly. TRACK
    // and EVERYTHING (every track, spanning right through the locator
    // too - see getEffectiveSelectionBounds()'s own comment) both get the
    // uniform whole-track treatment; the locator area's own separate
    // highlight (below, outside this per-track loop) covers the rest of
    // what EVERYTHING means.
    bool column_scoped_selection = row_track_in_selection &&
                                   sel_bounds.scope != SelectionScope::TRACK && sel_bounds.scope != SelectionScope::EVERYTHING && !isWholeSong(sel_bounds.scope);
    // Unfocused, the region still shows, faintly - it's where edits land.
    Color region_fg = styles.window_fg_color.blend(focus_, styles.highlight_fg_color);
    Color region_bg = styles.highlight_unfocused_bg_color.blend(focus_, cursorColor(styles));
    bool in_selection = row_track_in_selection && !column_scoped_selection;
    if (in_selection) {
      fg = region_fg;
      bg = region_bg;
    }

    if (i == -1 && isLiveMode()) {
      // Each track shows its own row numbers here - only a margin.
      setBgColor(styles.window_bg_color);
      putstr(display_row, current_pos, string(static_cast<size_t>(gutterWidth()), ' '));
      current_pos += gutterWidth();
    } else if (i == -1) {
      // fg/bg already reflect in_selection above (a fully-replacing cue,
      // left alone); an ordinary row's own fg/bg are pure ambient at this
      // point, so tintForPlayhead() is what actually adds the playhead's
      // own translucent tint on top - this cell has no column-scoped
      // selection of its own to check (it isn't part of any track).
      setFgColor(in_selection ? fg : tintForPlayhead(fg));
      setBgColor(in_selection ? bg : tintForPlayhead(bg));

      putstr(display_row, current_pos, pattern_row < 0 ? string(static_cast<size_t>(row_digits_ + 2), ' ') : fmt::format(" {:0{}x} ", pattern_row, row_digits_));

      setFgColor(styles.window_border_color);
      setBgColor(styles.window_bg_color);
	
      putstr(display_row, current_pos + row_digits_ + 2, glyph::kVerticalLine);
	
      current_pos += gutterWidth();
    } else {
      auto track_id = track_ids[static_cast<size_t>(i)];
      if (per_track_rows) {
        auto own = source_->trackAddress(track_id, address);
        if (own.block < 0 || own.row < 0 || !source_->showsRows(track_id)) {
          // No clip chosen yet, or before its first clip the track has no row here - nothing to
          // show, however a neighbouring column scrolls: blank up to its
          // divider.
          auto info_it = all_track_info.find(track_id);
          auto width = info_it != all_track_info.end() ? info_it->second.getTrackWidth() : 1;
          auto skipped = i == current_scroll_.track ? current_scroll_.col : 0;
          for (int k = 0; k < skipped && info_it != all_track_info.end(); k++) width -= info_it->second.getColumnWidth(k);
          auto blank = std::max(width - 1, 0);
          setBgColor(tintForRow(styles.window_bg_color));
          putstr(display_row, current_pos, string(static_cast<size_t>(blank), ' '));
          current_pos += blank;
          setFgColor(styles.window_border_color);
          putstr(display_row, current_pos, glyph::kVerticalLine);
          current_pos++;
          continue;
        }
      }
      // What's actually showing here (notes/velocity/delay only - see the
      // effect column's own separate resolution below): an active clip
      // instance's own Pattern (live-linked - editing it through any
      // instance updates every other one, ArrangementOps.h's own
      // resolveEditTarget()'s write-side counterpart), or this track's
      // own background Pattern otherwise - the same resolution real
      // playback uses for notes (SongState.h's own renderBlock()), so
      // this always shows exactly what's actually going to sound.
      auto read_target = source_->read(track_id, address);
      // Whether this cell is drawn as a clip instance (tint, identifier
      // digit, half-block edges) - only where the source marks clip
      // indirection. read_target.is_instance itself still says which clip
      // plays, for the sample waveform below.
      bool drawn_as_instance = read_target.is_instance && source_->showsClipIndirection();
      VisibleTrackInfo track_info;
      auto it = all_track_info.find(track_id);
      if (it != all_track_info.end()) track_info = it->second;
      auto track = song.getMasterTrack().getChildByInternalId(track_id);
      // A Pattern shorter than the song's own pattern length repeats
      // (Pattern.h's own getEffectiveRow() comment) - reads (and, per
      // keyDown()'s own writes) land on the tiled repeat's real row,
      // dimmed here below so it's clear at a glance which rows are the
      // resolved Pattern's own real content vs. a repeat of it. Per-track,
      // unlike is_neighboring_pattern's own whole-row dim above - two
      // tracks in the same row can have different (or no) length of
      // their own.
      auto pattern_length = read_target.repeat_length > 0 ? read_target.repeat_length : read_target.pattern->getLength();
      // The playhead's own row (highlight) keeps its plain tint regardless
      // of whether the content it's showing happens to be a repeat - the
      // dim is about telling looped content apart from a pattern's own
      // real rows, not something the playhead itself should ever show.
      bool is_repeat_row = pattern_length > 0 && read_target.unwrapped_row >= pattern_length && !highlight;
      if (per_track_rows && pattern_length > 0) {
        // Each track has its own position: the pass it's in is the bright
        // one, every other pass of its block a repeat. Outside the block
        // the whole column is already dimmed.
        auto own = source_->trackAddress(track_id, address);
        auto at = source_->trackAddress(track_id, source_->trackCursor(track_id));
        auto pass = [&](int row) { return row / pattern_length; };
        is_repeat_row = own.block == at.block && at.row >= 0 &&
                        pass(read_target.unwrapped_row) != pass(at.row);
      }
      if (is_repeat_row) {
	Color black;
	bg = bg.blend(kFadedRowDim, black);
	fg = fg.blend(kFadedRowDim, black);
      }
      // Background only, per this class's own "the notes are from an
      // instance" cue - VisibleTrackInfo::getColor() is the same identity
      // color ArrangementGrid's own capsule rendering uses for the same
      // clip, so a track reads as the same color everywhere in this app.
      // Left out of dim_fixed_color() below (VELOCITY/DELAY/EFFECT's own
      // fixed foreground colors) deliberately - this is a background-only
      // cue, not a general dim/tint the way is_neighboring_pattern/
      // is_repeat_row are.
      if (drawn_as_instance) bg = bg.blend(0.2f, track_info.getColor(styles.tracks));
      // VELOCITY/DELAY's own fixed bright colors and EFFECT's own
      // command_column_color (below) are picked independently of fg/bg -
      // tuned for contrast against the *undimmed* row background - so
      // they need this applied explicitly too, or they'd stay bright
      // while the note column and background around them dim. Mirrors
      // is_neighboring_pattern's/is_repeat_row's own blend exactly, so a
      // dimmed row reads consistently across every column type.
      auto dim_fixed_color = [&](Color c) -> Color {
	Color black;
	if (track_dim > 0.0f) c = c.blend(kFadedRowDim * track_dim, black);
	if (is_repeat_row) c = c.blend(kFadedRowDim, black);
	return c;
      };
      auto notes = read_target.pattern->getNotes(read_target.effective_row);
      // From the block's grid, deliberately not read_target.pattern's own
      // command column - in the arrangement a Command lives at the
      // track's background only (SongState.h's own playback masking-
      // fix), never a Clip's, so this always reads what's actually going
      // to play regardless of which Pattern supplied this row's notes.
      static const Command no_command;
      int command_row;
      auto command_pattern = grid->findCommands(track_id, pattern_row, command_row);
      auto & command = command_pattern ? command_pattern->getCommand(command_row) : no_command;

      // current_scroll_.col skips this many of this track's own leading
      // columns - only meaningful for the leftmost visible track (see
      // render()'s own comment); every other track always starts at its
      // own column 0.
      auto first_col = i == current_scroll_.track ? current_scroll_.col : 0;
      auto track_start_x = current_pos;
      if (first_col == 0 && !track_info.collapsed_ && track_info.row_number_width_ > 0) {
        // The track's own row number, blank where it has no row (before
        // its first clip).
        auto own = source_->trackAddress(track_id, address);
        auto own_row = own.block < 0 ? -1 : own.row;
        setFgColor(in_selection ? fg : tintForPlayhead(fg));
        setBgColor(in_selection ? bg : tintForPlayhead(bg));
        auto number = own_row < 0 ? string() : fmt::format("{:0{}x}", own_row, track_info.row_number_width_ - 1);
        number.resize(static_cast<size_t>(track_info.row_number_width_), ' ');
        putstr(display_row, current_pos, number);
        current_pos += track_info.row_number_width_;
      }
      for (auto k = first_col; k < track_info.getColumnCount(); k++) {
	if (k != first_col) {
	  putstr(display_row, current_pos++, " ");
	}
	// The first column also claims the row number (and, for the last, the
	// identifier cell and divider after it fall to it as well).
	spans.columns.push_back({ k == first_col ? track_start_x : current_pos, current_pos, i, k });
        const int cell_x0 = current_pos;
        // Only drives the active-character underline for numeric columns
	// further down now (which numbers columns are highlighted right at
	// the cursor's own row, unlike column_selected below) - a single-row,
	// exact-cursor-position flag, not a region membership one.
        bool column_highlighted = show_cursor && highlight && !playing_now && !rowsShifted() && group_id_ < 0 && current_cursor.isHighlighted(i, k);
        // Per-column override of the track-level fg/bg for a NOTE_COLUMN- or
	// COMMAND-scoped region (see getEffectiveSelectionBounds()) - set
	// across the *whole* selected row range, not just column_highlighted's
	// single row.
        bool column_selected = column_scoped_selection &&
                               ((sel_bounds.scope == SelectionScope::NOTE_COLUMN && !track_info.isTrackFxColumn(k) &&
                                 track_info.getNoteNumber(k) >= sel_bounds.note_lo && track_info.getNoteNumber(k) <= sel_bounds.note_hi) ||
                                (sel_bounds.scope == SelectionScope::COMMAND && track_info.isTrackFxColumn(k)) ||
                                (sel_bounds.scope == SelectionScope::STACK && cursor_stack && !track_info.isTrackFxColumn(k) &&
                                 track_info.getNoteNumber(k) < cursor_stack->columnsOf(track_id)));
        Color cur_fg = column_selected ? region_fg : fg;
	Color cur_bg = column_selected ? region_bg : bg;
	// A real selection (either scope) is a full, deliberate cue - cur_fg/
	// cur_bg already resolve to the highlight color for it, in_selection's
	// own case via fg/bg (set before this per-track loop even starts).
	// Every column type below checks this before ever calling
	// tintForPlayhead(), so a selected cell is never also partly tinted
	// on top.
	bool cell_is_selected = column_selected || in_selection;

	// A SampleTrack waveform's own coverage-bar color (SAMPLE branch,
	// below) sits under the row's own ambient grid tinting (bar/beat-
	// accent, neighboring-pattern/repeat-row dimming) - `base` itself,
	// which the waveform derives independently of fg (track identity/
	// plain text color, not the row's own ambient state) rather than
	// reusing it.
	auto waveformFg = [&](Color base) -> Color {
	  return cell_is_selected ? cur_fg : tintForPlayhead(base);
	};
	// Unlike waveformFg() above, the background *does* reflect the row's
	// own ambient state (bar/beat-accent, an active instance's own track-
	// color tint, ...) on an ordinary row - cell_bg already carries all
	// of that. Only the playhead case needs its own special base: cell_bg
	// there would already be the old, since-removed full-strength tint
	// (row_base_bg no longer carries that), so blending from plain
	// window_bg_color instead is what actually produces the translucent
	// tint, matching waveformFg()'s own playhead treatment.
	auto waveformBg = [&]() -> Color {
	  if (cell_is_selected) return cur_bg;
          return highlight && !smooth_cursor_ && (show_cursor || playing_now) ? tintForPlayhead(styles.window_bg_color) : cell_bg;
	};

	setFgColor(styles.window_border_color);
	setBgColor(cell_is_selected ? cur_bg : tintForPlayhead(bg));
	auto column_type = track_info.getColumnType(k);
	if (track_info.collapsed_) {
	  // Every column's own content is hidden (see
	  // VisibleTrackInfo::collapsed_) - just a blank placeholder cell,
	  // sized to line up with whatever width renderHeading() laid out
	  // for this same track (getTrackWidth() - 1, not a hardcoded
	  // literal - same reasoning as the SAMPLE placeholder just below),
	  // plus the track's own shared trailing "│" (drawn
	  // once this loop is done, below). A "·" marks the cell whenever this
	  // row has any background note at all, so a collapsed track doesn't
	  // look empty where it actually has content - an active instance's
	  // own leading row shows its hex digit there instead (no separate
	  // identifier cell of its own the way an uncollapsed track gets, see
	  // the divider block below - this single already-reserved cell is
	  // all a collapsed track has). Brighter than the ordinary 0.2
	  // instance tint every other cell of this clip uses - hiding the
	  // real content behind this one cell needs to read as "there's
	  // something here" at a glance, not blend into the row the way an
	  // ordinary tinted cell is meant to.
	  if (drawn_as_instance) setBgColor((cell_is_selected ? cur_bg : tintForPlayhead(bg)).blend(0.5f, track_info.getColor(styles.tracks)));
	  auto width = std::max(track_info.getTrackWidth() - 1, 0);
	  putstr(display_row, current_pos, std::string(static_cast<size_t>(width), ' '));
	  // An instance's own content never shows the "·" - it's specifically
	  // a background-content marker (the track's own inline Pattern, no
	  // instance involved), superseded here by the digit on the
	  // instance's own leading row and plain blank on every other row it
	  // covers (matching the uncollapsed divider's own "cells below just
	  // stay blank" convention).
	  bool any_note_defined = false;
	  for (auto & n : notes) {
	    if (n.isDefined()) { any_note_defined = true; break; }
	  }
	  bool is_leading_row = drawn_as_instance && read_target.unwrapped_row == 0;
	  bool show_dot = any_note_defined && !drawn_as_instance;
	  if (width > 0 && (show_dot || is_leading_row)) {
	    setFgColor(is_leading_row ? styles.clip_text_color : (cell_is_selected ? cur_fg : tintForPlayhead(fg)));
	    putstr(display_row, current_pos, is_leading_row ? clip_digit(read_target.clip_index) : "·");
	    setFgColor(styles.window_border_color);
	  }
	  current_pos += width;
	} else if (track && track->getType() == TrackType::SAMPLE) {
	  // A SampleTrack has no command column at all (SongStructure.cpp
	  // leaves has_track_fx_column_ at its own default, false - there's no
	  // Pattern behind this track for a Command to ever live in) - its
	  // one and only column is always this waveform placeholder.
	  cell_fg = cell_is_selected ? cur_fg : tintForPlayhead(fg);
	  cell_bg = cell_is_selected ? cur_bg : tintForPlayhead(bg);
	  setFgColor(cell_fg);
	  setBgColor(cell_bg);

	  // getColumnWidth(k) - 2, not - 1 - this column is always both the
	  // track's first and its real last column (a SampleTrack has exactly
	  // one), so it always carries the identifier-cell +1 on top of the
	  // ordinary border +1 every column's own getColumnWidth() bakes in
	  // (see that method's own comment). NOTE/VELOCITY/DELAY only ever
	  // give back the plain border +1 (their own drawing code below draws
	  // exactly getColumnWidth(k) - 1), since the identifier +1 only
	  // applies to a track's real last column - EFFECT, when it's that
	  // last column, draws getColumnWidth(k) - 2 for the same reason this
	  // does. Giving back only 1 here left this column's own trailing
	  // divider one cell out of step with renderHeading()'s (which stays
	  // correctly within budget, since it only ever reads getTrackWidth()
	  // as a single total, never per-column).
	  auto width = std::max(track_info.getContentColumnWidth(k) - 2, 1);
	  // A real, sample-bearing instance draws its own waveform slice for
	  // this row (renderWaveformRow() above) instead of a flat fill -
	  // background content, an explicit stop, and an instance whose clip
	  // has no sample content yet (nothing to show a shape for) all keep
	  // the plain 'x'/' ' fill.
	  auto clips = song.getClips(track_id);
	  ClipView sample_clip = (read_target.is_instance && read_target.clip_index >= 0 &&
	    read_target.clip_index < static_cast<int>(clips.size())) ? clips[static_cast<size_t>(read_target.clip_index)] : ClipView();
	  auto * background = source_->sampleBackground(track_id, pattern_idx);
	  auto background_rows = background ? background->getRowCount(song.getTempo()) : 0;
	  if (background && pattern_row >= background_rows) background = nullptr; // past the bed's end
	  if (sample_clip && sample_clip->hasSample()) {
	    auto & peaks = sample_clip->getWaveformPeaks(cellui::kWaveformSlices);
	    // A looping clip's own later laps wrap back into its own row
	    // range; a one-shot instance whose placed length outran its own
	    // audio (padding rows past what the recording actually covers)
	    // just holds on the last real row rather than reading out of
	    // bounds.
	    auto wf_row = read_target.unwrapped_row;
	    if (peaks.rowCount() > 0) {
	      wf_row = sample_clip->isLooping() ? wf_row % peaks.rowCount() : std::min(wf_row, peaks.rowCount() - 1);
	      if (wf_row < 0) wf_row = 0;
	    }
	    // The track's own identity color for the waveform's own "on"
	    // cells - the same color ArrangementGrid's own capsule and this
	    // track's own background tint (bg, above) already use, so the
	    // shape reads as unmistakably *this* track's content rather than
	    // plain text. Blended toward the plain, unhighlighted row
	    // foreground (styles.window_fg_color) as its own base - not
	    // dim_fixed_color() (which only ever pulls toward black) - then
	    // waveformFg() layers the playhead/selection cue on top (see its
	    // own comment).
	    auto waveform_fg = track_info.getColor(styles.tracks).blend(0.35f, styles.window_fg_color);
	    renderWaveformRow(peaks, wf_row, width, waveformFg(waveform_fg), waveformBg(), current_pos);
	    // renderWaveformRow() leaves both fg/bg at whatever its own last
	    // cell's quantized colors were, not cell_fg/cell_bg - restore both
	    // (unlike the old single-color-pair version, which only ever
	    // touched fg) so nothing after this branch inherits a stale blend.
	    setFgColor(cell_fg);
	    setBgColor(cell_bg);
	  } else if (read_target.is_instance) {
	    // An instance is placed here, but its own clip has no sample
	    // content yet - nothing to show a shape for, but a solid fill
	    // still reads as "something's supposed to be here." The track's
	    // own background bed, if it has one, keeps playing underneath a
	    // placed clip too (SongState.h's own comment on why they're two
	    // independent, simultaneously-mixing voices) - not shown here
	    // either, since this cell is already busy showing the clip's own
	    // placement; only the no-instance-at-all case below draws it.
	    putstr(display_row, current_pos, std::string(static_cast<size_t>(width), 'x'));
	  } else if (background) {
	    // No clip instance placed here, but this track has a real
	    // background bed (Arrangement::getSampleBackgroundContent(),
	    // ArrangementOps.h's own mergeClipToBackground()) - it plays here
	    // exactly like a real clip would (SongState.h's own
	    // renderBlock()), so it gets the same waveform treatment, not the
	    // plain dot placeholder below. Row-indexed directly by the
	    // arrangement's own row (unlike a clip's own instance-relative
	    // wf_row above) - the bed starts at row 0 and has no trim/loop/
	    // instance-offset concept of its own to account for.
	    auto & peaks = background->getWaveformPeaks(background_rows, cellui::kWaveformSlices);
	    auto wf_row = pattern_row;
	    if (peaks.rowCount() > 0) wf_row = std::min(wf_row, peaks.rowCount() - 1);
	    if (wf_row < 0) wf_row = 0;
	    // Bright, plain text color on an ordinary row, as its own base -
	    // the same brightness a defined note gets in a NOTE column
	    // (styles.window_fg_color), not tinted with the track's own
	    // identity color the way a real clip's waveform is, since that
	    // color means "a clip," and the bed isn't one. waveformFg() layers
	    // the playhead/selection cue on top, same as the real clip's own
	    // waveform above.
	    renderWaveformRow(peaks, wf_row, width, waveformFg(styles.window_fg_color), waveformBg(), current_pos);
	    setFgColor(cell_fg);
	    setBgColor(cell_bg);
	  } else {
	    // No clip instance placed here at all, and no background bed
	    // either - a regular dot pattern,
	    // matching every other column type's own "nothing defined here
	    // yet" placeholder (Note::toString()'s "···" for NOTE, "--" for
	    // VELOCITY/DELAY) rather than a blank void. Dimmed further than
	    // those (0.8, not their own 0.5 blend toward the cell background)
	    // - filling this whole, much wider box solidly with dots at that
	    // same ratio read as too prominent, more like real content than a
	    // faint placeholder. Blended toward cell_bg deliberately, not away
	    // from it - "faint" means close to whatever the row's own current
	    // background actually is (plain window background, playhead
	    // tint, or selection highlight alike), not a fixed contrast
	    // level fighting to stay visible against it.
	    setFgColor(cell_fg.blend(0.8f, cell_bg));
	    string dots;
	    for (int dot = 0; dot < width; dot++) dots += "·";
	    putstr(display_row, current_pos, dots);
	    // Reference lines - 0 amplitude at the exact center, the same
	    // column a real waveform's own bars are always centered on
	    // (renderWaveformRow()'s own comment), plus 0.5 amplitude at the
	    // quarter/three-quarter columns (where a half-amplitude bar's own
	    // two edges would sit, by that same centered-fill geometry) -
	    // roughly -6dBFS, a genuinely meaningful level reference rather
	    // than an arbitrary column. Only drawn here, where there's no
	    // clip instance at all, not over real content: a fixed divider
	    // line cutting through an actual waveform's own antialiased shape
	    // read as visual clutter rather than a helpful reference (see
	    // renderWaveformRow()'s own identical marks, drawn only where its
	    // own coverage is already ~0 for the same reason).
	    setFgColor(styles.window_border_color);
	    putstr(display_row, current_pos + width / 2, glyph::kVerticalLine);
	    // The two 0.5-amplitude lines read as secondary to the 0-amplitude
	    // one above - half its opacity (blended toward cell_bg, the same
	    // way a half-opacity layer would read against whatever's under
	    // it). Plain border gray, not tinted with any clip color - unlike
	    // renderWaveformRow()'s own identical lines, there's no clip
	    // actually here to tint with (that's the whole reason this branch
	    // runs at all).
	    setFgColor(cell_bg.blend(0.5f, styles.window_border_color));
	    putstr(display_row, current_pos + width / 4, glyph::kVerticalLine);
	    putstr(display_row, current_pos + 3 * width / 4, glyph::kVerticalLine);
	    setFgColor(cell_fg);
	  }
	  // No separate leading-row digit drawn here - this track's own
	  // trailing identifier cell (color_ordinal_ >= 0, below, once every
	  // column in this k-loop is done) already shows it, the same as
	  // every other color-eligible leaf track's own last column; drawing
	  // it a second time here duplicated it.
	  current_pos += width;
	} else if (column_type == ColumnType::TRACK_FX) {
	  // Falls back to cur_fg (the region's own dark foreground) when
	  // column_selected, same reasoning as velocity/delay's own cur_fg
	  // fallback below - command_column_color is tuned for contrast
	  // against the normal dark row background, not the bright
	  // effective-region highlight. Either way, tintForPlayhead() layers
	  // the playhead row's own translucent tint on top when not selected.
          cell_fg = command.isDefined() && !column_selected ? tintForPlayhead(dim_fixed_color(command.isValid() ? styles.command_column_color : styles.invalid_command_color)) : (cell_is_selected ? cur_fg : tintForPlayhead(fg));
          cell_bg = cell_is_selected ? cur_bg : tintForPlayhead(bg);
          // A command lights with a note or aftertouch on its row, at that one's velocity; a free one doesn't.
          float flash = 0.0f;
          if (command.isDefined() && !cell_is_selected) {
            int velocity = 0;
            for (auto & n : notes) {
              if (n.hasVelocityAndDelay() && !n.isOff()) velocity = std::max<int>(velocity, n.getVelocity());
            }
            if (velocity > 0) flash = noteFlashOf(track_id, 0) * StyleProvider::velocityFlash(velocity);
            cell_fg = StyleProvider::lit(cell_fg, flash);
          }
          setFgColor(cell_fg);
	  setBgColor(cell_bg);
	  auto s = to_string(command);
          putstr(display_row, current_pos, s);
          if (column_highlighted) {
	    setUnderline(true);
	    putstr(display_row, current_pos + new_cursor.subcol, s[static_cast<size_t>(new_cursor.subcol)]);
	    setUnderline(false);
	  }
	  current_pos += 4;
	} else if (column_type == ColumnType::LOCAL_FX) {
	  auto l = track_info.getNoteNumber(k);
	  auto note = l < static_cast<int>(notes.size()) ? notes[static_cast<size_t>(l)] : Note();
          string s(note.hasContent() ? note.getFx() : "...");
          // Unset characters show as a middle dot; s stays one byte per cell.
	  auto glyph = [](char c) { return c == Note::kFxEmpty ? string("\u00b7") : string(1, c); };
	  string shown;
	  for (char c : s) shown += glyph(c);
	  // Its own fixed hue, like the other data columns; the region's
	  // dark foreground inside the highlight.
	  cell_fg = column_selected ? cur_fg : tintForPlayhead(dim_fixed_color(styles.data_fx_color));
	  cell_bg = cell_is_selected ? cur_bg : tintForPlayhead(bg);
          float flash = 0.0f;
          if (!note.hasFx()) cell_fg = cell_fg.blend(0.5f, cell_bg);
          else if (!cell_is_selected)
            flash = noteFlashOf(track_id, note.getDelay()) * StyleProvider::velocityFlash(note.isOff() ? 0 : note.getVelocity());
          cell_fg = StyleProvider::lit(cell_fg, flash);
          setFgColor(cell_fg);
	  setBgColor(cell_bg);
          putstr(display_row, current_pos, shown);
          if (column_highlighted) {
	    setUnderline(true);
	    putstr(display_row, current_pos + new_cursor.subcol, glyph(s[static_cast<size_t>(new_cursor.subcol)]));
	    setUnderline(false);
	  }
	  current_pos += 3;
	} else if (column_type == ColumnType::NOTE) {
	  auto l = track_info.getNoteNumber(k);
	  auto note = l < static_cast<int>(notes.size()) ? notes[static_cast<size_t>(l)] : Note();
	  auto tuning = track ? song.getTuningForTrack(*track) : song.getTuning();

	  cell_fg = cell_is_selected ? cur_fg : tintForPlayhead(fg);
	  cell_bg = cell_is_selected ? cur_bg : tintForPlayhead(bg);
	  if (!note.isDefined()) cell_fg = cell_fg.blend(0.5f, cell_bg);
          // A note that has just started is lit past white.
          float note_flash = !cell_is_selected && note.isDefined() ? noteFlashOf(track_id, note.getDelay()) * StyleProvider::velocityFlash(note.isOff() ? 0 : note.getVelocity()) : 0.0f;
          cell_fg = StyleProvider::lit(cell_fg, note_flash);
          setFgColor(cell_fg);
	  setBgColor(cell_bg);
	  auto s = note.toString(tuning);
	  while (s.size() < 3) s += ' ';
	  // The comma arrows (alone or in a sharp or flat) in their own hues; the
	  // region's foreground inside the highlight, like velocity and delay.
	  auto comma_hue = [&](std::string_view glyph) { return commaHue(glyph, styles); };
	  int x = current_pos;
	  for (size_t at = 0; at < s.size();) {
	    size_t n = 1;
	    while (at + n < s.size() && (static_cast<unsigned char>(s[at + n]) & 0xC0) == 0x80) n++;
	    auto piece = s.substr(at, n);
	    if (auto hue = comma_hue(piece); hue && !cell_is_selected) {
	      Color c = tintForPlayhead(dim_fixed_color(*hue));
	      if (!note.isDefined()) c = c.blend(0.5f, cell_bg);
              setFgColor(StyleProvider::lit(c, note_flash));
            } else {
	      setFgColor(cell_fg);
	    }
            putstr(display_row, x, piece);
            x += Utf8::displayWidth(piece);
	    at += n;
	  }
	  current_pos += 3;
	} else if (column_type == ColumnType::VELOCITY || column_type == ColumnType::DELAY) {
	  auto l = track_info.getNoteNumber(k);
	  auto note = l < static_cast<int>(notes.size()) ? notes[static_cast<size_t>(l)] : Note();
	  string s;
	  auto own_address = source_->trackAddress(track_id, address);
	  if (pending_.valid && pending_.track_id == track_id && pending_.note_column == l && pending_.type == column_type &&
	      source_->trackAddress(track_id, pending_.at) == own_address) {
            s = fmt::format("{:02x}", pending_.value);
          } else if (note.hasVelocityAndDelay()) {
            // An OFF shows its release velocity here, like a note-on its own.
            s = fmt::format("{:02x}", column_type == ColumnType::VELOCITY ? note.getVelocity() : note.getDelay());
          } else {
            s = "--";
          }

          // The bright velocity/delay colors are tuned for contrast against the
	  // normal dark row background; inside the (bright) effective-region
	  // highlight they'd be nearly unreadable, so use the region's own
	  // (dark) foreground there instead - same idea as the note column.
	  // tintForPlayhead() layers the playhead row's own translucent tint
	  // on top of the bright color when not selected, same as every other
	  // column type.
	  cell_fg = column_selected ? cur_fg : tintForPlayhead(dim_fixed_color(column_type == ColumnType::VELOCITY ? styles.data_velocity_color : styles.data_delay_color));
	  cell_bg = cell_is_selected ? cur_bg : tintForPlayhead(bg);
          if (!note.hasVelocityAndDelay()) cell_fg = cell_fg.blend(0.5f, cell_bg);
          // Lit with its note, when it has a value to show.
          float flash = 0.0f;
          if (!cell_is_selected && note.hasVelocityAndDelay()) flash = noteFlashOf(track_id, note.getDelay()) * StyleProvider::velocityFlash(note.isOff() ? 0 : note.getVelocity());
          cell_fg = StyleProvider::lit(cell_fg, flash);
          setFgColor(cell_fg);
	  setBgColor(cell_bg);

          putstr(display_row, current_pos, s);
          if (column_highlighted) {
	    setUnderline(true);
	    putstr(display_row, current_pos + new_cursor.subcol, s[static_cast<size_t>(new_cursor.subcol)]);
	    setUnderline(false);
	  }
	  current_pos += 2;
	}
        // The cursor's note, with its velocity and delay (or its effect command).
        bool under_cursor = false;
        if (cursor_stack) {
          // On a group the cursor covers the stack's columns in each of its tracks.
          under_cursor = !track_info.isTrackFxColumn(k) && track_info.getNoteNumber(k) < cursor_stack->columnsOf(track_id);
        } else if (i == current_cursor.track && !onMaster() && current_cursor.col < track_info.getColumnCount()) {
          if (k == current_cursor.col) {
            cursor_sub_x0_ = cell_x0;
            cursor_sub_x1_ = current_pos;
          }
          bool cursor_fx = track_info.isTrackFxColumn(current_cursor.col);
          int cursor_note = anchorNote(track_info, current_cursor.col);
          under_cursor = track_info.isTrackFxColumn(k) == cursor_fx &&
                         (cursor_fx || (track_info.getNoteNumber(k) >= cursor_note && track_info.getNoteNumber(k) < cursor_note + cursor_width));
        }
        if (under_cursor) {
          cursor_x0_ = cursor_x0_ < 0 ? cell_x0 : std::min(cursor_x0_, cell_x0);
          cursor_x1_ = std::max(cursor_x1_, current_pos);
        }
      }

      // The track's own trailing identifier cell (VisibleTrackInfo::
      // getColumnWidth()'s own +1 budgets exactly this, for a color-
      // eligible, uncollapsed leaf track - see its own comment; a
      // collapsed track shows its own digit in its one existing
      // placeholder cell instead, no extra width - see the collapsed
      // branch above) - the same single hex digit ArrangementGrid's own
      // capsule shows, a solid full-strength cell only on the instance's
      // own leading row (unwrapped_row == 0 - the exact row it starts at,
      // not merely somewhere within its own reach), bright text on the
      // clip's own already-tinted `bg` (the same background every other
      // cell of this clip already uses, not a separately brightened
      // one). That solid cell is deliberately the "ear" sticking up off
      // an otherwise plain column - every row below it, still within the
      // same instance's own reach, fades to a half-block instead (clip
      // color on the left, plain row background on the right), so the
      // ear itself reads as a real protrusion, not indistinguishable
      // from a solid block running the instance's own whole length. The
      // clip color shows exactly once there - the ordinary divider right
      // after it (below) also drops to plain row background on its own
      // left half on one of these rows, rather than letting the clip
      // color bleed a second time into what's otherwise just the
      // boundary to whatever comes next. Any row with no instance at all
      // stays fully blank, still occupying this same reserved cell so
      // every row of this track lines up identically.
      bool is_continuation_row = drawn_as_instance && read_target.unwrapped_row != 0;
      if (!track_info.collapsed_ && track_info.color_ordinal_ >= 0) {
	if (is_continuation_row) {
	  setFgColor(in_selection ? bg : tintForPlayhead(bg));
	  setBgColor(in_selection ? bg : tintForPlayhead(track_base_bg));
	  putstr(display_row, current_pos, glyph::kLeftHalfBlock);
	} else {
	  Color id_fg = in_selection ? fg : tintForPlayhead(fg);
	  string id_glyph = " ";
	  if (drawn_as_instance) {
	    id_fg = styles.clip_text_color;
	    id_glyph = clip_digit(read_target.clip_index);
	  }
	  setFgColor(id_fg);
	  setBgColor(in_selection ? bg : tintForPlayhead(bg));
	  putstr(display_row, current_pos, id_glyph);
	}
	current_pos++;
      }

      // Whether the *next* track (this divider's own right half) is an
      // instance too - a cheap resolveInstanceAt() lookahead, not a full
      // resolveReadTarget() (this only needs the yes/no, never reads or
      // writes anything there). Starts from row_base_bg, not a flat
      // window_bg_color, so a bar/beat-accented row tints this the same
      // as every other cell in it, not a hardcoded plain background - or
      // this track's own bg when the *whole row* is selected
      // (in_selection), so a row-wide selection reaches all the way
      // across every divider in it (a column-scoped selection never
      // extends this far - only a genuine whole-track/EVERYTHING mark
      // does). The instance tint below is skipped when in_selection - a
      // real selection wins outright, same as every other cell.
      // The last track's trailing border is the widget's edge, not a divider
      // between selected cells, so a selection never reaches it.
      bool divider_selected = in_selection && i + 1 < static_cast<int>(track_ids.size());
      bool right_is_instance = false;
      Color right_bg = divider_selected ? bg : divider_base_bg;
      if (i + 1 < static_cast<int>(track_ids.size())) {
	auto next_track_id = track_ids[static_cast<size_t>(i + 1)];
	right_is_instance = source_->hasInstance(next_track_id, address);
	if (right_is_instance && !divider_selected) {
	  auto next_it = all_track_info.find(next_track_id);
	  if (next_it != all_track_info.end()) right_bg = right_bg.blend(0.2f, next_it->second.getColor(styles.tracks));
	}
      }
      if (!divider_selected) right_bg = tintForRow(right_bg); // over the instance's colour, as in the cells beside it

      // A collapsed track has no identifier cell/ear of its own (see
      // above) - its trailing divider stays the plain "│" always, the
      // same border every other row of it already shows, rather than
      // also switching to a half-block whenever either side happens to
      // be an instance. On a continuation row, `read_target.is_instance`
      // is true by definition (that's what makes it a continuation row),
      // so it alone is never reason enough for a half-block here - the
      // identifier cell just before this one already showed the clip's
      // own color once (its own fade-to-grey half); only a real reason
      // on the *right* (right_is_instance) still earns one, same as
      // that would on the divider after a track with no instance at
      // all.
      bool show_halfblock = !track_info.collapsed_ &&
	(is_continuation_row ? right_is_instance : (drawn_as_instance || right_is_instance));
      if (show_halfblock) {
	// Half-filled ("▌", U+258C - the same half-block ArrangementGrid's
	// own capsule padding uses) - this track's own tinted bg on the
	// left, the next track's own (right_bg above) on the right, so a
	// tinted span reads as one continuous block right up to wherever
	// an instance actually starts/ends instead of the divider always
	// breaking it one character early.
	setFgColor(divider_selected ? bg : tintForRow(is_continuation_row ? divider_base_bg : bg));
	setBgColor(right_bg);
	putstr(display_row, current_pos, glyph::kLeftHalfBlock);
      } else {
	// row_base_bg, not the plain flat window_bg_color - a "│" still
	// shows the row's own bar/beat-accent highlight (same as every
	// other cell in it), just never the instance-tint "▌" above uses -
	// a "│" means "no instance boundary worth showing here." Still
	// reaches the selection highlight too, same reasoning as right_bg
	// above.
	setFgColor(styles.window_border_color);
	setBgColor(divider_selected ? bg : tintForRow(divider_base_bg));
	putstr(display_row, current_pos, glyph::kVerticalLine);
      }
      current_pos++;
    }
  }

  track_marked.reset();
  column_end_ = current_pos;
  if (row_shifted) {
    address = base_address;
    pattern_idx = address.block, pattern_row = address.row;
    highlight = base_highlight;
  }

  // Cache this row's locator on-screen position whenever it's the
  // cursor/playhead's own row - highlight is true exactly then, in every
  // call site (see render()) - so startLocatorEdit() can read it
  // instead of re-deriving the same current_pos accumulation above
  // independently, which could drift out of sync with what's actually
  // drawn here.
  if (highlight) {
    locator_screen_row_ = display_row;
    locator_screen_col_ = current_pos + 2;
  }

  if (current_pos < cols && source_->hasLocators()) {
    spans.locator_x = current_pos;
    static const std::string no_locator;
    auto locator_row = source_->locatorRow({ pattern_idx, pattern_row });
    auto & locator = locator_row ? getController().getSong().getLocator(*locator_row) : no_locator;
    // Cursor parked on this row's locator slot (see GridPosition::
    // scope's own comment), or this row falls inside an EVERYTHING-scoped
    // selection (getEffectiveSelectionBounds() - one end on the
    // locator, the other on a real track, escalated to cover the
    // whole row) - either way the locator area itself needs to read as
    // selected too, not just the tracks.
    // All three ANDed with `focused` (not just `highlight`, which is the
    // playhead-row flag, untouched by focus - see this method's own new
    // `focused` parameter): these three feed row_selected/row_fully_filled
    // just below, the locator area's own share of the cursor/selection
    // highlight the per-column loop above already gates the same way.
    bool row_on_locator_cursor = focused && show_cursor && !playing_now && highlight && current_cursor.isOnLocator();
    bool row_in_everything_selection = focused && show_cursor && sel_bounds.scope == SelectionScope::EVERYTHING &&
                                       pattern_idx == point.block && pattern_row >= sel_bounds.row_lo && pattern_row <= sel_bounds.row_hi;
    // A genuine multi-row LOCATOR-scoped selection (mark and point both
    // on the locator, on different rows - see kill-region/kill-ring-
    // save/yank's own LOCATOR handling). Guarded on row_lo != row_hi so
    // the everyday degenerate case (no mark, or mark and point on the same
    // row's locator) keeps its existing single-row look below rather
    // than picking up the full-width selected fill meant for an actual
    // range.
    bool row_in_locator_selection = focused && show_cursor && sel_bounds.scope == SelectionScope::LOCATOR &&
                                    sel_bounds.row_lo != sel_bounds.row_hi &&
                                    pattern_idx == point.block && pattern_row >= sel_bounds.row_lo && pattern_row <= sel_bounds.row_hi;
    bool row_selected = row_on_locator_cursor || row_in_everything_selection || row_in_locator_selection;
    bool row_fully_filled = row_in_everything_selection || row_in_locator_selection;

    // Background for the gap after the last track. EVERYTHING means the
    // *whole row* is selected (getEffectiveSelectionBounds()'s own
    // comment), so it fills the full remaining width, same as a selected
    // track column always colors its full width regardless of content;
    // a multi-row LOCATOR selection gets the same full-width fill,
    // scoped to just the locator area since nothing on the grid is
    // selected in that scope (see getEffectiveSelectionBounds()). A lone
    // parked cursor with no wider selection only highlights the
    // text/placeholder itself plus one character of margin either side
    // (further down, once its width is known), not the whole row - that
    // full-row treatment is what row_fully_filled is for. Either way this
    // is the *same* highlight every other selected cell already uses,
    // not a separate color, so it doesn't read as some other kind of
    // state. Falls back to the playhead's own translucent tint
    // (tintForPlayhead(), same as every other column type) when this is
    // just the currently-playing/edit-cursor row and nothing here is
    // actually selected, or plain window_bg_color (already painted by
    // the leading padding fill above) otherwise - the red identity only
    // belongs on the text/placeholder span itself (plus its margin),
    // further down.
    if (row_fully_filled) {
      setFgColor(styles.highlight_fg_color);
      setBgColor(cursorColor(styles));
      putstr(display_row, current_pos, string(static_cast<size_t>(cols - current_pos), ' '));
    } else if (highlight) {
      setFgColor(tintForPlayhead(styles.window_fg_color));
      setBgColor(tintForPlayhead(styles.window_bg_color));
      putstr(display_row, current_pos, string(static_cast<size_t>(cols - current_pos), ' '));
    }

    if (current_pos + 2 < cols) {
      bool has_text = !locator.empty();
      // Only the cursor's own row gets the "type here" invite when
      // there's nothing written yet - a multi-row EVERYTHING or
      // LOCATOR selection shouldn't make every other selected row
      // look like it's individually about to be edited too, just selected.
      if (has_text || row_on_locator_cursor) {
	string text = has_text ? locator : string("(add locator)");

	// Whether to extend this span's own background one character
	// either side of the text, rather than coloring just the text
	// itself: everywhere except a fully-filled row (EVERYTHING, or a
	// genuine multi-row LOCATOR selection), which already filled
	// across the whole remaining width above - the playhead-only case
	// still sits inside that same whole-row fill too, but its own span
	// (a slightly darker shade, so it reads as a distinct thing within
	// the row) gets the same one-character margin as every other case.
	bool want_margin = !row_fully_filled;
	const Color & locator_ink = styles.locator_color;

	if (row_selected) {
	  // The same reversed (dark-on-bright) highlight every other
	  // selected cell uses - see the per-column loop above's own
	  // column_selected handling - a selected cell still reads as
	  // "selected" first, not the locator colour - but nudged a little
	  // toward this span's own colour (both fg and bg), same as
	  // the playhead-only case below, so the locator's own span
	  // still reads as its own span while selected/reversed.
	  setFgColor(styles.highlight_fg_color.blend(0.2f, locator_ink));
	  setBgColor(styles.highlight_bg_color.blend(0.2f, locator_ink));
	} else if (highlight) {
	  // Playhead row, nothing selected here specifically - the same
	  // translucent tint the rest of the row uses (not red - the
	  // playhead highlights the *whole* row, locator included), but
	  // nudged a little further toward this span's own red identity, as
	  // if a translucent red wash sat over the gap's own already-tinted
	  // fill - so the locator's own span still reads as red content,
	  // not just a darker patch of the same row tint.
	  setFgColor(tintForPlayhead(styles.window_fg_color).blend(0.2f, locator_ink));
	  setBgColor(tintForPlayhead(styles.window_bg_color).blend(0.2f, locator_ink));
	} else {
	  setFgColor(locator_ink);
	  setBgColor(styles.locator_bg_color);
	}

	if (want_margin) {
	  // Just the text plus one character of margin on each side, not
	  // the whole remaining row (that's what EVERYTHING is for) -
	  // without this, the text would otherwise sit directly against
	  // the plain, untinted background on either side.
	  auto margin_lo = current_pos + 1;
	  auto margin_hi = min(cols, current_pos + 2 + static_cast<int>(text.size()) + 1);
	  if (margin_hi > margin_lo) {
	    putstr(display_row, margin_lo, string(static_cast<size_t>(margin_hi - margin_lo), ' '));
	  }
	}
	putstr(display_row, current_pos + 2, text);
      }
    }
  }
}

// A wide cursor belongs to the track's chord registers, not to an
// arbitrary note column. Keep the corresponding field of note zero.
// The cursor's chords start at note column 0, but its sub-cursor may be on any field of the columns it spans.
void PatternEditor::anchorWideCursor(const VisibleTrackInfo & info) {
  if (!info.has_note_column_ || info.collapsed_ || info.getColumnCount() <= 0 ||
      new_cursor.col >= info.getColumnCount() || info.isTrackFxColumn(new_cursor.col)) return;
  if (info.getNoteNumber(new_cursor.col) >= cursorWidth()) new_cursor.col -= info.getNoteColumnRange(new_cursor.col).first;
}

int PatternEditor::anchorNote(const VisibleTrackInfo & info, int column) const {
  if (cursorWidth() > 1 && info.has_note_column_ && !info.isTrackFxColumn(column)) return 0;
  return info.getNoteNumber(column);
}

// The last column of the note columns a wide cursor spans.
int PatternEditor::wideCursorEnd(const VisibleTrackInfo & info) const {
  const int voices = std::clamp(cursorWidth(), 1, std::max(info.num_subtracks_, 1));
  return info.getNoteColumnRange((voices - 1) * (info.getNoteColumnRange(0).second + 1)).second;
}

void PatternEditor::clearAtCursor(bool whole, bool backward) {
  if (refusedOnMaster()) return;
  auto & controller = getController();
  auto & song = controller.getSong();
  const auto point = source_->cursor();
  auto tracks = trackIds(song);
  if (whole_song_ || tracks.empty()) return;
  if (current_cursor.track < 0 || current_cursor.track >= static_cast<int>(tracks.size())) return;
  Song::Edit edit(song, whole ? "clear cursor" : "clear cell");
  const auto track_id = tracks[static_cast<size_t>(current_cursor.track)];
  if (selection_active_) {
    const auto b = getEffectiveSelectionBounds(song, tracks);
    auto grid = source_->editGrid(selectionAnchor(), false);
    if (b.scope == SelectionScope::STACK) {
      if (auto stack = ChordStack::of(song, group_id_)) clearStackBlock(*grid, *stack, b.row_lo, b.row_hi);
    } else if (b.scope == SelectionScope::NOTE_COLUMN)
      clearPatternBlockNotes(*grid, b.row_lo, b.row_hi, tracks[static_cast<size_t>(b.track_lo)], b.note_lo, b.note_hi);
    else if (b.scope == SelectionScope::COMMAND)
      clearPatternBlockCommand(*grid, b.row_lo, b.row_hi, tracks[static_cast<size_t>(b.track_lo)]);
    else {
      if (b.scope == SelectionScope::TRACK || b.scope == SelectionScope::EVERYTHING)
        clearPatternBlock(*grid, b.row_lo, b.row_hi, tracks, b.track_lo, b.track_hi);
      if (b.scope == SelectionScope::LOCATOR || b.scope == SelectionScope::EVERYTHING)
        if (auto base = source_->locatorRow({point.block, 0}))
          clearPatternBlockLocators(song, *base, b.row_lo, b.row_hi);
    }
    setSelectionActive(false);
  } else if (current_cursor.isOnLocator()) {
    if (auto row = source_->locatorRow(point)) clearPatternBlockLocators(song, *row, 0, 0);
  } else {
    auto info = getTrackInfoFor(song, track_id);
    if (info.getColumnCount() <= 0 || info.collapsed_) return;
    auto type = info.getColumnType(current_cursor.col);
    auto grid = source_->editGrid(point, false);
    const int height = whole ? cursorRows(point) : 1;
    if (group_id_ >= 0) {
      // Every column of the stack, on the cursor's row (its rows, for a whole-cursor clear).
      auto stack = ChordStack::of(song, group_id_);
      if (!stack) return;
      for (auto child : stack->children()) {
        const auto last = source_->sourceRows(child, point).second;
        for (int d = 0; d < height && point.row + d <= last; d++) {
          int row;
          auto pattern = grid->find(child, point.row + d, row);
          if (!pattern) continue;
          for (int c = 0; c < stack->columnsOf(child); c++) pattern->deleteNote(row, c);
        }
      }
      for (int c = 0; c < stack->columns(); c++) controller.chordPlayer().stopNote(group_id_, c);
    } else if (type == ColumnType::TRACK_FX) {
      clearPatternBlockCommand(*grid, point.row, point.row + height - 1, track_id);
    } else if (info.has_note_column_) {
      const auto last = source_->sourceRows(track_id, point).second;
      int column = whole ? anchorNote(info, current_cursor.col) : info.getNoteNumber(current_cursor.col);
      int width = whole ? cursorWidth() : 1;
      for (int d = 0; d < height && point.row + d <= last; d++) {
        int row;
        auto pattern = grid->find(track_id, point.row + d, row);
        if (!pattern) continue;
        for (int c = column; c < column + width; c++) {
          if (type == ColumnType::NOTE) {
            pattern->deleteNote(row, c);
          } else {
            auto note = pattern->getNote(row, c);
            if (!note.hasContent()) continue;
            if (type == ColumnType::LOCAL_FX) note.clearFx();
            else if (type == ColumnType::VELOCITY) note.setVelocity(constants::NEUTRAL_VELOCITY);
            else if (type == ColumnType::DELAY) note.setDelay(0);
            else continue;
            pattern->setNote(row, c, note);
          }
        }
      }
      if (type == ColumnType::NOTE) {
        for (int c = column; c < column + width; c++) controller.chordPlayer().stopNote(track_id, c);
      }
    }
  }
  row_edited = true;
  new_cursor.subcol = 0;
  if (backward && !source_->cursorLocked() &&
      !(controller.getPlaybackInfo().isPlaying() && source_->cursorFollowsTransport()))
    source_->moveCursor(limitToSelectionPattern(-edit_step_size));
}

void PatternEditor::shiftAtCursor(bool insert, bool column) {
  if (refusedOnMaster()) return;
  auto & song = getController().getSong();
  auto tracks = trackIds(song);
  if (current_cursor.isOnLocator() || current_cursor.track < 0 ||
      current_cursor.track >= static_cast<int>(tracks.size())) return;
  if (column && refusedOnGroup("A group has no column of its own")) return;
  int track_id = tracks[static_cast<size_t>(current_cursor.track)];
  if (auto stack = column ? std::nullopt : ChordStack::of(song, group_id_)) {
    // A stack's rows move together or not at all.
    const auto point = source_->cursor();
    const auto rows = source_->sourceRows(stack->children().front(), point);
    for (auto child : stack->children()) {
      if (source_->sourceRows(child, point) != rows || source_->trackAddress(child, point).row != source_->trackAddress(stack->children().front(), point).row) {
        getController().log("The group's tracks have different clips here: move rows in each track");
        return;
      }
    }
    Song::Edit edit(song, insert ? "insert row" : "remove row");
    for (auto child : stack->children()) source_->shiftRows(child, point, insert, std::nullopt);
    row_edited = true;
    return;
  }
  std::optional<int> note_column;
  if (column) {
    auto info = getTrackInfoFor(song, track_id);
    if (!info.has_note_column_ || info.collapsed_ || info.isTrackFxColumn(current_cursor.col)) return;
    note_column = info.getNoteNumber(current_cursor.col);
  }
  Song::Edit edit(song, insert ? (column ? "insert column cell" : "insert row") :
                               (column ? "remove column cell" : "remove row"));
  source_->shiftRows(track_id, source_->cursor(), insert, note_column);
  row_edited = true;
}

void PatternEditor::syncNoteColumns(const Song & song) {
  auto track_ids = trackIds(song);
  int track_id = cursorTrackId(track_ids, new_cursor.track);
  if (track_id == columns_track_id_) return;
  if (auto stack = ChordStack::of(song, columns_track_id_)) {
    for (auto child : stack->children()) getController().trimNoteColumns(child);
  } else if (columns_track_id_ >= 0) {
    getController().trimNoteColumns(columns_track_id_);
  }
  columns_track_id_ = track_id;
}

Note PatternEditor::chordNote(const Song & song, int value) const {
  Note note(value, constants::DEFAULT_NOTE_ON_VELOCITY, chord_entry_.delay);
  // A note whose ratio is known is written with that ratio's correction.
  if (auto it = chord_entry_.ratios.find(value); it != chord_entry_.ratios.end() && chords::hasChords(song.getScale()) && edoStepsFor(song.getTuning()) > 0) {
    note.setTuningCorrection(ratioCorrectionCents(song.getTuning(), song.getScale(), it->second));
  } else {
    tuneNewNote(song, chord_entry_.track_id, note);
  }
  return note;
}

Note PatternEditor::levelNote(const Song & song, int track_id, const chords::Placed & placed, int delay) const {
  Note note(placed.value, constants::DEFAULT_NOTE_ON_VELOCITY, delay);
  if (chords::hasChords(song.getScale()) && edoStepsFor(song.getTuning()) > 0) {
    note.setTuningCorrection(ratioCorrectionCents(song.getTuning(), song.getScale(), placed.ratio));
  } else {
    tuneNewNote(song, track_id, note);
  }
  return note;
}

PatternEditor::ActiveKeyboardNote * PatternEditor::lowestBass(int track_id) {
  ActiveKeyboardNote * bass = nullptr;
  for (auto & [key, note] : active_keyboard_notes_) {
    // A Bass before the anchor of a bass key's Tenor.
    if (note.root && note.track_id == track_id && (!bass || std::make_pair(note.shifted, note.value) < std::make_pair(bass->shifted, bass->value))) bass = &note;
  }
  return bass;
}

// The ticks of a delay column that are `seconds` at the song's tempo, the nearest value.
static int delayTicks(const Song & song, double seconds) {
  const double row_seconds = 15.0 / std::max<int>(song.getTempo(), 1);
  return static_cast<int>(std::lround(255.0 * seconds / row_seconds));
}

// A bass key written with no Tenor says its note.
void PatternEditor::logBassName(int track_id, int bass_value, std::optional<std::size_t> ratio) {
  auto & song = getController().getSong();
  auto track = song.getMasterTrack().getChildByInternalId(track_id);
  if (!track || !chords::hasChords(song.getScale())) return;
  chords::ScaleChords scale(song.getScale(), song.getTuningForTrack(*track), song.getKey());
  if (!scale.hasChords()) return;
  auto note = ratio ? ratio : scale.noteAt(bass_value);
  if (note) getController().chordPlayer().sayBass(scale.noteName(*note));
}

chords::Levels PatternEditor::bassTenorLevels(int track_id, int bass_value, std::optional<std::size_t> ratio) {
  auto & song = getController().getSong();
  auto track = song.getMasterTrack().getChildByInternalId(track_id);
  if (!track) return {};
  std::map<int, std::size_t> known;
  if (ratio) known[bass_value] = *ratio;
  return chords::shiftedBassLevels(chords::ScaleChords(song.getScale(), song.getTuningForTrack(*track), song.getKey()), bass_value, widthOn(track_id), known);
}

// What a bass key with Shift writes: its Tenor and, unless an Alto held with it has it, the closing note. The Bass is another's.
void PatternEditor::writeBassMid(ActiveKeyboardNote * held, int track_id, RowAddress row, int bass_column, const chords::Levels & levels, bool closing, int delay, int velocity) {
  getController().chordPlayer().sayBass(levels.chord.name);
  std::vector<chords::Column> columns(levels.upper.begin() + 1, levels.upper.end());
  std::vector<chords::Spread> spreads(levels.spread.size() > 1 ? levels.spread.begin() + 1 : levels.spread.end(), levels.spread.end());
  if (!closing) columns.pop_back();
  writeStack(track_id, row, bass_column + chords::kBassColumns, columns, spreads, delay, velocity, held);
  const chords::Column anchor = columns.empty() ? std::nullopt : columns.front();
  if (anchor) chordEntered(track_id, anchor->value, anchor->ratio);
}

bool PatternEditor::altoSupplies(int track_id, const chords::Column & closing) const {
  const auto & s = chord_entry_;
  if (!closing || !s.open || !s.shifted || s.track_id != track_id) return false;
  if (hammer_chord_.active() && hammer_chord_.track_id == track_id) {
    return !hammer_chord_.slots.empty() && hammer_chord_.slots[0].value == std::optional<int>(closing->value) && hammer_chord_.slots[0].ratio == std::optional<std::size_t>(closing->ratio);
  }
  if (s.slot_values.empty() || s.slot_values[0] != std::optional<int>(closing->value)) return false;
  const auto ratio = s.ratios.find(closing->value);
  return ratio != s.ratios.end() && ratio->second == closing->ratio;
}

std::vector<PatternEditor::Ended> PatternEditor::endBassTenors(int track_id) {
  auto & player = getController().chordPlayer();
  const bool monitoring = getController().isMonitoring(track_id);
  std::vector<Ended> ended;
  auto silence = [&](int column) {
    if (monitoring) player.stopNote(track_id, column);
  };
  HammerLine line;
  if (hammer_bass_.active() && hammer_bass_.shifted && hammer_bass_.track_id == track_id) std::swap(line, hammer_bass_);
  for (auto & slot : line.slots) {
    if (slot.live >= 0) silence(slot.live);
    if (slot.value && slot.written >= 0) ended.push_back({slot.written, line.first_row.row, line.owner});
  }
  for (auto & [key, held] : active_keyboard_notes_) {
    if (!held.root && !held.hammer && !held.silent_bass) continue;
    if (held.track_id != track_id || !held.shifted || held.chord || held.body_key) continue;
    const bool in_line = std::any_of(line.keys.begin(), line.keys.end(), [k = key](const HammerKey & l) { return l.key == k; });
    for (size_t i = 0; i < held.mid_columns.size() && !in_line; i++) {
      if (held.mid_values[i] < 0) continue;
      silence(held.mid_columns[i]);
      ended.push_back({held.mid_columns[i], held.row, held.owner});
    }
    held.mid_columns.clear();
    held.mid_values.clear();
    held.mid_ratios.clear();
    held.root = false;
    held.owner = 0;
  }
  return ended;
}

std::vector<PatternEditor::Ended> PatternEditor::endRaisedTenor() {
  std::vector<Ended> ended;
  if (raised_.key < 0) return ended;
  const auto & note = raised_.note;
  for (size_t i = 0; i < note.mid_columns.size(); i++) {
    if (note.mid_values[i] < 0) continue;
    if (getController().isMonitoring(note.track_id)) getController().chordPlayer().stopNote(note.track_id, note.mid_columns[i]);
    ended.push_back({note.mid_columns[i], note.row, note.owner});
  }
  raised_ = RaisedTenor();
  return ended;
}

bool PatternEditor::moveHeldChord(const cellui::KeyDown & e, bool shifted) {
  auto & controller = getController();
  auto & info = controller.getPlaybackInfo();
  const bool transport_owns_row = info.isPlaying() && source_->cursorFollowsTransport();
  const int delay = source_->cursorFollowsTransport() || source_->cursorLocked() ? info.getCurrentDelay() : 0;
  auto point = source_->cursor();
  auto & s = chord_entry_;
  if (!s.open || s.shifted == shifted || s.given.empty()) return false;
  HammerKey key{-1, s.given[0], std::nullopt};
  if (auto ratio = s.ratios.find(s.given[0]); ratio != s.ratios.end()) key.ratio = ratio->second;
  for (auto & [id, held] : active_keyboard_notes_) {
    if (held.body_key && held.chord && !held.pad) key.key = id;
  }
  if (hammer_chord_.active()) key = hammer_chord_.keys.back();
  if (key.key < 0 || (!shifted && key.key != raised_chord_)) return false;
  const ChordPlayer::Together together(controller.chordPlayer());
  const int track_id = s.track_id, bass_column = s.bass_column;
  std::vector<Ended> ended;
  Song::Edit edit(controller.getSong(), "enter chord", Song::Edit::Kind::CONTENT);
  if (!transport_owns_row) {
    // What is there stays, and the chord goes on the next row; hammering has moved the cursor on already.
    const bool on_row = !hammer_chord_.active() && s.row == point;
    endHeldChord(track_id);
    if (on_row) {
      stepFromEntry(std::max({1, edit_step_size, cursorRows(point)}));
      pending_step_ = 0;
      point = source_->cursor();
    }
  } else if (hammer_chord_.active()) {
    ended = endHeldChord(track_id);
  } else if (s.row == point) {
    // On one row of the transport's the one register takes the other's place.
    for (int column = s.first_abs; column < s.first_abs + s.written; column++) {
      if (ownsColumn(track_id, column, s.owner)) clearColumn(track_id, point, cursorRows(point), column);
    }
  }
  enterChordKey(e, key.key, shifted, track_id, key.note, key.ratio, bass_column, point, delay, transport_owns_row);
  if (transport_owns_row) writeEnds(track_id, point.row, delay, ended);
  if (shifted) raised_chord_ = key.key;
  return true;
}

bool PatternEditor::lowerHeldKeys() {
  auto & controller = getController();
  if (controller.chordPlayer().lower()) return true;
  if (raised_.key >= 0) {
    auto & info = controller.getPlaybackInfo();
    const bool transport_owns_row = info.isPlaying() && source_->cursorFollowsTransport();
    const int track_id = raised_.note.track_id;
    const ChordPlayer::Together together(controller.chordPlayer());
    for (auto & end : endRaisedTenor()) {
      if (transport_owns_row && info.getAbsolutePosition() != end.row) writeReleaseOff(info.getAbsolutePosition(), track_id, end.column, info.getCurrentDelay(), end.owner);
    }
    return true;
  }
  if (raised_chord_ < 0) return false;
  // Shift let go together with the key writes nothing more.
  if (!lower_due_) lower_due_ = controller.now() + hammer::kReleaseTogether;
  return true;
}

void PatternEditor::lowerChordDue(bool force) {
  if (!lower_due_ || (!force && getController().now() < *lower_due_)) return;
  lower_due_.reset();
  hammerBackDue(getController().now(), true);
  cellui::KeyDown again;
  again.release_reported = true;
  again.timestamp = getController().now();
  moveHeldChord(again, false);
}

bool PatternEditor::raiseHeldKeys(const cellui::KeyDown & e) {
  auto & controller = getController();
  if (controller.chordPlayer().raise()) return true;
  if (lower_due_) {
    lower_due_.reset(); // still up
    return true;
  }
  if (!e.release_reported || !writesNotes()) return false;
  tickChordEntry();
  hammerBackDue(controller.now(), true);
  // A held chord key is the one that moves, and a pad has no Shift.
  if (chord_entry_.open) return moveHeldChord(e, true);

  auto & song = controller.getSong();
  auto & info = controller.getPlaybackInfo();
  const bool transport_owns_row = info.isPlaying() && source_->cursorFollowsTransport();
  const int delay = source_->cursorFollowsTransport() || source_->cursorLocked() ? info.getCurrentDelay() : 0;
  const auto point = source_->cursor();
  const ChordPlayer::Together together(controller.chordPlayer());
  const ActiveKeyboardNote * bass = nullptr;
  int bass_key = -1;
  for (auto & [id, held] : active_keyboard_notes_) {
    if (!held.root || held.shifted || held.pad || held.off_column == -2 || (bass && held.order < bass->order)) continue;
    bass = &held;
    bass_key = id;
  }
  if (!bass || bass_key == raised_.key || widthOn(bass->track_id) < chords::kTenorWidth) return false;
  const int track_id = bass->track_id;
  const auto levels = bassTenorLevels(track_id, bass->value, bass->ratio);
  if (levels.status != chords::Status::OK || levels.upper.empty()) return false;
  auto ended = endBassTenors(track_id);
  for (auto & end : endRaisedTenor()) ended.push_back(end);
  Song::Edit edit(song, "enter note", Song::Edit::Kind::CONTENT);
  clearForTenor(track_id, point, 1, 0);
  raised_.key = bass_key;
  raised_.note = ActiveKeyboardNote{-1, info.getAbsolutePosition(), track_id};
  raised_.note.silent_bass = true;
  raised_.note.owner = controller.newNoteOwner();
  writeBassMid(&raised_.note, track_id, point, 0, levels, true, delay, constants::DEFAULT_NOTE_ON_VELOCITY);
  if (transport_owns_row) writeEnds(track_id, point.row, delay, ended);
  row_edited = true;
  return true;
}

std::vector<PatternEditor::Ended> PatternEditor::endHeldChord(int track_id) {
  std::vector<Ended> ended;
  auto & s = chord_entry_;
  if (!s.open || s.track_id != track_id) return ended;
  for (int i = 0; i < s.written; i++) ended.push_back({s.first_abs + i, s.row.row, s.owner});
  if (hammer_chord_.active() && hammer_chord_.track_id == track_id) endChordHammer();
  supersedeChordKeys();
  finishChordEntry();
  return ended;
}

void PatternEditor::writeEnds(int track_id, int row, int delay, const std::vector<Ended> & ended) {
  for (auto & e : ended) {
    if (e.row != row) writeReleaseOff(row, track_id, e.column, delay, e.owner);
  }
}

std::vector<int> PatternEditor::heldAlto(int track_id, RowAddress row) const {
  std::vector<int> columns;
  const auto & s = chord_entry_;
  if (!s.open || !s.shifted || s.track_id != track_id || s.row != row) return columns;
  for (int i = 0; i < s.written; i++) columns.push_back(s.first_abs + i);
  return columns;
}

void PatternEditor::clearForAlto(int track_id, RowAddress row, int first_column, const std::vector<int> & own) {
  const bool whole = cursorRows(row) > 1;
  const auto stack = ChordStack::of(getController().getSong(), track_id);
  const int width = stack ? stack->columns() : whole ? widthOn(track_id)
                                                     : chords::kAltoWidth;
  for (int offset = whole ? 0 : chords::kBassColumns; offset < width; offset++) {
    const int column = first_column + offset;
    if (std::find(own.begin(), own.end(), column) != own.end()) continue;
    clearColumn(track_id, row, whole ? cursorRows(row) : 1, column);
  }
}

std::optional<int> PatternEditor::valueIn(int track_id, RowAddress row, int rows, int column) {
  for (int d = 0; d < rows; d++) {
    if (auto note = noteAt(track_id, RowAddress{row.block, row.row + d}, column); note.isNoteOn()) return note.getValue();
  }
  return std::nullopt;
}

std::vector<int> PatternEditor::altoUnderLoneNote(int track_id, RowAddress row, int rows, int first_column, const std::vector<int> & replaced) {
  std::vector<int> columns;
  std::vector<std::optional<int>> alto;
  for (int column = first_column + chords::kAltoFirst; column < first_column + chords::kSopranoFirst; column++) {
    alto.push_back(valueIn(track_id, row, rows, column));
    if (std::find(replaced.begin(), replaced.end(), column) == replaced.end()) columns.push_back(column);
  }
  if (chords::onlyClosesTenor(valueIn(track_id, row, rows, first_column + chords::kBassColumns), alto, edoStepsFor(getController().getSong().getTuning()))) return {};
  return columns;
}

void PatternEditor::clearForTenor(int track_id, RowAddress row, int rows, int first_column, const std::vector<int> & own) {
  // The Alto's closing note goes with it.
  std::vector<std::optional<int>> alto;
  for (int column = first_column + chords::kAltoFirst; column < first_column + chords::kSopranoFirst; column++) alto.push_back(valueIn(track_id, row, rows, column));
  const bool alto_goes = std::find(own.begin(), own.end(), first_column + chords::kAltoFirst) == own.end();
  const int after = first_column + chords::kSopranoFirst;
  const bool closed = alto_goes && chords::closesAlto(valueIn(track_id, row, rows, after), alto, edoStepsFor(getController().getSong().getTuning()));
  for (int column = first_column + chords::kBassColumns; column < after + (closed ? 1 : 0); column++) {
    if (std::find(own.begin(), own.end(), column) == own.end()) clearColumn(track_id, row, rows, column);
  }
}

void PatternEditor::clearColumn(int track_id, RowAddress row, int rows, int column) {
  auto grid = source_->editGrid(row, false);
  const auto cell = noteColumnOf(getController().getSong(), track_id, column);
  const auto last = source_->sourceRows(cell.first, row).second;
  for (int d = 0; d < rows && row.row + d <= last; d++) {
    int resolved;
    auto pattern = grid->find(cell.first, row.row + d, resolved);
    // A note-off ends the sound of an earlier note in its column: it stays.
    if (!pattern || pattern->getNote(resolved, cell.second).isOff()) continue;
    pattern->deleteNote(resolved, cell.second);
  }
}

// Notes written from a column on, each a little after the one before it and softer than the first; held, they sound with their key.
void PatternEditor::writeStack(int track_id, RowAddress row, int first_column, const std::vector<chords::Column> & columns, const std::vector<chords::Spread> & spreads, int delay, int velocity, ActiveKeyboardNote * held) {
  auto & controller = getController();
  auto & song = controller.getSong();
  std::vector<int> values, written;
  std::vector<chords::Spread> used;
  const auto owner = held ? held->owner : controller.newNoteOwner();
  for (size_t i = 0; i < columns.size(); i++) {
    // A column the spreads do not reach follows the last one by a step of the arpeggio.
    chords::Spread spread{0.0, 100};
    if (i < spreads.size()) {
      spread = spreads[i];
    } else if (!spreads.empty()) {
      spread = {spreads.back().seconds + std::chrono::duration<double>(kArpeggioStep).count() * static_cast<double>(i + 1 - spreads.size()), 100};
    }
    used.push_back(spread);
    Note note;
    int value = -1;
    if (const auto & placed = columns[i]) {
      note = levelNote(song, track_id, *placed, delay + delayTicks(song, spread.seconds));
      note.setVelocity(velocity * spread.percent / 100);
      value = placed->value;
    }
    setNoteAt(track_id, row, first_column + static_cast<int>(i), note);
    if (value >= 0) {
      claimColumn(track_id, first_column + static_cast<int>(i), owner);
      noteStruck(track_id, row, first_column + static_cast<int>(i));
      written.push_back(first_column + static_cast<int>(i));
    }
    values.push_back(value);
  }
  if (held || transportRuns()) dropStaleGlides(track_id, row, written);
  ensureColumns(track_id, first_column + static_cast<int>(columns.size()));
  if (!held) return;
  // The notes sound with their key: what changed is stopped and played again.
  const bool monitoring = controller.isMonitoring(track_id);
  const ChordPlayer::Together together(controller.chordPlayer());
  held->mid_columns.resize(values.size());
  held->mid_values.resize(values.size(), -1);
  held->mid_ratios.resize(values.size());
  for (size_t i = 0; i < values.size(); i++) {
    const int column = first_column + static_cast<int>(i);
    if (held->mid_values[i] == values[i] && held->mid_columns[i] == column) continue;
    if (monitoring && held->mid_values[i] >= 0) controller.chordPlayer().stopNote(track_id, held->mid_columns[i]);
    held->mid_columns[i] = column;
    held->mid_values[i] = values[i];
    held->mid_ratios[i] = columns[i] ? std::optional<std::size_t>(columns[i]->ratio) : std::nullopt;
    if (const auto & placed = columns[i]; placed && monitoring) controller.chordPlayer().sendNote(track_id, column, values[i], velocity * used[i].percent / 100, false, ratioCorrectionCents(song.getTuning(), song.getScale(), placed->ratio), used[i].seconds);
  }
}

int PatternEditor::freeVoiceColumn(int track_id, int from) const {
  auto taken = [&](int column) {
    for (auto & [key, note] : active_keyboard_notes_) {
      if (note.track_id == track_id && note.note_column == column && !note.silent_bass) return true;
      if (note.track_id == track_id && std::find(note.mid_columns.begin(), note.mid_columns.end(), column) != note.mid_columns.end()) return true;
    }
    auto & s = chord_entry_;
    if (getController().chordPlayer().columnInUse(track_id, column)) return true;
    if (audition_.active && audition_.track_id == track_id && std::find(audition_.columns.begin(), audition_.columns.end(), column) != audition_.columns.end()) return true;
    return std::find(s.voices.begin(), s.voices.end(), column) != s.voices.end() ||
           std::find(s.added_voices.begin(), s.added_voices.end(), column) != s.added_voices.end();
  };
  int column = from;
  const int step = getController().chordPlayer().voiceStep(track_id);
  while (taken(column)) column += step;
  return column;
}

bool PatternEditor::enterChordKey(const cellui::KeyDown & e, int key, bool shifted, int track_id, int midi_note, std::optional<std::size_t> ratio, int note_column, RowAddress point, int delay, bool transport_owns_row) {
  auto & controller = getController();
  auto & song = controller.getSong();
  if (pad_note_ && !ratio && ChordStack::of(song, track_id)) {
    controller.log("No note of the scale's gamut"); // nothing is written in the place of what is there
    return true;
  }
  raised_chord_ = -1;
  lower_due_.reset();
  endAudition();
  auto ended = shifted ? std::vector<Ended>() : endBassTenors(track_id);
  for (auto & end : endRaisedTenor()) {
    // Written on this row, it gives way to the chord.
    if (end.row == controller.getPlaybackInfo().getAbsolutePosition() && ownsColumn(track_id, end.column, end.owner)) clearColumn(track_id, point, 1, end.column);
    ended.push_back(end);
  }
  if (pad_note_ && hammer_chord_.active() && hammer_chord_.track_id == track_id) endChordHammer();
  // An entry stays on its row while its keys are held: a playing transport moving on is not a new chord.
  if (chord_entry_.open && (chord_entry_.track_id != track_id || chord_entry_.hold != e.release_reported || (chord_entry_.row != point && !transport_owns_row))) finishChordEntry();
  auto & s = chord_entry_;
  const auto columns = chords::cursorColumns(chordKeyWidth(track_id, shifted));
  std::vector<int> replaced;
  for (int i = 0; s.open && s.row == point && i < s.written; i++) replaced.push_back(s.first_abs + i);
  for (auto & end : ended) {
    if (end.row == point.row) replaced.push_back(end.column);
  }
  // A key that does not hammer (a pad, or a key over one), pressed once the transport has moved on, is a chord on the row reached.
  if (s.open && s.row != point) {
    for (auto & end : endHeldChord(track_id)) ended.push_back(end);
  }

  if (!s.open) {
    // The entry is an undo step of its own, not part of a run of typed notes.
    song.breakTypingRun();
    controller.setNoteHeld(true);
    s = ChordEntry();
    s.open = true;
    s.hold = e.release_reported;
    s.track_id = track_id;
    s.row = point;
    // The chord key writes the columns after the bass key's: those of its own register.
    s.bass_column = note_column;
    s.column = note_column + columns.lower;
    s.width = columns.upper;
    s.delay = delay;
    s.start = e.timestamp;
  } else {
    // A new body replaces the old one: its notes stop, and the key that held it no longer does.
    for (auto column : s.added_voices) controller.chordPlayer().stopNote(track_id, column);
    s.added_voices.clear();
    arpeggio_ = Arpeggio();
    supersedeChordKeys();
    if (s.column != s.bass_column + columns.lower) {
      // A pad over a held key of another register: its own columns.
      s.column = s.bass_column + columns.lower;
      s.width = columns.upper;
      s.written = 0;
    }
  }

  s.replaced = std::move(replaced);
  // The lowest root held is the chord's bass; it has sounded and stays as it is.
  s.bass = -1;
  s.ratios.clear();
  const ActiveKeyboardNote * root = lowestBass(track_id);
  if (root) {
    s.bass = root->value;
    if (root->ratio) s.ratios[root->value] = *root->ratio;
  }
  s.shifted = shifted;
  s.owner = controller.newNoteOwner();
  s.given = {midi_note};
  if (ratio) s.ratios[midi_note] = *ratio;
  if (s.hold) {
    ActiveKeyboardNote held{freeVoiceColumn(track_id, s.column), controller.getPlaybackInfo().getAbsolutePosition(), track_id};
    held.value = midi_note;
    held.chord = true;
    held.body_key = true;
    held.pad = pad_note_.has_value();
    held.owner = s.owner;
    held.shifted = shifted;
    held.order = s.next_order++;
    active_keyboard_notes_[key] = held;
  }
  applyChordCompletion(!s.hold);
  // The new chord's notes end those before it; a column it leaves empty is still the chord's before it, and needs an off.
  if (transport_owns_row) writeEnds(track_id, s.row.row, delay, ended);
  row_edited = true;
  if (!s.hold) {
    // With no releases to wait for, the entry ends here and the cursor steps on.
    finishChordEntry();
    if (!transport_owns_row) stepFromEntry(edit_step_size);
    settleLastEntry();
  } else if (!transport_owns_row) {
    pending_step_ = edit_step_size;
  }
  return true;
}

// The name of the open entry's chord over the lowest bass held now, which a bass key pressed a moment after the chord key adds;
// empty where there is no bass or no entry.
std::string PatternEditor::chordEntryStatus() {
  auto & s = chord_entry_;
  if (!s.open || !s.has_chord || s.given.empty()) return "";
  auto & song = getController().getSong();
  auto track = song.getMasterTrack().getChildByInternalId(s.track_id);
  auto * bass = lowestBass(s.track_id);
  if (!track || !bass) return "";
  chords::ScaleChords scale(song.getScale(), song.getTuningForTrack(*track), song.getKey());
  auto known = s.ratios;
  if (bass->ratio) known[bass->value] = *bass->ratio;
  auto levels = chords::chordLevels(scale, bass->value, s.given[0], chordKeyWidth(s.track_id, s.shifted), known);
  if (s.shifted && widthOn(s.track_id) == chords::kTenorWidth && levels.message.empty()) levels.message = chords::kNoAlto;
  if (levels.status != chords::Status::OK) return "";
  return levels.message.empty() ? levels.chord.name : levels.chord.name + " (" + levels.message + ")";
}

void PatternEditor::applyChordCompletion(bool released) {
  auto & controller = getController();
  auto & song = controller.getSong();
  auto & s = chord_entry_;
  s.pending = false;
  auto track = song.getMasterTrack().getChildByInternalId(s.track_id);
  if (!track || s.given.empty()) return;
  chords::ScaleChords scale(song.getScale(), song.getTuningForTrack(*track), song.getKey());
  const int key_note = s.given[0];
  auto levels = chords::chordLevels(scale, s.bass >= 0 ? std::optional<int>(s.bass) : std::nullopt, key_note, chordKeyWidth(s.track_id, s.shifted), s.ratios);
  if (s.shifted && widthOn(s.track_id) == chords::kTenorWidth && levels.message.empty()) levels.message = chords::kNoAlto;
  // Only the register the key writes: the other columns of the cursor are left as they are.
  const int first_column = static_cast<int>(levels.from) + levels.first - chords::cursorColumns(chordKeyWidth(s.track_id, s.shifted)).lower;
  // The clearing and the notes written are one undo step.
  std::optional<Song::Edit> whole_entry;
  if (!s.shifted) {
    whole_entry.emplace(song, "enter chord", Song::Edit::Kind::CONTENT);
    const int cleared_rows = cursorRows(s.row);
    clearForTenor(s.track_id, s.row, cleared_rows, s.bass_column, levels.closes() ? std::vector<int>() : altoUnderLoneNote(s.track_id, s.row, cleared_rows, s.bass_column, s.replaced));
  } else if (!s.applied && !(controller.getPlaybackInfo().isPlaying() && source_->cursorFollowsTransport())) {
    whole_entry.emplace(song, "enter chord", Song::Edit::Kind::CONTENT);
    std::vector<int> kept;
    for (int i = 0; i < s.written; i++) kept.push_back(s.column + first_column + i);
    for (auto & [key, held] : active_keyboard_notes_) {
      if (!held.root || held.track_id != s.track_id) continue;
      if (!held.shifted) kept.push_back(s.bass_column);
      for (size_t i = 0; i < held.mid_columns.size(); i++) {
        if (held.mid_values[i] >= 0) kept.push_back(held.mid_columns[i]);
      }
    }
    clearForAlto(s.track_id, s.row, s.bass_column, kept);
  }
  const std::vector<chords::Column> upper(levels.upper.begin() + static_cast<std::ptrdiff_t>(levels.from), levels.upper.begin() + static_cast<std::ptrdiff_t>(levels.to));
  if (levels.status == chords::Status::OK) {
    controller.chordPlayer().sayChord(levels.message.empty() ? levels.chord.name : levels.chord.name + " (" + levels.message + ")", [this] { return chordEntryStatus(); });
    s.has_chord = true;
  } else {
    s.has_chord = false;
    if (levels.status == chords::Status::NO_CHORD) controller.chordPlayer().sayChord(levels.message);
  }
  std::vector<int> body; // the notes that sound
  for (auto & column : upper) {
    if (column) {
      body.push_back(column->value);
      s.ratios[column->value] = column->ratio;
    }
  }
  const int count = static_cast<int>(upper.size());
  if (count == 0) {
    s.written = 0;
    return;
  }

  // A row is 15 / tempo seconds: the notes are staggered by a few thousandths of it, written as their delays,
  // so playback sounds as the keys did.
  const double row_seconds = 15.0 / std::max<int>(song.getTempo(), 1);
  const int step_ticks = std::max(1, static_cast<int>(std::lround(255.0 * std::chrono::duration<double>(kArpeggioStep).count() / row_seconds)));
  const int rows = cursorRows(s.row);
  {
    Song::Edit edit(song, "enter chord", Song::Edit::Kind::CONTENT);
    std::vector<Note> notes;
    int present = 0;
    for (int i = 0; i < count; i++) {
      const auto & column = upper[static_cast<size_t>(i)];
      if (!column) {
        notes.push_back(Note()); // a note the scale lacks: its column stays empty
        continue;
      }
      auto note = chordNote(song, column->value);
      // On one row a register's notes are spread as a bass key's stack is, the lowest one first on the row.
      const bool spread = rows <= 1 && static_cast<size_t>(i) < levels.spread.size();
      if (spread) {
        note.setDelay(s.delay + delayTicks(song, levels.spread[static_cast<size_t>(i)].seconds));
        note.setVelocity(note.getVelocity() * levels.spread[static_cast<size_t>(i)].percent / 100);
      } else if (rows <= 1) {
        note.setDelay(s.delay + present * step_ticks);
      }
      present++;
      notes.push_back(note);
    }
    writeChordCells(s.track_id, s.row, s.column + first_column, std::max(count, s.written), notes);
    for (int i = 0; i < count; i++) {
      if (!upper[static_cast<size_t>(i)]) continue;
      const int column = s.column + first_column + i;
      claimColumn(s.track_id, column, s.owner);
      // An arpeggio has note i in row i of the cursor.
      const RowAddress row{s.row.block, s.row.row + (rows <= 1 ? 0 : std::min(i, rows - 1))};
      noteStruck(s.track_id, row, column);
      if (s.hold || transportRuns()) dropStaleGlides(s.track_id, row, {column});
    }
    const auto key_ratio = s.ratios.find(key_note);
    chordEntered(s.track_id, key_note, key_ratio == s.ratios.end() ? std::nullopt : std::optional<std::size_t>(key_ratio->second));
  }
  s.written = count;
  s.first_abs = s.column + first_column;
  s.slot_values.clear();
  for (auto & column : upper) s.slot_values.push_back(column ? std::optional<int>(column->value) : std::nullopt);
  s.applied = true;
  ensureColumns(s.track_id, s.column + first_column + count);
  row_edited = true;
  if (!controller.isMonitoring(s.track_id)) return;

  // The body sounds at once, lowest first a few milliseconds apart; with more rows each as playback will play it.
  auto now = getController().now();
  arpeggio_ = Arpeggio();
  arpeggio_.track_id = s.track_id;
  arpeggio_.from_column = s.column + first_column;
  arpeggio_.audition = released;
  for (const auto & column : upper) {
    if (column) arpeggio_.corrections[column->value] = ratioCorrectionCents(song.getTuning(), song.getScale(), column->ratio);
  }
  const auto row_time = std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(row_seconds));
  auto last_time = now;
  if (rows <= 1 && !levels.spread.empty()) {
    // The Tenor of a chord key at a width of three: each note in its own time and level, the lower first.
    std::vector<std::pair<int, chords::Spread>> voices;
    for (size_t i = 0; i < upper.size() && i < levels.spread.size(); i++) {
      if (upper[i]) voices.emplace_back(upper[i]->value, levels.spread[i]);
    }
    std::sort(voices.begin(), voices.end(), [](const auto & a, const auto & b) { return a.first < b.first; });
    for (auto & [value, spread] : voices) {
      arpeggio_.values.push_back(value);
      arpeggio_.times.push_back(now + std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(spread.seconds)));
      arpeggio_.velocities.push_back(ChordPlayer::velocityOf(spread.percent));
      if (controller.chordPlayer().isStack(s.track_id)) {
        for (size_t i = 0; i < upper.size(); i++) {
          const int column = s.column + first_column + static_cast<int>(i);
          if (upper[i] && upper[i]->value == value && std::find(arpeggio_.columns.begin(), arpeggio_.columns.end(), column) == arpeggio_.columns.end()) {
            arpeggio_.columns.push_back(column);
            break;
          }
        }
      }
      last_time = std::max(last_time, arpeggio_.times.back());
    }
  }
  const bool spread_body = !arpeggio_.values.empty();
  for (int i = 0; i < static_cast<int>(body.size()) && !spread_body; i++) {
    arpeggio_.values.push_back(body[static_cast<size_t>(i)]);
    if (rows > 1) {
      arpeggio_.times.push_back(std::max(now, s.start + row_time * std::min(i, rows - 1)));
      last_time = std::max(last_time, arpeggio_.times.back());
    }
  }
  if (controller.chordPlayer().isStack(s.track_id) && !spread_body) {
    // Each note sounds where it is written, on that child's instrument.
    std::vector<std::pair<int, int>> voices;
    for (size_t i = 0; i < upper.size(); i++) {
      if (upper[i]) voices.emplace_back(upper[i]->value, s.column + first_column + static_cast<int>(i));
    }
    if (rows <= 1) std::sort(voices.begin(), voices.end());
    arpeggio_.values.clear();
    for (auto & [value, column] : voices) {
      arpeggio_.values.push_back(value);
      arpeggio_.columns.push_back(column);
    }
  } else if (rows <= 1) {
    std::sort(arpeggio_.values.begin(), arpeggio_.values.end());
  }
  arpeggio_.interval = rows > 1 ? std::chrono::steady_clock::duration::zero() : std::chrono::duration_cast<std::chrono::steady_clock::duration>(kArpeggioStep);
  arpeggio_.next = now;
  if (released) {
    audition_.active = true;
    audition_.track_id = s.track_id;
    audition_.columns = s.voices;
    audition_.until = (rows > 1 || spread_body ? last_time : now + arpeggio_.interval * static_cast<int>(body.size())) + kAuditionTime;
    s.voices.clear();
  }
  // On one row all go to the audio thread now, each with its own delay; over rows each is sent as it comes.
  playArpeggio(now, rows <= 1);
}

void PatternEditor::playArpeggio(std::chrono::steady_clock::time_point now, bool ahead) {
  auto & controller = getController();
  const ChordPlayer::Together together(controller.chordPlayer());
  while (!arpeggio_.values.empty()) {
    const auto due = arpeggio_.times.empty() ? arpeggio_.next : arpeggio_.times.front();
    if (now < due && !ahead) break;
    const double delay = ahead ? std::max(0.0, std::chrono::duration<double>(due - now).count()) : 0.0;
    int column = freeVoiceColumn(arpeggio_.track_id, arpeggio_.columns.empty() ? arpeggio_.from_column : arpeggio_.columns.front());
    if (!arpeggio_.columns.empty()) arpeggio_.columns.erase(arpeggio_.columns.begin());
    const auto at = arpeggio_.corrections.find(arpeggio_.values.front());
    controller.chordPlayer().sendNote(arpeggio_.track_id, column, arpeggio_.values.front(), arpeggio_.velocities.empty() ? constants::DEFAULT_NOTE_ON_VELOCITY : arpeggio_.velocities.front(), true,
                                      at == arpeggio_.corrections.end() ? std::nullopt : std::optional<double>(at->second), delay);
    (arpeggio_.audition ? audition_.columns : chord_entry_.added_voices).push_back(column);
    arpeggio_.values.erase(arpeggio_.values.begin());
    if (!arpeggio_.times.empty()) {
      arpeggio_.times.erase(arpeggio_.times.begin());
      if (!arpeggio_.velocities.empty()) arpeggio_.velocities.erase(arpeggio_.velocities.begin());
      continue;
    }
    arpeggio_.next += arpeggio_.interval;
  }
}

void PatternEditor::finishChordEntry() {
  auto & s = chord_entry_;
  if (!s.open) return;
  auto & controller = getController();
  for (auto column : s.added_voices) {
    controller.chordPlayer().stopNote(s.track_id, column);
  }
  // Notes still to sound with the held keys have nothing to join.
  if (!arpeggio_.audition) arpeggio_ = Arpeggio();
  last_entry_ = LastEntry();
  for (auto value : s.given) {
    auto known = s.ratios.find(value);
    recordEntryNote(s.track_id, s.row, s.column, value, known == s.ratios.end() ? std::nullopt : std::optional<std::size_t>(known->second));
  }
  last_entry_.register_column = s.column - s.bass_column;
  s = ChordEntry();
  controller.setNoteHeld(false);
  controller.getSong().breakTypingRun();
}

// The line a key joins: the key of its kind that is held, whose notes sound in the line's slots. False where none is held.
// A bass key with Shift enters a Tenor: it and a Bass are no line, and leave each other alone.
bool PatternEditor::startHammerLine(HammerLine & line, bool bass, int track_id, bool shifted) {
  if (line.active()) return line.track_id == track_id && (!bass || line.shifted == shifted);
  auto & controller = getController();
  line = HammerLine();
  line.track_id = track_id;
  line.first_row = source_->cursor();
  if (bass) {
    int base_key = -1;
    const ActiveKeyboardNote * base = nullptr;
    for (auto & [key, held] : active_keyboard_notes_) {
      if (held.root && !held.hammer && !held.pad && held.shifted == shifted && held.track_id == track_id && (!base || held.order < base->order)) {
        base = &held;
        base_key = key;
      }
    }
    if (!base || base->off_column == -2) return false; // it wrote nothing: nothing bends
    line.shifted = base->shifted;
    line.owner = base->owner;
    line.keys = {{base_key, base->value, base->ratio}};
    if (base->silent_bass) {
      line.slots.push_back({std::nullopt, base->off_column, -1, std::nullopt}); // the Bass column: nothing sounds there
    } else {
      line.slots.push_back({base->value, base->off_column >= 0 ? base->off_column : base->note_column, base->note_column, base->ratio});
    }
    for (size_t i = 0; i < base->mid_columns.size(); i++) {
      HammerSlot slot;
      slot.written = base->mid_columns[i];
      if (base->mid_values[i] >= 0) {
        slot.value = base->mid_values[i];
        if (i < base->mid_ratios.size()) slot.ratio = base->mid_ratios[i];
        slot.live = base->mid_columns[i];
      }
      line.slots.push_back(slot);
    }
    return true;
  }
  auto & s = chord_entry_;
  if (!s.open || !s.hold || s.track_id != track_id || s.slot_values.empty()) return false;
  int base_key = -1;
  for (auto & [key, held] : active_keyboard_notes_) {
    if (held.body_key && held.chord && !held.hammer && !held.pad && held.track_id == track_id) base_key = key;
  }
  if (base_key < 0 || s.given.empty()) return false;
  // Notes still to sound have their columns now.
  if (arpeggio_.track_id == track_id && !arpeggio_.values.empty()) playArpeggio(getController().now() + std::chrono::hours(1));
  line.shifted = s.shifted;
  line.owner = s.owner;
  auto ratio = s.ratios.find(s.given[0]);
  line.keys = {{base_key, s.given[0], ratio == s.ratios.end() ? std::nullopt : std::optional<std::size_t>(ratio->second)}};
  // The body sounds lowest first, in the columns the arpeggio found.
  std::vector<size_t> order;
  for (size_t i = 0; i < s.slot_values.size(); i++) {
    if (s.slot_values[i]) order.push_back(i);
  }
  std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return *s.slot_values[a] < *s.slot_values[b]; });
  line.slots.assign(s.slot_values.size(), HammerSlot());
  for (size_t i = 0; i < s.slot_values.size(); i++) {
    line.slots[i].value = s.slot_values[i];
    if (const auto & value = s.slot_values[i]) {
      if (auto at = s.ratios.find(*value); at != s.ratios.end()) line.slots[i].ratio = at->second;
    }
    line.slots[i].written = s.first_abs + static_cast<int>(i);
  }
  for (size_t i = 0; i < order.size() && i < s.added_voices.size(); i++) line.slots[order[i]].live = s.added_voices[i];
  (void)controller;
  return true;
}

bool PatternEditor::hammerOn(int key, int track_id, int note, std::optional<std::size_t> ratio, bool bass, bool shifted, bool transport_owns_row) {
  HammerLine & line = bass ? hammer_bass_ : hammer_chord_;
  hammerBackDue(getController().now(), true);
  lowerChordDue(true);
  if (!startHammerLine(line, bass, track_id, shifted)) return false;
  endAudition();
  ActiveKeyboardNote held{-1, getController().getPlaybackInfo().getAbsolutePosition(), track_id};
  held.hammer = true;
  held.root = bass;
  held.shifted = bass && line.shifted;
  held.chord = !bass;
  held.value = note;
  held.ratio = ratio;
  held.order = next_root_order_++;
  held.owner = line.owner;
  active_keyboard_notes_[key] = held;
  line.keys.push_back({key, note, ratio});
  hammerTo(line, bass, line.keys.back(), transport_owns_row, endRaisedTenor());
  row_edited = true;
  return true;
}

// The slots take the notes of `target`: the ones that sound bend, one with no target ends, one with nothing sounding starts.
// All of it is written on the next row.
void PatternEditor::hammerTo(HammerLine & line, bool bass, const HammerKey & target, bool transport_owns_row, const std::vector<Ended> & raised) {
  const ChordPlayer::Together together(getController().chordPlayer());
  auto & controller = getController();
  auto & song = controller.getSong();
  auto & info = controller.getPlaybackInfo();
  auto track = song.getMasterTrack().getChildByInternalId(line.track_id);
  if (!track) return;
  chords::ScaleChords scale(song.getScale(), song.getTuningForTrack(*track), song.getKey());
  std::map<int, std::size_t> known;
  if (target.ratio) known[target.note] = *target.ratio;
  if (bass) {
    // Only the newest bass key counts as the bass.
    for (auto & key : line.keys) {
      if (auto it = active_keyboard_notes_.find(key.key); it != active_keyboard_notes_.end()) {
        it->second.root = key.key == line.keys.back().key;
        it->second.value = line.keys.back().note;
        it->second.ratio = line.keys.back().ratio;
      }
    }
  }
  chords::Hammered result;
  std::vector<Ended> ended;
  if (bass) {
    if (line.shifted) {
      const auto levels = bassTenorLevels(line.track_id, target.note, target.ratio);
      if (levels.status == chords::Status::OK && !altoSupplies(line.track_id, levels.upper.back())) {
        ended = endHeldChord(line.track_id);
        if (!ended.empty()) controller.setNoteHeld(true); // the bass keys are
        // The closing note the Alto had.
        if (line.slots.size() < levels.upper.size()) line.slots.push_back({std::nullopt, line.slots.front().written + chords::kAltoFirst, -1, std::nullopt});
      }
    }
    result = chords::hammeredBass(scale, target.note, line.shifted, widthOn(line.track_id), known, line.slots.size());
  } else {
    auto * root = lowestBass(line.track_id);
    if (root && root->ratio) known[root->value] = *root->ratio;
    result = chords::hammeredChord(scale, root ? std::optional<int>(root->value) : std::nullopt, target.note, false, chordKeyWidth(line.track_id, line.shifted), known, line.slots.size());
  }
  if (!result.ok) return;
  if (bass) {
    controller.chordPlayer().sayBass(result.name);
  } else {
    controller.chordPlayer().sayChord(result.name);
  }
  std::vector<std::optional<int>> sounding, aimed;
  for (size_t i = 0; i < line.slots.size(); i++) {
    sounding.push_back(line.slots[i].value);
    const auto & aim = result.columns[i];
    aimed.push_back(aim ? std::optional<int>(aim->value) : std::nullopt);
  }
  // Voice leading sends each note to the nearest of the new chord; otherwise every note moves as far as the root.
  const int shift = target.note - line.root.value_or(line.keys.front().note);
  line.root = target.note;
  // The Bass column of a Tenor's line is not its own: no note is placed there.
  const std::ptrdiff_t own = bass && line.shifted ? chords::kBassColumns : 0;
  auto moves = hammer::planTransition(sounding, aimed, own, getController().chordPlayer().voiceLeading(), shift);
  auto & player = controller.chordPlayer();
  auto ratioAt = [&](int value) -> std::optional<std::size_t> {
    for (const auto & aim : result.columns) {
      if (aim && aim->value == value) return aim->ratio;
    }
    return std::nullopt;
  };
  if (line.motion_transport && *line.motion_transport != transport_owns_row) {
    for (auto & slot : line.slots) slot.motion.reset();
  }
  line.motion_transport = transport_owns_row;
  std::vector<ChordPlayer::HammerPitch> pitches;
  for (size_t i = 0; i < moves.size(); ++i) {
    auto & slot = line.slots[i];
    if (moves[i].glides())
      pitches.push_back({slot.written, *moves[i].from, *moves[i].to, slot.ratio, ratioAt(*moves[i].to), &slot.motion});
  }
  // Step entry has its own authored timeline, independently of how long
  // the user waits between keys. Running transport uses the gesture clock.
  // The one selected code is also used for monitoring the written entry.
  const int step = std::max(1, edit_step_size);
  std::optional<hammer::PitchMotion::Time> when;
  if (!transport_owns_row) {
    const double seconds = line.rows * step * 15.0 / std::max<int>(song.getTempo(), 1);
    when = hammer::PitchMotion::Time{} + std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(seconds));
  }
  const auto codes = player.hammerCodes(line.track_id, pitches, when);

  // The row: the transport's, or one edit step below the last.
  const RowAddress row = transport_owns_row ? source_->cursor() : source_->advance(line.first_row, line.rows * step);
  const int delay = transport_owns_row ? info.getCurrentDelay() : 0;
  if (row.block < source_->blockCount() && row.row >= 0) {
    Song::Edit edit(song, "hammer", Song::Edit::Kind::CONTENT);
    // A row can represent only one attack: replacing a strike by a later
    // target in that same row must still strike on playback.
    std::vector<Note> previous;
    std::vector<bool> struck; // on this very row, by this line's keys
    for (auto & slot : line.slots) {
      previous.push_back(slot.written < 0 ? Note() : noteAt(line.track_id, row, slot.written));
      struck.push_back(previous.back().isNoteOn() && struckHere(line.track_id, row, slot.written));
    }
    // Every note of the line is written anew: a line of Tenors (chord keys without Shift, bass keys with it) replaces as a Tenor does.
    if (bass == line.shifted) {
      auto keep = bass ? heldAlto(line.track_id, row) : std::vector<int>();
      for (auto & slot : line.slots) if (slot.value && slot.written >= 0) keep.push_back(slot.written);
      clearForTenor(line.track_id, row, 1, 0, keep);
    }
    std::map<int, int> durations; // by track, of the ones with a note that glides
    std::vector<int> strikes;
    for (size_t i = 0; i < moves.size(); i++) {
      if (line.slots[i].written < 0) continue;
      if (moves[i].ends()) {
        if (Controller::takesOff(previous[i]) && Controller::takesOff(noteAt(line.track_id, row, line.slots[i].written))) setNoteAt(line.track_id, row, line.slots[i].written, Note::off(constants::NEUTRAL_VELOCITY, delay));
      } else if (moves[i].to) {
        for (const auto & aim : result.columns) {
          if (aim && aim->value == moves[i].to.value_or(-1)) {
            auto note = levelNote(song, line.track_id, *aim, delay);
            const int leaf = noteColumnOf(song, line.track_id, line.slots[i].written).first;
            // A note struck on this row stays a strike when it glides on within it.
            const bool glides = moves[i].glides() && codes.at(leaf) >= 0 && !struck[i];
            if (glides) {
              durations[leaf] = codes.at(leaf);
            } else {
              noteStruck(line.track_id, row, line.slots[i].written);
              strikes.push_back(line.slots[i].written);
            }
            setNoteAt(line.track_id, row, line.slots[i].written, note);
            claimColumn(line.track_id, line.slots[i].written, line.owner);
            break;
          }
        }
      }
    }
    chordEntered(line.track_id, target.note, target.ratio);
    if (transport_owns_row) writeEnds(line.track_id, row.row, delay, ended);
    for (auto & end : raised) {
      if (Controller::takesOff(noteAt(line.track_id, row, end.column))) setNoteAt(line.track_id, row, end.column, Note::off(constants::NEUTRAL_VELOCITY, delay));
    }
    auto grid = source_->editGrid(row, true);
    for (const auto & [leaf, code] : durations) {
      int command_row = 0;
      if (auto pattern = grid->obtainCommands(leaf, row.row, command_row)) pitch_glide::writeRow(pattern, command_row, code);
    }
    dropStaleGlides(line.track_id, row, strikes);
  }
  line.rows++;
  line.last_position = info.getAbsolutePosition();
  if (!transport_owns_row && !auto_started_playback_) {
    // The cursor goes on at once, to one edit step below the row written.
    const int owed = line.rows * step - line.moved;
    line.moved = line.rows * step;
    pending_step_ = std::max(0, pending_step_ - owed);
    if (owed > 0) stepFromEntry(owed);
  }

  // What is heard uses the very same selected ratio as the written cell.
  auto correctionAt = [&](int value) -> std::optional<double> {
    for (const auto & aim : result.columns) {
      if (aim && aim->value == value) return ratioCorrectionCents(song.getTuning(), song.getScale(), aim->ratio);
    }
    return std::nullopt;
  };
  const bool monitoring = controller.isMonitoring(line.track_id);
  for (size_t i = 0; i < moves.size(); i++) {
    auto & slot = line.slots[i];
    const int to = moves[i].to.value_or(0);
    if (moves[i].glides()) {
      if (monitoring && slot.live >= 0) {
        const int code = codes.at(player.hammerLeaf(line.track_id, slot.written));
        if (code >= 0) player.glideNote(line.track_id, slot.live, to, code, correctionAt(to));
        else player.sendNote(line.track_id, slot.live, to, constants::DEFAULT_NOTE_ON_VELOCITY, true, correctionAt(to));
      }
      slot.value = moves[i].to;
      slot.ratio = ratioAt(to);
    } else if (moves[i].ends()) {
      if (slot.live >= 0) {
        if (monitoring) player.stopNote(line.track_id, slot.live);
      }
      slot.value.reset();
      slot.motion.reset();
      slot.live = -1;
    } else if (moves[i].starts()) {
      slot.value = moves[i].to;
      slot.ratio = ratioAt(to);
      if (!monitoring) continue;
      auto taken = [&](int column) {
        for (auto & other : line.slots) {
          if (other.live == column) return true;
        }
        return false;
      };
      int column = freeVoiceColumn(line.track_id, std::max(slot.written, 0));
      while (taken(column)) column = freeVoiceColumn(line.track_id, column + player.voiceStep(line.track_id));
      player.sendNote(line.track_id, column, to, constants::DEFAULT_NOTE_ON_VELOCITY, true, correctionAt(to));
      slot.live = column;
    }
  }
}

void PatternEditor::supersedeChordKeys() {
  for (auto & [key, held] : active_keyboard_notes_) {
    if (!held.chord) continue;
    held.chord = false;
    held.owner = 0;
  }
}

void PatternEditor::endChordHammer() {
  auto & player = getController().chordPlayer();
  for (auto & slot : hammer_chord_.slots) {
    if (slot.live < 0) continue;
    player.stopNote(hammer_chord_.track_id, slot.live);
  }
  hammer_chord_ = HammerLine();
  supersedeChordKeys();
}

bool PatternEditor::releaseHammer(int key, bool transport_owns_row) {
  for (bool bass : {true, false}) {
    HammerLine & line = bass ? hammer_bass_ : hammer_chord_;
    auto at = std::find_if(line.keys.begin(), line.keys.end(), [&](const HammerKey & k) { return k.key == key; });
    if (at == line.keys.end()) continue;
    const bool newest = at == line.keys.end() - 1;
    line.keys.erase(at);
    if (!line.keys.empty()) {
      // Releasing an older key changes nothing; the newest, with one before it held, moves the notes back to it.
      // It waits a moment: all the keys let go at once make no hammer-off.
      if (newest) {
        if (!line.back) line.back_due = getController().now() + hammer::kReleaseTogether;
        line.back_transport = transport_owns_row;
      }
      if (newest || line.back) line.back = line.keys.back();
      return true;
    }
    // The last key: the notes end, and a playing transport writes the offs where it has got to.
    auto & controller = getController();
    auto & info = controller.getPlaybackInfo();
    const bool monitoring = controller.isMonitoring(line.track_id);
    const int release_row = info.getAbsolutePosition();
    for (auto & slot : line.slots) {
      if (slot.live >= 0) {
        if (monitoring) controller.chordPlayer().stopNote(line.track_id, slot.live);
      }
      if (transport_owns_row && slot.value && slot.written >= 0 && release_row != line.last_position) {
        writeReleaseOff(release_row, line.track_id, slot.written, info.getCurrentDelay(), line.owner);
      }
    }
    line = HammerLine();
    if (!bass) {
      bool chord_keys_down = std::any_of(active_keyboard_notes_.begin(), active_keyboard_notes_.end(), [](const auto & kv) { return kv.second.chord; });
      if (!chord_keys_down && chord_entry_.open) finishChordEntry();
    }
    return true;
  }
  return false;
}

void PatternEditor::hammerBackDue(std::chrono::steady_clock::time_point now, bool force) {
  for (bool bass : {true, false}) {
    HammerLine & line = bass ? hammer_bass_ : hammer_chord_;
    if (!line.back || (!force && now < line.back_due)) continue;
    const HammerKey target = *line.back;
    line.back.reset();
    if (line.active()) hammerTo(line, bass, target, line.back_transport);
  }
}

void PatternEditor::endAudition() {
  if (!audition_.active) return;
  auto & controller = getController();
  for (auto column : audition_.columns) {
    controller.chordPlayer().stopNote(audition_.track_id, column);
  }
  audition_ = Audition();
  if (arpeggio_.audition) arpeggio_ = Arpeggio();
}

void PatternEditor::tickControl() {
  tickChordEntry();
  // Heals a hold whose release never arrived.
  getController().setNoteHeld(!active_keyboard_notes_.empty() || chord_entry_.open || chord_palette_.open);
}

void PatternEditor::tickChordEntry() {
  auto now = getController().now();
  playArpeggio(now);
  hammerBackDue(now, false);
  lowerChordDue(false);
  if (audition_.active && now >= audition_.until) endAudition();
}

void PatternEditor::recordEntryNote(int track_id, RowAddress row, int column, int value, std::optional<std::size_t> ratio) {
  auto & last = last_entry_;
  if (!(last.valid && last.fresh && last.track_id == track_id && last.row == row)) {
    last = LastEntry();
    last.valid = last.fresh = true;
    last.track_id = track_id;
    last.row = row;
    last.column = column;
  }
  last.column = std::min(last.column, column);
  if (std::find(last.given.begin(), last.given.end(), value) == last.given.end()) last.given.push_back(value);
  if (ratio) last.ratios[value] = *ratio;
}

void PatternEditor::settleLastEntry() {
  auto & last = last_entry_;
  if (!last.valid || !last.fresh) return;
  last.fresh = false;
  last.version = getController().getSong().getVersion();
  last.cursor = source_->cursor();
  last.cursor_track = new_cursor.track;
  last.cursor_col = new_cursor.col;
}

// The correction written on a note, which tells which of the ratios of a key it is.
static std::optional<double> correctionOf(const Note & note) {
  return note.hasTuningCorrection() ? std::optional<double>(note.getTuningCorrectionCents()) : std::nullopt;
}

std::vector<int> PatternEditor::chordAt(int track_id, RowAddress row, int column, std::map<int, std::size_t> * ratios, bool tenor) {
  std::vector<int> values;
  auto & song = getController().getSong();
  auto track = song.getMasterTrack().getChildByInternalId(track_id);
  std::optional<chords::ScaleChords> scale;
  if (ratios && track) scale.emplace(song.getScale(), song.getTuningForTrack(*track), song.getKey());
  // A cursor of more rows holds its chord as an arpeggio: note i in column i and row i (the last row, for the notes beyond it).
  const int rows = cursorRows(row);
  // The closing note of a Tenor or a triad is not part of it.
  const int limit = tenor ? chords::kTenorColumns : widthOn(track_id) == chords::kTriadWidth ? chords::kTriadColumns
                                                                                             : kPaletteColumns;
  for (int i = 0; i < limit; i++) {
    auto note = noteAt(track_id, RowAddress{row.block, row.row + std::min(i, rows - 1)}, column + i);
    if (!note.isNoteOn()) break;
    values.push_back(note.getValue());
    if (scale) {
      if (auto degree = scale->noteAt(note.getValue(), correctionOf(note))) (*ratios)[note.getValue()] = *degree;
    }
  }
  return values;
}

void PatternEditor::writeChordCells(int track_id, RowAddress row, int column, int columns, const std::vector<Note> & notes) {
  const int rows = cursorRows(row);
  const int count = static_cast<int>(notes.size());
  if (rows <= 1) {
    for (int i = 0; i < std::max(columns, count); i++) setNoteAt(track_id, row, column + i, i < count ? notes[static_cast<size_t>(i)] : Note());
    return;
  }
  // An arpeggio: note i in column i, in row i of the cursor (the last row takes the notes beyond it).
  for (int d = 0; d < rows; d++) {
    for (int i = 0; i < std::max(columns, count); i++) {
      bool here = i < count && std::min(i, rows - 1) == d;
      setNoteAt(track_id, RowAddress{row.block, row.row + d}, column + i, here ? notes[static_cast<size_t>(i)] : Note());
    }
  }
}

// The note in a row's bass column, which the palette leaves as it is and names its chords over.
void PatternEditor::readBass(int track_id, RowAddress row, int column, ChordPalette & palette) {
  auto note = noteAt(track_id, row, column);
  palette.bass = note.isNoteOn() ? note.getValue() : -1;
  if (auto cents = palette.bass >= 0 ? correctionOf(note) : std::nullopt) {
    auto & song = getController().getSong();
    if (auto track = song.getMasterTrack().getChildByInternalId(track_id)) {
      chords::ScaleChords scale(song.getScale(), song.getTuningForTrack(*track), song.getKey());
      if (auto ratio = scale.noteAt(palette.bass, cents)) palette.ratios[palette.bass] = *ratio;
    }
  }
}

void PatternEditor::stepChordPalette(int direction) {
  auto & controller = getController();
  auto & song = controller.getSong();
  auto & palette = chord_palette_;
  if (palette.open) {
    int count = static_cast<int>(palette.lines.size());
    if (count == 0) return;
    palette.selected = ((palette.selected + direction) % count + count) % count;
    writePaletteChord();
    return;
  }
  if (!chords::hasChords(song.getScale())) {
    controller.log("The song's scale has no chords");
    return;
  }
  auto track_ids = trackIds(song);
  if (track_ids.empty() || current_cursor.track < 0 || current_cursor.track >= static_cast<int>(track_ids.size())) return;
  if (chord_entry_.open) finishChordEntry();
  settleLastEntry();

  // The entry just made, if nothing was edited or moved since; else the note in the cursor's first column.
  ChordPalette opened;
  auto & last = last_entry_;
  bool on_entry = last.valid && last.version == song.getVersion() && last.cursor == source_->cursor() && last.cursor_track == new_cursor.track &&
                  last.cursor_col == new_cursor.col;
  if (on_entry) {
    opened.track_id = last.track_id;
    opened.row = last.row;
    opened.column = last.column;
    opened.given = last.given;
    opened.ratios = last.ratios;
    opened.tenor = last.register_column == chords::kBassColumns;
    if (last.register_column > 0) readBass(opened.track_id, opened.row, opened.column - last.register_column, opened);
    if (opened.tenor) {
      // Written an octave below the key.
      auto there = chordAt(opened.track_id, opened.row, opened.column, &opened.ratios, true);
      opened.given.clear();
      if (!there.empty()) opened.given = {there[0]};
    }
  } else {
    opened.track_id = cursorTrackId(track_ids, current_cursor.track);
    if (group_id_ < 0 || opened.track_id != group_id_) {
      controller.log("Chords are entered on a group track");
      return;
    }
    // Without a note the palette still opens, on no chord.
    opened.row = source_->cursor();
    // The first column is the bass column, then come the Tenor and the Alto; a row with an Alto is opened on that.
    readBass(opened.track_id, opened.row, 0, opened);
    opened.column = chords::cursorColumns(widthOn(opened.track_id)).lower;
    opened.tenor = opened.column == chords::kBassColumns;
    auto there = chordAt(opened.track_id, opened.row, opened.column, &opened.ratios, opened.tenor);
    if (there.size() < 2 && opened.column > chords::kBassColumns) {
      // One note above a whole Tenor is what closes it.
      auto tenor = chordAt(opened.track_id, opened.row, chords::kBassColumns, &opened.ratios, true);
      if (tenor.size() > there.size()) {
        opened.tenor = true;
        opened.column = chords::kBassColumns;
        there = std::move(tenor);
      }
    }
    if (!there.empty()) opened.given = {there[0]};
  }
  auto track = song.getMasterTrack().getChildByInternalId(opened.track_id);
  if (!track) return;
  auto tuning = song.getTuningForTrack(*track);
  chords::ScaleChords scale(song.getScale(), tuning, song.getKey());
  if (!opened.given.empty()) {
    int lowest = *std::min_element(opened.given.begin(), opened.given.end());
    if (!opened.ratios.count(lowest) && !scale.noteAt(lowest)) {
      controller.log(Note::keyToString(tuning, lowest % std::max(scale.edo(), 1)) + " is not a note of the song's scale");
      return;
    }
  }
  // The notes of the chord the cursor holds: a triad at seven columns, whose closing note is not one of them.
  const int width = widthOn(opened.track_id);
  opened.size = width == chords::kTriadWidth ? chords::kTriadColumns : width > 1 ? chords::cursorColumns(width).upper
                                                                                 : palette_size_;
  // Fewer notes than were played is no completion: the size starts above them. A Tenor is two notes and an Alto three or more.
  opened.size = std::clamp(std::max(opened.size, static_cast<int>(opened.given.size()) + 1), opened.leastSize(width), chords::kMaxSize);
  if (opened.tenor) opened.size = chords::kTenorColumns;
  if (!opened.given.empty() && chords::complete(scale, opened.given, opened.size, opened.ratios).status != chords::Status::OK) {
    opened.given.clear();
    opened.ratios.clear();
    controller.log("No chord of the scale contains these notes");
  }

  int span = 0;
  if (!opened.given.empty()) {
    span = static_cast<int>(chordAt(opened.track_id, opened.row, opened.column, nullptr, opened.tenor).size());
    for (int i = 0; i < kPaletteSaved; i++) opened.original.push_back(noteAt(opened.track_id, opened.row, opened.column + i));
    if (cursorRows(opened.row) > 1 && width > 1) {
      auto grid = source_->readGrid(opened.row);
      for (int d = 0; d < cursorRows(opened.row); d++) {
        for (int c = 0; c < opened.column; c++) {
          const auto cell = noteColumnOf(song, opened.track_id, c);
          int row;
          auto pattern = grid->find(cell.first, opened.row.row + d, row);
          opened.original_prefix.push_back(pattern ? pattern->getNote(row, cell.second) : Note());
        }
      }
    }
    // A cursor of more rows also has what is in its other rows to give back.
    for (int d = 1; d < cursorRows(opened.row); d++) {
      for (int i = 0; i < kPaletteSaved; i++) opened.original_below.push_back(noteAt(opened.track_id, RowAddress{opened.row.block, opened.row.row + d}, opened.column + i));
    }
  }
  std::map<int, std::size_t> current_ratios;
  auto current = opened.given.empty() ? std::vector<int>() : chordAt(opened.track_id, opened.row, opened.column, &current_ratios, opened.tenor);
  opened.span = span;
  opened.open = true;
  palette = std::move(opened);

  // The whole session is one undo step.
  song.breakTypingRun();
  controller.setNoteHeld(true);
  fillChordPalette();
  // The chord in the pattern is where the selection starts; one that is no line of the list gives way to the first.
  int count = static_cast<int>(palette.lines.size());
  if (count == 0) return;
  int found = -1;
  for (int i = 0; i < count; i++) {
    auto & line = palette.lines[static_cast<size_t>(i)];
    if (line.notes != current) continue;
    // Two chords on the same keys can differ by the comma between two ratios of a key.
    bool same = true;
    for (size_t n = 0; n < current.size(); n++) same = same && current_ratios.count(current[n]) && current_ratios[current[n]] == line.ratios[n];
    if (same && found < 0) found = i;
  }
  // A row that is no chord of the list (a root and its chord, say) is not recognised: nothing is offered as the current
  // one and nothing is written until a chord is picked.
  if (found < 0 && !on_entry && current.size() > 1) {
    palette.lines.clear();
    palette.spelled.clear();
    palette.original.clear();
    palette.original_below.clear();
    palette.original_prefix.clear();
    palette.given.clear();
    palette.span = 0;
    palette.unrecognised = true;
    controller.log("The palette does not recognise the chord in this row");
    return;
  }
  palette.selected = found >= 0 ? ((found + direction) % count + count) % count : 0;
  writePaletteChord();
}

void PatternEditor::fillChordPalette() {
  auto & song = getController().getSong();
  auto & palette = chord_palette_;
  palette.lines.clear();
  palette.spelled.clear();
  palette.selected = 0;
  auto track = song.getMasterTrack().getChildByInternalId(palette.track_id);
  if (!track) return;
  chords::ScaleChords scale(song.getScale(), song.getTuningForTrack(*track), song.getKey());
  palette.lines = chords::complete(scale, palette.given, palette.size, palette.ratios).chords;
  // The Tenor's are the note's own two power chords, not two notes of a larger chord.
  if (palette.tenor) std::erase_if(palette.lines, [](const chords::Completion & chord) { return !chord.anchored; });
  if (palette.bass >= 0) {
    for (auto & line : palette.lines) chords::nameOverBass(scale, line, palette.bass, palette.ratios);
  }
  for (auto & line : palette.lines) {
    std::string names;
    for (auto degree : line.ratios) {
      if (!names.empty()) names += ' ';
      names += scale.noteName(degree);
    }
    palette.spelled.push_back(names);
  }
}

// The Soprano a chosen chord has over the Alto the palette was opened on, at the widest cursor: empty where the chord is of fewer than
// five notes, lacks a note of the Alto or the cursor has no Soprano.
std::vector<chords::Column> PatternEditor::paletteSoprano(const chords::Completion & chord) {
  auto & palette = chord_palette_;
  if (widthOn(palette.track_id) < chords::kSopranoWidth || chord.whole.size() < 5 || palette.given.empty()) return {};
  if (static_cast<int>(palette.original.size()) < chords::kAltoColumns) return {};
  auto & song = getController().getSong();
  auto track = song.getMasterTrack().getChildByInternalId(palette.track_id);
  if (!track) return {};
  chords::ScaleChords scale(song.getScale(), song.getTuningForTrack(*track), song.getKey());
  std::vector<int> notes;
  std::vector<std::size_t> ratios;
  for (int i = 0; i < chords::kAltoColumns; i++) {
    auto & note = palette.original[static_cast<size_t>(i)];
    if (!note.isNoteOn()) return {};
    notes.push_back(note.getValue());
    auto known = palette.ratios.find(note.getValue());
    auto degree = known != palette.ratios.end() ? std::optional<std::size_t>(known->second) : scale.noteAt(note.getValue(), correctionOf(note));
    if (!degree) return {};
    ratios.push_back(*degree);
  }
  const int key = palette.given[0];
  auto known = palette.ratios.find(key);
  auto key_ratio = known != palette.ratios.end() ? std::optional<std::size_t>(known->second) : scale.noteAt(key);
  if (!key_ratio) return {};
  return chords::sopranoOf(scale, notes, ratios, notes.front() > notes.back(), chord, key, *key_ratio);
}

void PatternEditor::writePaletteChord() {
  auto & controller = getController();
  auto & song = controller.getSong();
  auto & palette = chord_palette_;
  force_full_redraw_ = true;
  if (palette.lines.empty()) return;
  auto & chord = palette.lines[static_cast<size_t>(palette.selected)];
  int count = static_cast<int>(chord.notes.size());
  palette.span = std::max({palette.span, palette.size, count});
  // The notes take the velocity and delay of the one the chord stands on.
  Note proto = palette.original.empty() ? Note() : palette.original[0];
  bool has_proto = proto.isNoteOn();
  {
    Song::Edit edit(song, "choose chord", Song::Edit::Kind::CONTENT);
    std::vector<Note> notes;
    for (int i = 0; i < count; i++) {
      Note note(chord.notes[static_cast<size_t>(i)], has_proto ? proto.getVelocity() : constants::DEFAULT_NOTE_ON_VELOCITY, has_proto ? proto.getDelay() : 0);
      // Each note is written with its own ratio's correction.
      note.setTuningCorrection(ratioCorrectionCents(song.getTuning(), song.getScale(), chord.ratios[static_cast<size_t>(i)]));
      notes.push_back(note);
    }
    // At the widest cursor a chord of five or six notes that has the notes of the Alto is written as Shift does: the Alto as it is, then the
    // Soprano's anchor, the notes the chord adds and the Soprano's closing note.
    int written = count;
    if (auto soprano = paletteSoprano(chord); !soprano.empty()) {
      notes.assign(palette.original.begin(), palette.original.begin() + chords::kAltoColumns);
      for (auto & column : soprano) {
        Note note = column ? Note(column->value, has_proto ? proto.getVelocity() : constants::DEFAULT_NOTE_ON_VELOCITY, has_proto ? proto.getDelay() : 0) : Note();
        if (column) note.setTuningCorrection(ratioCorrectionCents(song.getTuning(), song.getScale(), column->ratio));
        notes.push_back(note);
      }
      written = static_cast<int>(notes.size());
      palette.span = std::max(palette.span, written);
    }
    const int width = widthOn(palette.track_id);
    if (cursorRows(palette.row) > 1 && width > 1) {
      // The arpeggio replaces the entire rectangle, not only the columns
      // used by the selected chord. The closing note of a Tenor or a triad is
      // not a palette member; write it explicitly if there was one.
      const int rows = cursorRows(palette.row);
      const bool closes = palette.tenor ? count == chords::kTenorColumns : width == chords::kTriadWidth && palette.column == chords::kAltoFirst && count == chords::kTriadColumns;
      if (closes && written == count) {
        const int d = std::min(count, rows - 1);
        const size_t index = static_cast<size_t>(d - 1) * kPaletteSaved + static_cast<size_t>(count);
        if (index < palette.original_below.size()) {
          const auto & closing = palette.original_below[index];
          auto track = song.getMasterTrack().getChildByInternalId(palette.track_id);
          int octave = track ? edoStepsFor(song.getTuningForTrack(*track)) : 0;
          if (closing.isNoteOn() && octave > 0 && !palette.given.empty() &&
              closing.getValue() == palette.given.front() + octave) {
            notes.push_back(closing);
            palette.span = std::max(palette.span, count + 1);
            written++;
          }
        }
      }
      auto grid = source_->editGrid(palette.row, false);
      if (auto stack = ChordStack::of(song, palette.track_id)) {
        const ChordStack & held = *stack;
        for (auto child : held.children()) clearPatternBlockNotes(*grid, palette.row.row, palette.row.row + rows - 1, child, 0, held.columnsOf(child) - 1);
      } else {
        clearPatternBlockNotes(*grid, palette.row.row, palette.row.row + rows - 1, palette.track_id, 0, width - 1);
      }
    }
    writeChordCells(palette.track_id, palette.row, palette.column, palette.span, notes);
    count = written;
  }
  ensureColumns(palette.track_id, palette.column + count);
  row_edited = true;
  controller.logNotes(chord.name);

  // Heard as it is shown: the whole chord, until the selection moves or a moment has passed.
  endAudition();
  audition_.active = true;
  audition_.track_id = palette.track_id;
  const ChordPlayer::Together together(controller.chordPlayer());
  for (size_t i = 0; i < chord.notes.size(); i++) {
    int column = freeVoiceColumn(palette.track_id, palette.column);
    controller.chordPlayer().sendNote(palette.track_id, column, chord.notes[i], constants::DEFAULT_NOTE_ON_VELOCITY, true, ratioCorrectionCents(song.getTuning(), song.getScale(), chord.ratios[i]));
    audition_.columns.push_back(column);
  }
  audition_.until = getController().now() + kAuditionTime;
}

void PatternEditor::resizeChordPalette(int delta) {
  auto & palette = chord_palette_;
  if (palette.tenor) {
    getController().log("The Tenor is a root and its fifth");
    return;
  }
  const int size = palette.size + delta, least = palette.leastSize(widthOn(palette.track_id));
  if (size < least || size > chords::kMaxSize) {
    getController().log(fmt::format("A chord of the palette has {} to {} notes", least, chords::kMaxSize));
    return;
  }
  palette.size = size;
  fillChordPalette();
  if (palette.lines.empty()) getController().log(fmt::format("No chord of {} notes contains these notes", size));
  writePaletteChord();
}

void PatternEditor::closeChordPalette(bool accept) {
  auto & palette = chord_palette_;
  if (!palette.open) return;
  auto & controller = getController();
  auto & song = controller.getSong();
  if (!accept) {
    Song::Edit edit(song, "cancel chord", Song::Edit::Kind::CONTENT);
    for (int i = 0; i < static_cast<int>(palette.original.size()); i++) setNoteAt(palette.track_id, palette.row, palette.column + i, palette.original[static_cast<size_t>(i)]);
    for (std::size_t k = 0; k < palette.original_below.size(); k++) {
      int d = 1 + static_cast<int>(k) / kPaletteSaved;
      setNoteAt(palette.track_id, RowAddress{palette.row.block, palette.row.row + d}, palette.column + static_cast<int>(k) % kPaletteSaved, palette.original_below[k]);
    }
    if (!palette.original_prefix.empty()) {
      for (size_t i = 0; i < palette.original_prefix.size(); i++) {
        int d = static_cast<int>(i) / palette.column;
        setNoteAt(palette.track_id, RowAddress{palette.row.block, palette.row.row + d}, static_cast<int>(i) % palette.column, palette.original_prefix[i]);
      }
    }
    row_edited = true;
  }
  endAudition();
  if (widthOn(palette.track_id) == 1) palette_size_ = palette.size;
  // Opened again with nothing else done, the palette is on the same notes.
  last_entry_ = LastEntry();
  for (auto value : palette.given) {
    auto known = palette.ratios.find(value);
    recordEntryNote(palette.track_id, palette.row, palette.column, value, known == palette.ratios.end() ? std::nullopt : std::optional<std::size_t>(known->second));
  }
  last_entry_.register_column = palette.column >= chords::kBassColumns && widthOn(palette.track_id) > 1 ? palette.column : 0;
  palette = ChordPalette();
  controller.setNoteHeld(false);
  song.breakTypingRun();
  settleLastEntry();
  force_full_redraw_ = true;
}

bool PatternEditor::chordPaletteKey(const cellui::KeyDown & e) {
  // One key each: Up and Down choose, the cursor's width keys size the chords,
  // Enter or the palette's own key accepts, keyboard-quit cancels.
  if (auto command = keymap_.lookup(cellui::KeyStroke::pack(e.key, e.mods.ctrl, e.mods.alt, e.mods.shift, e.mods.meta), keymapProfile())) {
    static const cellui::Command palette_commands[] = {{"chord-palette"}, {"widen-cursor"}, {"narrow-cursor"}};
    if (std::find(std::begin(palette_commands), std::end(palette_commands), *command) != std::end(palette_commands)) return commands_.execute(*command);
    if (command->name == "keyboard-quit") {
      closeChordPalette(false);
      return true;
    }
  }
  if (e.mods.ctrl || e.mods.alt || e.mods.meta || e.mods.shift) return false;
  if (e.key == Key::Down) {
    stepChordPalette(1);
  } else if (e.key == Key::Up) {
    stepChordPalette(-1);
  } else if (e.key == Key::PageDown || e.key == Key::PageUp) {
    pageChordPalette(e.key == Key::PageDown ? 1 : -1);
  } else if (e.key == Key::Enter) {
    if (!e.repeat) closeChordPalette(true);
  } else {
    return false;
  }
  return true;
}

void PatternEditor::renderChordPalette() {
  auto & palette = chord_palette_;
  if (!palette.open) {
    palette_list_plane_.reset();
    palette_plane_.reset();
    palette_drawn_ = false;
    return;
  }
  palette_drawn_ = true;
  auto [pos_y, pos_x] = screenPosition();
  auto [rows, cols] = getDim();
  int count = static_cast<int>(palette.lines.size());
  int list_rows = std::max(1, std::min(count, rows - 1));
  int panel_rows = list_rows + 1; // the list, then the size and the keys
  if (!palette_plane_) {
    palette_plane_ = getPlane().createChild();
    palette_plane_->setElevation(palette_plane_->getStyles().theme.elevation.overlay);
  }
  auto & plane = *palette_plane_;
  plane.resize(panel_rows, cols);
  placeChild(plane, rows - panel_rows, 0);
  plane.moveToTop();
  auto & styles = plane.getStyles();
  auto set = [&](const Color & fg, const Color & bg) {
    plane.setFgColor(fg);
    plane.setBgColor(bg);
  };
  auto quiet = styles.theme.text_secondary;
  std::string blank(static_cast<size_t>(std::max(cols, 0)), ' ');
  int name_width = 0;
  for (auto & line : palette.lines) name_width = std::max(name_width, Utf8::displayWidth(line.name));
  // The selection stays in view when the list is longer than the panel.
  // (the wheel can have scrolled it away from the selection, which stays where the keys left it.)
  if (palette.window.count() != count) palette.window.reset(count, palette.selected);
  else if (palette.window.selected() != palette.selected) palette.window.select(palette.selected);
  palette.top = pos_y + rows - panel_rows;
  palette.left = pos_x;
  palette.panel_rows = panel_rows;
  palette.list_rows = list_rows;
  palette.panel_cols = cols;
  // The list follows its scroll position with an animation where the display scrolls smoothly.
  auto now = uiNow();
  double seconds = palette.last_tick == std::chrono::steady_clock::time_point() ? 0.0 : std::min(0.1, std::chrono::duration<double>(now - palette.last_tick).count());
  palette.last_tick = now;
  palette.window.setSmooth(getPlane().smoothScroll() && !styles.reducedMotion());
  palette.window.tick(seconds);
  palette.window.firstVisible(list_rows);
  // The panel under the rows, which are a plane of their own over it.
  set(styles.window_fg_color, styles.picker_bg_color);
  for (int i = 0; i < list_rows; i++) plane.putstr(i, 0, blank);
  if (count == 0) {
    set(quiet, styles.picker_bg_color);
    plane.putstr(0, 1, Utf8::truncateToWidth(palette.unrecognised ? std::string("The palette does not recognise the chord in this row") : palette.given.empty() ? std::string("No note to build a chord on")
                                                                                                                                      : palette.tenor           ? std::string("The note has no fifth in the scale")
                                                                                                                                                                : fmt::format("No chord of {} notes contains these notes", palette.size),
                                             cols - 2));
  }
  if (!palette_list_plane_) {
    palette_list_plane_ = getPlane().createChild();
    palette_list_plane_->setElevation(palette_plane_->elevation());
    palette_list_plane_->setCastsShadow(false);
  }
  auto & body = *palette_list_plane_;
  placeChild(body, palette.top - pos_y, 0);
  body.resize(list_rows, cols - 1);
  body.setScrollOffset(palette.window.fraction(), 0);
  body.erase();
  body.moveToTop();
  auto set_body = [&](const Color & fg, const Color & bg) {
    body.setFgColor(fg);
    body.setBgColor(bg);
  };
  int drawn = count == 0 ? 0 : list_rows + (palette.window.smooth() ? 1 : 0);
  for (int i = 0; i < drawn && palette.window.firstShown() + i < count; i++) {
    int index = palette.window.firstShown() + i;
    bool selected = index == palette.selected;
    bool pressed = index == palette.window.pressed();
    if (pressed) set_body(styles.window_accent_fg_color, styles.row_pressed_bg_color);
    else if (selected) set_body(styles.highlight_fg_color, styles.highlight_bg_color);
    else set_body(styles.window_fg_color, styles.picker_bg_color);
    body.putstr(i, 0, blank.substr(0, blank.size() - 1));
    // Two columns in the display's proportional face: the chord's name, then its notes by name.
    auto & line = palette.lines[static_cast<size_t>(index)];
    const cellui::TextStyle column{cellui::TextFont::PROPORTIONAL, cellui::TextOverflow::ELLIPSIS, cellui::kPlainFace, cellui::TextAlign::LEFT};
    body.putText(i, 1, std::min(name_width, cols - 3), line.name, column);
    if (name_width + 4 < cols) body.putText(i, name_width + 3, cols - name_width - 5, palette.spelled[static_cast<size_t>(index)], column);
  }
  cellui::drawScrollbar(plane, 0, cols - 1, list_rows, count, list_rows, palette.window.shown(), styles.picker_bg_color, quiet, styles.window_accent_fg_color);
  // The size and the keys, on the surface the list is raised from.
  set(styles.window_accent_fg_color, styles.picker_bg_color);
  plane.putstr(list_rows, 0, blank);
  auto title = palette.tenor ? std::string("Tenor") : fmt::format("Chord: {} notes", palette.size);
  plane.putstr(list_rows, 1, Utf8::truncateToWidth(title, cols - 2), cellui::kBoldFace);
  const std::string hint = "Up/Down choose  Enter accept  " + bindingFor("keyboard-quit") + " cancel";
  int hint_width = Utf8::displayWidth(hint);
  if (Utf8::displayWidth(title) + hint_width + 4 <= cols) {
    set(quiet, styles.picker_bg_color);
    plane.putstr(list_rows, cols - 1 - hint_width, hint);
  }
}

void PatternEditor::pageChordPalette(int direction) {
  auto & palette = chord_palette_;
  int count = static_cast<int>(palette.lines.size());
  if (!palette.open || count == 0) return;
  int page = std::max(1, palette.list_rows - 1);
  int selected = std::clamp(palette.selected + direction * page, 0, count - 1);
  if (selected == palette.selected) return;
  palette.selected = selected;
  writePaletteChord();
}

bool PatternEditor::inChordPalette(int row, int col) const {
  auto & palette = chord_palette_;
  return palette.open && palette.panel_rows > 0 && row >= palette.top && row < palette.top + palette.panel_rows && col >= palette.left &&
         col < palette.left + palette.panel_cols;
}

int PatternEditor::chordPaletteLineAt(int row, int col) const {
  auto & palette = chord_palette_;
  int line = row - palette.top;
  if (!inChordPalette(row, col) || line < 0 || line >= palette.list_rows) return -1;
  int index = palette.window.indexAt(line);
  return index >= 0 && index < static_cast<int>(palette.lines.size()) ? index : -1;
}

// A line is chosen by the release of the left button over it after a press on a line, shown pressed and following the
// pointer meanwhile; the rest of the panel is inert, and a press off the panel accepts the chord as it always has.
bool PatternEditor::chordPaletteMouseDown(const cellui::MouseDown & e) {
  auto & palette = chord_palette_;
  if (!inChordPalette(e.row, e.col)) return false;
  int index = chordPaletteLineAt(e.row, e.col);
  palette.pressing = true;
  palette.press_on_line = index >= 0;
  palette.window.setPressed(index);
  force_full_redraw_ = true;
  return true;
}

bool PatternEditor::chordPaletteMouseMove(const cellui::MouseMove & e) {
  auto & palette = chord_palette_;
  if (!palette.open || !palette.pressing) return false;
  if (palette.press_on_line) palette.window.setPressed(chordPaletteLineAt(e.row, e.col));
  force_full_redraw_ = true;
  return true;
}

bool PatternEditor::chordPaletteMouseUp(const cellui::MouseUp & e) {
  auto & palette = chord_palette_;
  if (!palette.open || !palette.pressing) return false;
  int index = chordPaletteLineAt(e.row, e.col);
  bool chosen = palette.press_on_line && index >= 0;
  palette.pressing = false;
  palette.window.setPressed(-1);
  if (chosen) {
    palette.selected = index;
    writePaletteChord();
    closeChordPalette(true);
  }
  force_full_redraw_ = true;
  return true;
}

// Over the panel the wheel browses the chords without choosing: the selection stays where it is, out of view if need be.
bool PatternEditor::chordPaletteWheel(const cellui::Wheel & e) {
  auto & palette = chord_palette_;
  if (!inChordPalette(e.row, e.col) || e.dy == 0) return false;
  palette.window.scroll(e.dy > 0 ? -1 : 1, palette.list_rows);
  force_full_redraw_ = true;
  return true;
}
