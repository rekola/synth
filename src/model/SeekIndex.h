#ifndef _SEEKINDEX_H_
#define _SEEKINDEX_H_

#include <vector>

class Command;
class Pattern;
struct PlaybackContent;
class SongStructure;

// What a seek has to know about the arrangement: the song's pitch offset
// (YUxx/YDxx) and the tempo (arrangement tempo changes, ZTxx) as playing from
// row 0 would leave them at a row. Built with the playback content, so the
// audio thread answers a seek with a binary search instead of replaying every
// row up to it. It covers the rows below kSeekHorizon; a seek beyond that
// (a long-looping song) is replayed the slow way.
namespace seek_index {

constexpr int kHorizon = 16384; // rows

// The signed amount (sixteenths of a step) a slide command moves by,
// remembering a nonzero one in `memory`.
int slideAmount(const Command & command, int & memory);

// The BPM a ZTxx at `row` of a track's pattern sets (0: none); the last column wins.
int tempoInPattern(const Pattern & pattern, int row);

// The BPM the arrangement itself sets at `row` (0: none): a tempo change,
// then a ZTxx of a track's background or the clip it plays there, the last
// track in song order winning.
int arrangementTempoAt(const PlaybackContent & content, const SongStructure & structure, int row);

struct Index {
  // State after each row that has an event, rows ascending.
  std::vector<int> pitch_rows;
  std::vector<double> pitch_units;
  std::vector<int> pitch_memory; // YU/YD's remembered amount
  std::vector<int> tempo_rows;
  std::vector<int> tempo_bpm;

  bool covers(int position) const { return position <= kHorizon; }

  // Offset and slide memory as the rows before `position` leave them.
  void pitchBefore(int position, double & units, int & memory) const;
  // The tempo the rows before `position` leave (0: none set).
  int tempoBefore(int position) const;
};

Index build(const PlaybackContent & content, const SongStructure & structure);

} // namespace seek_index

#endif
