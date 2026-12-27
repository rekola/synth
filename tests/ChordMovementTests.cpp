#include "TestFramework.h"

#include "../src/model/ChordMovement.h"

#include <algorithm>
#include <cmath>
#include <set>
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

// What the graph shows for a note is what its key enters, and all that entry offers for it besides.
TEST(chord_movement_every_note_has_the_chord_its_key_enters_and_the_others_it_is_offered) {
  for (auto kind : {Scale::OTONAL, Scale::UTONAL, Scale::DIAMOND}) {
    for (auto tuning : {Tuning::EDO53, Tuning::EDO31}) {
      for (bool borrowed : {false, true}) {
        const ScaleChords scale(kind, tuning, 0, borrowed);
        const auto nodes = chordsOffered(scale);
        auto nodeWith = [&](const Completion & chord) {
          auto wanted = chord.ratios;
          std::sort(wanted.begin(), wanted.end());
          const ChordNode * found = nullptr;
          int count = 0;
          for (auto & node : nodes) {
            auto notes = node.notes;
            std::sort(notes.begin(), notes.end());
            if (notes != wanted || node.root != chord.root || (node.direction == Direction::DOWNWARD) != chord.downward) continue;
            found = &node;
            count++;
          }
          CHECK(count == 1);
          return found;
        };
        for (auto degree : scaleGamutIndices(kind)) {
          const int key = 5 * scale.edo() + scale.stepOf(degree);
          const auto entered = chordLevels(scale, std::nullopt, key, kAltoWidth, {{key, degree}});
          std::size_t holding = 0;
          for (auto & node : nodes) holding += static_cast<std::size_t>(std::count(node.degrees.begin(), node.degrees.end(), degree));
          CHECK(holding == (entered.status == Status::OK ? 1u : 0u));
          if (entered.status != Status::OK) continue;
          const auto * node = nodeWith(entered.chord);
          CHECK(node && std::count(node->degrees.begin(), node->degrees.end(), degree) == 1);
          for (auto & chord : complete(scale, {key}, kAltoColumns, {{key, degree}}).chords) CHECK(nodeWith(chord) != nullptr);
        }
      }
    }
  }
  CHECK(chordsOffered(ScaleChords(Scale::MAJOR, Tuning::EDO53, 0)).empty());
}

TEST(chord_movement_the_tritones_have_their_chords) {
  const auto nodes = chordsOffered(otonal());
  const auto & own = named(nodes, "F♯↑ 7♯9");
  CHECK(own.degrees.size() == 1 && otonal().noteName(own.degrees.front()) == "F♯↑");
  CHECK(named(nodes, "D subharmonic 7sus2").notes.size() == 4); // of F♭
  const ScaleChords utonal(Scale::UTONAL, Tuning::EDO53, 0);
  const auto mirrored = chordsOffered(utonal);
  CHECK(utonal.noteName(named(mirrored, "G♭↓ subharmonic 7♯9").degrees.front()) == "G♭↓");
}

TEST(chord_movement_is_the_same_both_ways_and_whole_to_itself) {
  const auto nodes = chordsOffered(otonal());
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
  const auto nodes = chordsOffered(otonal());
  // C E G A♯↑ to F A C D♯: the C stays.
  const auto fourth = movement(named(nodes, "C harmonic seventh"), named(nodes, "F harmonic seventh"));
  CHECK(fourth.kept == 1);
  CHECK_NEAR(fourth.root, 1.0, 1e-9);
  CHECK(fourth.cents > 0.0);
}

TEST(chord_movement_an_otonal_scale_and_its_mirror_score_alike) {
  auto scores = [](Scale scale) {
    std::vector<double> out;
    auto nodes = chordsOffered(ScaleChords(scale, Tuning::EDO53, 0));
    // The seventh chords: a triad and the like is named after its lowest note in both scales, which is no mirror image.
    std::erase_if(nodes, [](const ChordNode & node) { return node.name.find("harmonic seventh") == std::string::npos; });
    CHECK(nodes.size() == 7);
    for (auto & edge : bestMovements(nodes, nodes.size())) out.push_back(edge.movement.score);
    return out;
  };
  const auto up = scores(Scale::OTONAL), down = scores(Scale::UTONAL);
  CHECK(up.size() == down.size());
  for (std::size_t i = 0; i < std::min(up.size(), down.size()); i++) CHECK_NEAR(up[i], down[i], 1e-9);
}

