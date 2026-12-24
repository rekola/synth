#ifndef _ROWTIMELINE_H_
#define _ROWTIMELINE_H_

#include <array>
#include <cstddef>

// Where the sequencer's rows lie in a renderer's frames, for what follows the
// song's position. Held in place, so queuing on the audio thread allocates
// nothing. Entries are block-relative and kept in order; the last one that has
// begun stays as the present one however long ago it was.

// A row under way.
struct RowStart {
  int from = 0;       // holds from this frame
  int row_frame = 0;  // where the row started, which may be before `from`
  int row = 0;        // of the song
  int live_clock = 0; // rows played
  int row_samples = 1;

  bool sameAs(const RowStart & other) const {
    return row_frame == other.row_frame && row == other.row && live_clock == other.live_clock && row_samples == other.row_samples;
  }
  // Keeps the frame numbers of a row long past in range.
  void rebase() {
    constexpr int kFar = 1 << 28;
    if (row_frame > -kFar) return;
    const int rows = -row_frame / row_samples;
    row_frame += rows * row_samples;
    row += rows;
    live_clock += rows;
  }
};

// What a track's rows are counted from: the song's start, or a clip's launch.
struct PhaseOrigin {
  int from = 0;
  int launch_clock = -1; // the live clock at the launch; -1: the song

  bool sameAs(const PhaseOrigin & other) const { return launch_clock == other.launch_clock; }
  void rebase() {}
};

template <class Entry, size_t N>
class Timeline {
 public:
  void add(const Entry & entry) {
    while (size_ > 0 && entries_[size_ - 1].from >= entry.from) size_--;
    if (size_ > 0 && entries_[size_ - 1].sameAs(entry)) return;
    if (size_ == N) erase(1); // the present one goes first
    entries_[size_++] = entry;
  }
  // The one holding at `frame`, or null before the first.
  const Entry * at(int frame) const {
    const Entry * found = nullptr;
    for (size_t i = 0; i < size_ && entries_[i].from <= frame; i++) found = &entries_[i];
    return found;
  }
  // The first frame after `frame` where another holds, or `limit`.
  int nextAfter(int frame, int limit) const {
    for (size_t i = 0; i < size_; i++)
      if (entries_[i].from > frame) return entries_[i].from < limit ? entries_[i].from : limit;
    return limit;
  }
  // `offset` frames pass (negative), as for everything queued.
  void shift(int offset) {
    for (size_t i = 0; i < size_; i++) {
      entries_[i].from += offset;
      if constexpr (requires { entries_[i].row_frame; }) entries_[i].row_frame += offset;
    }
    size_t past = 0;
    while (past + 1 < size_ && entries_[past + 1].from <= 0) past++;
    if (past) erase(past);
    if (size_ > 0) {
      entries_[0].rebase();
      if (entries_[0].from < 0) entries_[0].from = 0;
    }
  }
  void dropFrom(int frame) {
    while (size_ > 0 && entries_[size_ - 1].from >= frame) size_--;
  }
  // Only what holds now stays.
  void dropQueued() {
    while (size_ > 0 && entries_[size_ - 1].from > 0) size_--;
  }
  void take(Timeline & source) {
    for (size_t i = 0; i < source.size_; i++) add(source.entries_[i]);
    source.size_ = 0;
  }

 private:
  void erase(size_t count) {
    for (size_t i = count; i < size_; i++) entries_[i - count] = entries_[i];
    size_ -= count;
  }

  std::array<Entry, N> entries_{};
  size_t size_ = 0;
};

using RowTimeline = Timeline<RowStart, 64>;
using OriginTimeline = Timeline<PhaseOrigin, 8>;

#endif
