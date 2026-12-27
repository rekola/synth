#include "ChordStack.h"

#include "Chords.h"
#include "LeafTrack.h"
#include "Song.h"

#include <algorithm>

// Effects around a single track do not change its role in the group. A
// shared effect (or an inner group) is not a single pitched instrument.
static const Track & unwrapSingleEffects(const Track & track) {
  const Track * leaf = &track;
  while (leaf->getType() == TrackType::EFFECT && leaf->getChildren().size() == 1)
    leaf = leaf->getChildren().front().get();
  return *leaf;
}

std::optional<ChordStack> ChordStack::of(const Song & song, int track_id) {
  auto track = song.getMasterTrack().getChildByInternalId(track_id);
  if (!track || track->getType() != TrackType::GROUP) return std::nullopt;
  ChordStack stack;
  for (auto & child : track->getChildren()) {
    const auto & leaf = unwrapSingleEffects(*child);
    if (leaf.getType() == TrackType::INSTRUMENT_CONTROL && static_cast<int>(stack.children_.size()) < kRegisters) stack.children_.push_back(leaf.getInternalId());
  }
  if (stack.children_.empty()) return std::nullopt;
  // The registers each child takes, going up from the Bass.
  static constexpr int kShares[kRegisters][kRegisters] = {{4}, {1, 3}, {1, 1, 2}, {1, 1, 1, 1}};
  int first = 0;
  for (size_t i = 0; i < stack.children_.size(); i++) {
    stack.first_.push_back(first);
    first += kShares[stack.children_.size() - 1][i];
  }
  stack.first_.push_back(first);
  return stack;
}

int ChordStack::leadOf(const Song & song, int track_id) {
  auto stack = of(song, track_id);
  return stack ? stack->children_.front() : track_id;
}

bool ChordStack::holds(const Song & song, int group_id, int child_id) {
  auto stack = of(song, group_id);
  return stack && stack->columnsOf(child_id) > 0;
}

static const Track * parentGroup(const Track & track, int track_id) {
  for (auto & child : track.getChildren()) {
    if (track.getType() == TrackType::GROUP && unwrapSingleEffects(*child).getInternalId() == track_id) return &track;
    if (auto found = parentGroup(*child, track_id)) return found;
  }
  return nullptr;
}

bool ChordStack::isGrouped(const Song & song, int track_id) { return parentGroup(song.getMasterTrack(), track_id) != nullptr; }

std::string ChordStack::registersIn(const Song & song, int track_id) {
  auto group = parentGroup(song.getMasterTrack(), track_id);
  auto stack = group ? of(song, group->getInternalId()) : std::nullopt;
  return stack ? stack->registersOf(track_id) : "";
}

int ChordStack::registerStart(int index) const {
  // The Soprano is not played: its one column is where the Alto's closing note goes.
  const int starts[] = {0, chords::kBassColumns, chords::kAltoFirst, chords::kAltoFirst + chords::kAltoColumns, chords::kAltoWidth};
  return starts[index];
}

int ChordStack::columns() const { return registerStart(kRegisters); }

std::pair<int, int> ChordStack::locate(int column) const {
  const int voice = column / kVoiceStride, base = column % kVoiceStride;
  size_t child = 0;
  while (child + 1 < children_.size() && base >= registerStart(first_[child + 1])) child++;
  return {children_[child], base - registerStart(first_[child]) + voice * kVoiceStride};
}

int ChordStack::writtenColumn(int column) {
  const int written = column % kVoiceStride + column / kVoiceStride * chords::kAltoWidth;
  return written < LeafTrack::kMaxNoteColumns ? written : -1;
}

int ChordStack::firstColumn(int child_id) const {
  auto it = std::find(children_.begin(), children_.end(), child_id);
  return it == children_.end() ? 0 : registerStart(first_[static_cast<size_t>(it - children_.begin())]);
}

int ChordStack::columnsOf(int child_id) const {
  auto it = std::find(children_.begin(), children_.end(), child_id);
  if (it == children_.end()) return 0;
  auto i = static_cast<size_t>(it - children_.begin());
  return registerStart(first_[i + 1]) - registerStart(first_[i]);
}

std::string ChordStack::registersOf(int child_id) const {
  auto it = std::find(children_.begin(), children_.end(), child_id);
  if (it == children_.end()) return "";
  auto i = static_cast<size_t>(it - children_.begin());
  std::string out;
  for (int r = first_[i]; r < first_[i + 1]; r++) {
    if (!out.empty()) out += ' ';
    out += "BTAS"[r];
  }
  return out;
}

std::pair<int, int> noteColumnOf(const Song & song, int track_id, int column) {
  if (auto stack = ChordStack::of(song, track_id)) return stack->locate(column);
  return {track_id, column};
}
