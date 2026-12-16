#pragma once

#include <cmath>
#include <optional>
#include <vector>

// Hammering on and off: while a key is held, another key of the same kind (a bass key under a bass key, a chord key under a
// chord key) moves the sounding notes to its own chord without striking them again, and releasing the newest one moves them
// back to the one before it. These are the parts that need no editor or player.
namespace hammer {

// The part of a row in which the note with the furthest to go arrives.
constexpr double kArrivalFraction = 0.25;

// The glide command's code (sixteenths of a step a row) that brings a note `furthest_steps` scale steps in the arrival
// fraction of a row; FF, the instant glide, where the command cannot say a rate that high.
inline int glideCode(double furthest_steps) {
  const double needed = std::ceil(furthest_steps * 16.0 / kArrivalFraction);
  if (needed >= 255.0) return 255;
  return needed < 1.0 ? 1 : static_cast<int>(needed);
}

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

// The distance, in scale steps, the furthest gliding note has to go; none when no note glides.
inline std::optional<int> furthest(const std::vector<Move> & moves) {
  std::optional<int> best;
  for (auto & move : moves) {
    if (!move.glides()) continue;
    const int distance = std::abs(move.to.value_or(0) - move.from.value_or(0));
    if (!best || distance > *best) best = distance;
  }
  return best;
}

// The code of the glide command a hammer's row carries. With nothing gliding there is no command.
inline std::optional<int> rowGlideCode(const std::vector<Move> & moves) {
  auto distance = furthest(moves);
  if (!distance) return std::nullopt;
  return glideCode(*distance);
}

} // namespace hammer
