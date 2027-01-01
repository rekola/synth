#include "Glyphs.h"
#include "ClipGrid.h"
#include "ContextMenu.h"

#include "ClipCard.h"
#include "LevelMeter.h"
#include "TrackNameEdit.h"
#include "ScenePatternSource.h"

#include "../playback/InputEvent.h"
#include <cellui/KeyStroke.h>
#include "StyleProvider.h"
#include "../Controller.h"
#include "../model/Song.h"
#include "../state/LiveTrackInfo.h"
#include "../model/ArrangementOps.h"
#include "../model/PatternBlockOps.h"
#include "../model/LeafTrack.h"
#include "../model/Clip.h"
#include "../model/SendFader.h"
#include "../model/SongStructure.h"
#include "../util/FloatText.h"
#include "../util/Utf8.h"

#include <cellui/Dial.h>
#include <cellui/Gauge.h>

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <memory>
#include <fmt/format.h>

using namespace std;

namespace {

const LeafTrack *
asLeafTrack(const Song & song, int track_id) {
  return dynamic_cast<const LeafTrack *>(song.getMasterTrack().getChildByInternalId(track_id));
}

// A group whose tracks are folded out of the grid.
bool isFolded(const Song & song, int track_id) {
  auto track = song.getMasterTrack().getChildByInternalId(track_id);
  return track && track->getType() == TrackType::GROUP && track->isCollapsed();
}

// Where a clip slot's background sits between its dark and bright state
// color right now (0..1): playing and recording pulse smoothly, queued
// states flash on and off - the terminal's stand-in for the Launchpad's own
// hardware-animated pulse/flash.
float statePulse(ClipHighlight state, bool reduced_motion, std::chrono::steady_clock::time_point at) {
  // With motion off the slot holds a steady shade: full for running, half for
  // queued, whose glyph already tells them apart.
  if (reduced_motion) {
    switch (state) {
      case ClipHighlight::PLAYING:
      case ClipHighlight::RECORDING:
        return 1.0f;
      case ClipHighlight::QUEUED:
      case ClipHighlight::RECORD_QUEUED:
      case ClipHighlight::RECORD_STOPPING:
        return 0.5f;
      default:
        return 0.0f;
    }
  }
  using Clock = std::chrono::steady_clock;
  auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(at.time_since_epoch()).count();
  switch (state) {
  case ClipHighlight::PLAYING:
  case ClipHighlight::RECORDING: {
    float phase = static_cast<float>(ms % 1000) / 1000.0f;
    return 0.5f - 0.5f * std::cos(phase * 6.2831853f);
  }
  case ClipHighlight::QUEUED:
  case ClipHighlight::RECORD_QUEUED:
  case ClipHighlight::RECORD_STOPPING:
    return (ms / 250) % 2 == 0 ? 1.0f : 0.0f;
  default: return 0.0f;
  }
}

// A header's trailing " ◆IMS": taken over by Live View (a double-width
// glyph), Monitor, Mute, Solo.
constexpr int kHeaderFlagsWidth = 5;
}

ClipGrid::ClipGrid(cellui::Plane & parent) : UIElement(parent) {
  setName("clip-grid");
  getPlane().setDebugLabel("clip-grid");  // existing visual diagnostics
  getPlane().setMouseCursor(cellui::MouseCursor::POINTER);
  auto handled = [](bool taken) { return taken ? cellui::Handled::yes : cellui::Handled::no; };
  connections_.push_back(on<cellui::KeyDown>([this, handled](const cellui::KeyDown & e, cellui::EventContext &) { return handled(keyDown(e)); }));
  connections_.push_back(on<cellui::KeyUp>([this, handled](const cellui::KeyUp & e, cellui::EventContext &) { return handled(keyUp(e)); }));
  connections_.push_back(on<cellui::MouseDown>([this, handled](const cellui::MouseDown & e, cellui::EventContext &) { return handled(mouseDown(e)); }));
  connections_.push_back(on<cellui::MouseMove>([this, handled](const cellui::MouseMove & e, cellui::EventContext &) { return handled(mouseMove(e)); }));
  connections_.push_back(on<cellui::MouseUp>([this, handled](const cellui::MouseUp & e, cellui::EventContext &) { return handled(mouseUp(e)); }));
  connections_.push_back(on<cellui::DragOver>([this, handled](const cellui::DragOver & e, cellui::EventContext &) { return handled(dragOver(e)); }));
  connections_.push_back(on<cellui::DragLeave>([this](const cellui::DragLeave &, cellui::EventContext &) {
    if (drop_target_ || track_drop_target_) drag_version_++;
    drop_target_.reset();
    track_drop_target_.reset();
    return cellui::Handled::yes;
  }));
  connections_.push_back(on<cellui::Drop>([this, handled](const cellui::Drop & e, cellui::EventContext &) { return handled(drop(e)); }));
  connections_.push_back(on<cellui::DragMove>([this](const cellui::DragMove & e, cellui::EventContext &) {
    if (ghost_) {
      ghost_->setAccepted(e.accepted);
      ghost_->moveTo(e.y, e.x);
    }
    if (drag_copy_ != e.mods.ctrl) {
      drag_copy_ = e.mods.ctrl;
      drag_version_++;
    }
    return cellui::Handled::yes;
  }));
  connections_.push_back(on<cellui::DragEnd>([this](const cellui::DragEnd &, cellui::EventContext &) {
    ghost_.reset();
    drag_source_.reset();
    drop_target_.reset();
    track_drag_source_.reset();
    track_drop_target_.reset();
    drag_candidate_.reset();
    drag_copy_ = false;
    drag_version_++;
    return cellui::Handled::yes;
  }));
  // The dial under the pointer shows it.
  connections_.push_back(on<cellui::MouseMove>([this](const cellui::MouseMove & e, cellui::EventContext &) {
    for (auto & [key, dial] : dials_) dial->setHover(dial->contains(e.row, e.col));
    return cellui::Handled::no;
  }));
  connections_.push_back(on<cellui::Leave>([this](const cellui::Leave &, cellui::EventContext &) {
    for (auto & [key, dial] : dials_) dial->setHover(false);
    return cellui::Handled::no;
  }));
  connections_.push_back(on<cellui::Wheel>([this, handled](const cellui::Wheel & e, cellui::EventContext &) { return handled(wheel(e)); }));
  // Mute/Solo apply to the cursor's own column (a per-track state, not
  // tied to any particular row), same as the 'l' loop toggle stays a
  // manual keyDown() branch below rather than a command - there's
  // nothing else in this app either binding is likely to collide with.
  commands_.define(cellui::Command{"rename"}, [this]() { startRename(); });
  commands_.define(cellui::Command{"rename-track"}, [this]() {
    const Song & song = getController().getSong();
    startTrackRename(song, song.getClipColumnIds());
  });
  commands_.define(cellui::Command{"toggle-mute"}, [this]() {
    if (auto id = getCursorTrackId(); id >= 0) toggleColumn(id, false);
  });
  commands_.define(cellui::Command{"cycle-monitor"}, [this]() {
    if (auto id = getCursorTrackId(); id >= 0 && !refusedOnGroup(id)) getController().cycleTrackMonitor(id);
  });
  commands_.define(cellui::Command{"toggle-solo"}, [this]() {
    if (auto id = getCursorTrackId(); id >= 0) toggleColumn(id, true);
  });
  // Folds a group's tracks out of the grid; on a track's own column, what it does in the pattern editor.
  commands_.define(cellui::Command{"toggle-track-collapse"}, [this]() {
    if (auto id = getCursorTrackId(); id >= 0) getController().toggleTrackCollapsed(id);
  });
  keymap_.bind(cellui::KeymapProfile::TERMINAL, cellui::KeyStroke::pack('c', true, false, true, false), cellui::Command{"toggle-track-collapse"});
  // 'm'/'s' are this view's own shortcuts; backslash/Ctrl-backslash match
  // PatternEditor's own toggle-mute/toggle-solo bindings, so either works
  // regardless of which of the two views is currently focused.
  keymap_.bind(cellui::KeyStroke::pack('m', false, false, false, false), cellui::Command{"toggle-mute"});
  keymap_.bind(cellui::KeyStroke::pack('s', false, false, false, false), cellui::Command{"toggle-solo"});
  keymap_.bind(cellui::KeyStroke::pack('i', false, false, false, false), cellui::Command{"cycle-monitor"});
  keymap_.bind(cellui::KeyStroke::pack('\\', false, false, false, false), cellui::Command{"toggle-mute"});
  keymap_.bind(cellui::KeyStroke::pack('\\', true, false, false, false), cellui::Command{"toggle-solo"});

  // The slot under the cursor, when it's a clip row on a real track.
  auto cursor_slot = [this]() -> std::optional<std::pair<int, int>> {
    if (rowKindFor(cursor_row_) != RowKind::CLIP) return std::nullopt;
    auto track_ids = getController().getSong().getClipColumnIds();
    if (cursor_track_index_ < 0 || cursor_track_index_ >= static_cast<int>(track_ids.size())) return std::nullopt;
    if (refusedOnGroup(track_ids[static_cast<size_t>(cursor_track_index_)])) return std::nullopt;
    // A CLIP row's own physical offset doubles as its clip-list index.
    return std::make_pair(track_ids[static_cast<size_t>(cursor_track_index_)], physicalFor(cursor_row_));
  };
  auto copy_clip = [this, cursor_slot]() {
    auto slot = cursor_slot();
    if (!slot) return false;
    auto & song = getController().getSong();
    auto clips = song.getClips(slot->first);
    if (slot->second < 0 || slot->second >= static_cast<int>(clips.size()) || clips[static_cast<size_t>(slot->second)].isEmpty()) return false;
    clip_clipboard_ = clips[static_cast<size_t>(slot->second)].toClip();
    auto track = song.getMasterTrack().getChildByInternalId(slot->first);
    clip_clipboard_track_type_ = track ? static_cast<int>(track->getType()) : -1;
    clip_clipboard_tuning_ = track ? song.getTuningForTrack(*track) : song.getTuning();
    return true;
  };
  // Copies the clip under the cursor into the clipboard.
  commands_.define(cellui::Command{"kill-ring-save"}, [this, copy_clip]() {
    getController().log(copy_clip() ? "Copied clip" : "No clip to copy");
  });
  // Cuts the clip under the cursor into the clipboard and removes it from
  // its slot; on an empty slot it removes the slot's stop button instead,
  // which isn't clip content and never reaches the clipboard. Del,
  // Backspace and Ctrl-K are bound too - the same keys this app treats as
  // "remove what's at the cursor" elsewhere.
  commands_.define(cellui::Command{"kill-region"}, [this, cursor_slot, copy_clip]() {
    auto slot = cursor_slot();
    if (!slot) return;
    copy_clip();
    getController().getClipPlayer().deleteClip(slot->first, slot->second);
  });
  // Pastes the clipboard's clip into the slot under the cursor as an
  // independent copy, overwriting what is there. Copying a clip and
  // yanking it onto the slot below is how a clip is duplicated.
  commands_.define(cellui::Command{"yank"}, [this, cursor_slot]() {
    auto slot = cursor_slot();
    if (!slot) return;
    if (!clip_clipboard_) {
      getController().log("Nothing to yank");
      return;
    }
    auto & song = getController().getSong();
    auto track = song.getMasterTrack().getChildByInternalId(slot->first);
    if (!track || static_cast<int>(track->getType()) != clip_clipboard_track_type_) {
      getController().log("Yank: that clip came from a different kind of track");
      return;
    }
    // A clip from a song in another tuning moves to it by pitch.
    auto clip = *clip_clipboard_;
    auto tuning = song.getTuningForTrack(*track);
    if (tuning != clip_clipboard_tuning_) convertClipTuning(clip, clip_clipboard_tuning_, tuning);
    placeClipCopy(song, slot->first, slot->second, std::move(clip));
  });
  // Snaps the notes of the clip under the cursor to the nearest row.
  commands_.define(cellui::Command{"quantize-clip"}, [this]() {
    if (rowKindFor(cursor_row_) != RowKind::CLIP) return;
    auto & song = getController().getSong();
    auto track_ids = song.getClipColumnIds();
    if (cursor_track_index_ < 0 || cursor_track_index_ >= static_cast<int>(track_ids.size())) return;
    if (refusedOnGroup(track_ids[static_cast<size_t>(cursor_track_index_)])) return;
    auto done = quantizeClip(song, track_ids[static_cast<size_t>(cursor_track_index_)], physicalFor(cursor_row_));
    getController().log(done ? "Quantised clip" : "Quantise: nothing to quantise there");
  });
  // Stops the cursor track's clips on the next bar, leaving the other tracks.
  commands_.define(cellui::Command{"stop-track-clips"}, [this]() {
    auto track_ids = getController().getSong().getClipColumnIds();
    if (cursor_track_index_ < 0 || cursor_track_index_ >= static_cast<int>(track_ids.size())) return;
    for (auto id : getController().getSong().getPlayableTrackIdsUnder(track_ids[static_cast<size_t>(cursor_track_index_)])) getController().getClipPlayer().stopTrack(id);
  });
  // Adds or removes the stop button of the empty slot under the cursor -
  // a no-op on a slot with a clip, same as kill-region on an empty one.
  commands_.define(cellui::Command{"toggle-stop-button"}, [this]() {
    if (rowKindFor(cursor_row_) != RowKind::CLIP) return;
    auto & song = getController().getSong();
    auto track_ids = song.getClipColumnIds();
    if (cursor_track_index_ < 0 || cursor_track_index_ >= static_cast<int>(track_ids.size())) return;
    auto track_id = track_ids[static_cast<size_t>(cursor_track_index_)];
    if (refusedOnGroup(track_id)) return;
    auto clip_row = physicalFor(cursor_row_);
    auto clips = song.getClips(track_id);
    if (clip_row < 0 || (static_cast<size_t>(clip_row) < clips.size() && !clips[static_cast<size_t>(clip_row)].isEmpty())) return;
    Song::Edit edit(song, "toggle stop button");
    auto slot = song.ensureClipAt(track_id, clip_row);
    slot.setStopButton(!slot.hasStopButton());
  });
  // Del, Backspace, and Ctrl-K all reach it - the same three keys this
  // app already treats as "delete something at the cursor" elsewhere
  // (Backspace/Del clearing note content, Ctrl-K placing a stop instance,
  // both in PatternEditor; ArrangementGrid's own Backspace doing the
  // same) - rather than a dedicated modifier shortcut of its own.
  keymap_.bind(cellui::KeyStroke::pack(Key::Delete, false, false, false, false), cellui::Command{"kill-region"});
  keymap_.bind(cellui::KeyStroke::pack(Key::Backspace, false, false, false, false), cellui::Command{"kill-region"});
  keymap_.bind(cellui::KeyStroke::pack('k', true, false, false, false), cellui::Command{"kill-region"});
  // Cut, copy and paste: the terminal keymap's shortcuts, the usual
  // desktop ones elsewhere.
  keymap_.bind(cellui::KeymapProfile::TERMINAL, cellui::KeyStroke::pack('w', true, false, false, false), cellui::Command{"kill-region"});
  keymap_.bind(cellui::KeymapProfile::TERMINAL, cellui::KeyStroke::pack('w', false, true, false, false), cellui::Command{"kill-ring-save"});
  keymap_.bind(cellui::KeymapProfile::TERMINAL, cellui::KeyStroke::pack('y', true, false, false, false), cellui::Command{"yank"});
  keymap_.bind(cellui::KeymapProfile::DESKTOP, cellui::KeyStroke::pack('x', true, false, false, false), cellui::Command{"kill-region"});
  keymap_.bind(cellui::KeymapProfile::DESKTOP, cellui::KeyStroke::pack('c', true, false, false, false), cellui::Command{"kill-ring-save"});
  keymap_.bind(cellui::KeymapProfile::DESKTOP, cellui::KeyStroke::pack('v', true, false, false, false), cellui::Command{"yank"});
  // The terminal shortcut is InteractiveUI's: its C-c prefix is global, so a widget's
  // own C-c sequence would never be reached.
  keymap_.bind(cellui::KeymapProfile::DESKTOP, cellui::KeyStroke::pack('r', true, false, false, false), cellui::Command{"rename"});
  keymap_.bind(cellui::KeymapProfile::DESKTOP, cellui::KeyStroke::pack('u', true, false, false, false), cellui::Command{"quantize-clip"});
  keymap_.bind(cellui::KeymapProfile::DESKTOP, cellui::KeyStroke::pack('e', true, false, false, false), cellui::Command{"toggle-stop-button"});
  keymap_.bind(cellui::KeymapProfile::DESKTOP, cellui::KeyStroke::pack(Key::Enter, true, false, false, false), cellui::Command{"stop-track-clips"});
  assertCommandBindingsValid();
}