TEST(chord_movement_each_chord_has_its_best_movements) {
  const auto nodes = chordsOffered(otonal());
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

TEST(chord_movement_keeps_the_two_interpretations_of_a_minor_triad_separate) {
  const auto nodes = chordsOffered(otonal());
  const auto & upward = named(nodes, "A minor");
  const auto & downward = named(nodes, "A minor (from E)");
  CHECK(upward.root != downward.root);
  CHECK(upward.direction == Direction::UPWARD);
  CHECK(downward.direction == Direction::DOWNWARD);
  CHECK(std::is_permutation(upward.notes.begin(), upward.notes.end(), downward.notes.begin(), downward.notes.end()));
}

// Many movements score the same: rounding, which is not the same in every build, does not choose among them.
TEST(chord_movement_equal_scores_are_in_the_order_of_the_chords) {
  for (auto kind : {Scale::OTONAL, Scale::UTONAL, Scale::DIAMOND}) {
    for (bool borrowed : {false, true}) {
      const auto nodes = chordsOffered(ScaleChords(kind, Tuning::EDO53, 0, borrowed));
      const auto edges = bestMovements(nodes, nodes.size()); // all of them
      int ties = 0;
      for (std::size_t i = 1; i < edges.size(); i++) {
        const auto & x = edges[i - 1];
        const auto & y = edges[i];
        if (std::fabs(x.movement.score - y.movement.score) > 1e-9) continue;
        ties++;
        CHECK(std::pair(x.a, x.b) < std::pair(y.a, y.b));
      }
      CHECK(ties > 0);
    }
  }
}

TEST(chord_movement_every_chord_can_be_reached) {
  for (auto kind : {Scale::OTONAL, Scale::UTONAL, Scale::DIAMOND}) {
    for (bool borrowed : {false, true}) {
      const auto nodes = chordsOffered(ScaleChords(kind, Tuning::EDO53, 0, borrowed));
      const auto edges = bestMovements(nodes, 2);
      std::vector<bool> reached(nodes.size(), false);
      reached[0] = true;
      for (std::size_t round = 0; round < nodes.size(); round++) {
        for (auto & edge : edges) {
          if (reached[edge.a] || reached[edge.b]) reached[edge.a] = reached[edge.b] = true;
        }
      }
      CHECK(std::count(reached.begin(), reached.end(), true) == static_cast<std::ptrdiff_t>(nodes.size()));
    }
  }
}

TEST(chord_movement_a_voice_goes_as_far_as_the_movement_says) {
  for (int key : {0, 9}) {
    const ScaleChords scale(Scale::OTONAL, Tuning::EDO53, key);
    const auto nodes = chordsOffered(scale);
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

TEST(chord_movement_exact_comma_variants_are_not_common_tones) {
  auto index = [](Ratio r) {
    for (std::size_t i = 0; i < gamut::kExtendedDiamond.size(); ++i)
      if (gamut::kExtendedDiamond[i].ratio == r) return i;
    return gamut::kExtendedDiamond.size();
  };
  const auto a = index(Ratio{15, 8}), b = index(Ratio{28, 15});
  ChordNode x{{a}, {}, "", Direction::UPWARD, a};
  ChordNode y{{b}, {}, "", Direction::UPWARD, b};
  const auto m = movement(x, y);
  CHECK(m.kept == 0);
  CHECK_NEAR(m.cents, (Ratio{225, 224}).cents(), 1e-8);
  CHECK_NEAR(m.largest, m.cents, 1e-8);
  CHECK(m.smooth > 0.95);
  CHECK(m.score < 1.0);
}

TEST(chord_movement_all_components_are_reciprocal) {
  auto mirror = [](ChordNode node) {
    for (auto & note : node.notes) note = gamut::kExtendedDiamond[note].mirror;
    node.root = gamut::kExtendedDiamond[node.root].mirror;
    node.direction = node.direction == Direction::UPWARD ? Direction::DOWNWARD : Direction::UPWARD;
    return node;
  };
  const auto nodes = chordsOffered(otonal());
  for (const auto & a : nodes) for (const auto & b : nodes) {
    const auto up = movement(a, b), down = movement(mirror(a), mirror(b));
    CHECK(up.kept == down.kept);
    CHECK_NEAR(up.cents, down.cents, 1e-8);
    CHECK_NEAR(up.largest, down.largest, 1e-8);
    CHECK_NEAR(up.root, down.root, 1e-8);
    CHECK_NEAR(up.structure, down.structure, 1e-8);
    CHECK_NEAR(up.score, down.score, 1e-8);
  }
  const auto same_shape = movement(named(nodes, "C harmonic seventh"), named(nodes, "F harmonic seventh"));
  CHECK_NEAR(same_shape.structure, 1.0, 1e-9);
  CHECK_NEAR(same_shape.root, 1.0, 1e-9);
}

TEST(chord_movement_does_not_depend_on_the_song_key) {
  const auto c = chordsOffered(otonal());
  const ScaleChords transposed(Scale::OTONAL, Tuning::EDO53, 9);
  const auto d = chordsOffered(transposed);
  CHECK(c.size() == d.size());
  for (std::size_t i = 0; i < std::min(c.size(), d.size()); ++i) {
    CHECK(c[i].notes == d[i].notes);
    CHECK(c[i].root == d[i].root);
    CHECK(c[i].degrees == d[i].degrees);
    CHECK(c[i].direction == d[i].direction);
  }
  const auto first = bestMovements(c, 2), second = bestMovements(d, 2);
  CHECK(first.size() == second.size());
  for (std::size_t i = 0; i < std::min(first.size(), second.size()); ++i) {
    CHECK(first[i].a == second[i].a && first[i].b == second[i].b);
    CHECK_NEAR(first[i].movement.score, second[i].movement.score, 1e-9);
  }
}

TEST(chord_movement_preferred_chords_keep_a_connected_backbone) {
  const auto nodes = chordsOffered(otonal());
  const auto edges = bestMovements(nodes, 2);
  std::set<std::size_t> reached{0};
  for (std::size_t i = 0; i < nodes.size(); ++i) {
    for (const auto & edge : edges) {
      if (nodes[edge.a].degrees.empty() || nodes[edge.b].degrees.empty()) continue;
      if (reached.contains(edge.a) || reached.contains(edge.b)) {
        reached.insert(edge.a);
        reached.insert(edge.b);
      }
    }
  }
  for (std::size_t i = 0; i < nodes.size(); ++i) {
    if (!nodes[i].degrees.empty()) CHECK(reached.contains(i));
  }
}
