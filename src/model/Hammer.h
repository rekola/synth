#pragma once

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <optional>
#include <vector>

// Hammering on and off: while a key is held, another key of the same kind (a bass key under a bass key, a chord key under a
// chord key) moves the sounding notes to its own chord without striking them again, and releasing the newest one moves them
// back to the one before it. These are the parts that need no editor or player.
namespace hammer {

// The part of a row in which the note with the furthest to go arrives, where the glide command can say a rate that high.
constexpr double kArrivalFraction = 0.35;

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

namespace detail {
// The values of `aimed` no note was given go to columns where nothing sounds; with none free, to one whose note would end, which
// then glides there.
inline void placeLeftovers(std::vector<std::optional<int>> & out, const std::vector<std::optional<int>> & sounding, const std::vector<std::optional<int>> & aimed, std::vector<bool> & used) {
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
}
} // namespace detail

// What each sounding note glides to when the root moves by `shift` scale steps: every note moves as far as the root does, so the
// intervals between them hold. A note whose moved value is not in `aimed` ends (none). A value of `aimed` no note reaches starts
// in a column where nothing sounds; with none free it takes one whose note would end, which then glides there.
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
  detail::placeLeftovers(out, sounding, aimed, used);
  return out;
}

// Voice leading: each sounding note glides to a note of `aimed`, the notes matched in order from the lowest so that the notes
// travel the least in all and no two cross. A note with no partner ends; a value with no note starts as in retarget().
inline std::vector<std::optional<int>> voiceLead(const std::vector<std::optional<int>> & sounding, const std::vector<std::optional<int>> & aimed) {
  std::vector<std::optional<int>> out(sounding.size());
  std::vector<bool> used(aimed.size(), false);
  std::vector<size_t> from, to; // columns / indices of the notes, lowest first
  for (size_t i = 0; i < sounding.size(); i++) {
    if (sounding[i]) from.push_back(i);
  }
  for (size_t j = 0; j < aimed.size(); j++) {
    if (aimed[j]) to.push_back(j);
  }
  std::stable_sort(from.begin(), from.end(), [&](size_t a, size_t b) { return sounding[a].value_or(0) < sounding[b].value_or(0); });
  std::stable_sort(to.begin(), to.end(), [&](size_t a, size_t b) { return aimed[a].value_or(0) < aimed[b].value_or(0); });
  const size_t n = from.size(), m = to.size();
  constexpr long kSkip = 1000000; // a skipped note costs more than any distance, so as many as can be are matched
  std::vector<std::vector<long>> cost(n + 1, std::vector<long>(m + 1, 0));
  for (size_t i = 0; i <= n; i++) {
    for (size_t j = 0; j <= m; j++) {
      if (i == 0 && j == 0) continue;
      long best = std::numeric_limits<long>::max();
      if (i > 0 && j > 0) best = cost[i - 1][j - 1] + std::labs(static_cast<long>(sounding[from[i - 1]].value_or(0)) - aimed[to[j - 1]].value_or(0));
      if (i > 0) best = std::min(best, cost[i - 1][j] + kSkip);
      if (j > 0) best = std::min(best, cost[i][j - 1] + kSkip);
      cost[i][j] = best;
    }
  }
  size_t i = n, j = m;
  while (i > 0 && j > 0) {
    const long match = cost[i - 1][j - 1] + std::labs(static_cast<long>(sounding[from[i - 1]].value_or(0)) - aimed[to[j - 1]].value_or(0));
    if (cost[i][j] == match) {
      out[from[i - 1]] = aimed[to[j - 1]];
      used[to[j - 1]] = true;
      i--;
      j--;
    } else if (cost[i][j] == cost[i - 1][j] + kSkip) {
      i--;
    } else {
      j--;
    }
  }
  detail::placeLeftovers(out, sounding, aimed, used);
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