int
ClipGrid::clipRowCount() const {
  return ScenePatternSource::sceneCount(getController().getSong());
}

ClipGrid::RowKind
ClipGrid::rowKindFor(int logical_row) const {
  if (logical_row == 0) return RowKind::HEADER;
  if (logical_row <= clipRowCount()) return RowKind::CLIP;
  if (logical_row == clipRowCount() + 1) return RowKind::SENDS;
  if (logical_row == clipRowCount() + 2) return RowKind::MAIN;
  return RowKind::DIRECTION;
}

int
ClipGrid::physicalFor(int logical_row) const {
  auto clip_rows = clipRowCount();
  if (logical_row <= 0) return -1;
  if (logical_row <= clip_rows) return logical_row - 1;
  if (logical_row == clip_rows + 1) return clip_rows + kSendsBottom;
  if (logical_row == clip_rows + 2) return clip_rows + kMainBottom;
  return clip_rows + kDirectionValue;
}

void ClipGrid::ensureCursorVisible(int visible_rows, int visible_cols, int view_cols, int num_tracks) {
  // Column num_tracks is the master's, the last one.
  auto num_columns = num_tracks + 1;
  cursor_track_index_ = clamp(cursor_track_index_, 0, num_tracks);
  cursor_row_ = clamp(cursor_row_, 1, logicalRowCount() - 1); // never the header row

  const int pitch = kColWidth + 1;
  const int max_x = max(0, num_columns * pitch - max(view_cols, visible_cols * pitch));
  scroll_x_ = clamp(scroll_x_, 0, max_x);
  scroll_row_ = clamp(scroll_row_, 0, max(0, physicalRowCount() - visible_rows));
  if (view_detached_) return; // the mouse wheel scrolled away from the cursor

  // The cursor's column is kept whole in view.
  if (cursor_track_index_ * pitch < scroll_x_) scroll_x_ = cursor_track_index_ * pitch;
  if (visible_cols > 0 && cursor_track_index_ * pitch + kColWidth > scroll_x_ + view_cols) scroll_x_ = cursor_track_index_ * pitch + kColWidth - view_cols;
  scroll_x_ = clamp(scroll_x_, 0, max_x);

  auto cursor_physical = physicalFor(cursor_row_);
  if (cursor_physical < scroll_row_) scroll_row_ = cursor_physical;
  if (visible_rows > 0 && cursor_physical >= scroll_row_ + visible_rows) scroll_row_ = cursor_physical - visible_rows + 1;
  scroll_row_ = clamp(scroll_row_, 0, max(0, physicalRowCount() - visible_rows));
}

void
ClipGrid::startClipRename(const Song & song, const std::vector<int> & track_ids) {
  if (inline_editor_.isOpen()) return;
  if (rowKindFor(cursor_row_) != RowKind::CLIP) return; // not on a clip row at all
  if (cursor_track_index_ < 0 || cursor_track_index_ >= static_cast<int>(track_ids.size())) return;
  auto track_id = track_ids[static_cast<size_t>(cursor_track_index_)];
  auto clips = song.getClips(track_id);
  auto clip_row = physicalFor(cursor_row_); // a CLIP row's own physical offset doubles as its clip-list index
  // Same content-aware "an empty filler reads as no clip here" reasoning
  // as kill-region above - nothing to give a name to yet.
  if (clip_row < 0 || static_cast<size_t>(clip_row) >= clips.size() || clips[static_cast<size_t>(clip_row)].isEmpty()) return; // no clip here to rename

  auto physical_row = clip_row - scroll_row_ + 1; // +1 for the header row
  auto [ rows, cols ] = getDim();
  if (physical_row < 0 || physical_row >= rows) return; // off-screen - shouldn't happen given ensureCursorVisible(), a cosmetic nuisance if it ever does
  auto col_x = columnX(cursor_track_index_);
  if (col_x < 0) return; // column itself scrolled off - same defensive case

  // The editable span is the name only: the leading marker, two-cell play and clip
  // number are structural, and the trailing loop/edited icons stay too,
  // matching render()'s layout. As with a track name, the span gets a barely
  // darkened track color behind white text.
  auto clip = clips[static_cast<size_t>(clip_row)];
  bool is_edited_clip = track_clip_source_ && track_clip_source_(track_id) == clip_row;
  auto trailing = std::max(2, 2 * ((is_edited_clip ? 1 : 0) + (clip.isLooping() ? 1 : 0)));
  auto prefix_width = 3 + static_cast<int>(std::to_string(clip_row + 1).size()) + 1; // marker + two-cell play + "N "
  auto name_area_end = kColWidth - trailing;
  auto edit_width = std::max(name_area_end - prefix_width, 1);

  SongStructure structure(song);
  cellui::InlineEditor::Field field;
  field.row = physical_row;
  field.col = col_x + std::min(prefix_width, kColWidth - 1);
  field.width = edit_width;
  field.initial_text = clip.getName();
  field.text_color = synthStyles().clip_text_color;
  field.backdrop = structure.getBaselineInfo(track_id).getColor(synthStyles().tracks).blend(0.05f, Color(0, 0, 0));
  renaming_track_id_.reset();
  inline_editor_.open(field, [this, track_id, clip_row](std::string text) {
    auto & target_song = getController().getSong();
    auto target_clips = target_song.getClips(track_id);
    if (static_cast<size_t>(clip_row) < target_clips.size()) {
      Song::Edit edit(target_song, "rename clip");
      target_clips[static_cast<size_t>(clip_row)].setName(std::move(text));
    }
  });
}

void ClipGrid::startSceneRename() {
  if (inline_editor_.isOpen()) return;
  auto scene = physicalFor(cursor_row_);
  auto row = scene - scroll_row_ + 1; // +1 for the header row
  auto column_x = columnX(cursor_track_index_);
  if (row < 1 || row >= getDim().first || column_x < 0) return;

  // The editable span follows the launch button and ends with the column;
  // longer text scrolls in it. Typing "90 BPM" or "3/4" sets the scene's
  // tempo or time signature (shown at the right of the slot), "0 BPM" or
  // "0/4" clears it; a name without one leaves it alone.
  cellui::InlineEditor::Field field;
  field.row = row;
  field.col = column_x + 3;
  field.width = max(1, min(kColWidth - 3, getDim().second - field.col));
  field.initial_text = getController().getSong().getSceneName(scene);
  renaming_track_id_.reset();
  inline_editor_.open(field, [this, scene](std::string text) {
    auto & target_song = getController().getSong();
    Song::Edit edit(target_song, "edit scene");
    target_song.setSceneFromText(scene, text);
  });
}

void
ClipGrid::startTrackRename(const Song & song, const std::vector<int> & track_ids) {
  if (inline_editor_.isOpen()) return;
  if (cursor_track_index_ < 0 || cursor_track_index_ >= static_cast<int>(track_ids.size())) return;
  auto track_id = track_ids[static_cast<size_t>(cursor_track_index_)];
  auto * track = song.getMasterTrack().getChildByInternalId(track_id);
  if (!track) return;

  auto col_x = columnX(cursor_track_index_);
  if (col_x < 0) return; // column itself scrolled off

  // The field covers the name in the header's label, after the chip and the
  // "T<N> " prefix; render() draws the same label.
  SongStructure structure(song);
  const int chip_width = 1;
  auto name_area_width = kColWidth - kHeaderFlagsWidth - chip_width;
  auto field = track_name_edit::field(synthStyles(), structure.getBaselineInfo(track_id), track->getName(), 0, col_x + chip_width, name_area_width);
  if (song.isGroupTrack(track_id)) { // no number before the name
    field.col = col_x + chip_width;
    field.width = name_area_width;
  }
  renaming_track_id_ = track_id;
  inline_editor_.open(field, [this, track_id](std::string text) {
    auto & target_song = getController().getSong();
    if (target_song.getMasterTrack().getChildByInternalId(track_id)) {
      Song::Edit edit(target_song, "rename track");
      target_song.editTrack(track_id, [&](Track & target) { target.setName(std::move(text)); });
    }
  });
}

void
ClipGrid::activateCell(const Song & song, const std::vector<int> & track_ids) {
  auto num_tracks = static_cast<int>(track_ids.size());
  // A clip row acts exactly like a Launchpad Live View pad press
  // landing on that same cell (ClipPlayer::triggerClip(), via
  // trigger_callback_ - see setTriggerCallback()'s own comment) - an empty
  // row stops/cancels whatever the track is doing, the same as pressing an
  // unassigned pad would, so it's called unconditionally on any CLIP row
  // rather than only a populated one.
  auto kind = rowKindFor(cursor_row_);
  if (cursor_track_index_ == num_tracks) {
    // The master column: a clip row launches that scene, the Sends and Main
    // dials edit the master's sends (Main is the song's volume), the last
    // row stops every track.
    if (kind == RowKind::CLIP && scene_callback_) {
      scene_callback_(physicalFor(cursor_row_));
    } else if (kind == RowKind::SENDS || kind == RowKind::MAIN) {
      if (auto * dial = cursorDial()) dial->startEdit();
    } else if (kind == RowKind::DIRECTION && stop_all_callback_) {
      stop_all_callback_();
    }
    return;
  }
  if (cursor_track_index_ < 0 || cursor_track_index_ > num_tracks) return;
  if (kind == RowKind::SENDS || kind == RowKind::MAIN) {
    if (auto * dial = cursorDial()) dial->startEdit();
  } else if (kind == RowKind::CLIP && trigger_callback_) {
    trigger_callback_(track_ids[static_cast<size_t>(cursor_track_index_)], physicalFor(cursor_row_));
  } else if (kind == RowKind::DIRECTION) {
    startDirectionEdit(track_ids[static_cast<size_t>(cursor_track_index_)]);
  }
}

