#include "TestFramework.h"

#include "../src/model/ChordMovement.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

using namespace chords;

namespace {

const ScaleChords & otonal() {
  static const ScaleChords scale(Scale::OTONAL, Tuning::EDO53, 0);
  return scale;
}

const ChordNode & named(const std::vector<ChordNode> & nodes, const std::string & name) {
  for (auto & node : nodes) {
    if (node.name == name) return node;
  }
  CHECK(false);
  return nodes.front();
}

} // namespace

TEST(chord_movement_every_degree_with_a_chord_is_in_one_node) {
  for (auto kind : {Scale::OTONAL, Scale::UTONAL, Scale::DIAMOND}) {
    const ScaleChords scale(kind, Tuning::EDO53, 0);
    const auto nodes = firstChords(scale);
    std::vector<std::size_t> found, expected;
    for (auto & node : nodes) {
      found.insert(found.end(), node.degrees.begin(), node.degrees.end());
      for (auto degree : node.degrees) CHECK(std::find(node.notes.begin(), node.notes.end(), degree) != node.notes.end());
    }
    for (auto degree : scaleGamutIndices(kind)) {
      if (scale.holds(degree) && !scale.chordsOf(degree).empty()) expected.push_back(degree);
    }
    std::sort(found.begin(), found.end());
    std::sort(expected.begin(), expected.end());
    CHECK(found == expected);
  }
  CHECK(firstChords(ScaleChords(Scale::MAJOR, Tuning::EDO53, 0)).empty());
}

TEST(chord_movement_the_degrees_of_one_chord_share_its_node) {
  const auto nodes = firstChords(otonal());
  CHECK(nodes.size() == 7);
  const auto & tonic = named(nodes, "C harmonic seventh");
  CHECK(tonic.notes.size() == 4);
  CHECK(tonic.degrees.size() == 4); // C, E, G and A♯↑
  CHECK(otonal().noteName(tonic.notes.front()) == "C");
}

TEST(chord_movement_is_the_same_both_ways_and_whole_to_itself) {
  const auto nodes = firstChords(otonal());
  for (auto & a : nodes) {
    const auto same = movement(a, a);
    CHECK_NEAR(same.score, 1.0, 1e-9);
    CHECK(same.kept == static_cast<int>(a.notes.size()));
    CHECK_NEAR(same.cents, 0.0, 1e-9);
    for (auto & b : nodes) {
      const auto there = movement(a, b), back = movement(b, a);
      CHECK_NEAR(there.score, back.score, 1e-9);
      CHECK(there.score >= 0.0 && there.score <= 1.0);
      CHECK(there.kept == back.kept);
    }
  }
}

TEST(chord_movement_counts_the_notes_kept_and_how_far_the_others_go) {
  const auto nodes = firstChords(otonal());
  // C E G A♯↑ to F A C D♯: the C stays.
  const auto fourth = movement(named(nodes, "C harmonic seventh"), named(nodes, "F harmonic seventh"));
  CHECK(fourth.kept == 1);
  CHECK_NEAR(fourth.root, 1.0, 1e-9);
  CHECK(fourth.cents > 0.0);
}

TEST(chord_movement_an_otonal_scale_and_its_mirror_score_alike) {
  auto scores = [](Scale scale) {
    std::vector<double> out;
    const auto nodes = firstChords(ScaleChords(scale, Tuning::EDO53, 0));
    for (auto & edge : bestMovements(nodes, nodes.size())) out.push_back(edge.movement.score);
    return out;
  };
  const auto up = scores(Scale::OTONAL), down = scores(Scale::UTONAL);
  CHECK(up.size() == down.size());
  for (std::size_t i = 0; i < std::min(up.size(), down.size()); i++) CHECK_NEAR(up[i], down[i], 1e-9);
}

TEST(chord_movement_each_chord_has_its_best_movements) {
  const auto nodes = firstChords(otonal());
  const auto edges = bestMovements(nodes, 2);
  CHECK(edges.size() < nodes.size() * (nodes.size() - 1) / 2);
  for (std::size_t n = 0; n < nodes.size(); n++) {
    double best = 0.0, shown = 0.0;
    int joined = 0;
    for (std::size_t other = 0; other < nodes.size(); other++) {
      if (other != n) best = std::max(best, movement(nodes[n], nodes[other]).score);
    }
    for (auto & edge : edges) {
      CHECK(edge.a < edge.b);
      if (edge.a != n && edge.b != n) continue;
      joined++;
      shown = std::max(shown, edge.movement.score);
    }
    CHECK(joined >= 2);
    CHECK_NEAR(shown, best, 1e-9);
  }
  CHECK(bestMovements({}, 2).empty());
}

TEST(chord_movement_a_voice_goes_as_far_as_the_movement_says) {
  for (int key : {0, 9}) {
    const ScaleChords scale(Scale::OTONAL, Tuning::EDO53, key);
    const auto nodes = firstChords(scale);
    const int middle = 5 * 53;
    const ChordNode * before = nullptr;
    std::vector<int> sounding;
    // Round the chords several times: the voices never leave the middle, and always make the chord.
    for (std::size_t i = 0; i < 40; i++) {
      const auto & node = nodes[(i * 3) % nodes.size()];
      const auto notes = voicedAfter(scale, before, sounding, node, middle, key);
      CHECK(notes.size() == node.notes.size());
      for (std::size_t n = 0; n < notes.size(); n++) {
        CHECK(scale.degreeOf(notes[n]) == node.notes[n]);
        CHECK(notes[n] > middle - 53 && notes[n] < middle + 3 * 53);
      }
      // The voices together go as far as the movement says, but for whole octaves and the rounding to steps.
      if (before && notes.size() == sounding.size()) {
        auto from = sounding, to = notes;
        std::sort(from.begin(), from.end());
        std::sort(to.begin(), to.end());
        double sum = 0.0;
        for (std::size_t n = 0; n < to.size(); n++) sum += std::fabs(to[n] - from[n]) * 1200.0 / 53.0;
        const double mean = sum / static_cast<double>(to.size());
        if (mean < 600.0) CHECK_NEAR(mean, movement(*before, node).cents, 12.0);
      }
      before = &node;
      sounding = notes;
    }
  }
}
