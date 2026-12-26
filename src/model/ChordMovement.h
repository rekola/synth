#pragma once

#include "Chords.h"

#include <cstddef>
#include <optional>
#include <string>
#include <utility>
#include <vector>

// Which chords of a scale lead well to which: the chords its degrees give, and how smooth it is to go from one to another.
namespace chords {

// A chord, whichever of its notes it is played from.
struct ChordNode {
  std::vector<std::size_t> notes;   // gamut indices, rising from the note it is named after
  std::vector<std::size_t> degrees; // the scale's notes whose key enters this chord (with no bass), in the scale's order; none for a chord only offered as another one
  std::string name;                 // "C harmonic seventh"
  Direction direction = Direction::UPWARD;
};

// Every chord of up to four notes that chord entry offers for a note of the scale (complete()), each once: those a key enters
// first, in the order of the degrees, then the others. Empty for a scale with no chords.
std::vector<ChordNode> chordsOffered(const ScaleChords & scale);

// How a chord goes over into another. The same both ways: tension and resolution are not in it.
struct Movement {
  int kept = 0;           // the notes the two share
  double cents = 0.0;     // how far a voice moves on average, each going to a note of the other chord the nearest way in all
  double root = 0.0;      // how simple the interval between the two roots is: 1 for the same root or a fifth, toward 0
  double score = 0.0;     // the three together, 0 to 1
};

// What each of the three counts for in the score; they sum to 1. First guesses, to be set by ear.
constexpr double kKeptWeight = 0.4, kSmoothWeight = 0.3, kRootWeight = 0.3;
// A voice that moves this far on average is not smooth at all.
constexpr double kFarthestCents = 200.0;

Movement movement(const ChordNode & from, const ChordNode & to);

// The movements worth showing: each chord's `most` best, and the best that join chords these leave apart, so that every chord
// can be reached. By the indices of the two chords (the lower first).
struct ChordEdge {
  std::size_t a = 0, b = 0;
  Movement movement;
};
std::vector<ChordEdge> bestMovements(const std::vector<ChordNode> & nodes, std::size_t most);

// The chord as note values: with nothing before it, rising from its root in the octave of `middle`; after a chord, each
// voice of that one going to the note movement() pairs it with, so that a movement sounds as it was judged. Moved by whole
// octaves where it has wandered an octave from `middle`. The values are in the order of the chord's notes, and `before_notes`
// is what this gave for `before`. `key` is the scale's.
std::vector<int> voicedAfter(const ScaleChords & scale, const ChordNode * before, const std::vector<int> & before_notes, const ChordNode & chord, int middle, int key);

} // namespace chords