void ClipGrid::startDirectionEdit(int track_id) {
  if (inline_editor_.isOpen()) return;
  auto leaf = asLeafTrack(getController().getSong(), track_id);
  if (!leaf) return;                                     // a group has no position
  auto row = physicalFor(cursor_row_) - scroll_row_ + 1; // +1 for the header row
  auto col = columnX(cursor_track_index_) + cursor_direction_ * kDirectionFieldWidth;
  if (row < 1 || row >= getDim().first || col < 0) return;

  const int which = cursor_direction_;
  cellui::InlineEditor::Field field;
  field.row = row;
  field.col = col;
  field.width = kDirectionFieldWidth;
  field.initial_text = float_text::format(which == 0 ? leaf->getAzimuth() : which == 1 ? leaf->getElevation()
                                                                                       : leaf->getDistance());
  field.replace_on_type = true;
  renaming_track_id_.reset();
  inline_editor_.open(field, [this, track_id, which, before = field.initial_text](const std::string & text) {
    if (text == before) return; // a finer value than the row shows stays as it is
    const char * begin = text.data();
    const char * end = begin + text.size();
    while (begin != end && (*begin == ' ' || *begin == '+')) begin++;
    float value = 0.0f;
    if (std::from_chars(begin, end, value).ec != std::errc() || !std::isfinite(value)) {
      if (!text.empty()) getController().log("Not a number: " + text);
      return;
    }
    // Rounded to what the row shows.
    auto & controller = getController();
    if (which == 0)
      controller.setTrackAzimuth(track_id, std::remainder(std::round(value), 360.0f) + 0.0f);
    else if (which == 1)
      controller.setTrackElevation(track_id, std::clamp(std::round(value), -90.0f, 90.0f));
    else
      controller.setTrackDistance(track_id, std::clamp(std::round(value * 10.0f) / 10.0f, 0.0f, 100.0f));
  });
}

ClipGrid::Pressed
ClipGrid::hitTest(int screen_y, int screen_x, int num_tracks) const {
  Pressed hit;
  auto [pos_y, pos_x] = screenPosition();
  auto [ rows, cols ] = getDim();
  auto y = screen_y - pos_y, x = screen_x - pos_x;
  if (y < 0 || y >= rows || x < 0 || x >= cols) return hit;
  auto cell = contentCell(x);
  auto column = cell / (kColWidth + 1);
  if (cell % (kColWidth + 1) == kColWidth || column > num_tracks) return hit; // a divider, or past the last column

  auto clip_rows = clipRowCount();
  hit.column = column;
  if (y == 0) {
    hit.physical = -1;
    hit.launch = cell % (kColWidth + 1) == 1; // a group's fold mark
    return hit;
  }
  auto physical = rowAtCell(y - 1);
  if (physical < clip_rows) {
    hit.logical_row = physical + 1;
    hit.launch = cell % (kColWidth + 1) < 3; // marker and two-cell launch control
  } else if (physical == clip_rows + kTrackStatus && column < num_tracks && cell % (kColWidth + 1) < 3) {
    hit.launch = true; // the stop button, in the slots' launch cells
    hit.physical = physical;
  } else if (physical >= clip_rows + kSendsTop && physical <= clip_rows + kSendsBottom) {
    // Anywhere in the group picks a dial: the left half is A's, the rest B's.
    hit.logical_row = clip_rows + 1;
    hit.send = cell % (kColWidth + 1) < kDialX + kDialStride ? 0 : 1;
    physical = clip_rows + kSendsBottom;
  } else if (physical >= clip_rows + kMainTop && physical <= clip_rows + kMainBottom) {
    hit.logical_row = clip_rows + 2;
    physical = clip_rows + kMainBottom;
  } else if (physical == clip_rows + kDirectionValue) {
    hit.logical_row = clip_rows + 3;
    if (column < num_tracks) hit.send = std::min(cell % (kColWidth + 1) / kDirectionFieldWidth, kDirectionFields - 1);
  }
  if (hit.logical_row > 0) hit.physical = physical;
  return hit;
}

cellui::Plane & ClipGrid::body() {
  if (!body_plane_) body_plane_ = getPlane().createChild();
  return *body_plane_;
}

cellui::Plane & ClipGrid::header() {
  if (!header_plane_) header_plane_ = getPlane().createChild();
  return *header_plane_;
}

cellui::Dial & ClipGrid::dialAt(int track_id, int send) {
  auto key = (static_cast<uint64_t>(track_id) << 2) | static_cast<uint64_t>(send);
  auto & slot = dials_[key];
  if (!slot) {
    cellui::DialSpec spec;
    spec.letter = send == 0 ? "M" : send == 1 ? "A"
                                              : "B";
    spec.min = kSendArcBottomDb;
    spec.max = 0.0f;
    spec.step = kSendStepDb;
    spec.off = kSendOffDb;
    spec.drag_per_row = kSendStepDb;
    spec.wheel_step = kSendStepDb;
    spec.typed_min = kSendOffDb;
    spec.typed_max = 0.0f;
    slot = std::make_unique<cellui::Dial>(body(), spec);
    slot->setId((uint64_t{1} << 32) | key);
    auto * dial = slot.get();
    dial->on_change = [this, track_id, send](float db) {
      auto & controller = getController();
      if (send == 0)
        controller.setTrackSendMain(track_id, db);
      else if (send == 1)
        controller.setTrackSendA(track_id, db);
      else
        controller.setTrackSendB(track_id, db);
    };
    // A whole drag is one step of undo.
    dial->on_turn_begin = [this] { getController().getSong().document().beginGroup("turn dial"); };
    dial->on_turn_end = [this] { getController().getSong().document().endGroup(); };
    dial->on_click = [this, track_id, send] { selectDial(track_id, send); };
  }
  return *slot;
}

void ClipGrid::setCursorTrack(int track_id) {
  const Song & song = getController().getSong();
  auto columns = song.getClipColumnIds();
  if (track_id == song.getMasterTrack().getInternalId()) {
    cursor_track_index_ = static_cast<int>(columns.size());
    return;
  }
  auto it = std::find(columns.begin(), columns.end(), track_id);
  // A track folded away is stood for by its group.
  if (it == columns.end()) {
    it = std::find_if(columns.begin(), columns.end(), [&](int id) {
      return isFolded(song, id) && song.getMasterTrack().getChildByInternalId(id)->getChildByInternalId(track_id);
    });
  }
  if (it != columns.end()) cursor_track_index_ = static_cast<int>(it - columns.begin());
}

int ClipGrid::getCursorTrackId() const {
  auto columns = getController().getSong().getClipColumnIds();
  return cursor_track_index_ >= 0 && cursor_track_index_ < static_cast<int>(columns.size()) ? columns[static_cast<size_t>(cursor_track_index_)] : -1;
}

void ClipGrid::selectColumn(int track_id) {
  if (getController().getSong().isGroupTrack(track_id) && group_callback_)
    group_callback_(track_id);
  else if (!getController().refusesSelection(track_id))
    getController().getSong().setCurrentTrackId(track_id);
}

bool ClipGrid::refusedOnGroup(int track_id) {
  if (!getController().getSong().isGroupTrack(track_id)) return false;
  getController().log("A group holds no clips: move into one of its tracks");
  return true;
}

void ClipGrid::toggleColumn(int track_id, bool solo) {
  auto & song = getController().getSong();
  auto ids = song.getPlayableTrackIdsUnder(track_id);
  auto on = [&](int id) {
    auto leaf = asLeafTrack(song, id);
    return leaf && (solo ? leaf->isSolo() : leaf->isMuted());
  };
  const bool all = std::all_of(ids.begin(), ids.end(), on);
  Song::Edit edit(song, solo ? "toggle solo" : "toggle mute", Song::Edit::Kind::STRUCTURE, Song::Edit::Origin::SYNC);
  for (auto id : ids) {
    if (on(id) != all) continue;
    if (solo)
      getController().toggleTrackSolo(id);
    else
      getController().toggleTrackMuted(id);
  }
  if (solo)
    getController().log(all ? "Solo off" : "Solo on");
  else
    getController().log(all ? "Unmuted" : "Muted");
}

// Puts the cursor on a dial, the way a click on any cell does.
void ClipGrid::selectDial(int track_id, int send) {
  const Song & song = getController().getSong();
  auto track_ids = song.getClipColumnIds();
  auto num_tracks = static_cast<int>(track_ids.size());
  int column = num_tracks; // the master's
  for (int i = 0; i < num_tracks; i++) {
    if (track_ids[static_cast<size_t>(i)] == track_id) column = i;
  }
  cursor_track_index_ = column;
  cursor_send_ = std::max(0, send - 1);
  cursor_row_ = clipRowCount() + (send == 0 ? 2 : 1);
  view_detached_ = false;
  if (column < num_tracks) selectColumn(track_id);
}

// The dial under the cursor, if it is on one.
cellui::Dial * ClipGrid::cursorDial() {
  auto kind = rowKindFor(cursor_row_);
  if (kind != RowKind::SENDS && kind != RowKind::MAIN) return nullptr;
  const Song & song = getController().getSong();
  auto track_ids = song.getClipColumnIds();
  auto num_tracks = static_cast<int>(track_ids.size());
  if (cursor_track_index_ < 0 || cursor_track_index_ > num_tracks) return nullptr;
  auto track_id = cursor_track_index_ < num_tracks ? track_ids[static_cast<size_t>(cursor_track_index_)] : song.getMasterTrack().getInternalId();
  if (song.isGroupTrack(track_id)) return nullptr;
  return &dialAt(track_id, kind == RowKind::MAIN ? 0 : cursor_send_ + 1);
}

bool ClipGrid::isDialEditing() const {
  for (auto & [key, dial] : dials_) {
    if (dial->isEditing()) return true;
  }
  return false;
}

// The mouse for the dials: one being dragged gets all of it, wherever the
// pointer is; any other takes a press or the wheel over it.
bool ClipGrid::dialPress(float y, int row, int col, bool shift) {
  for (auto & [key, dial] : dials_) {
    if (dial->isDragging()) {
      dial->press(y, row, col, shift);
      return true;
    }
  }
  for (auto & [key, dial] : dials_) {
    if (dial->press(y, row, col, shift)) {
      return true;
    }
  }
  return false;
}

bool ClipGrid::dialRelease() {
  for (auto & [key, dial] : dials_) {
    if (dial->isDragging()) {
      dial->release();
      return true;
    }
  }
  return false;
}

bool ClipGrid::dialWheel(int row, int col, bool up, bool shift) {
  for (auto & [key, dial] : dials_) {
    if (dial->wheel(row, col, up, shift)) return true;
  }
  return false;
}

bool ClipGrid::handleMouse(int row, int col, float fy, bool shift, bool release) {
  const Song & song = getController().getSong(); // see keyDown()'s own comment on why const
  auto track_ids = song.getClipColumnIds();
  auto num_tracks = static_cast<int>(track_ids.size());
  auto target = hitTest(row, col, num_tracks);

  // A dial takes its own presses, drags and releases.
  if (release ? dialRelease() : dialPress(fy, row, col, shift)) {
    pressed_ = Pressed();
    return true;
  }

  // A press, and each drag while held (another press), shows the cell under
  // the mouse as pressed; the release picks it.
  if (!release) {
    auto [pos_y, pos_x] = screenPosition();
    auto [ rows, cols ] = getDim();
    auto y = row - pos_y, x = col - pos_x;
    if (y < 0 || y >= rows || x < 0 || x >= cols) return false;
    pressed_ = target;
    return true;
  }
  auto pressed = pressed_;
  pressed_ = Pressed();
  // Only what was shown pressed - a terminal that doesn't report drags
  // never moved it here.
  if (target.column < 0 || target != pressed) return true;

  // A stop leaves the selection, and so where live notes go, alone.
  if (isStopButton(target)) {
    for (auto id : song.getPlayableTrackIdsUnder(track_ids[static_cast<size_t>(target.column)])) getController().getClipPlayer().stopTrack(id);
    return true;
  }

  cursor_track_index_ = target.column;
  if (target.logical_row == 0) { // the header, or a label/divider row: selects the track and leaves the cursor its row
    if (target.column < num_tracks) {
      const auto track_id = track_ids[static_cast<size_t>(target.column)];
      selectColumn(track_id);
      if (song.isGroupTrack(track_id) && target.launch && target.physical == -1) getController().toggleTrackCollapsed(track_id);
    } else if (target.physical == -1 && group_callback_) {
      group_callback_(song.getMasterTrack().getInternalId());
    }
    return true;
  }
  cursor_row_ = target.logical_row;
  if (rowKindFor(cursor_row_) == RowKind::DIRECTION)
    cursor_direction_ = std::max(0, target.send);
  else
    cursor_send_ = std::max(0, target.send); // meaningful on the Sends row only
  view_detached_ = false;
  if (target.column < num_tracks) selectColumn(track_ids[static_cast<size_t>(target.column)]);

  // The dials' groups only take the cursor; the dials open their own editors.
  auto kind = rowKindFor(cursor_row_);
  if (kind == RowKind::CLIP && cursor_track_index_ < num_tracks && !target.launch) {
    auto track_id = track_ids[static_cast<size_t>(cursor_track_index_)];
    if (song.isGroupTrack(track_id)) return true;
    int slot = physicalFor(cursor_row_);
    auto clip = song.getClips(track_id)[static_cast<size_t>(slot)];
    if (select_callback_ && clip && !clip.isEmpty()) select_callback_(track_id, slot);
  } else if (kind != RowKind::SENDS && kind != RowKind::MAIN) {
    activateCell(song, track_ids);
  }
  return true;
}

// Renames the clip under the cursor, or the track when there's no clip there
// (the cursor never sits on the header row itself); on the master column's
// scene slot, the scene.
void ClipGrid::startRename() {
  const Song & song = getController().getSong();
  auto track_ids = song.getClipColumnIds();
  auto num_tracks = static_cast<int>(track_ids.size());
  if (cursor_track_index_ == num_tracks && rowKindFor(cursor_row_) == RowKind::CLIP) {
    startSceneRename();
    return;
  }
  auto clip_index = getCursorClipIndex();
  bool on_clip = false;
  if (clip_index >= 0 && cursor_track_index_ >= 0 && cursor_track_index_ < num_tracks) {
    auto clips = song.getClips(track_ids[static_cast<size_t>(cursor_track_index_)]);
    on_clip = clip_index < static_cast<int>(clips.size()) && !clips[static_cast<size_t>(clip_index)].isEmpty();
  }
  if (on_clip)
    startClipRename(song, track_ids);
  else
    startTrackRename(song, track_ids);
}

