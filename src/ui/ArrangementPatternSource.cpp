#include "ArrangementPatternSource.h"
#include "../Controller.h"
#include "../model/Song.h"
#include "../model/Arrangement.h"
#include "../model/Clip.h"
#include "../model/PatternGrid.h"

#include <algorithm>

Song &
ArrangementPatternSource::song() const {
  return controller_.getSong();
}

RowAddress
ArrangementPatternSource::cursor() const {
  return { 0, controller_.getPlaybackInfo().getAbsolutePosition() };
}

void
ArrangementPatternSource::moveCursor(int delta_rows) {
  controller_.moveEditPosition(delta_rows);
}

RowAddress
ArrangementPatternSource::normalize(int block, int row) const {
  if (block > 0 || row >= Song::kMaxArrangementRows) return { 1, 0 }; // past the end
  return { 0, row };
}

int
ArrangementPatternSource::blockLength(int) const {
  return Song::kMaxArrangementRows;
}

ReadTarget
ArrangementPatternSource::read(int track_id, RowAddress address) const {
  return resolveReadTarget(song(), track_id, address.row, controller_.getFocusedClip());
}

EditTarget
ArrangementPatternSource::edit(int track_id, RowAddress address) {
  return resolveEditTarget(song(), track_id, address.row, controller_.getFocusedClip());
}

std::unique_ptr<const PatternGrid>
ArrangementPatternSource::readGrid(RowAddress anchor) const {
  const Song & s = song();
  return std::make_unique<ArrangementRegionGrid>(s, anchor.row, controller_.getFocusedClip());
}

std::unique_ptr<PatternGrid>
ArrangementPatternSource::editGrid(RowAddress anchor, bool) {
  return std::make_unique<ArrangementRegionGrid>(song(), anchor.row, controller_.getFocusedClip());
}

std::pair<int, int>
ArrangementPatternSource::sourceRows(int track_id, RowAddress anchor) const {
  const Song & s = song();
  return ArrangementRegionGrid(s, anchor.row, controller_.getFocusedClip()).sourceRows(track_id);
}

void
ArrangementPatternSource::collectTrackInfo(RowAddress, int, std::unordered_map<int, VisibleTrackInfo> & track_info) const {
  const Song & s = song();
  auto arrangement = s.getArrangement();
  arrangement.getTrackInformation(track_info);

  // getTrackInformation() above only scans each track's own background
  // Pattern - a placed clip's own leaf Pattern lives outside it, so a
  // chord recorded into one would otherwise show too few note columns.
  // Every clip placed anywhere gets the same treatment, a
  // note-recording session's own newly-placed clip (Controller::
  // ensureNoteRecordingClip()) included.
  for (auto & [ instance_track_id, instances ] : arrangement.getInstancesByTrack()) {
    auto clips = s.getClips(instance_track_id);
    for (auto & [ instance_row, clip_id ] : instances) {
      if (clip_id == "OFF") continue;
      for (auto clip : clips) {
        if (clip.getId() != clip_id) continue;
        // A SampleTrack's own clip carries raw audio, not a Pattern.
        if (!clip.hasSample()) clip.getLeafPattern().updateSubtrackInfo(track_info[instance_track_id]);
        break;
      }
    }
  }
}

std::optional<int>
ArrangementPatternSource::locatorRow(RowAddress address) const {
  return address.row;
}

void
ArrangementPatternSource::shiftRows(int track_id, RowAddress address, bool insert, std::optional<int> column) {
  auto & s = song();
  auto target = read(track_id, address);
  if (target.pattern.isEmpty()) return;
  // A clip shift is local to its pattern's repeat period. Background
  // insertion retains the existing extra row at the arrangement's end.
  int length = target.is_instance
    ? std::max(s.getClips(track_id)[static_cast<size_t>(target.clip_index)].getLength(), 1)
    : std::min(std::max(s.getArrangementLength(), address.row + 1) + (insert ? 1 : 0), Song::kMaxArrangementRows);
  if (target.pattern.getLength() > 0) length = std::min(length, target.pattern.getLength());
  auto writable = edit(track_id, address);
  if (writable.effective_row < 0 || writable.effective_row >= length) return;
  if (column) writable.pattern->shiftNoteColumn(writable.effective_row, length, *column, insert);
  else if (insert) writable.pattern->insertRow(writable.effective_row, length);
  else writable.pattern->deleteRow(writable.effective_row, length);
  // Track commands live in the background, so a row moves as one unit.
  if (target.is_instance && !column) {
    auto background = s.getArrangement().patternFor(track_id);
    int rows = std::min(std::max(s.getArrangementLength(), address.row + 1) + (insert ? 1 : 0), Song::kMaxArrangementRows);
    if (background.getLength() > 0) rows = std::min(rows, background.getLength());
    int at = background.getEffectiveRow(address.row, 0);
    if (at >= 0 && at < rows) background.shiftCommandRows(at, rows, insert);
  }
}

bool
ArrangementPatternSource::hasInstance(int track_id, RowAddress address) const {
  return resolveInstanceAt(song(), track_id, address.row).clip_index >= 0;
}

bool
ArrangementPatternSource::stopInstance(int track_id, RowAddress address) {
  auto & s = song();
  if (resolveInstanceAt(s, track_id, address.row).clip_index == Arrangement::kNoInstance) return false;
  placeStopInstance(s, track_id, address.row);
  return true;
}

const SampleContent *
ArrangementPatternSource::sampleBackground(int track_id, int) const {
  return song().getArrangement().getSampleBackgroundContent(track_id);
}

bool ArrangementPatternSource::startsBar(int, int row) const {
  return row >= 0 && song().getArrangementBars().rowInBar(row) == 0;
}

bool ArrangementPatternSource::startsBeat(int, int row) const {
  if (row < 0) return false;
  auto bars = song().getArrangementBars();
  return bars.rowInBar(row) % bars.beatRows(row) == 0;
}

int ArrangementPatternSource::barRows(RowAddress address) const {
  return song().getArrangementBars().barRows(std::max(address.row, 0));
}

double ArrangementPatternSource::trackScrollRate(int) const {
  if (!controller_.getPlaybackInfo().isPlaying()) return 0.0;
  // A row is a sixteenth.
  return song().getTempo() * 4.0 / 60.0;
}

bool ArrangementPatternSource::trackHasPlayhead(int) const {
  return controller_.getPlaybackInfo().isPlaying();
}
