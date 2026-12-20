#include "ScenePatternSource.h"
#include "../Controller.h"
#include "../model/Song.h"
#include "../model/Clip.h"
#include "../model/PatternGrid.h"

#include <algorithm>

namespace {

// A region's rows, each track's resolved through its own position (see
// ScenePatternSource's own comment): row r of the anchor's scene is, for
// a track, that track's row as far from its own position as r is from the
// cursor. Built over a const Song, it's read-only.
class PositionedSceneGrid : public PatternGrid {
 public:
  PositionedSceneGrid(const ScenePatternSource & source, Song & song, int anchor_block)
    : source_(source), read_(song), write_(&song), anchor_block_(anchor_block) { }
  PositionedSceneGrid(const ScenePatternSource & source, const Song & song, int anchor_block)
    : source_(source), read_(song), write_(nullptr), anchor_block_(anchor_block) { }

  PatternView find(int track_id, int row, int & pattern_row) const override {
    pattern_row = row;
    auto address = trackRow(track_id, row);
    if (!address) return nullptr;
    const SceneGrid grid(read_, address->block, source_.blockLength(address->block));
    return grid.find(track_id, address->row, pattern_row);
  }
  PatternView obtain(int track_id, int row, int & pattern_row) override {
    pattern_row = row;
    auto address = trackRow(track_id, row);
    if (!write_ || !address) return nullptr;
    return SceneGrid(*write_, address->block, source_.blockLength(address->block)).obtain(track_id, address->row, pattern_row);
  }

 private:
  std::optional<RowAddress> trackRow(int track_id, int row) const {
    auto address = source_.trackAddress(track_id, { anchor_block_, row });
    if (address.block < 0 || address.block >= source_.blockCount()) return std::nullopt;
    return address;
  }

  const ScenePatternSource & source_;
  const Song & read_;
  Song * write_;
  int anchor_block_;
};

}

Song &
ScenePatternSource::song() const {
  return controller_.getSong();
}

int
ScenePatternSource::sceneCount(const Song & song) {
  return std::max(8, song.getUsedSceneCount() + 1);
}

ScenePatternSource::SceneCache &
ScenePatternSource::sceneCache() const {
  const Song & s = song();
  if (scene_cache_.song != &s || scene_cache_.version != s.getVersion()) {
    scene_cache_.song = &s;
    scene_cache_.version = s.getVersion();
    scene_cache_.count = sceneCount(s);
    scene_cache_.lengths.assign(static_cast<size_t>(scene_cache_.count), -1);
  }
  return scene_cache_;
}

int
ScenePatternSource::blockCount() const {
  return sceneCache().count;
}

int
ScenePatternSource::blockLength(int block) const {
  auto & cache = sceneCache();
  bool cached = block >= 0 && block < cache.count;
  if (cached && cache.lengths[static_cast<size_t>(block)] >= 0) return cache.lengths[static_cast<size_t>(block)];
  const Song & s = song();
  SceneGrid grid(s, block, 0);
  int length = 0;
  for (auto track_id : s.getRootTrackIds()) {
    if (auto clip = grid.clipFor(track_id)) length = std::max(length, clip->getLength());
  }
  if (length <= 0) length = s.getSceneBarRows(block);
  if (cached) cache.lengths[static_cast<size_t>(block)] = length;
  return length;
}

bool ScenePatternSource::startsBar(int block, int row) const {
  return row >= 0 && row % song().getSceneBarRows(block) == 0;
}

bool ScenePatternSource::startsBeat(int block, int row) const {
  return row >= 0 && row % song().getSceneBeatRows(block) == 0;
}

int ScenePatternSource::barRows(RowAddress address) const {
  return song().getSceneBarRows(std::clamp(address.block, 0, std::max(blockCount() - 1, 0)));
}

RowAddress
ScenePatternSource::clamp(RowAddress address) const {
  address.block = std::clamp(address.block, 0, blockCount() - 1);
  address.row = std::clamp(address.row, 0, blockLength(address.block) - 1);
  return address;
}

std::unordered_map<int, bool> &
ScenePatternSource::selected() const {
  return selected_[controller_.getCurrentSongName()];
}