// The editors: a rename or a dial being typed into takes every key.
bool ClipGrid::keyUp(const cellui::KeyUp &) { return isReaderActive(); }

void ClipGrid::putButtonGlyph(cellui::Plane & plane, int y, int x, const char * glyph) {
  plane.putText(y, x + 1, 2, glyph, cellui::TextStyle{cellui::TextFont::PROPORTIONAL, cellui::TextOverflow::CLIP, cellui::TextFace{}, cellui::TextAlign::CENTER});
}

// The body of a clip slot: the icon text, the name in the display's own face
// (in a window a proportional one) cut to `label_cols`, and the loop and
// edited icons packed against the right edge.
void ClipGrid::putClipSlot(cellui::Plane & plane, int y, int x, const string & text, const string & label, int label_cols,
                           bool looping, bool edited, Color fg, Color bg) {
  plane.setFgColor(fg);
  plane.setBgColor(bg);
  plane.putstr(y, x, string(static_cast<size_t>(kColWidth), ' ')); // opaque row background first
  plane.putstr(y, x, text.substr(0, 1));
  // Match the WIDE Spinner arrow: a centered proportional triangle in a
  // two-cell button. The first cell is the edit-focus marker, while the
  // following two are the launch/stop control; the name follows directly.
  if (text.size() > 1) {
    const bool stop = text[1] == 'S';
    putButtonGlyph(plane, y, x, stop ? glyph::kStop : glyph::kPlay);
  }
  if (!label.empty() && x + 3 >= 0) plane.putText(y, x + 3, label_cols, label, cellui::TextStyle{cellui::TextFont::PROPORTIONAL, cellui::TextOverflow::ELLIPSIS, cellui::TextFace{500}});
  if (looping) plane.putstr(y, x + kColWidth - 2, glyph::kLoop);
  if (edited) plane.putstr(y, x + kColWidth - (looping ? 4 : 2), glyph::kEdited);
}

std::optional<std::pair<int, int>> ClipGrid::clipSlotAt(int row, int col) const {
  auto num_tracks = static_cast<int>(getController().getSong().getClipColumnIds().size());
  auto hit = hitTest(row, col, num_tracks);
  if (hit.column < 0 || hit.column >= num_tracks || hit.logical_row <= 0 || rowKindFor(hit.logical_row) != RowKind::CLIP) return std::nullopt;
  return std::make_pair(hit.column, hit.physical);
}

// A clip only lands on a track of the kind it came from (note values mean
// different things under different tunings, audio only fits audio).
bool ClipGrid::canHold(int track_id, int track_type) const {
  return trackHoldsKind(getController().getSong(), track_id, track_type);
}

// The clip under the press is picked up: a ghost follows the pointer and its
// slot shows empty until the drag ends.
void ClipGrid::startClipDrag(const cellui::MouseMove & e) {
  if (!drag_candidate_) return;
  auto candidate = *drag_candidate_;
  drag_candidate_.reset();
  if (candidate.clip_index < 0) {
    startTrackDrag(candidate, e);
    return;
  }
  auto & song = getController().getSong();
  auto track_ids = song.getClipColumnIds();
  if (candidate.track_index >= static_cast<int>(track_ids.size())) return;
  auto track_id = track_ids[static_cast<size_t>(candidate.track_index)];
  auto clips = song.getClips(track_id);
  if (candidate.clip_index >= static_cast<int>(clips.size()) || clips[static_cast<size_t>(candidate.clip_index)].isEmpty()) return;
  auto track = song.getMasterTrack().getChildByInternalId(track_id);
  ClipDrag drag{track_id, candidate.clip_index, track ? static_cast<int>(track->getType()) : -1, clips[static_cast<size_t>(candidate.clip_index)].toClip()};
  auto name = std::to_string(candidate.clip_index + 1);
  if (!drag.clip.getName().empty()) name += " " + drag.clip.getName();
  bool looping = drag.clip.isLooping();
  SongStructure structure(song);
  auto & styles = synthStyles();
  Color track_color = structure.getBaselineInfo(track_id).getColor(styles.tracks);
  // Where in the slot the pointer took hold of it.
  auto cell = contentCell(e.col - screenPosition().second);
  float grab_x = static_cast<float>(cell % (kColWidth + 1)) + (e.x - static_cast<float>(e.col));
  float grab_y = e.y - static_cast<float>(e.row);
  // The grid hands the pointer to the session: its own press is over. A
  // display without drag and drop refuses, and the press stays a click.
  if (postToRoot(cellui::StartDrag{this, cellui::DragPayload{"clip", std::move(drag)}}) != cellui::Handled::yes) return;
  pressed_ = Pressed();
  drag_source_ = std::make_pair(candidate.track_index, candidate.clip_index);
  drag_label_ = name;
  drag_looping_ = looping;
  drag_copy_ = e.mods.ctrl;
  drag_version_++;
  ghost_ = std::make_unique<cellui::DragGhost>(overlayParent(), 1, kColWidth, grab_y, grab_x, [name, looping, track_color](cellui::Plane & plane, int y, int x, bool) {
    // The same wherever it is; the pointer says whether it can land.
    clip_card::lift(plane, plane.getStyles());
    putClipSlot(plane, y, x, " P", name, kColWidth - 3 - std::max(2, looping ? 2 : 0), looping, false, ::synthStyles(plane).clip_text_color, track_color);
  });
  ghost_->moveTo(e.y, e.x);
}

// The header's text: the track's number and its name, if it has one.
std::string ClipGrid::trackLabel(int track_id, bool editing) const {
  auto & song = getController().getSong();
  SongStructure structure(song);
  auto track = song.getMasterTrack().getChildByInternalId(track_id);
  if (song.isGroupTrack(track_id)) return editing ? "" : track->getName().empty() ? "Group"
                                                                                  : track->getName();
  auto leaf = dynamic_cast<const LeafTrack *>(track);
  return track_name_edit::label(structure.getBaselineInfo(track_id).color_ordinal_, leaf ? leaf->getName() : std::string(), editing);
}

// A track picked up by its header: a ghost of the header follows the pointer,
// and the header it was lifted from shows dim.
void ClipGrid::startTrackDrag(const DragCandidate & candidate, const cellui::MouseMove & e) {
  auto track_ids = getController().getSong().getClipColumnIds();
  if (candidate.track_index >= static_cast<int>(track_ids.size())) return;
  auto track_id = track_ids[static_cast<size_t>(candidate.track_index)];
  auto label = trackLabel(track_id);
  auto & styles = synthStyles();
  SongStructure structure(getController().getSong());
  auto under = getController().getSong().getPlayableTrackIdsUnder(track_id);
  Color chip = styles.trackChipColor(structure.getBaselineInfo(under.empty() ? track_id : under.front()).color_ordinal_);
  auto cell = contentCell(e.col - screenPosition().second);
  float grab_x = static_cast<float>(cell % (kColWidth + 1)) + (e.x - static_cast<float>(e.col));
  float grab_y = e.y - static_cast<float>(e.row);
  if (postToRoot(cellui::StartDrag{this, cellui::DragPayload{"track", TrackDrag{track_id}}}) != cellui::Handled::yes) return;
  pressed_ = Pressed();
  track_drag_source_ = candidate.track_index;
  drag_version_++;
  ghost_ = std::make_unique<cellui::DragGhost>(overlayParent(), 1, kColWidth, grab_y, grab_x, [label, chip](cellui::Plane & plane, int y, int x, bool) {
    auto & st = ::synthStyles(plane);
    const int chip_width = 1;
    plane.setLift(st.theme.elevation.card);
    plane.setFgColor(st.window_accent_fg_color);
    plane.setBgColor(st.heading_bg_color);
    plane.putstr(y, x, std::string(static_cast<size_t>(kColWidth), ' '));
    plane.putText(y, x + chip_width, kColWidth - chip_width, label, cellui::TextStyle{cellui::TextFont::PROPORTIONAL, cellui::TextOverflow::ELLIPSIS});
    if (chip_width > 0) {
      plane.setFgColor(chip);
      plane.putstr(y, x, glyph::kLeftHalfBlock);
    }
  });
  ghost_->moveTo(e.y, e.x);
}

// Any cell of a track's column takes the dragged track, if it is its sibling.
bool ClipGrid::trackDragOver(const cellui::DragOver & e) {
  auto * drag = e.payload.get<TrackDrag>();
  auto & song = getController().getSong();
  auto track_ids = song.getClipColumnIds();
  auto hit = hitTest(e.row, e.col, static_cast<int>(track_ids.size()));
  bool accepted = drag && hit.column >= 0 && hit.column < static_cast<int>(track_ids.size()) &&
                  song.canMoveTrack(drag->track_id, track_ids[static_cast<size_t>(hit.column)]);
  std::optional<int> target;
  if (accepted && !(track_drag_source_ && *track_drag_source_ == hit.column)) target = hit.column;
  if (target != track_drop_target_) {
    track_drop_target_ = target;
    drag_version_++;
  }
  return accepted;
}

// The dragged track takes the place of the one under the pointer, and stays the current one.
bool ClipGrid::trackDrop(const cellui::Drop & e) {
  auto * drag = e.payload.get<TrackDrag>();
  auto & song = getController().getSong();
  auto track_ids = song.getClipColumnIds();
  auto hit = hitTest(e.row, e.col, static_cast<int>(track_ids.size()));
  if (!drag || hit.column < 0 || hit.column >= static_cast<int>(track_ids.size())) return false;
  auto onto = track_ids[static_cast<size_t>(hit.column)];
  if (!song.canMoveTrack(drag->track_id, onto)) return false;
  if (onto == drag->track_id) { // a click whose pointer moved a little
    selectColumn(onto);
    return true;
  }
  song.moveTrack(drag->track_id, onto);
  song.setCurrentTrackId(drag->track_id);
  getController().log("Moved track");
  return true;
}

bool ClipGrid::dragOver(const cellui::DragOver & e) {
  if (e.payload.get<TrackDrag>()) return trackDragOver(e);
  auto * drag = e.payload.get<ClipDrag>();
  if (!drag) return false;
  auto slot = clipSlotAt(e.row, e.col);
  std::optional<std::pair<int, int>> target;
  bool accepted = false;
  if (slot) {
    auto track_ids = getController().getSong().getClipColumnIds();
    // Its own slot is a candidate like any other; dropping there does nothing.
    accepted = canHold(track_ids[static_cast<size_t>(slot->first)], drag->track_type);
    if (accepted) target = slot;
  }
  if (target != drop_target_) {
    drop_target_ = target;
    drag_version_++;
  }
  return accepted;
}

// Moves the clip to the slot (Ctrl copies it), as a yank of what a kill would
// have taken: whatever is at the slot goes, and a moved clip's slot empties
// the way a kill empties it.
bool ClipGrid::drop(const cellui::Drop & e) {
  if (e.payload.get<TrackDrag>()) return trackDrop(e);
  auto * drag = e.payload.get<ClipDrag>();
  auto slot = clipSlotAt(e.row, e.col);
  if (!drag || !slot) return false;
  auto & song = getController().getSong();
  auto track_ids = song.getClipColumnIds();
  auto target_track = track_ids[static_cast<size_t>(slot->first)];
  if (!canHold(target_track, drag->track_type)) return false;
  if (target_track == drag->track_id && slot->second == drag->clip_index) return true;
  Song::Edit edit(song, e.mods.ctrl ? "copy clip" : "move clip");
  placeClipCopy(song, target_track, slot->second, drag->clip);
  if (!e.mods.ctrl) getController().getClipPlayer().deleteClip(drag->track_id, drag->clip_index);
  getController().log(e.mods.ctrl ? "Copied clip" : "Moved clip");
  return true;
}

bool ClipGrid::openContextMenu(const cellui::MouseDown & e) {
  if (inline_editor_.isOpen() || isDialEditing()) return true;
  const Song & song = getController().getSong();
  auto track_ids = song.getClipColumnIds();
  auto num_tracks = static_cast<int>(track_ids.size());
  auto target = hitTest(e.row, e.col, num_tracks);
  if (target.column < 0 || target.column >= num_tracks) return false; // the master column has none
  const bool header = target.logical_row == 0;
  if (!header && rowKindFor(target.logical_row) != RowKind::CLIP) return false;
  // The cell under the pointer is the one the menu is about.
  cursor_track_index_ = target.column;
  if (!header) cursor_row_ = target.logical_row;
  view_detached_ = false;
  auto track_id = track_ids[static_cast<size_t>(target.column)];
  selectColumn(track_id);

  OpenContextMenu menu;
  menu.row = e.row;
  menu.col = e.col;
  using Item = ContextMenuItem;
  if (getController().getSong().isGroupTrack(track_id)) {
    if (header)
      menu.items = {Item::named(isFolded(song, track_id) ? "Unfold Group" : "Fold Group", "toggle-track-collapse"), Item::line(), Item::named("Mute", "toggle-mute"), Item::named("Solo", "toggle-solo"), Item::named("Arm for Recording", "toggle-record-arm"), Item::line(), Item::named("Rename Track...", "rename-track"), Item::named("Stop Track Clips", "stop-track-clips")};
    else
      menu.items = {{"Launch", [this] { activateCell(getController().getSong(), getController().getSong().getClipColumnIds()); }},
                    Item::named("Stop Track Clips", "stop-track-clips")};
  } else if (header) {
    menu.items = {Item::named("Monitor", "cycle-monitor"), Item::named("Mute", "toggle-mute"), Item::named("Solo", "toggle-solo"), Item::named("Arm for Recording", "toggle-record-arm"),
                  Item::line(), Item::named("Rename Track...", "rename-track"), Item::named("Stop Track Clips", "stop-track-clips")};
  } else {
    auto clip_index = physicalFor(target.logical_row);
    auto clips = song.getClips(track_id);
    bool populated = clip_index >= 0 && clip_index < static_cast<int>(clips.size()) && !clips[static_cast<size_t>(clip_index)].isEmpty();
    if (populated) {
      menu.items = {{"Launch", [this] { activateCell(getController().getSong(), getController().getSong().getClipColumnIds()); }},
                    Item::named("Stop Track Clips", "stop-track-clips"),
                    Item::line(),
                    Item::named("Clip Properties...", "clip-properties"),
                    Item::named("Double Clip Length", "double-clip-length"),
                    Item::named("Halve Clip Length", "halve-clip-length"),
                    Item::named("Rename Clip...", "rename"),
                    Item::named("Quantize Clip", "quantize-clip"),
                    Item::named("Humanize Clip", "humanize-clip"),
                    Item::named("Duplicate to Next Empty Slot", "duplicate"),
                    Item::named("Arm for Recording", "toggle-record-arm"),
                    Item::line(),
                    Item::named("Cut", "kill-region"),
                    Item::named("Copy", "kill-ring-save"),
                    Item::named("Paste", "yank"),
                    {"Delete Clip", [this, track_id, clip_index] { getController().getClipPlayer().deleteClip(track_id, clip_index); }}};
    } else {
      menu.items = {Item::named("Paste", "yank"), Item::named("Toggle Stop Button", "toggle-stop-button"), Item::named("Arm for Recording", "toggle-record-arm")};
    }
  }
  postToRoot(std::move(menu));
  return true;
}

