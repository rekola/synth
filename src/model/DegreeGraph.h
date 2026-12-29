#pragma once

#include "Chords.h"

#include <cstddef>
#include <optional>
#include <string>
#include <utility>
#include <vector>

// The degrees of a scale as harmonic destinations, and how well one leads to another. A degree is a root; the register says
// which of its structures is heard.
namespace chords {

// A set of notes built from a root or hanging from a top. Two of different roots and directions can share a pitch-class set.
struct RootedChord {
  std::vector<std::size_t> notes; // gamut indices, rising from the root or top
  std::string name;               // "C harmonic seventh"
  Direction direction = Direction::UPWARD;
  std::size_t root = 0; // the harmonic root or subharmonic top
};

// A root of the scale with what its key plays at each register. The other direction's chords, inversions and voicings are the
// chord palette's and make no degree.
struct Degree {
  std::size_t ratio = 0; // gamut index
  RootedChord tenor;     // the note alone where the scale has no fifth for it (the diamond's tritones)
  std::optional<RootedChord> alto;
};

// The scale's own notes, by ascending ratio. Empty for a scale with no chords.
std::vector<Degree> degreesOf(const ScaleChords & scale);
// A root of the scale or of the other one (isRoot()), with the chords it has there.
Degree degreeOn(const ScaleChords & scale, std::size_t ratio);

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

Movement movement(const RootedChord & from, const RootedChord & to);

// How near two notes of the gamut are by the exact interval between them alone, octaves apart: 1 for a fifth or a fourth, less
// the larger the odd parts of its ratio. The same both ways and for the reciprocal interval; the chords on the notes are not in it.
double degreeAffinity(std::size_t from, std::size_t to);

// How a degree goes over into another whose structure of register `heard` is next. The affinity of the degrees is what the graph
// is built on; how the Tenors and the Altos compare is said beside it.
struct Transition {
  double degree = 0.0; // degreeAffinity() of the roots
  Movement tenor;
  std::optional<Movement> alto; // from the structure that sounds at `from` to the destination's Alto, where that is heard
};
// `sounding` is the register heard at `from`, which is its Tenor where it has no Alto.
Transition transition(const Degree & from, Register sounding, const Degree & to, Register heard);

// The odd parts of an interval whose product is at most this always make an edge: 3/2, 5/4, 7/4 and 9/8, with their inversions.
constexpr int kEdgeOddProduct = 9;
// The `most` the degree graph is drawn with.
constexpr std::size_t kNearestOfEach = 2;

// The pairs of notes worth an edge, by degreeAffinity(): the simple intervals (kEdgeOddProduct), those with fewer than `most`
// nearer ones at either end, and the nearest that join notes these leave apart, so that every note can be reached. Pairs equally near are taken or left together, so the
// order of the notes does not matter. By the indices into `ratios` (the lower first), the nearest first.
struct DegreeEdge {
  std::size_t a = 0, b = 0;
  double affinity = 0.0;
};
std::vector<DegreeEdge> degreeEdges(const std::vector<std::size_t> & ratios, std::size_t most);

// The chord as note values: with nothing before it, rising from its root or hanging from its top in the octave of `middle`; after a chord, each
// voice of that one going to the note movement() pairs it with, so that a movement sounds as it was judged. Moved by whole
// octaves where it has wandered an octave from `middle`. The values are in the order of the chord's notes, and `before_notes`
// is what this gave for `before`. `key` is the scale's.
std::vector<int> voicedAfter(const ScaleChords & scale, const RootedChord * before, const std::vector<int> & before_notes, const RootedChord & chord, int middle, int key);

} // namespace chords
