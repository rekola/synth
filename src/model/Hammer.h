#pragma once

#include <algorithm>
#include <chrono>
#include <cmath>
#include <optional>
#include <vector>

// Hammering on and off: while a key is held, another key of the same kind (a bass key under a bass key, a chord key under a
// chord key) moves the sounding notes to its own chord without striking them again, and releasing the newest one moves them
// back to the one before it. These are the parts that need no editor or player.
namespace hammer {

// The part of a row in which the note with the furthest to go arrives, where the glide command can say a rate that high.
constexpr double kArrivalFraction = 0.5;

// The highest rate the command can say: FF is instant, not a rate.
constexpr int kMaxGlideCode = 0xFE;

// The glide command's code (sixteenths of a step a row) that brings a note `furthest_steps` scale steps in the arrival
// fraction of a row, never zero (which would repeat the last rate) and never above what the command can say.
inline int glideCode(double furthest_steps) {
  const double needed = std::ceil(furthest_steps * 16.0 / kArrivalFraction);
  if (needed >= kMaxGlideCode) return kMaxGlideCode;
  return needed < 1.0 ? 1 : static_cast<int>(needed);
}

// Keys let go within this time of each other are let go together: no hammer-off is made for the newest of them.
constexpr std::chrono::milliseconds kReleaseTogether{40};

// What one column does in a hammer: its note before and after (none: nothing sounds there, or nothing is aimed there).
struct Move {
  std::optional<int> from, to;
  bool glides() const { return from && to; }  // sounds and has a target: the note bends, it is not struck again
  bool ends() const { return from && !to; }   // sounds and has no target: it is turned off
  bool starts() const { return !from && to; } // nothing sounds: the note plays as usual
};

// What each sounding note glides to when the root moves by `shift` scale steps: every note moves as far as the root does, so the
// intervals between them hold. A note whose moved value is not in `aimed` ends (none). A value of `aimed` no note reaches starts in a
// column where nothing sounds; with none free it takes one whose note would end, which then glides there.
inline std::vector<std::optional<int>> retarget(const std::vector<std::optional<int>> & sounding, const std::vector<std::optional<int>> & aimed, int shift) {
  std::vector<std::optional<int>> out(sounding.size());
  std::vector<bool> used(aimed.size(), false);
  for (size_t i = 0; i < sounding.size(); i++) {
    if (!sounding[i]) continue;
    const int moved = sounding[i].value_or(0) + shift;
    for (size_t j = 0; j < aimed.size(); j++) {
      if (!used[j] && aimed[j] == std::optional<int>(moved)) {
        out[i] = moved;
        used[j] = true;
        break;
      }
    }
  }
  auto place = [&](size_t j, bool empty_column) {
    for (size_t i = 0; i < out.size(); i++) {
      if (out[i] || (sounding[i].has_value() == empty_column)) continue;
      out[i] = aimed[j];
      used[j] = true;
      return true;
    }
    return false;
  };
  for (size_t j = 0; j < aimed.size(); j++) {
    if (used[j] || !aimed[j]) continue;
    if (!place(j, true)) place(j, false);
  }
  return out;
}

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

// The rows a hammer's glide takes to land its furthest note: the first carries the rate, each next one `G00`, which goes
// on at that rate. At least one.
inline int landingRows(const std::vector<Move> & moves) {
  auto distance = furthest(moves);
  if (!distance) return 1;
  const int code = glideCode(*distance);
  return std::max(1, (*distance * 16 + code - 1) / code);
}

} // namespace hammer