std::unordered_map<int, RowAddress> &
ScenePatternSource::positions() const {
  return positions_[controller_.getCurrentSongName()];
}

bool
ScenePatternSource::isPlaying(int track_id) const {
  auto it = playheads_.find(track_id);
  return it != playheads_.end() && it->second.row >= 0;
}

bool
ScenePatternSource::anyPlaying() const {
  for (auto & [ track_id, playhead ] : playheads_) {
    if (playhead.row >= 0) return true;
  }
  return false;
}

int
ScenePatternSource::loopLength(int track_id, int scene) const {
  auto clips = song().getClips(track_id);
  if (scene < 0 || scene >= static_cast<int>(clips.size())) return 1;
  return std::max(1, clips[static_cast<size_t>(scene)].getLength());
}

int
ScenePatternSource::sceneRow(int track_id, const Playhead & playhead) const {
  if (!playhead.looping || playhead.elapsed < 0) return playhead.row;
  return playhead.elapsed % loopLength(track_id, playhead.scene);
}

bool
ScenePatternSource::isLooping(int track_id) const {
  auto it = playheads_.find(track_id);
  return it != playheads_.end() && it->second.row >= 0 && it->second.looping && it->second.elapsed >= 0;
}

RowAddress
ScenePatternSource::position(int track_id) const {
  if (isPlaying(track_id)) {
    auto & playhead = playheads_.at(track_id);
    return clamp({ playhead.scene, sceneRow(track_id, playhead) });
  }
  return clamp(positions()[track_id]);
}

std::unordered_map<int, int> &
ScenePatternSource::offsets() const {
  return offsets_[controller_.getCurrentSongName()];
}

int
ScenePatternSource::offset(int track_id) const {
  if (track_id == cursor_track_id_) return 0;
  auto & lines = offsets();
  auto it = lines.find(track_id);
  return it != lines.end() ? it->second : 0;
}

void
ScenePatternSource::moveOtherLines(int rows) {
  if (rows == 0) return;
  for (auto track_id : song().getRootTrackIds()) {
    if (track_id != cursor_track_id_) offsets()[track_id] = offset(track_id) + rows;
  }
}

void
ScenePatternSource::setPlayheads(std::unordered_map<int, Playhead> playheads) {
  // A track that stops stays where its playhead left it, on its line.
  for (auto & [ track_id, playhead ] : playheads_) {
    auto it = playheads.find(track_id);
    if (playhead.row < 0 || (it != playheads.end() && it->second.row >= 0)) continue;
    positions()[track_id] = clamp({ playhead.scene, sceneRow(track_id, playhead) });
    selected()[track_id] = true;
  }
  // How far each playhead that keeps playing has moved - through a loop
  // too, where its position wraps back.
  std::unordered_map<int, int> moved;
  int cursor_jump = 0;
  for (auto & [ track_id, playhead ] : playheads) {
    auto it = playheads_.find(track_id);
    if (playhead.row < 0 || it == playheads_.end() || it->second.row < 0) continue;
    auto & old = it->second;
    auto between = rowsBetween(clamp({ old.scene, sceneRow(track_id, old) }), clamp({ playhead.scene, sceneRow(track_id, playhead) }));
    auto rows = between;
    if (old.scene == playhead.scene && old.looping && playhead.looping && old.elapsed >= 0 && playhead.elapsed >= 0) {
      rows = playhead.elapsed - old.elapsed;
    }
    moved[track_id] = rows;
    if (old.scene == playhead.scene && old.looping && playhead.looping && playhead.elapsed > old.elapsed &&
        playhead.elapsed / loopLength(track_id, playhead.scene) != old.elapsed / loopLength(track_id, playhead.scene)) {
      pass_changed_[track_id] = std::chrono::steady_clock::now();
    }
    if (track_id == cursor_track_id_) cursor_jump = between - rows;
  }
  cursor_jump_ += cursor_jump;
  playheads_ = std::move(playheads);
  // Each playhead's line moves down the screen with it - the cursor row
  // with the cursor track's - until the view scrolls within the margin of
  // an edge (PatternEditor, keepTrackLinesVisible()); every other line
  // stays where it is.
  auto cursor_it = moved.find(cursor_track_id_);
  auto cursor_moved = cursor_it != moved.end() ? cursor_it->second : 0;
  moveOtherLines(-cursor_moved);
  for (auto & [ track_id, rows ] : moved) {
    if (track_id != cursor_track_id_) offsets()[track_id] = offset(track_id) + rows;
  }
}