bool ClipGrid::mouseDown(const cellui::MouseDown & e) {
  if (e.button == 3) return openContextMenu(e);
  if (e.button != 1) return false;
  if (inline_editor_.isOpen()) return true;
  for (auto & [key, dial] : dials_) {
    if (!dial->isEditing()) continue;
    // A click anywhere else closes the editor (and then does what it would).
    if (dial->contains(e.row, e.col)) return true;
    dial->cancelEdit();
  }
  bool taken = handleMouse(e.row, e.col, e.y, e.mods.shift, false);
  // A press on a clip may turn into a drag.
  drag_candidate_.reset();
  if (taken) {
    auto num_tracks = static_cast<int>(getController().getSong().getClipColumnIds().size());
    auto hit = hitTest(e.row, e.col, num_tracks);
    if (hit.column >= 0 && hit.column < num_tracks && hit.physical == -1) {
      drag_candidate_ = DragCandidate{hit.column, -1, e.y, e.x};
    } else if (auto slot = clipSlotAt(e.row, e.col)) {
      auto track_ids = getController().getSong().getClipColumnIds();
      auto clips = getController().getSong().getClips(track_ids[static_cast<size_t>(slot->first)]);
      if (slot->second < static_cast<int>(clips.size()) && !clips[static_cast<size_t>(slot->second)].isEmpty())
        drag_candidate_ = DragCandidate{slot->first, slot->second, e.y, e.x};
    }
  }
  return taken;
}

// The pointer moving with the button held: the pressed cell follows it.
bool ClipGrid::mouseMove(const cellui::MouseMove & e) {
  if (!(e.buttons & 1)) return false;
  if (inline_editor_.isOpen() || isDialEditing()) return true;
  if (drag_candidate_ && cellui::dragStarted(drag_candidate_->y, drag_candidate_->x, e.y, e.x)) {
    startClipDrag(e);
    if (ghost_) return true;
  }
  return handleMouse(e.row, e.col, e.y, e.mods.shift, false);
}

bool ClipGrid::mouseUp(const cellui::MouseUp & e) {
  if (e.button != 1) return false;
  drag_candidate_.reset();
  if (inline_editor_.isOpen()) return true;
  if (isDialEditing()) return true;
  return handleMouse(e.row, e.col, e.y, e.mods.shift, true);
}

// The mouse wheel scrolls the view (Shift: tracks), not the cursor, until
// the cursor next moves; over a dial the vertical wheel turns it.
bool ClipGrid::wheel(const cellui::Wheel & e) {
  if (inline_editor_.isOpen() || isDialEditing()) return true;
  bool sideways = e.dx != 0;
  if (!sideways && dialWheel(e.row, e.col, e.dy > 0, e.mods.shift)) return true;
  int direction = sideways ? (e.dx > 0 ? 1 : -1) : (e.dy > 0 ? -1 : 1);
  if (sideways || e.mods.shift)
    scroll_x_ += direction * wheel_acceleration_x_.step(kWheelCells, e, uiNow());
  else
    scroll_row_ += direction * wheel_acceleration_.step(kWheelRows, e, uiNow());
  view_detached_ = true;
  return true;
}

bool ClipGrid::keyDown(const cellui::KeyDown & e) {
  // const - Song::getClips() has a non-const overload that inserts an
  // empty entry for a track that doesn't have one yet (needed for actual
  // mutation elsewhere, e.g. ArrangementOps.cpp); most of this method
  // only reads, so binding const here keeps every getClips() call below
  // side-effect free regardless of which overload it'd otherwise resolve
  // to. The two branches that actually write (a clip rename commit, the
  // loop toggle) each fetch their own non-const reference locally instead
  // of widening this one.
  const Song & song = getController().getSong();
  auto track_ids = song.getClipColumnIds();
  auto num_tracks = static_cast<int>(track_ids.size());

  // While a rename editor is open it owns every key.
  if (inline_editor_.key(e)) return true;
  for (auto & [key, dial] : dials_) {
    if (dial->isEditing()) return dial->key(e.key, e.mods);
  }

  if (dispatchCommand(e.key, e.mods)) return true;

  // Navigation, plus the manual (non-command) part of this widget's own
  // input handling: Enter (clip focus toggle, on a clip row),
  // 'l' (toggle its own loop flag) - Mute/
  // Solo are dispatchCommand()'s job now, handled above via this
  // constructor's own toggle-mute/toggle-solo bindings.
  if (e.key == Key::Up)
    cursor_row_--;
  else if (e.key == Key::Down)
    cursor_row_++;
  else if (e.key == Key::Left || e.key == Key::Right) {
    int step = e.key == Key::Left ? -1 : 1;
    bool on_sends = rowKindFor(cursor_row_) == RowKind::SENDS;
    bool on_direction = rowKindFor(cursor_row_) == RowKind::DIRECTION && cursor_track_index_ >= 0 && cursor_track_index_ < num_tracks &&
                        asLeafTrack(song, track_ids[static_cast<size_t>(cursor_track_index_)]);
    // On the Sends row the two dials are stops of their own, on the Direction
    // row its fields: Left and Right walk through them, then on into the next column.
    if (on_sends && cursor_send_ + step >= 0 && cursor_send_ + step <= 1)
      cursor_send_ += step;
    else if (on_direction && cursor_direction_ + step >= 0 && cursor_direction_ + step < kDirectionFields)
      cursor_direction_ += step;
    else if (cursor_track_index_ + step >= 0 && cursor_track_index_ + step <= num_tracks) {
      cursor_track_index_ += step;
      cursor_send_ = step > 0 ? 0 : 1;
      cursor_direction_ = step > 0 ? 0 : kDirectionFields - 1;
    }
  } else if (e.key == Key::PageUp)
    cursor_row_ -= getDim().first;
  else if (e.key == Key::PageDown)
    cursor_row_ += getDim().first;
  else if (e.key == 'l' && !e.mods.ctrl && !e.mods.alt) {
    // Loop toggle - only meaningful on a clip row that actually has a
    // clip; a no-op (but still consumed) anywhere else.
    if (rowKindFor(cursor_row_) == RowKind::CLIP && cursor_track_index_ >= 0 && cursor_track_index_ < num_tracks) {
      auto track_id = track_ids[static_cast<size_t>(cursor_track_index_)];
      auto clips = song.getClips(track_id);
      auto clip_row = physicalFor(cursor_row_); // a CLIP row's own physical offset doubles as its clip-list index
      if (clip_row >= 0 && static_cast<size_t>(clip_row) < clips.size() && !clips[static_cast<size_t>(clip_row)].isEmpty()) {
        auto & mutable_song = getController().getSong(); // non-const - this branch genuinely writes
        auto clip = mutable_song.getClips(track_id)[static_cast<size_t>(clip_row)];
        Song::Edit edit(mutable_song, "toggle clip loop");
        clip.setLooping(!clip.isLooping());
      }
    }
    return true;
  } else if (e.key == Key::Enter) {
    activateCell(song, track_ids);
    return true;
  } else
    return false;

  cursor_track_index_ = clamp(cursor_track_index_, 0, num_tracks); // num_tracks: the master column
  cursor_row_ = clamp(cursor_row_, 1, logicalRowCount() - 1); // never the header row

  // Song::getCurrentTrackId() sync - see PatternEditor::render()'s own
  // equivalent for why this matters (a command like merge-clip-to-
  // background needs to find the right track regardless of which widget
  // actually moved the cursor last).
  if (cursor_track_index_ >= 0 && cursor_track_index_ < num_tracks) {
    selectColumn(track_ids[static_cast<size_t>(cursor_track_index_)]);
  }

  return true;
}

