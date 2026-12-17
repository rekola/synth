#pragma once

#include <chrono>
#include <cmath>
#include <optional>
#include <vector>

// Hammering on and off: while a key is held, another key of the same kind (a bass key under a bass key, a chord key under a
// chord key) moves the sounding notes to its own chord without striking them again, and releasing the newest one moves them
// back to the one before it. These are the parts that need no editor or player.
namespace hammer {

// The glide command's code of a hammer's row: eight scale steps a row, the same whatever the distance.
constexpr int kGlideCode = 0x80;

// Keys let go within this time of each other are let go together: no hammer-off is made for the newest of them.
constexpr std::chrono::milliseconds kReleaseTogether{40};

// What one column does in a hammer: its note before and after (none: nothing sounds there, or nothing is aimed there).
struct Move {
  std::optional<int> from, to;
  bool glides() const { return from && to; }  // sounds and has a target: the note bends, it is not struck again
  bool ends() const { return from && !to; }   // sounds and has no target: it is turned off
  bool starts() const { return !from && to; } // nothing sounds: the note plays as usual
};

// A move for each column of the register the first key wrote, from what sounds now to what the new key gives.
inline std::vector<Move> plan(const std::vector<std::optional<int>> & sounding, const std::vector<std::optional<int>> & target) {
  std::vector<Move> moves(sounding.size());
  for (size_t i = 0; i < sounding.size(); i++) {
    moves[i].from = sounding[i];
    if (i < target.size()) moves[i].to = target[i];
  }
  return moves;
}

// The code of the glide command a hammer's row carries. With nothing gliding there is no command.
inline std::optional<int> rowGlideCode(const std::vector<Move> & moves) {
  for (auto & move : moves) {
    if (move.glides()) return kGlideCode;
  }
  return std::nullopt;
}

} // namespace hammer
