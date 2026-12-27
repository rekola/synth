#include "ChordMovement.h"

#include "Gamut.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <limits>
#include <map>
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
  double cents = 0.0;                                     // the mean distance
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
  double least = std::numeric_limits<double>::max();
  do {
    double sum = 0.0;
    for (std::size_t f = 0; f < few.size(); f++) sum += distance(f, order[f]);
    if (sum < least - 1e-9) {
      least = sum;
      best = order;
    }
  } while (std::next_permutation(order.begin(), order.end()));
  double total = least;
  for (std::size_t i = 0; i < many.size(); i++) {
    std::size_t f = i;
    if (i >= few.size()) {
      f = 0;
      for (std::size_t other = 1; other < few.size(); other++) {
        if (distance(other, best[i]) < distance(f, best[i])) f = other;
      }
      total += distance(f, best[i]);
    }
    out.pairs.push_back(swapped ? std::pair{best[i], f} : std::pair{f, best[i]});
  }
  out.cents = total / static_cast<double>(many.size());
  return out;
}

// The bits of an interval's numbers, whichever way round it is taken: a fifth and a fourth are log2(6).
double complexity(std::size_t from, std::size_t to) {
  const Ratio a = ratioOf(from), b = ratioOf(to);
  const Ratio up = Ratio(static_cast<std::int64_t>(b.num) * a.den, static_cast<std::int64_t>(b.den) * a.num).reduced();
  const Ratio down = Ratio(up.den, up.num).reduced();
  auto bits = [](const Ratio & r) { return std::log2(static_cast<double>(r.num) * r.den); };
  return std::min(bits(up), bits(down));
}

} // namespace

std::vector<ChordNode> chordsOffered(const ScaleChords & scale) {
  std::vector<ChordNode> out;
  if (!scale.hasChords()) return out;
  std::map<std::set<std::size_t>, std::size_t> at; // by its notes
  auto nodeOf = [&](const Completion & chord) {
    const auto & notes = chord.whole.empty() ? chord.ratios : chord.whole;
    const auto [found, added] = at.try_emplace(std::set<std::size_t>(notes.begin(), notes.end()), out.size());
    if (!added) return found->second;
    ChordNode node;
    node.notes.assign(found->first.begin(), found->first.end());
    // A triad read down from its top note is named after its lowest, and is the chord the lists have upward from there.
    const bool hung_triad = chord.whole.empty() && chord.triad && chord.downward;
    const std::size_t root = hung_triad ? chord.ratios.back() : chord.root;
    std::sort(node.notes.begin(), node.notes.end(), [&](std::size_t a, std::size_t b) {
      auto above = [&](std::size_t note) {
        const double cents = ratioOf(note).cents() - ratioOf(root).cents();
        return cents < -1e-9 ? cents + 1200.0 : cents;
      };
      return above(a) < above(b);
    });
    // Named from its own root, not from the note it was found at. A run has no kind, and its name is its own.
    node.name = chord.whole.empty() ? chord.name : scale.chordName(Entry{node.notes, chord.kind, chord.root}) + (chord.borrowed ? " (borrowed)" : "");
    node.direction = chord.downward && !hung_triad ? Direction::DOWNWARD : Direction::UPWARD;
    out.push_back(std::move(node));
    return out.size() - 1;
  };
  std::vector<Completion> others;
  for (auto degree : scaleGamutIndices(scale.lists())) {
    // An octave high enough for a chord to hang from the note.
    const int value = scale.key() + 5 * scale.edo() + scale.stepOf(degree);
    auto result = complete(scale, {value}, kAltoColumns, {{value, degree}});
    if (result.status != Status::OK) continue;
    out[nodeOf(result.chords.front())].degrees.push_back(degree);
    others.insert(others.end(), std::next(result.chords.begin()), result.chords.end());
  }
  for (auto & chord : others) nodeOf(chord);
  return out;
}

Movement movement(const ChordNode & from, const ChordNode & to) {
  Movement out;
  if (from.notes.empty() || to.notes.empty()) return out;
  for (auto note : from.notes) out.kept += std::find(to.notes.begin(), to.notes.end(), note) != to.notes.end();
  out.cents = pair(from.notes, to.notes).cents;
  const double bits = complexity(from.notes.front(), to.notes.front()), fifth = std::log2(6.0);
  out.root = bits <= fifth ? 1.0 : fifth / bits;
  const double kept = static_cast<double>(out.kept) / static_cast<double>(std::max(from.notes.size(), to.notes.size()));
  const double smooth = std::max(0.0, 1.0 - out.cents / kFarthestCents);
  // Many movements score the same: rounded, or the last bit, which differs from build to build, would rank them.
  out.score = std::round((kKeptWeight * kept + kSmoothWeight * smooth + kRootWeight * out.root) * 1e6) / 1e6;
  return out;
}

std::vector<ChordEdge> bestMovements(const std::vector<ChordNode> & nodes, std::size_t most) {
  std::vector<ChordEdge> all;
  for (std::size_t a = 0; a < nodes.size(); a++) {
    for (std::size_t b = a + 1; b < nodes.size(); b++) all.push_back({a, b, movement(nodes[a], nodes[b])});
  }
  std::stable_sort(all.begin(), all.end(), [](const ChordEdge & x, const ChordEdge & y) { return x.movement.score > y.movement.score; });
  // An edge stays while either of its chords has fewer than `most` better ones, or where nothing better joins the two at all.
  std::vector<std::size_t> part(nodes.size());
  std::iota(part.begin(), part.end(), std::size_t{0});
  std::vector<std::size_t> better(nodes.size(), 0);
  std::vector<ChordEdge> out;
  for (auto & edge : all) {
    const std::size_t a = part[edge.a], b = part[edge.b];
    if (better[edge.a] < most || better[edge.b] < most || a != b) {
      out.push_back(edge);
      std::replace(part.begin(), part.end(), b, a);
    }
    better[edge.a]++;
    better[edge.b]++;
  }
  return out;
}

std::vector<int> voicedAfter(const ScaleChords & scale, const ChordNode * before, const std::vector<int> & before_notes, const ChordNode & chord, int middle, int key) {
  std::vector<int> out;
  const int edo = scale.edo();
  if (edo <= 0 || chord.notes.empty()) return out;
  auto stepAt = [&](std::size_t note) { return key + scale.stepOf(note); };
  if (before && !before_notes.empty() && before_notes.size() == before->notes.size()) {
    out.resize(chord.notes.size());
    for (auto [from, to] : pair(before->notes, chord.notes).pairs) {
      const int voice = before_notes[from], step = stepAt(chord.notes[to]);
      out[to] = step + edo * static_cast<int>(std::lround(static_cast<double>(voice - step) / edo));
    }
    double mean = 0.0;
    for (int note : out) mean += static_cast<double>(note) / static_cast<double>(out.size());
    // A chord's own middle is half an octave above its root.
    const int octaves = static_cast<int>((mean - middle - edo / 2.0) / edo);
    for (int & note : out) note -= octaves * edo;
  } else {
    const int root = stepAt(chord.notes.front()), lowest = middle + (((root - middle) % edo) + edo) % edo;
    for (auto note : chord.notes) out.push_back(lowest + (((stepAt(note) - root) % edo) + edo) % edo);
  }
  return out;
}

} // namespace chords