bool
ClipGrid::render(const StyleProvider & styles, bool refresh, bool focused) {
  // The cursor shows only while the window has the focus.
  focused = focused && styles.window_focused;
  // Losing the focus closes a dial's editor.
  if (!focused) {
    for (auto & [key, dial] : dials_) dial->cancelEdit();
  }
  const Song & song = getController().getSong(); // see keyDown()'s own comment on why const
  auto track_ids = song.getClipColumnIds();
  auto num_tracks = static_cast<int>(track_ids.size());

  auto [ rows, cols ] = getDim();
  if (rows < 2 || cols < 1) return false;

  auto visible_rows = max(0, rows - 1); // row 0 is the header, never scrolled
  auto visible_cols = max(0, cols) / (kColWidth + 1); // whole columns, what the cursor is kept within

  // A moved cursor reattaches a view the mouse wheel detached.
  if (view_detached_ && (cursor_track_index_ != current_cursor_track_index_ || cursor_row_ != current_cursor_row_)) view_detached_ = false;
  ensureCursorVisible(visible_rows, visible_cols, max(0, cols), num_tracks);

  // The rows below the header scroll by parts of a row where the display can.
  row_axis_.setSmooth(getPlane().smoothScroll() && !styles.reducedMotion());
  row_axis_.setExtent(physicalRowCount(), visible_rows);
  row_axis_.scrollTo(scroll_row_);
  {
    auto tick_now = uiNow();
    scroll_dt_ = std::min(0.1, std::chrono::duration<double>(tick_now - last_scroll_tick_).count());
    row_axis_.tick(scroll_dt_);
    last_scroll_tick_ = tick_now;
  }
  first_row_ = row_axis_.firstShown();

  // The columns scroll sideways by cells, by parts of one too.
  const int pitch = kColWidth + 1;
  col_axis_.setSmooth(getPlane().smoothScroll() && !styles.reducedMotion());
  col_axis_.setExtent((num_tracks + 1) * pitch, max(0, cols));
  col_axis_.scrollTo(scroll_x_);
  col_axis_.tick(scroll_dt_);
  first_col_ = col_axis_.firstShown() / pitch;
  col_shift_ = col_axis_.firstShown() - first_col_ * pitch;
  // Columns drawn: a last one cut off by either edge too, so the whole width fills.
  const int drawn_cols = (max(0, cols) + col_shift_ + (col_axis_.smooth() ? 1 : 0) + kColWidth) / pitch;
  // One row more than fits, for the plane to shift into view.
  const int drawn_rows = visible_rows + (row_axis_.smooth() ? 1 : 0);

  // Which clip (if any) is currently focused for editing - shown as a
  // marker on its own row below, independent of cursor position. Read
  // once here (not per-cell) since it's the same value for every column.
  auto focused_clip_id = getController().getFocusedClip();

  // How focused the grid is, eased: the cursor fades in and out with it.
  focus_ = fades_.value(0, focused ? 1.0f : 0.0f, !styles.reducedMotion(), uiNow());
  // One more frame after it ends draws the final state.
  bool fading = fades_.active(uiNow()) || focus_fade_drawn_;
  focus_fade_drawn_ = fades_.active(uiNow());
  fades_.sweep();
  auto new_version = song.getMajorVersion();
  bool editor_redraw = inline_editor_.consumeRedrawRequest();
  // What the dials show: pressed or not, and what is being typed.
  uint64_t dials_state = 0;
  for (auto & [key, dial] : dials_) dials_state += dial->version() + (dial->isPressed() ? 1u << 20 : 0u);
  bool dials_changed = dials_state != current_dials_state_;
  current_dials_state_ = dials_state;
  auto clip_rows = clipRowCount();
  // The tracks of each column, a group's being those it holds.
  std::vector<std::vector<int>> under;
  for (auto id : track_ids) under.push_back(song.getPlayableTrackIdsUnder(id));
  auto clipState = [&](int track_index, int clip_row) {
    if (!clip_state_source_ || track_index >= num_tracks || clip_row >= clip_rows) return ClipHighlight::NONE;
    auto id = track_ids[static_cast<size_t>(track_index)];
    return song.isGroupTrack(id) ? groupClipState(under[static_cast<size_t>(track_index)], clip_row, clip_state_source_) : clip_state_source_(id, clip_row);
  };
  auto sceneState = [&](int clip_row) {
    if (!clip_state_source_ || clip_row >= clip_rows) return ClipHighlight::NONE;
    return combinedClipState(song.getPlayableTrackIds(), clip_row, clip_state_source_);
  };
  auto master_id = song.getMasterTrack().getInternalId();
  // The track (or, past the last track, the master) a column index shows.
  auto columnTrackId = [&](int column) { return column < num_tracks ? track_ids[static_cast<size_t>(column)] : master_id; };
  std::vector<ClipHighlight> clip_states;
  for (auto vc = 0; vc < drawn_cols && first_col_ + vc <= num_tracks; vc++) {
    auto column = first_col_ + vc;
    for (auto vr = 0; vr < drawn_rows; vr++) {
      clip_states.push_back(column < num_tracks ? clipState(column, first_row_ + vr) : sceneState(first_row_ + vr));
    }
  }
  std::vector<int> track_clips;
  for (auto track_id : track_ids) track_clips.push_back(track_clip_source_ ? track_clip_source_(track_id) : -1);
  bool clip_states_changed = clip_states != current_clip_states_ || track_clips != current_track_clips_;
  current_clip_states_ = std::move(clip_states);
  current_track_clips_ = std::move(track_clips);

  // The track status, while its row is in view.
  std::vector<TrackStatus> track_status;
  if (first_row_ <= clip_rows + kTrackStatus && clip_rows + kTrackStatus < first_row_ + drawn_rows) {
    for (auto column = first_col_; column < min(num_tracks, first_col_ + drawn_cols); column++) track_status.push_back(trackStatus(columnTrackId(column)));
  }
  bool track_status_changed = track_status != current_track_status_;
  current_track_status_ = std::move(track_status);

  // The meters, in steps of what they can draw (negative while clipping) - only a change they
  // could show redraws.
  auto & playback_info = getController().getPlaybackInfo();
  auto now = uiNow();
  auto elapsed = std::chrono::duration<float>(now - last_meter_update_).count();
  auto meter_dt = std::min(elapsed, 0.25f);
  last_meter_update_ = now;
  std::vector<int> meter_steps;
  const int meter_levels = charts_ ? charts_->sparklineSteps(body(), kMeterRows) : 1;
  for (auto vc = 0; vc < drawn_cols && first_col_ + vc <= num_tracks; vc++) {
    auto track_id = columnTrackId(first_col_ + vc);
    auto & track_info = playback_info.getTrackInfo(track_id);
    auto & meter = meters_[track_id];
    bool sampled = meter_intervals_ && meter_intervals_->hasReading(track_id);
    auto reading = sampled ? meter_intervals_->reading(track_id) : level_meter::IntervalReading{
        level_meter::fraction(track_info.getMeterValue()), level_meter::fraction(track_info.getMeterValue()), track_info.isClipping()};
    if (direct_meters_) {
      meter.fraction = reading.level;
      meter.peak_fraction = reading.peak;
      meter.clip_lamp.update(reading.clipped, elapsed);
    } else {
      meter.fraction = level_meter::fraction(meter.ballistics.update(track_info.getMeterValue(), meter_dt));
      meter.peak_fraction = meter.peak_hold.update(meter.fraction, meter_dt);
      meter.clip_lamp.update(reading.clipped, meter_dt);
    }
    auto steps = meter.level_steps.update(meter.fraction, meter_levels);
    meter_steps.push_back(meter.clip_lamp.lit() ? -1 - steps : steps);
    meter_steps.push_back(meter.peak_steps.update(meter.peak_fraction, meter_levels));
  }
  bool meters_changed = meter_steps != current_meter_steps_;
  current_meter_steps_ = std::move(meter_steps);

  if (!refresh && !editor_redraw && !dials_changed && !clip_states_changed && !track_status_changed && !meters_changed && !fading && new_version == current_song_version_ &&
      cursor_track_index_ == current_cursor_track_index_ && cursor_row_ == current_cursor_row_ && cursor_send_ == current_cursor_send_ && cursor_direction_ == current_cursor_direction_ &&
      col_axis_.shown() == current_shown_col_ && row_axis_.shown() == current_shown_row_ &&
      focused == current_focused_ && focused_clip_id == current_focused_clip_id_ && pressed_ == current_pressed_ &&
      pressed_.physical == current_pressed_.physical && drag_version_ == current_drag_version_) {
    return false;
  }
  current_focused_clip_id_ = focused_clip_id;
  current_pressed_ = pressed_;
  current_drag_version_ = drag_version_;
  current_song_version_ = new_version;
  current_cursor_track_index_ = cursor_track_index_;
  current_cursor_row_ = cursor_row_;
  current_cursor_send_ = cursor_send_;
  current_cursor_direction_ = cursor_direction_;
  current_shown_col_ = col_axis_.shown();
  current_shown_row_ = row_axis_.shown();
  current_focused_ = focused;

  // The dials are placed again below; one that is not (scrolled out of view,
  // or past the last column) takes no input.
  for (auto & [key, dial] : dials_) dial->setClip(0, 0);

  setFgColor(styles.window_fg_color);
  setBgColor(styles.window_bg_color);
  erase();
  // erase() alone leaves this plane's own base cell showing through
  // wherever nothing below explicitly writes a cell (its own semi-
  // transparent debug base, cellui::Plane::createChild()) - this widget shares
  // its exact screen rect with pattern_editor_ (see UI::layout()), so
  // any such gap would show pattern_editor_'s last real content bleeding
  // through underneath rather than a plain blank. fill() (plain spaces,
  // the color just set) guarantees every cell in the plane is genuinely
  // opaque before anything more specific gets drawn over it - the same
  // reasoning ArrangementGrid's own per-column loop satisfies by simply
  // never leaving a column unwritten in the first place (it always draws
  // a blank/background glyph for an out-of-range column rather than
  // stopping early - see its own render()).
  fill();

  auto & body_plane = body();
  placeChild(body_plane, 1, 0);
  body_plane.resize(visible_rows, cols);
  body_plane.setScrollOffset(row_axis_.fraction(), col_axis_.fraction());
  body_plane.setFgColor(styles.window_fg_color);
  body_plane.setBgColor(styles.window_bg_color);
  body_plane.erase();
  for (auto i = 0; i < drawn_rows; i++) body_plane.putstr(i, 0, string(static_cast<size_t>(cols + 1), ' '));
  auto & header_plane = header();
  placeChild(header_plane, 0, 0);
  header_plane.resize(1, cols);
  header_plane.setScrollOffset(0, col_axis_.fraction());
  header_plane.setFgColor(styles.window_fg_color);
  header_plane.setBgColor(styles.window_bg_color);
  header_plane.erase();
  header_plane.putstr(0, 0, string(static_cast<size_t>(cols + 1), ' '));

  SongStructure structure(song);
  auto cursor_physical = physicalFor(cursor_row_);

  for (auto vc = 0; vc < drawn_cols; vc++) {
    auto track_index = first_col_ + vc;
    if (track_index == num_tracks) {
      renderMasterColumn(styles, vc * (kColWidth + 1) - col_shift_, drawn_rows, focus_ > 0.0f, num_tracks, sceneState);
      renderMeter(styles, vc * (kColWidth + 1) - col_shift_, drawn_rows, master_id);
      break;
    }
    if (track_index > num_tracks) break;
    auto track_id = track_ids[static_cast<size_t>(track_index)];
    auto x = vc * (kColWidth + 1) - col_shift_;
    auto * leaf = asLeafTrack(song, track_id);
    auto clips = song.getClips(track_id);
    const bool group = song.isGroupTrack(track_id);
    const auto & tracks = under[static_cast<size_t>(track_index)];
    // What a group's column shows of its tracks: all muted, all soloed, any taken over.
    auto all_of = [&](auto test) { return !tracks.empty() && std::all_of(tracks.begin(), tracks.end(), [&](int id) { auto l = asLeafTrack(song, id); return l && test(*l); }); };

    // Header (row 0, never part of the scrolled/cursor-addressable row
    // axis below) - the exact same "T<N> name" label PatternEditor's own
    // renderHeading() draws (N = color_ordinal_, not track_index - the
    // same stable-across-scroll count that also picks the track's own
    // identity color), T<N> prefix followed by the track's own
    // name, in the display's own face where it has one, then a trailing "MS" pair showing this track's own
    // Mute/Solo state (bright when on, dim otherwise - there's no
    // dedicated Mute/Solo row any more, see this class's own header
    // comment). Plain accent color for the name, like every other
    // non-clip cell in this column - the track's own identity color is
    // reserved for its clip cells alone.
    // With chips the track's colour is a half-cell slice at the left of the
    // header (StyleProvider::trackChipColor()).
    const int chip_width = 1;
    auto name_width = kColWidth - kHeaderFlagsWidth - chip_width;
    // -1 is the header row's own physical value (physicalFor()'s own
    // comment) - never a real physical_row inside the loop below, so this
    // is the header's one and only cursor check.
    bool header_is_cursor = focus_ > 0.0f && track_index == cursor_track_index_ && cursor_physical == -1;
    bool header_pressed = isPressed(track_index, -1);
    header_plane.setFgColor(header_pressed     ? styles.highlight_fg_color
                            : header_is_cursor ? styles.window_accent_fg_color.blend(focus_, styles.highlight_fg_color)
                                               : styles.window_accent_fg_color);
    header_plane.setBgColor(header_pressed     ? styles.row_pressed_bg_color
                            : header_is_cursor ? styles.heading_bg_color.blend(focus_, styles.highlight_bg_color)
                                               : styles.heading_bg_color);
    header_plane.putstr(0, x, string(static_cast<size_t>(kColWidth), ' ')); // opaque header background first, across the whole column
    // The header of a track in the air shows dim; the one it would take the
    // place of is tinted, with an arrow to the side the track lands on.
    bool lifted = track_drag_source_ && *track_drag_source_ == track_index;
    bool drop_here = track_drop_target_ && *track_drop_target_ == track_index;
    if (drop_here) header_plane.setBgColor(styles.heading_bg_color.blend(0.5f, styles.cursor_tint_color));
    if (drop_here) header_plane.putstr(0, x, string(static_cast<size_t>(kColWidth), ' '));
    if (lifted) header_plane.setFgColor(styles.window_border_color);
    bool renaming = renaming_track_id_ == track_id && inline_editor_.isOpen();
    const int mark_width = group && !renaming ? 2 : 0;
    if (mark_width) header_plane.putstr(0, x + chip_width, isFolded(song, track_id) ? glyph::kCollapsed : glyph::kExpanded);
    header_plane.putText(0, x + chip_width + mark_width, name_width - mark_width, trackLabel(track_id, renaming), cellui::TextStyle{cellui::TextFont::PROPORTIONAL, cellui::TextOverflow::ELLIPSIS});
    if (drop_here) {
      header_plane.setFgColor(styles.window_fg_color);
      bool before = track_drag_source_ && track_index < *track_drag_source_;
      header_plane.putstr(0, before ? x : x + kColWidth - 1, before ? "<" : ">");
    }
    if (chip_width > 0) {
      header_plane.setFgColor(styles.trackChipColor(structure.getBaselineInfo(group ? tracks.front() : track_id).color_ordinal_));
      header_plane.putstr(0, x, glyph::kLeftHalfBlock);
    }
    bool muted = all_of([](const LeafTrack & l) { return l.isMuted(); });
    bool solo = all_of([](const LeafTrack & l) { return l.isSolo(); });
    auto monitor = leaf ? leaf->getMonitor() : LeafTrack::Monitor::AUTO;
    // The leading two cells mark a track playing Live View rather than
    // the arrangement; otherwise they're left to the header's own blank.
    if (std::any_of(tracks.begin(), tracks.end(), [&](int id) { return getController().getClipPlayer().isTakenOver(id); })) {
      header_plane.setFgColor(styles.clip_override_color);
      header_plane.putstr(0, x + name_width, glyph::kDiamond);
    }
    header_plane.setFgColor(monitor == LeafTrack::Monitor::IN ? styles.monitor_color : monitor == LeafTrack::Monitor::AUTO ? styles.window_fg_color
                                                                                                                           : styles.window_border_color);
    if (!group) header_plane.putstr(0, x + name_width + 2, monitor == LeafTrack::Monitor::AUTO ? "A" : "I");
    header_plane.setFgColor(muted ? styles.mute_color : styles.window_border_color);
    header_plane.putstr(0, x + name_width + 3, "M");
    header_plane.setFgColor(solo ? styles.solo_color : styles.window_border_color);
    header_plane.putstr(0, x + name_width + 4, "S");

    for (auto vr = 0; vr < drawn_rows; vr++) {
      auto physical_row = first_row_ + vr;
      auto y = vr;
      bool is_cursor_cell = focus_ > 0.0f && track_index == cursor_track_index_ && physical_row == cursor_physical;
      // The cursor track's clip being edited in the pattern editor below
      // is marked with a pencil.
      bool is_edited_clip = track_clip_source_ && track_index == cursor_track_index_ && physical_row < clip_rows && physical_row == track_clip_source_(track_id);

      // The rows of the Sends and Main groups are the dials': a plain
      // background here (and the Sends caption), the dials drawn over it
      // after the loop.
      if (!group && ((physical_row >= clip_rows + kSendsTop && physical_row <= clip_rows + kSendsBottom) ||
                     (physical_row >= clip_rows + kMainTop && physical_row <= clip_rows + kMainBottom))) {
        putDialGroupRow(styles, y, x, physical_row - clip_rows);
        continue;
      }
      if (physical_row == clip_rows + kTrackStatus) {
        putTrackStatus(styles, y, x, current_track_status_[static_cast<size_t>(vc)], isPressed(track_index, physical_row));
        continue;
      }

      // A clip row's own trailing repeat glyph (U+21BB) renders wider in
      // this terminal than this codebase's own width tools (Utf8::
      // displayWidth(), and so the frame encoder's own column-advance) can
      // account for - the same "ambiguous width" mismatch documented
      // elsewhere in this codebase, just not one this file can route
      // around by avoiding the glyph entirely, since a loop indicator is
      // the whole point here. Rather than trying to reserve its exact
      // real column count (unknowable from in here) and risk a gap at
      // the end regardless of which way the miscount goes, the row's own
      // background is painted as an opaque, plain-ASCII-measured full
      // width first, then the actual icon/name content drawn on top of
      // it - so however many real columns the glyph actually consumes,
      // there's no un-colored sliver left showing through underneath it.
      if (physical_row < clip_rows) {
        auto clip_row = static_cast<size_t>(physical_row);
        Color row_fg = styles.clip_text_color, row_bg = styles.grid_bg_color;
        string text;
        // The clip's name, set by the display in its own face (in a window a
        // proportional one) and cut to its box.
        string clip_label;
        int label_cols = 0;
        // Content-aware, not just in-bounds - holes are allowed (Song::
        // ensureClipAt()), so an in-bounds but still-empty filler renders
        // as the plain "nothing here" stop icon below, same as a row
        // genuinely past the list's own end.
        bool has_real_clip = clip_row < clips.size() && !clips[clip_row].isEmpty() &&
                             !(drag_source_ && !drag_copy_ && *drag_source_ == std::make_pair(track_index, static_cast<int>(clip_row))); // its clip is in the air
        if (group) {
          // A group slot is filled, in the colour of its first track with a clip there, and launches them all.
          std::optional<int> first;
          bool stops = false;
          for (auto id : tracks) {
            auto held = song.getClips(id);
            const bool has = clip_row < held.size() && !held[clip_row].isEmpty();
            if (has && !first) first = id;
            stops = stops || clip_row >= held.size() || held[clip_row].hasStopButton();
          }
          if (first) {
            text = " P";
            row_bg = structure.getBaselineInfo(*first).getColor(styles.tracks).blend(0.3f, styles.grid_bg_color);
            has_real_clip = true;
          } else {
            text = stops ? " S" : "";
            row_fg = styles.window_fg_color.blend(0.5f, Color(0, 0, 0));
            row_bg = styles.grid_bg_color.blend(0.07f, Color(255, 255, 255));
          }
        } else if (has_real_clip) {
          auto clip = clips[clip_row];
          // The number as the pattern editor counts clips, then the name if it has one.
          auto name = std::to_string(clip_row + 1);
          if (!clip.getName().empty()) name += " " + clip.getName();
          // Leading marker: whether this clip is the one currently
          // focused for editing (Controller::getFocusedClip(), set when
          // a Launchpad opens it for step editing), a blank space otherwise so the play glyph/
          // name still line up. Plain ASCII, not a Unicode glyph -
          // "ambiguous width" characters silently render as two columns
          // on plenty of terminal fonts, breaking this fixed-width
          // layout; confirmed the hard way earlier switching this marker
          // away from one for the same reason.
          auto marker = clip.getId() == focused_clip_id ? "*" : " ";
          // Play icon (two-cell wide, the same proportional outline triangle
          // as cellui's WIDE Spinner arrow) always shown for a
          // real clip; the repeat icon is a separate, additional glyph at
          // the row's own far right, shown only when the clip loops.
          // Reserves 2 trailing columns for the loop icon below - one for
          // the glyph itself, one of slack in case it renders wider here
          // than this row's own background-painting already accounts
          // for, so an over-wide render spills into blank space of its
          // own row rather than the divider column just past it.
          // Icons pack against the right edge (loop rightmost), two columns
          // each: they may render two cells wide.
          auto trailing = std::max(2, 2 * ((is_edited_clip ? 1 : 0) + (clip.isLooping() ? 1 : 0)));
          auto clip_name_width = kColWidth - 3 - trailing; // marker + two-cell play + trailing columns
          clip_label = name;
          label_cols = clip_name_width;
          text = marker + string("P");
          row_bg = structure.getBaselineInfo(track_id).getColor(styles.tracks);
        } else {
          // Without a stop button, launching the slot does nothing.
          bool stops = clip_row >= clips.size() || clips[clip_row].hasStopButton();
          text = stops ? " S" : "";
          // Dim - an empty slot is background information, not something
          // to draw the eye the way a real clip's own bright white does -
          // but not window_border_color's own near-invisible divider
          // shade either, halfway to plain text gray instead so the glyph
          // still reads clearly as a real stop icon, not a smudge.
          row_fg = styles.window_fg_color.blend(0.5f, Color(0, 0, 0));
          // Slightly brighter than the grid, so the empty slots stand out as
          // slots, apart from the sends below.
          row_bg = styles.grid_bg_color.blend(0.07f, Color(255, 255, 255));
        }
        // The slot's transport/recording state, as its Launchpad pad shows
        // it (ClipHighlight): a colored glyph in the icon's place -
        // green for a clip playing or queued to launch (dim while the
        // transport is paused), red for an armed
        // track's slots (dim while merely armed or stopping, bright while
        // a take is queued or recording). The glyph's shape tells queued
        // from running; the slot's background below also pulses/flashes.
        auto state = clipState(track_index, static_cast<int>(clip_row));
        const char * state_glyph = nullptr;
        Color glyph_fg = row_fg;
        switch (state) {
        case ClipHighlight::NONE: break;
        case ClipHighlight::PLAYING: state_glyph = glyph::kPlay; glyph_fg = styles.clip_playing_color; break;
        case ClipHighlight::PAUSED: state_glyph = glyph::kPlay; glyph_fg = styles.clip_paused_color; break;
        case ClipHighlight::QUEUED: state_glyph = glyph::kPlay; glyph_fg = styles.clip_playing_color; break;
        case ClipHighlight::ARMED_EMPTY: state_glyph = glyph::kRecordArmed; glyph_fg = styles.clip_armed_color; break;
        case ClipHighlight::RECORD_QUEUED: state_glyph = glyph::kRecordArmed; glyph_fg = styles.clip_recording_color; break;
        case ClipHighlight::RECORDING: state_glyph = glyph::kRecording; glyph_fg = styles.clip_recording_color; break;
        case ClipHighlight::RECORD_STOPPING: state_glyph = glyph::kRecording; glyph_fg = styles.clip_armed_color; break;
        }
        // The slot takes the state color, pulsing or flashing between its
        // dark and bright shade like the Launchpad pad (before the cursor/
        // tint below, so those still apply on top).
        if (has_real_clip && state != ClipHighlight::NONE) {
          bool red = state == ClipHighlight::RECORDING || state == ClipHighlight::RECORD_QUEUED
            || state == ClipHighlight::RECORD_STOPPING;
          Color bright = red ? styles.clip_recording_color : styles.clip_playing_color;
          Color dark = bright.blend(0.6f, Color(0, 0, 0));
          row_bg = state == ClipHighlight::PAUSED ? styles.clip_paused_color
                                                  : dark.blend(statePulse(state, styles.reducedMotion(), uiNow()), bright);
        }
        if (is_cursor_cell && !has_real_clip) {
          row_fg = row_fg.blend(focus_, styles.highlight_fg_color);
          row_bg = row_bg.blend(focus_, styles.highlight_bg_color);
        } else if (is_cursor_cell) {
          // A clip's background is its track's identity color - the cursor
          // brightens it rather than replacing it, the same as
          // ArrangementGrid's cursor on its colored instance cells.
          row_fg = row_fg.blend(focus_, styles.highlight_fg_color);
          row_bg = row_bg.blend(0.5f * focus_, styles.cursor_tint_color);
        }
        if (isPressed(track_index, physical_row)) {
          row_fg = styles.highlight_fg_color;
          row_bg = styles.row_pressed_bg_color;
        }
        // The slot a dragged clip would land on shows it, half strength.
        bool previewed = drop_target_ && *drop_target_ == std::make_pair(track_index, static_cast<int>(clip_row));
        if (previewed) {
          row_fg = styles.clip_text_color;
          row_bg = structure.getBaselineInfo(track_id).getColor(styles.tracks).blend(0.5f, styles.grid_bg_color);
          text = " P";
          clip_label = drag_label_;
          label_cols = kColWidth - 3 - std::max(2, drag_looping_ ? 2 : 0);
        }
        // A clip stands on the grid like a card; an empty slot lies flat. The
        // cursor stands as high, so no clip's shadow falls on it, but casts none
        // of its own.
        if (has_real_clip || previewed || is_cursor_cell) clip_card::lift(body_plane, styles, is_cursor_cell);
        putClipSlot(body_plane, y, x, text, clip_label, label_cols, previewed ? drag_looping_ : !group && has_real_clip && clips[clip_row].isLooping(), is_edited_clip && !previewed, row_fg, row_bg);
        if (state_glyph) {
          body_plane.setFgColor(glyph_fg);
          putButtonGlyph(body_plane, y, x, state_glyph);
        }
        clip_card::flat(body_plane);
        continue;
      }

      if (leaf && (physical_row == clip_rows + kDirectionLabel || physical_row == clip_rows + kDirectionValue)) {
        const bool values = physical_row == clip_rows + kDirectionValue;
        putDirectionRow(styles, y, x, values ? leaf : nullptr, is_cursor_cell ? cursor_direction_ : -1, isPressed(track_index, physical_row) ? pressed_.send : -1);
        continue;
      }

      string text;
      Color fg = styles.window_fg_color, bg = styles.grid_bg_color;
      bool is_divider = physical_row == clip_rows + kMainDivider || physical_row == clip_rows + kDirectionDivider;

      if (is_divider) {
        text = dividerLine(physical_row - clip_rows);
        fg = styles.window_border_color;
      }
      text = Utf8::padToWidth(Utf8::truncateToWidth(text, kColWidth), kColWidth);

      // Only a group's rows below its clips reach here with is_cursor_cell
      // true - every other row is handled directly above, each with its own
      // cursor treatment.
      if (is_cursor_cell) {
        fg = fg.blend(focus_, styles.highlight_fg_color);
        bg = bg.blend(focus_, styles.highlight_bg_color);
      }
      if (isPressed(track_index, physical_row)) {
        fg = styles.highlight_fg_color;
        bg = styles.row_pressed_bg_color;
      }
      body_plane.setFgColor(fg);
      body_plane.setBgColor(bg);
      body_plane.putstr(y, x, text);
    }

    if (leaf) renderDials(styles, x, drawn_rows, track_index, track_id, leaf->getSends());
    if (!group) renderMeter(styles, x, drawn_rows, track_id);

    setFgColor(styles.window_border_color);
    setBgColor(styles.heading_bg_color); // the header row's own backdrop, not the plain window background below it
    putDivider(header_plane, styles, 0, x + kColWidth);
    // Dividers belong to no track, so no track's clip mark reaches them.
    for (auto y = 0; y < drawn_rows; y++) putDivider(body_plane, styles, y, x + kColWidth);
  }

  inline_editor_.paintBackdrop();
  return true;
}

