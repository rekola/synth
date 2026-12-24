#include "ChordMovement.h"

#include "Gamut.h"

#include <algorithm>
#include <cmath>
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
  double least = std::numeric_limits<double>::infinity();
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

std::vector<ChordNode> firstChords(const ScaleChords & scale) {
  std::vector<ChordNode> out;
  if (!scale.hasChords()) return out;
  std::vector<std::set<std::size_t>> seen;
  for (auto degree : scaleGamutIndices(scale.lists())) {
    if (!scale.holds(degree)) continue;
    const auto chords = scale.chordsOf(degree);
    if (chords.empty()) continue;
    const Entry & entry = *chords.front();
    std::set<std::size_t> notes(entry.notes.begin(), entry.notes.end());
    std::size_t at = 0;
    while (at < out.size() && (seen[at] != notes || out[at].notes.front() != entry.root)) at++;
    if (at == out.size()) {
      Entry named = entry;
      std::sort(named.notes.begin(), named.notes.end(), [&](std::size_t a, std::size_t b) {
        auto above = [&](std::size_t note) {
          const double cents = ratioOf(note).cents() - ratioOf(entry.root).cents();
          return cents < -1e-9 ? cents + 1200.0 : cents;
        };
        return above(a) < above(b);
      });
      seen.push_back(std::move(notes));
      out.push_back({named.notes, {}, scale.chordName(named), directionOf(entry.kind)});
    }
    out[at].degrees.push_back(degree);
  }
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
  out.score = kKeptWeight * kept + kSmoothWeight * smooth + kRootWeight * out.root;
  return out;
}

std::vector<ChordEdge> bestMovements(const std::vector<ChordNode> & nodes, std::size_t most) {
  std::vector<ChordEdge> all;
  for (std::size_t a = 0; a < nodes.size(); a++) {
    for (std::size_t b = a + 1; b < nodes.size(); b++) all.push_back({a, b, movement(nodes[a], nodes[b])});
  }
  std::stable_sort(all.begin(), all.end(), [](const ChordEdge & x, const ChordEdge & y) { return x.movement.score > y.movement.score; });
  // An edge stays while either of its chords has fewer than `most` better ones.
  std::vector<std::size_t> better(nodes.size(), 0);
  std::vector<ChordEdge> out;
  for (auto & edge : all) {
    if (better[edge.a] < most || better[edge.b] < most) out.push_back(edge);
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
