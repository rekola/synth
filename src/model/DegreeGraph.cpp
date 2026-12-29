#include "DegreeGraph.h"

#include "Gamut.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <limits>
#include <numeric>
#include <set>

namespace chords {

namespace {

Ratio ratioOf(std::size_t gamut_index) { return gamut::kExtendedDiamond[gamut_index].ratio; }

// Cents from one note to the nearest octave of another, -600 to 600.
double centsBetween(std::size_t from, std::size_t to) {
  const double cents = ratioOf(to).cents() - ratioOf(from).cents();
  return cents - 1200.0 * std::round(cents / 1200.0);
}

// The note of `to` each note of `from` goes to, so that the notes travel the least in all. Where the chords are of
// different sizes the notes of the larger that are left go to (or come from) the nearest.
struct Pairing {
  std::vector<std::pair<std::size_t, std::size_t>> pairs; // indices into the two chords' notes; every note of both is in one
  std::size_t primary = 0;                                // the one-to-one assignment, before the split/merged voices
  double cents = 0.0;
  double largest = 0.0;
};

Pairing pair(const std::vector<std::size_t> & from, const std::vector<std::size_t> & to) {
  Pairing out;
  if (from.empty() || to.empty()) return out;
  const bool swapped = from.size() > to.size();
  const auto & few = swapped ? to : from;
  const auto & many = swapped ? from : to;
  auto distance = [&](std::size_t f, std::size_t m) { return std::fabs(centsBetween(few[f], many[m])); };
  // A chord has six notes at most, so every order is tried.
  std::vector<std::size_t> order(many.size()), best;
  std::iota(order.begin(), order.end(), std::size_t{0});
  // Every extra voice also contributes its nearest movement. Including it
  // *during* the search is necessary: optimizing only the one-to-one
  // assignment does not minimize the total for unequal cardinalities.
  std::vector<std::size_t> nearest(many.size());
  for (std::size_t m = 0; m < many.size(); ++m) {
    for (std::size_t f = 1; f < few.size(); ++f) {
      if (distance(f, m) < distance(nearest[m], m)) nearest[m] = f;
    }
  }
  double least = std::numeric_limits<double>::max();
  double smallest_max = std::numeric_limits<double>::max();
  do {
    double sum = 0.0, largest = 0.0;
    for (std::size_t i = 0; i < many.size(); ++i) {
      const auto f = i < few.size() ? i : nearest[order[i]];
      const double travel = distance(f, order[i]);
      sum += travel;
      largest = std::max(largest, travel);
    }
    if (sum < least - 1e-9 || (std::abs(sum - least) < 1e-9 && largest < smallest_max - 1e-9)) {
      least = sum;
      smallest_max = largest;
      best = order;
    }
  } while (std::next_permutation(order.begin(), order.end()));
  out.primary = few.size();
  for (std::size_t i = 0; i < many.size(); ++i) {
    const auto f = i < few.size() ? i : nearest[best[i]];
    out.pairs.push_back(swapped ? std::pair{best[i], f} : std::pair{f, best[i]});
  }
  out.cents = least / static_cast<double>(many.size());
  out.largest = smallest_max;
  return out;
}

std::set<Ratio> structure(const RootedChord & node) {
  std::set<Ratio> out;
  for (auto note : node.notes) {
    if (note == node.root) continue;
    const Ratio interval = ratioOf(note) / ratioOf(node.root);
    out.insert(node.direction == Direction::UPWARD ? interval.reduced() : interval.mirror());
  }
  return out;
}

double structureAffinity(const RootedChord & a, const RootedChord & b) {
  const auto x = structure(a), y = structure(b);
  std::size_t shared = 0;
  for (Ratio r : x) shared += y.contains(r);
  const auto total = x.size() + y.size() - shared;
  return total == 0 ? 1.0 : static_cast<double>(shared) / static_cast<double>(total);
}

} // namespace

namespace {

RootedChord rootedChord(const Completion & chord) {
  RootedChord out;
  out.name = chord.name;
  out.root = chord.root;
  out.direction = chord.downward ? Direction::DOWNWARD : Direction::UPWARD;
  const std::set<std::size_t> pitches(chord.ratios.begin(), chord.ratios.end());
  out.notes.assign(pitches.begin(), pitches.end());
  std::sort(out.notes.begin(), out.notes.end(), [&](std::size_t a, std::size_t b) {
    return (ratioOf(a) / ratioOf(out.root)).reduced() < (ratioOf(b) / ratioOf(out.root)).reduced();
  });
  return out;
}

// The product of the two sides of the reduced interval between two notes, the powers of two left out.
long oddProduct(std::size_t from, std::size_t to) {
  const Ratio interval = (ratioOf(to) / ratioOf(from)).reduced();
  auto odd = [](long n) {
    while (n % 2 == 0) n /= 2;
    return n;
  };
  return odd(interval.num) * odd(interval.den);
}

} // namespace

// Octave-independent height of an exact local interval: the number of
// prime-lattice steps weighted by log2(prime), with the octave axis removed.
// Equivalently log2 of the product of the odd parts of its reduced fraction.
double degreeAffinity(std::size_t from, std::size_t to) {
  const double height = std::log2(static_cast<double>(oddProduct(from, to)));
  return height <= std::log2(3.0) ? 1.0 : std::log2(3.0) / height;
}

Degree degreeOn(const ScaleChords & scale, std::size_t ratio) {
  // An octave high enough for a chord to hang from the note.
  const int value = scale.key() + 5 * scale.edo() + scale.stepOf(ratio);
  auto preferred = [&](int size) -> std::optional<RootedChord> {
    const auto result = complete(scale, {value}, size, {{value, ratio}});
    if (result.chords.empty() || !result.chords.front().preferred) return std::nullopt;
    return rootedChord(result.chords.front());
  };
  Degree degree;
  degree.ratio = ratio;
  degree.tenor = preferred(kTenorColumns).value_or(RootedChord{{ratio}, scale.noteName(ratio), Direction::UPWARD, ratio});
  degree.alto = preferred(kAltoColumns);
  return degree;
}

std::vector<Degree> degreesOf(const ScaleChords & scale) {
  std::vector<Degree> out;
  if (!scale.hasChords()) return out;
  for (auto ratio : scaleGamutIndices(scale.lists())) out.push_back(degreeOn(scale, ratio));
  return out;
}

Movement movement(const RootedChord & from, const RootedChord & to) {
  Movement out;
  if (from.notes.empty() || to.notes.empty()) return out;
  for (auto note : from.notes) out.kept += std::find(to.notes.begin(), to.notes.end(), note) != to.notes.end();
  const auto assigned = pair(from.notes, to.notes);
  out.cents = assigned.cents;
  out.largest = assigned.largest;
  out.root = degreeAffinity(from.root, to.root);
  out.structure = structureAffinity(from, to);
  const double kept = static_cast<double>(out.kept) / static_cast<double>(std::max(from.notes.size(), to.notes.size()));
  out.smooth = std::exp(-0.5 * (out.cents / kMeanCents + out.largest / kLargestCents));
  // Many movements score the same: rounded, or the last bit, which differs from build to build, would rank them.
  out.score = std::round((kKeptWeight * kept + kSmoothWeight * out.smooth + kRootWeight * out.root + kStructureWeight * out.structure) * 1e6) / 1e6;
  return out;
}

Transition transition(const Degree & from, Register sounding, const Degree & to, Register heard) {
  Transition out;
  out.degree = degreeAffinity(from.ratio, to.ratio);
  out.tenor = movement(from.tenor, to.tenor);
  if (heard == Register::ALTO && to.alto) out.alto = movement(sounding == Register::ALTO && from.alto ? *from.alto : from.tenor, *to.alto);
  return out;
}

std::vector<DegreeEdge> degreeEdges(const std::vector<std::size_t> & ratios, std::size_t most) {
  // Two affinities this near are of intervals equally simple, which rounding tells apart differently in different builds.
  constexpr double kSame = 1e-9;
  std::vector<DegreeEdge> all;
  for (std::size_t a = 0; a < ratios.size(); a++) {
    for (std::size_t b = a + 1; b < ratios.size(); b++) all.push_back({a, b, degreeAffinity(ratios[a], ratios[b])});
  }
  std::sort(all.begin(), all.end(), [](const DegreeEdge & x, const DegreeEdge & y) {
    if (std::fabs(x.affinity - y.affinity) > kSame) return x.affinity > y.affinity;
    return std::pair(x.a, x.b) < std::pair(y.a, y.b);
  });
  std::vector<DegreeEdge> out;
  std::vector<std::size_t> part(ratios.size()), nearer(ratios.size(), 0);
  std::iota(part.begin(), part.end(), std::size_t{0});
  for (auto level = all.begin(); level != all.end();) {
    const auto end = std::find_if(level, all.end(), [&](const DegreeEdge & edge) { return level->affinity - edge.affinity > kSame; });
    const auto from = out.size();
    std::copy_if(level, end, std::back_inserter(out), [&](const DegreeEdge & edge) { return oddProduct(ratios[edge.a], ratios[edge.b]) <= kEdgeOddProduct || nearer[edge.a] < most || nearer[edge.b] < most || part[edge.a] != part[edge.b]; });
    for (auto i = from; i < out.size(); i++) {
      const auto joined = part[out[i].b];
      std::replace(part.begin(), part.end(), joined, part[out[i].a]);
    }
    for (; level != end; ++level) ++nearer[level->a], ++nearer[level->b];
  }
  return out;
}

std::vector<int> voicedAfter(const ScaleChords & scale, const RootedChord * before, const std::vector<int> & before_notes, const RootedChord & chord, int middle, int key) {
  std::vector<int> out;
  const int edo = scale.edo();
  if (edo <= 0 || chord.notes.empty()) return out;
  auto stepAt = [&](std::size_t note) { return key + scale.stepOf(note); };
  if (before && !before_notes.empty() && before_notes.size() == before->notes.size()) {
    out.resize(chord.notes.size());
    const auto assigned = pair(before->notes, chord.notes);
    // When voices merge, the secondary assignments describe voices that end,
    // not additional targets: do not overwrite a target's primary voicing.
    const auto count = before->notes.size() > chord.notes.size() ? assigned.primary : assigned.pairs.size();
    for (std::size_t i = 0; i < count; ++i) {
      auto [from, to] = assigned.pairs[i];
      const int voice = before_notes[from], step = stepAt(chord.notes[to]);
      const double desired = centsBetween(before->notes[from], chord.notes[to]) * edo / 1200.0;
      out[to] = step + edo * static_cast<int>(std::lround((voice + desired - step) / edo));
    }
    double mean = 0.0;
    for (int note : out) mean += static_cast<double>(note) / static_cast<double>(out.size());
    // A chord's own middle is half an octave above its root.
    const int octaves = static_cast<int>((mean - middle - edo / 2.0) / edo);
    for (int & note : out) note -= octaves * edo;
  } else {
    const int root = stepAt(chord.root), anchor = middle + (((root - middle) % edo) + edo) % edo;
    for (auto note : chord.notes) {
      const int step = stepAt(note);
      if (chord.direction == Direction::DOWNWARD)
        out.push_back(anchor - (((root - step) % edo) + edo) % edo);
      else
        out.push_back(anchor + (((step - root) % edo) + edo) % edo);
    }
  }
  return out;
}

} // namespace chords
