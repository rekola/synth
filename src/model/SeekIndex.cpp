#include "SeekIndex.h"

#include "ArrangementOps.h"
#include "Command.h"
#include "PlaybackContent.h"
#include "SongStructure.h"

#include <algorithm>
#include <unordered_set>

namespace seek_index {

int slideAmount(const Command & command, int & memory) {
  int code = command.getPitchSlideCode();
  if (code > 0)
    memory = code;
  else
    code = memory;
  return command.isPitchSlideDown() ? -code : code;
}

int tempoInPattern(const Pattern & pattern, int row) {
  int bpm = 0;
  for (auto & command : pattern.getCommandsAt(row))
    if (command.isDefined() && command.isTempoSet() && command.getTempoBpm() > 0) bpm = command.getTempoBpm();
  return bpm;
}

namespace {

// The track ids with something in the arrangement, in song order.
std::vector<int>
tracksInSongOrder(const PlaybackContent & content, const SongStructure & structure) {
  auto & arrangement = content.arrangement;
  std::vector<int> ids;
  for (auto & [track_id, pattern] : arrangement.getPatternsByTrack()) ids.push_back(track_id);
  for (auto & [track_id, instances] : arrangement.getInstancesByTrack())
    if (!instances.empty()) ids.push_back(track_id);
  std::sort(ids.begin(), ids.end(), [&](int a, int b) { return structure.getOrdinalFor(a) < structure.getOrdinalFor(b); });
  ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
  return ids;
}

// Calls fn(row) for every row below the horizon where `pattern`, read at
// (row - start) wrapped by `length` (0: not at all), would read a row that
// has a command `wanted` accepts.
template <class Wanted, class Fn>
void forRowsWithCommands(const Pattern & pattern, int start, int length, Wanted wanted, Fn fn) {
  for (auto & [row, columns] : pattern.getCommandsByRow()) {
    bool any = false;
    for (auto & command : columns) any = any || (command.isDefined() && wanted(command));
    if (!any) continue;
    int first = static_cast<int>(row);
    if (length > 0 && first >= length) continue; // never read: the wrap stays below the length
    for (int at = start + first; at < kHorizon; at += length > 0 ? length : kHorizon) fn(at);
  }
}

// Every (row, track) below the horizon where a command `wanted` accepts
// might be read: a superset, checked by the caller.
template <class Wanted>
std::vector<std::pair<int, int> >
candidates(const PlaybackContent & content, const std::vector<int> & track_ids, Wanted wanted) {
  std::vector<std::pair<int, int> > out;
  for (int track_id : track_ids) {
    auto & arrangement = content.arrangement;
    auto background = arrangement.getPatternsByTrack().find(track_id);
    if (background != arrangement.getPatternsByTrack().end()) {
      auto & pattern = background->second;
      forRowsWithCommands(pattern, 0, pattern.getLength(), wanted, [&](int row) { out.emplace_back(row, track_id); });
    }
    auto instances = arrangement.getInstancesByTrack().find(track_id);
    if (instances == arrangement.getInstancesByTrack().end()) continue;
    auto & clips = content.getClips(track_id);
    for (auto & [start, clip_id] : instances->second) {
      auto active = resolveInstanceAt(content, track_id, start);
      if (active.clip_index < 0 || static_cast<size_t>(active.clip_index) >= clips.size()) continue;
      auto & clip = clips[static_cast<size_t>(active.clip_index)];
      auto & pattern = clip.getLeafPattern();
      int length = pattern.getLength() > 0 ? pattern.getLength() : (clip.getLength() > 0 ? clip.getLength() : 1);
      forRowsWithCommands(pattern, active.start_row, length, wanted, [&](int row) { out.emplace_back(row, track_id); });
    }
  }
  return out;
}

} // namespace

int arrangementTempoAt(const PlaybackContent & content, const SongStructure & structure, int row) {
  auto & arrangement = content.arrangement;
  auto track_ids = tracksInSongOrder(content, structure);
  int bpm = 0;
  if (auto change = arrangement.getTempoChanges().find(row); change != arrangement.getTempoChanges().end()) bpm = change->second;
  for (int track_id : track_ids) {
    auto background = arrangement.getPatternsByTrack().find(track_id);
    if (background != arrangement.getPatternsByTrack().end())
      if (int at = tempoInPattern(background->second, background->second.getEffectiveRow(row, 0)); at > 0) bpm = at;
    auto active = resolveInstanceAt(content, track_id, row);
    if (active.clip_index < 0) continue;
    auto & clips = content.getClips(track_id);
    if (static_cast<size_t>(active.clip_index) >= clips.size()) continue;
    auto & clip = clips[static_cast<size_t>(active.clip_index)];
    auto & pattern = clip.getLeafPattern();
    if (int at = tempoInPattern(pattern, pattern.getEffectiveRow(row - active.start_row, clip.getLength() > 0 ? clip.getLength() : 1)); at > 0) bpm = at;
  }
  return bpm;
}

void Index::pitchBefore(int position, double & units, int & memory) const {
  auto it = std::lower_bound(pitch_rows.begin(), pitch_rows.end(), position); // first event at or after
  size_t n = static_cast<size_t>(it - pitch_rows.begin());
  units = n ? pitch_units[n - 1] : 0.0;
  memory = n ? pitch_memory[n - 1] : 0;
}

int Index::tempoBefore(int position) const {
  auto it = std::lower_bound(tempo_rows.begin(), tempo_rows.end(), position);
  size_t n = static_cast<size_t>(it - tempo_rows.begin());
  return n ? tempo_bpm[n - 1] : 0;
}

Index build(const PlaybackContent & content, const SongStructure & structure) {
  Index index;
  auto & arrangement = content.arrangement;

  if (content.has_global_pitch_commands) {
    // The tracks in the order the replay visits them: a set built the way
    // SongState builds it, so ties between tracks fall the same way.
    std::unordered_set<int> track_set;
    for (auto & [track_id, pattern] : arrangement.getPatternsByTrack()) track_set.insert(track_id);
    for (auto & [track_id, instances] : arrangement.getInstancesByTrack())
      if (!instances.empty()) track_set.insert(track_id);
    std::vector<int> visit_order(track_set.begin(), track_set.end());
    std::unordered_map<int, int> position_of;
    for (size_t i = 0; i < visit_order.size(); i++) position_of[visit_order[i]] = static_cast<int>(i);

    auto wanted = [](const Command & command) { return command.isGlobalPitchSlide(); };
    auto pairs = candidates(content, visit_order, wanted);
    std::sort(pairs.begin(), pairs.end(), [&](auto & a, auto & b) { return a.first != b.first ? a.first < b.first : position_of[a.second] < position_of[b.second]; });
    pairs.erase(std::unique(pairs.begin(), pairs.end()), pairs.end());

    double units = 0.0;
    int memory = 0;
    for (auto & [row, track_id] : pairs) {
      auto scan = [&](const Pattern & pattern, int at) {
        for (auto & command : pattern.getCommandsAt(at))
          if (command.isDefined() && command.isGlobalPitchSlide()) units += slideAmount(command, memory);
      };
      auto background = arrangement.getPatternsByTrack().find(track_id);
      if (background != arrangement.getPatternsByTrack().end()) scan(background->second, background->second.getEffectiveRow(row, 0));
      auto active = resolveInstanceAt(content, track_id, row);
      if (active.clip_index >= 0) {
        auto & clips = content.getClips(track_id);
        if (static_cast<size_t>(active.clip_index) < clips.size()) {
          auto & clip = clips[static_cast<size_t>(active.clip_index)];
          auto & pattern = clip.getLeafPattern();
          scan(pattern, pattern.getEffectiveRow(row - active.start_row, clip.getLength() > 0 ? clip.getLength() : 1));
        }
      }
      // The state after this row: later pairs of the same row overwrite it.
      if (!index.pitch_rows.empty() && index.pitch_rows.back() == row) {
        index.pitch_units.back() = units;
        index.pitch_memory.back() = memory;
      } else {
        index.pitch_rows.push_back(row);
        index.pitch_units.push_back(units);
        index.pitch_memory.push_back(memory);
      }
    }
  }

  if (content.has_tempo_commands) {
    auto track_ids = tracksInSongOrder(content, structure);
    auto pairs = candidates(content, track_ids, [](const Command & command) { return command.isTempoSet(); });
    std::vector<int> rows;
    for (auto & [row, track_id] : pairs) rows.push_back(row);
    for (auto & [row, bpm] : arrangement.getTempoChanges())
      if (row >= 0 && row < kHorizon) rows.push_back(row);
    std::sort(rows.begin(), rows.end());
    rows.erase(std::unique(rows.begin(), rows.end()), rows.end());
    for (int row : rows) {
      int at = arrangementTempoAt(content, structure, row);
      if (at > 0) {
        index.tempo_rows.push_back(row);
        index.tempo_bpm.push_back(at);
      }
    }
  }
  return index;
}

} // namespace seek_index
