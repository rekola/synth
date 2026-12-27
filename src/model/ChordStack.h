#pragma once

#include <optional>
#include <string>
#include <utility>
#include <vector>

class Song;

// The chord entry of a group track: the four registers of a chord (Bass, Tenor, Alto, Soprano) shared among its pitched
// instrument children, in their order. Its columns are those of the widest cursor (the Bass, two of the Tenor, the Alto, and in
// the Soprano's place the Alto's closing note; the Soprano itself is not played), and each is a note column of one child.
class ChordStack {
 public:
  static constexpr int kRegisters = 4;
  // A column of the stack this far above another is one more voice sounding in the same child column.
  static constexpr int kVoiceStride = 16; // a track's most note columns

  // The stack of group track `track_id`; none where it is no group or has no pitched instrument among its children.
  static std::optional<ChordStack> of(const Song & song, int track_id);
  // The track that stands for `track_id` where a single playing track is needed: a stack's first child, else itself.
  static int leadOf(const Song & song, int track_id);
  // Whether `child_id` plays registers of group `group_id`'s stack.
  static bool holds(const Song & song, int group_id, int child_id);
  // The registers a track has in its group's stack, such as "B T"; empty outside one.
  static std::string registersIn(const Song & song, int track_id);
  // Whether the track belongs directly to a group, including through single-track effects.
  static bool isGrouped(const Song & song, int track_id);

  // The children with registers, lowest first: at most four.
  const std::vector<int> & children() const { return children_; }
  // All the columns of the stack.
  int columns() const;
  // The note column of a child that a column of the stack is.
  std::pair<int, int> locate(int column) const;
  // The note column of a track that a note sounding in `column` of it is written in: a second voice goes after the columns of
  // the stack, and one more has no column left (-1).
  static int writtenColumn(int column);
  // The stack column of a child's first note column, and how many it has: 0 for a track that is no child of the stack.
  int firstColumn(int child_id) const;
  int columnsOf(int child_id) const;
  // The registers of a child, such as "B T"; empty for a track that is no child of the stack.
  std::string registersOf(int child_id) const;

 private:
  int registerStart(int index) const;
  std::vector<int> children_;
  std::vector<int> first_; // each child's first register, then kRegisters
};

// The note column that column `column` of track `track_id` is: itself, except on a group track with a stack.
std::pair<int, int> noteColumnOf(const Song & song, int track_id, int column);
