#pragma once

#include "Chords.h"

#include <cstddef>
#include <optional>
#include <string>
#include <utility>
#include <vector>

// Which chords of a scale lead well to which: the chords its degrees give, and how smooth it is to go from one to another.
namespace chords {

// An exact chord interpretation, whichever of its notes it is played from.
// Different roots/tops and directions can share a pitch-class set.
struct ChordNode {
  std::vector<std::size_t> notes;   // gamut indices, rising from the note it is named after
  std::vector<std::size_t> degrees; // the scale's notes whose key enters this chord as its Alto, in the scale's order; none for a chord only offered as another one
  std::string name;                 // "C harmonic seventh"
  Direction direction = Direction::UPWARD;
  std::size_t root = 0; // the harmonic root or subharmonic top, not an audition degree
};

// Every chord of three or four notes that chord entry offers for a note of the scale (complete()), each once: those a key enters
// as its Alto, in the order of the degrees, then the others. Empty for a scale with no chords.
std::vector<ChordNode> chordsOffered(const ScaleChords & scale);

// How a chord goes over into another. The same both ways: tension and resolution are not in it.
struct Movement {
  int kept = 0;           // the notes the two share
  double cents = 0.0;     // mean circular assignment distance, including unmatched voices
  double largest = 0.0;   // largest movement in that minimum-total-cost assignment
  double root = 0.0;      // octave-independent harmonic lattice affinity
  double structure = 0.0; // overlap of exact intervals from the root/top, in its direction
  double smooth = 0.0;    // continuous voice-leading affinity (mean and largest movement)
  double score = 0.0;     // all components together, 0 to 1
};

// Relative weights for a symmetric, exploratory affinity, not a theory of
// resolution: voice leading dominates; exact common tones complement it.
constexpr double kKeptWeight = 0.10, kSmoothWeight = 0.50, kRootWeight = 0.25, kStructureWeight = 0.15;
// Characteristic costs, not cutoffs: 200 cents mean movement and 400 cents
// largest movement contribute equally to the exponent of smoothness.
constexpr double kMeanCents = 200.0, kLargestCents = 400.0;

Movement movement(const ChordNode & from, const ChordNode & to);

// The movements worth showing: each chord's `most` best, and the best that join chords these leave apart, so that every chord
// can be reached. Apply the same rule between preferred key chords so alternatives cannot hide all their direct relationships.
// By the indices of the two chords (the lower first), ranked by decreasing score.
struct ChordEdge {
  std::size_t a = 0, b = 0;
  Movement movement;
};
std::vector<ChordEdge> bestMovements(const std::vector<ChordNode> & nodes, std::size_t most);

// The chord as note values: with nothing before it, rising from its root or hanging from its top in the octave of `middle`; after a chord, each
// voice of that one going to the note movement() pairs it with, so that a movement sounds as it was judged. Moved by whole
// octaves where it has wandered an octave from `middle`. The values are in the order of the chord's notes, and `before_notes`
// is what this gave for `before`. `key` is the scale's.
std::vector<int> voicedAfter(const ScaleChords & scale, const ChordNode * before, const std::vector<int> & before_notes, const ChordNode & chord, int middle, int key);

} // namespace chords