void
ScenePatternSource::setCursorTrack(int track_id) {
  if (track_id == cursor_track_id_) return;
  // The cursor row moves to the new track's line, so every other line is
  // now that much nearer to it - the old cursor track's, at the old cursor
  // row, among them.
  auto shift = offset(track_id);
  auto old_cursor_track_id = cursor_track_id_;
  cursor_track_id_ = track_id;
  offsets().erase(track_id);
  if (old_cursor_track_id >= 0) offsets()[old_cursor_track_id] = 0;
  moveOtherLines(-shift);
}

bool ScenePatternSource::keepTrackLinesVisible(RowAddress top, int rows, int margin, bool by_page) {
  bool moved = false;
  for (auto track_id : song().getRootTrackIds()) {
    if (track_id == cursor_track_id_) continue;
    auto line = rowsBetween(top, trackCursor(track_id));
    auto low = margin, high = std::max(margin, rows - 1 - margin);
    auto kept = std::clamp(line, low, high);
    if (kept == line) continue;
    // By page, a line that left comes back at the far end, then stays still for a page.
    if (by_page) kept = line < low ? high : low;
    offsets()[track_id] = offset(track_id) + kept - line;
    moved = true;
  }
  return moved;
}

RowAddress
ScenePatternSource::cursor() const {
  return position(cursor_track_id_);
}

bool
ScenePatternSource::cursorLocked() const {
  return isPlaying(cursor_track_id_) && controller_.getPlaybackInfo().isPlaying();
}

void
ScenePatternSource::moveCursor(int delta_rows) {
  if (cursorLocked()) return;
  if (isPlaying(cursor_track_id_)) {
    // Paused with a clip under the cursor: its playhead is the cursor,
    // within the clip. A launched clip's moves every other launched clip
    // along; one the arrangement is playing moves the arrangement's position.
    auto & playhead = playheads_.at(cursor_track_id_);
    auto clips = song().getClips(cursor_track_id_);
    if (playhead.scene < 0 || playhead.scene >= static_cast<int>(clips.size())) return;
    auto clip = clips[static_cast<size_t>(playhead.scene)];
    auto length = std::max(1, clip.getLength());
    auto & clip_player = controller_.getClipPlayer();
    if (clip_player.isTakenOver(cursor_track_id_) && clip.isLooping() && playhead.looping && playhead.elapsed >= 0) {
      // A launched looping clip's playhead runs on through its loop, so the
      // view moves with it the way it does while playing. Elapsed rows
      // can't go below 0, so a step back past the start is a whole number
      // of loops further on, which the view makes up for.
      auto short_by = std::max(0, -(playhead.elapsed + delta_rows));
      auto loops = (short_by + length - 1) / length;
      clip_player.shiftLaunchedClips(delta_rows + loops * length);
      cursor_jump_ += loops * length;
      return;
    }
    // A looping clip wraps either way; a one-shot stops at its ends.
    auto target = clip.isLooping() ? ((playhead.row + delta_rows) % length + length) % length
                                   : std::clamp(playhead.row + delta_rows, 0, length - 1);
    auto moved = target - playhead.row;
    if (clip_player.isTakenOver(cursor_track_id_))
      clip_player.shiftLaunchedClips(moved);
    else if (moved != 0) controller_.setEditPosition(controller_.getPlaybackInfo().getAbsolutePosition() + moved);
    return;
  }
  auto old_cursor = cursor();
  auto address = advance(old_cursor, delta_rows);
  if (address.row < 0) address = { 0, 0 };
  if (address.block >= blockCount()) address = { blockCount() - 1, blockLength(blockCount() - 1) - 1 };
  positions()[cursor_track_id_] = address;
  selected()[cursor_track_id_] = true;
  // Moved by hand, the stopped tracks move along, each on its own line;
  // the playing tracks' lines stay put as the cursor row moves away.
  auto moved = rowsBetween(old_cursor, address);
  moveStoppedTracks(moved);
  for (auto & [ track_id, playhead ] : playheads_) {
    if (playhead.row >= 0 && track_id != cursor_track_id_) offsets()[track_id] = offset(track_id) - moved;
  }
}