void
ClipGrid::renderMeter(const StyleProvider & styles, int x, int rows, int track_id) {
  if (x + kColWidth - 1 < 0) return; // the meter's cell is scrolled out at the left
  auto & meter = meters_[track_id];
  auto top = clipRowCount() + kMainTop - first_row_; // the meter's top cell
  cellui::SparklineReading reading{meter.fraction, meter.peak_fraction};
  cellui::SparklineLook look{styles.grid_bg_color, std::nullopt};
  // Inside the body plane.
  if (charts_) charts_->drawSparkline(body(), top, x + kColWidth - 1, kMeterRows, reading, look, 0, rows, static_cast<uint64_t>(track_id) + 2);
  // The clip lamp, in the meter's own column in the Sends group's last row: the B dial ends before it, so the
  // cell is free, and the meter's bar starts below the divider that follows.
  meter.clip_lamp.draw(body(), clipRowCount() + kSendsBottom - first_row_, x + kColWidth - ClipLamp::kCols, styles.grid_bg_color, rows);
}

void
ClipGrid::renderMasterColumn(const StyleProvider & styles, int x, int rows, bool focused, int num_tracks,
                             const std::function<ClipHighlight(int clip_row)> & scene_state) {
  const Song & song = getController().getSong();
  auto & master = song.getMasterTrack();
  auto clip_rows = clipRowCount();
  auto cursor_physical = physicalFor(cursor_row_);
  bool cursor_here = cursor_track_index_ == num_tracks;
  auto track_ids = song.getClipColumnIds();
  auto & body_plane = body();

  // Header: the master has no Mute/Solo or Monitor - only leaf tracks do.
  auto & header_plane = header();
  const bool header_pressed = isPressed(num_tracks, -1);
  header_plane.setFgColor(header_pressed ? styles.highlight_fg_color : styles.window_accent_fg_color);
  header_plane.setBgColor(header_pressed ? styles.row_pressed_bg_color : styles.heading_bg_color);
  header_plane.putstr(0, x, string(static_cast<size_t>(kColWidth), ' '));
  // One cell in, where a track's name starts after its colour chip.
  header_plane.putText(0, x + 1, kColWidth - 1, "Master", cellui::TextStyle{cellui::TextFont::PROPORTIONAL, cellui::TextOverflow::ELLIPSIS});

  for (auto vr = 0; vr < rows; vr++) {
    auto physical_row = first_row_ + vr;
    auto y = vr;
    if (physical_row >= physicalRowCount()) break;
    bool is_cursor_cell = focused && cursor_here && physical_row == cursor_physical;
    Color fg = styles.window_fg_color, bg = styles.grid_bg_color;
    if (is_cursor_cell) {
      fg = fg.blend(focus_, styles.highlight_fg_color);
      bg = bg.blend(focus_, styles.highlight_bg_color);
    }
    if (isPressed(num_tracks, physical_row)) {
      fg = styles.highlight_fg_color;
      bg = styles.row_pressed_bg_color;
    }

    if (physical_row < clip_rows) {
      // A scene slot: launches clip row k on every track, showing the
      // scene's name after the launch glyph; dim when no track has a clip
      // there (launching it just stops everything).
      bool has_any_clip = false;
      for (auto track_id : track_ids) {
        auto clips = song.getClips(track_id);
        if (static_cast<size_t>(physical_row) < clips.size() && !clips[static_cast<size_t>(physical_row)].isEmpty()) has_any_clip = true;
      }
      if (!has_any_clip && !is_cursor_cell) fg = styles.window_fg_color.blend(0.5f, Color(0, 0, 0));
      body_plane.setFgColor(fg);
      body_plane.setBgColor(bg);
      auto tempo = song.getSceneTempo(physical_row);
      auto signature = song.getSceneTimeSignature(physical_row);
      auto tempo_text = tempo > 0 ? " " + std::string(glyph::kQuarterNote) + std::to_string(tempo) : std::string();
      if (signature.isSet()) tempo_text += " " + std::to_string(signature.numerator) + "/" + std::to_string(signature.denominator);
      auto name_width = kColWidth - 3 - Utf8::displayWidth(tempo_text);
      // The cursor above the clips' shadows, as on a track's slots.
      if (is_cursor_cell) body_plane.setLift(styles.theme.elevation.card, false, false);
      // The name in the display's proportional face, cut to its box; the tempo and signature follow it.
      body_plane.putstr(y, x, Utf8::padToWidth("   " + string(static_cast<size_t>(std::max(0, name_width)), ' ') + tempo_text, kColWidth));
      auto scene_name = song.getSceneName(physical_row);
      if (!scene_name.empty() && name_width > 0 && x + 3 >= 0)
        body_plane.putText(y, x + 3, name_width, scene_name, cellui::TextStyle{cellui::TextFont::PROPORTIONAL, cellui::TextOverflow::ELLIPSIS, cellui::TextFace{500}});
      auto state = scene_state(physical_row);
      if (state == ClipHighlight::PLAYING || state == ClipHighlight::QUEUED || state == ClipHighlight::PAUSED) {
        body_plane.setFgColor(state == ClipHighlight::PAUSED ? styles.clip_paused_color : styles.clip_playing_color);
      }
      putButtonGlyph(body_plane, y, x, glyph::kPlay);
      body_plane.setLift(0);
      continue;
    }

    auto offset = physical_row - clip_rows;
    if ((offset >= kSendsTop && offset <= kSendsBottom) || (offset >= kMainTop && offset <= kMainBottom)) {
      // The master's own Send Main/A/B: the dry mix and the send bus's two
      // returns - the same dials, and parameters, a track has.
      putDialGroupRow(styles, y, x, offset);
      continue;
    }
    std::string text;
    const bool stop_all = offset == kDirectionValue; // the master has no position; the row stops every track instead
    if (offset == kTrackStatus || offset == kMainDivider || offset == kDirectionDivider) {
      text = dividerLine(offset);
      fg = styles.window_border_color;
    }
    body_plane.setFgColor(fg);
    body_plane.setBgColor(bg);
    body_plane.putstr(y, x, Utf8::padToWidth(text, kColWidth));
    if (stop_all) {
      putButtonGlyph(body_plane, y, x, glyph::kStop);
      // The label where a slot's name starts, in the same face.
      if (x + 3 >= 0) body_plane.putText(y, x + 3, kColWidth - 3, "Stop all", cellui::TextStyle{cellui::TextFont::PROPORTIONAL, cellui::TextOverflow::ELLIPSIS, cellui::TextFace{500}});
    }
  }

  renderDials(styles, x, rows, num_tracks, master.getInternalId(), master.getSends());

  // The trailing divider every column has, the header's in its backdrop.
  putDivider(header_plane, styles, 0, x + kColWidth);
  for (auto y = 0; y < rows && first_row_ + y < physicalRowCount(); y++) putDivider(body_plane, styles, y, x + kColWidth);
}