void
ScenePatternSource::moveStoppedTracks(int rows) {
  if (rows == 0) return;
  for (auto track_id : song().getRootTrackIds()) {
    if (track_id == cursor_track_id_ || isPlaying(track_id)) continue;
    auto moved = advance(position(track_id), rows);
    if (moved.row < 0) moved = { 0, 0 };
    positions()[track_id] = clamp(moved);
  }
}

void
ScenePatternSource::setTrackPosition(int track_id, RowAddress address) {
  if (isPlaying(track_id)) {
    // Paused with a clip under the cursor: the playhead is the position,
    // so it is moved within its clip.
    auto & playhead = playheads_.at(track_id);
    if (track_id == cursor_track_id_ && playhead.scene == address.block) moveCursor(address.row - sceneRow(track_id, playhead));
    return;
  }
  positions()[track_id] = clamp(address);
  selected()[track_id] = true;
}

void ScenePatternSource::clampClipPosition(int track_id, int scene, int length) {
  auto & saved = positions();
  auto it = saved.find(track_id);
  if (it != saved.end() && it->second.block == scene) {
    it->second.row = std::min(it->second.row, length - 1);
  }
}

void ScenePatternSource::selectClip(int track_id) {
  selected()[track_id] = true;
}

bool ScenePatternSource::hasClipSelected(int track_id) const {
  if (isPlaying(track_id)) return true;
  auto it = selected().find(track_id);
  return it != selected().end() && it->second;
}

RowAddress
ScenePatternSource::normalize(int block, int row) const {
  auto count = blockCount();
  while (block < count && row >= blockLength(block)) {
    row -= blockLength(block);
    block++;
  }
  return { block, row };
}

int
ScenePatternSource::rowsFromPosition(int track_id, RowAddress address) const {
  return rowsBetween(cursor(), address) - offset(track_id);
}

RowAddress
ScenePatternSource::trackAddress(int track_id, RowAddress address) const {
  if (isLooping(track_id)) {
    auto at = position(track_id);
    auto length = loopLength(track_id, at.block);
    auto delta = rowsFromPosition(track_id, address);
    // Rows from before the clip was launched don't exist.
    if (playheads_.at(track_id).elapsed + delta < 0) return { at.block, -1 };
    auto row = at.row + delta;
    return { at.block, ((row % length) + length) % length };
  }
  if (track_id == cursor_track_id_) return address;
  return advance(position(track_id), rowsFromPosition(track_id, address));
}

double
ScenePatternSource::trackScrollRate(int track_id) const {
  if (!isPlaying(track_id) || !controller_.getPlaybackInfo().isPlaying()) return 0.0;
  // A row is a sixteenth.
  return song().getTempo() * 4.0 / 60.0;
}

long ScenePatternSource::trackLine(int track_id, RowAddress address) const {
  if (isLooping(track_id)) return playheads_.at(track_id).elapsed + rowsFromPosition(track_id, address);
  return PatternSource::trackLine(track_id, address);
}

namespace {
constexpr std::chrono::milliseconds kPassFade(300);
}

float
ScenePatternSource::fadeProgress(int track_id) const {
  auto it = pass_changed_.find(track_id);
  if (it == pass_changed_.end() || reduced_motion_) return 1.0f;
  auto elapsed = std::chrono::duration<float>(std::chrono::steady_clock::now() - it->second);
  return std::min(1.0f, elapsed / std::chrono::duration<float>(kPassFade));
}

bool
ScenePatternSource::isFading() const {
  for (auto & entry : pass_changed_) {
    if (isLooping(entry.first) && fadeProgress(entry.first) < 1.0f) return true;
  }
  return false;
}

float
ScenePatternSource::loopPassDim(int track_id, RowAddress address) const {
  if (!isLooping(track_id)) return 0.0f;
  auto at = position(track_id);
  auto length = loopLength(track_id, at.block);
  auto row = at.row + rowsFromPosition(track_id, address);
  auto pass = row >= 0 ? row / length : -1 - (-row - 1) / length;
  // The pass just entered takes the dimming off, the one just left puts it on.
  auto progress = fadeProgress(track_id);
  if (pass == 0) return 1.0f - progress;
  if (pass == -1) return progress;
  return 1.0f;
}

ReadTarget
ScenePatternSource::read(int track_id, RowAddress address) const {
  const Song & s = song();
  // No clip chosen on this track yet: nothing to show.
  if (!hasClipSelected(track_id)) return {PatternView::empty(), 0, address.row, false, -1};
  address = trackAddress(track_id, address);
  // Rows before the first scene show nothing.
  if (address.row < 0) return { PatternView::empty(), 0, address.row, false, -1 };
  SceneGrid grid(s, address.block, 0);
  auto clip = grid.clipFor(track_id);
  if (!clip) return { PatternView::empty(), 0, address.row, false, -1 };
  auto length = clip->getLength() > 0 ? clip->getLength() : 1;
  // A sample clip has no Pattern, but the waveform drawing still needs to
  // know which clip this is.
  if (clip->hasSample()) return { PatternView::empty(), 0, address.row, true, address.block, false, length };
  auto clip_row = SceneGrid::clipRow(clip, address.row);
  if (clip_row < 0) return { PatternView::empty(), 0, address.row, false, -1 };
  return { clip->getLeafPattern(), clip_row, address.row, true, address.block, false, length };
}

EditTarget
ScenePatternSource::edit(int track_id, RowAddress address) {
  if (!hasClipSelected(track_id)) return {PatternView::discarded(), 0};
  address = trackAddress(track_id, address);
  int pattern_row;
  if (address.block >= 0 && address.block < blockCount() && address.row >= 0) {
    SceneGrid grid(song(), address.block, blockLength(address.block));
    if (auto pattern = grid.obtain(track_id, address.row, pattern_row)) return { pattern, pattern_row };
  }
  // A slot holding sample audio has no Pattern to write notes into (and no
  // note columns to type them in), and there's no slot before the first
  // scene - writes land nowhere.
  return { PatternView::discarded(), 0 };
}

std::unique_ptr<const PatternGrid>
ScenePatternSource::readGrid(RowAddress anchor) const {
  const Song & s = song();
  return std::make_unique<PositionedSceneGrid>(*this, s, anchor.block);
}

std::unique_ptr<PatternGrid>
ScenePatternSource::editGrid(RowAddress anchor, bool) {
  return std::make_unique<PositionedSceneGrid>(*this, song(), anchor.block);
}

void ScenePatternSource::collectTrackInfo(RowAddress, int, std::unordered_map<int, VisibleTrackInfo> & track_info) const {
  // Every clip of the track, not just the visible rows: a playing track's
  // window scrolls, and a width derived from it would change as it does.
  const Song & s = song();
  for (auto track_id : s.getRootTrackIds()) {
    auto & info = track_info[track_id];
    int digits = 2;
    for (auto clip : s.getClips(track_id)) {
      if (!clip.hasSample()) clip.getLeafPattern().updateSubtrackInfo(info);
      // Hex digits the clip's last row needs; the width grows only when one does.
      while ((std::max(clip.getLength(), 1) - 1) >> (4 * digits) > 0) digits++;
    }
    info.row_number_width_ = digits + 1;
  }
}

void
ScenePatternSource::shiftRows(int track_id, RowAddress address, bool insert, std::optional<int> column) {
  address = trackAddress(track_id, address);
  if (address.row < 0) return;
  SceneGrid grid(song(), address.block, 0);
  auto clip = grid.clipFor(track_id);
  int pattern_row;
  if (auto pattern = grid.find(track_id, address.row, pattern_row)) {
    int length = std::max(clip->getLength(), 1);
    if (pattern->getLength() > 0) length = std::min(length, pattern->getLength());
    if (column) pattern->shiftNoteColumn(pattern_row, length, *column, insert);
    else if (insert) pattern->insertRow(pattern_row, length);
    else pattern->deleteRow(pattern_row, length);
  }
}

std::optional<int>
ScenePatternSource::positionRow(int track_id, int block) const {
  auto at = trackCursor(track_id);
  if (at.block != block) return std::nullopt;
  return at.row;
}