// The column after a track: a gutter of the window's own colour.
void ClipGrid::putDivider(cellui::Plane & plane, const StyleProvider & styles, int y, int x) {
  plane.setFgColor(styles.window_border_color);
  plane.setBgColor(styles.window_bg_color);
  plane.putstr(y, x, " ");
}

// A divider row's text: blank, but the one under the Sends is always a rule, setting them apart from the track's other
// parameters.
std::string ClipGrid::dividerLine(int offset) const {
  if (offset == kMainDivider) {
    std::string rule;
    for (int i = 0; i < kColWidth; i++) rule += glyph::kHorizontalLine;
    return rule;
  }
  return std::string(static_cast<size_t>(kColWidth), ' ');
}

TrackStatus ClipGrid::trackStatus(int track_id) const {
  TrackStatus status;
  auto & controller = getController();
  const Song & song = controller.getSong();
  auto & info = controller.getPlaybackInfo();
  if (song.isGroupTrack(track_id)) {
    // Its stop button stands for those of its tracks: queued while any is, else lit while any has something to stop.
    for (auto id : song.getPlayableTrackIdsUnder(track_id)) status.stop = std::max(status.stop, trackStatus(id).stop);
    return status;
  }
  auto leaf = asLeafTrack(song, track_id);
  if (leaf && controller.isMonitoring(track_id)) status.input = leaf->getType() == TrackType::SAMPLE ? TrackStatus::Input::AUDIO : TrackStatus::Input::NOTES;

  auto it = playheads_.find(track_id);
  if (it == playheads_.end()) return status;
  auto & playhead = it->second;
  auto live = info.getLiveTrack(track_id);
  // A take's stop is queued apart from the clips'.
  if ((live && live->queued == LiveTrackInfo::kSilent) ||
      (playhead.clip_index >= 0 && controller.getClipPlayer().clipHighlight(track_id, playhead.clip_index) == ClipHighlight::RECORD_STOPPING)) {
    status.stop = TrackStatus::Stop::QUEUED;
  } else if (playhead.row >= 0 || playhead.queued_clip.value_or(-1) >= 0) {
    status.stop = TrackStatus::Stop::ACTIVE;
  }
  // The tempo heard, or while nothing is, the one the info line shows.
  const int tempo = max(1, info.isPlaying() ? info.getTempo() : static_cast<int>(song.getArrangementTempoAt(info.getAbsolutePosition())));
  status.clip = clipProgress(playhead, song.getSceneBeatRows(playhead.clip_index), 60.0f / 4.0f / static_cast<float>(tempo));
  status.paused = status.clip && !info.isPlaying();
  return status;
}

void ClipGrid::putTrackStatus(const StyleProvider & styles, int y, int x, const TrackStatus & status, bool pressed) {
  // After the stop button and the input: the passes played, the pie and the length, or the bar and the time.
  constexpr int kInputX = 3, kPassesX = 5, kPassesCols = 3, kPieX = 9, kBeatsX = kPieX + cellui::kPieGaugeCols + 1;
  constexpr int kBarX = 6, kBarCols = 4, kTimeX = kBarX + kBarCols + 1;
  auto & plane = body();
  plane.setFgColor(styles.window_fg_color);
  plane.setBgColor(styles.grid_bg_color);
  plane.putstr(y, x, std::string(static_cast<size_t>(kColWidth), ' '));
  if (status.input != TrackStatus::Input::NONE) plane.putstr(y, x + kInputX, status.input == TrackStatus::Input::NOTES ? glyph::kKeyboard : glyph::kMicrophone);

  // With nothing to stop it is as dim as an empty slot's.
  if (pressed) {
    plane.setFgColor(styles.highlight_fg_color);
    plane.setBgColor(styles.row_pressed_bg_color);
    plane.putstr(y, x, "   ");
  } else if (status.stop != TrackStatus::Stop::ACTIVE) {
    plane.setFgColor(status.stop == TrackStatus::Stop::QUEUED ? styles.clip_playing_color : styles.window_fg_color.blend(0.5f, Color(0, 0, 0)));
  }
  putButtonGlyph(plane, y, x, glyph::kStop);
  if (!status.clip) return;

  plane.setFgColor(styles.window_fg_color);
  plane.setBgColor(styles.grid_bg_color);
  auto number = [&](int col, int cols, const std::string & text, cellui::TextAlign align) {
    if (x + col < 0) return; // cut off at the left
    cellui::TextStyle style{cellui::TextFont::PROPORTIONAL, cellui::TextOverflow::ELLIPSIS};
    style.align = align;
    plane.putText(y, x + col, cols, text, style);
  };
  auto & clip = *status.clip;
  const cellui::GaugeLook look{status.paused ? styles.clip_paused_color : styles.clip_playing_color, styles.grid_bg_color.blend(0.25f, styles.window_fg_color), styles.grid_bg_color};
  if (clip.looping) {
    number(kPassesX, kPassesCols, clip.before, cellui::TextAlign::RIGHT);
    // A length too long for its box ("12.75") takes the gap after the pie.
    const int beats_x = Utf8::displayWidth(clip.after) > kColWidth - kBeatsX ? kBeatsX - 1 : kBeatsX;
    number(beats_x, kColWidth - beats_x, clip.after, cellui::TextAlign::LEFT);
    if (x + kPieX + cellui::kPieGaugeCols > 0) cellui::drawPieGauge(plane, y, x + kPieX, clip.fraction, look);
  } else {
    number(kTimeX, kColWidth - kTimeX, clip.after, cellui::TextAlign::RIGHT);
    if (x + kBarX + kBarCols > 0) cellui::drawBarGauge(plane, y, x + kBarX, kBarCols, clip.fraction, look);
  }
}

void ClipGrid::putDirectionRow(const StyleProvider & styles, int y, int x, const LeafTrack * leaf, int cursor_field, int pressed_field) {
  auto & plane = body();
  plane.setBgColor(styles.grid_bg_color);
  plane.putstr(y, x, std::string(static_cast<size_t>(kColWidth), ' '));
  const std::string labels[] = {"Az", "El", "Dist"};
  for (int i = 0; i < kDirectionFields; i++) {
    const int col = x + i * kDirectionFieldWidth;
    if (col < 0) continue; // cut off at the left
    Color fg = leaf ? styles.window_fg_color : styles.window_accent_fg_color, bg = styles.grid_bg_color;
    if (i == cursor_field) {
      fg = fg.blend(focus_, styles.highlight_fg_color);
      bg = bg.blend(focus_, styles.highlight_bg_color);
    }
    if (i == pressed_field) {
      fg = styles.highlight_fg_color;
      bg = styles.row_pressed_bg_color;
    }
    auto text = !leaf ? labels[i] : i == 0 ? fmt::format("{:.0f}", leaf->getAzimuth())
                                : i == 1   ? fmt::format("{:.0f}", leaf->getElevation())
                                           : fmt::format("{:.1f}", leaf->getDistance());
    plane.setFgColor(fg);
    plane.setBgColor(bg);
    plane.putstr(y, col, std::string(static_cast<size_t>(kDirectionFieldWidth), ' '));
    cellui::TextStyle style{cellui::TextFont::PROPORTIONAL, cellui::TextOverflow::ELLIPSIS};
    style.align = cellui::TextAlign::CENTER;
    plane.putText(y, col, kDirectionFieldWidth, text, style);
  }
}

void ClipGrid::putDialGroupRow(const StyleProvider & styles, int y, int x, int offset) {
  auto & body_plane = body();
  body_plane.setFgColor(styles.window_fg_color);
  body_plane.setBgColor(styles.grid_bg_color);
  body_plane.putstr(y, x, std::string(static_cast<size_t>(kColWidth), ' '));
  // The caption stands in the free corner above B.
  if (offset == kSendsTop) {
    body_plane.setFgColor(styles.window_accent_fg_color);
    // Proportional, in three boxes so the "n" stands in the middle cell of B's slot whatever the letters' widths.
    auto caption = [&](int col, int cols, const char * text, cellui::TextAlign align) {
      cellui::TextStyle style{cellui::TextFont::PROPORTIONAL, cellui::TextOverflow::CLIP};
      style.align = align;
      body_plane.putText(y, col, cols, text, style);
    };
    const int box = x + kDialX + kDialStride;
    caption(box, 2, "Se", cellui::TextAlign::RIGHT);
    caption(box + 2, 1, "n", cellui::TextAlign::CENTER);
    caption(box + 3, 2, "ds", cellui::TextAlign::LEFT);
  }
}

void ClipGrid::renderDials(const StyleProvider & styles, int x, int rows, int column, int track_id, const SendLevels & sends) {
  auto clip_rows = clipRowCount();
  bool cursor_column = focus_ > 0.0f && column == cursor_track_index_;
  auto kind = rowKindFor(cursor_row_);
  struct Slot {
    int send, offset, dx; // 0 Main, 1 A, 2 B; the slot's first row below the clip rows, and its first cell in the column
    float level;
    bool on; // under the cursor
  };
  const Slot slots[] = {
      {1, kSendsTop, kDialX, sends.a, cursor_column && kind == RowKind::SENDS && cursor_send_ == 0},
      {2, kSendsBTop, kDialX + kDialStride, sends.b, cursor_column && kind == RowKind::SENDS && cursor_send_ == 1},
      {0, kMainTop, kMainX, sends.main, cursor_column && kind == RowKind::MAIN},
  };
  for (auto & slot : slots) {
    if (x + slot.dx + kDialWidth <= 0) continue; // scrolled out at the left: not drawn, and takes no input
    auto & dial = dialAt(track_id, slot.send);
    dial.setPosition(clip_rows + slot.offset - first_row_, x + slot.dx);
    dial.setClip(0, rows);
    dial.setLook(styles.window_accent_fg_color, styles.grid_bg_color);
    dial.setValue(sendLinearToDb(slot.level));
    dial.setSelected(slot.on ? focus_ : 0.0f);
    dial.draw();
  }
}
