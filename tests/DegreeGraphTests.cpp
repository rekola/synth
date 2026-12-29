#include "TestFramework.h"

#include "../src/model/DegreeGraph.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <string>
#include <vector>

using namespace chords;

namespace {

const ScaleChords & otonal() {
  static const ScaleChords scale(Scale::OTONAL, Tuning::EDO53, 0);
  return scale;
}

const Degree & named(const std::vector<Degree> & degrees, const ScaleChords & scale, const std::string & name) {
  for (auto & degree : degrees) {
    if (scale.noteName(degree.ratio) == name) return degree;
  }
  CHECK(false);
  return degrees.front();
}

RootedChord altoOf(const std::vector<Degree> & degrees, const std::string & name) {
  const auto & alto = named(degrees, otonal(), name).alto;
  CHECK(alto.has_value());
  return alto.value_or(RootedChord());
}

// Every structure the graph can sound.
std::vector<RootedChord> structures(const std::vector<Degree> & degrees) {
  std::vector<RootedChord> out;
  for (auto & degree : degrees) {
    out.push_back(degree.tenor);
    if (degree.alto) out.push_back(*degree.alto);
  }
  return out;
}

} // namespace

// One node for each note of the scale, with what its key plays at each register.
TEST(degree_graph_has_each_note_of_the_scale_once_with_what_its_key_plays) {
  for (auto kind : {Scale::OTONAL, Scale::UTONAL, Scale::DIAMOND}) {
    for (auto tuning : {Tuning::EDO53, Tuning::EDO31}) {
      const ScaleChords scale(kind, tuning, 0);
      const auto degrees = degreesOf(scale);
      const auto natives = scaleGamutIndices(kind);
      CHECK(degrees.size() == natives.size());
      for (std::size_t i = 0; i < std::min(degrees.size(), natives.size()); i++) {
        const auto & degree = degrees[i];
        CHECK(degree.ratio == natives[i]);
        const int key = 5 * scale.edo() + scale.stepOf(degree.ratio);
        const std::map<int, std::size_t> known{{key, degree.ratio}};
        auto same = [](std::vector<std::size_t> a, std::vector<std::size_t> b) {
          std::sort(a.begin(), a.end());
          std::sort(b.begin(), b.end());
          return a == b;
        };
        const auto tenor = chordLevels(scale, std::nullopt, key, kTenorWidth, known);
        CHECK(same(degree.tenor.notes, tenor.chord.ratios) && degree.tenor.name == tenor.chord.name);
        const auto alto = chordLevels(scale, std::nullopt, key, kAltoWidth, known);
        CHECK(degree.alto.has_value() == (alto.status == Status::OK));
        if (degree.alto) CHECK(same(degree.alto->notes, alto.chord.ratios) && degree.alto->name == alto.chord.name);
      }
    }
  }
  CHECK(degreesOf(ScaleChords(Scale::MAJOR, Tuning::EDO53, 0)).empty());
}

// Every degree of the scales has a Tenor and an Alto, and the supporting notes in them are no nodes. A degree of the diamond whose
// chord ends at the Tenor is a degree like the others.
TEST(degree_graph_has_a_tenor_and_an_alto_on_every_degree_of_the_scales) {
  for (auto kind : {Scale::OTONAL, Scale::UTONAL}) {
    const auto degrees = degreesOf(ScaleChords(kind, Tuning::EDO53, 0));
    CHECK(degrees.size() == 16);
    CHECK(std::count_if(degrees.begin(), degrees.end(), [](const Degree & d) { return d.alto.has_value(); }) == 16);
    for (auto & degree : degrees) CHECK(degree.tenor.notes.size() == 2);
  }
  const ScaleChords diamond(Scale::DIAMOND, Tuning::EDO53, 0);
  const auto degrees = degreesOf(diamond);
  CHECK(named(degrees, diamond, "D♯").tenor.name == "D♯ harmonic fifth");
  CHECK(!named(degrees, diamond, "D♯").alto);
}

// The degrees' own affinity is of the interval between them, whatever register is heard; the Tenors and the Altos are compared beside it.
TEST(degree_graph_a_transition_tells_the_degrees_the_tenors_and_the_altos_apart) {
  for (auto kind : {Scale::OTONAL, Scale::UTONAL, Scale::DIAMOND}) {
    const auto degrees = degreesOf(ScaleChords(kind, Tuning::EDO53, 0));
    for (auto & from : degrees) {
      for (auto & to : degrees) {
        const auto tenor = transition(from, Register::TENOR, to, Register::TENOR);
        CHECK(!tenor.alto);
        CHECK_NEAR(tenor.degree, degreeAffinity(from.ratio, to.ratio), 1e-12);
        CHECK_NEAR(tenor.tenor.score, movement(from.tenor, to.tenor).score, 1e-12);
        for (auto sounding : {Register::TENOR, Register::ALTO}) {
          const auto alto = transition(from, sounding, to, Register::ALTO);
          CHECK_NEAR(alto.degree, tenor.degree, 1e-12);
          CHECK(alto.alto.has_value() == to.alto.has_value());
          // An Alto is heard after what sounds: the Tenor where the degree left has no Alto.
          if (alto.alto && to.alto) CHECK_NEAR(alto.alto->score, movement(sounding == Register::ALTO && from.alto ? *from.alto : from.tenor, *to.alto).score, 1e-12);
        }
      }
    }
  }
}

TEST(degree_graph_affinity_is_the_simplicity_of_the_interval) {
  auto index = [](Ratio ratio) {
    for (std::size_t i = 0; i < gamut::kExtendedDiamond.size(); i++) {
      if (gamut::kExtendedDiamond[i].ratio == ratio) return i;
    }
    CHECK(false);
    return std::size_t{0};
  };
  const auto c = index({1, 1});
  double last = 1.0;
  CHECK_NEAR(degreeAffinity(c, c), 1.0, 1e-12);
  CHECK_NEAR(degreeAffinity(c, index({4, 3})), 1.0, 1e-12);
  for (auto ratio : {Ratio{3, 2}, Ratio{5, 4}, Ratio{7, 4}, Ratio{5, 3}, Ratio{7, 6}, Ratio{7, 5}, Ratio{15, 14}}) {
    const double affinity = degreeAffinity(c, index(ratio));
    CHECK(affinity <= last && affinity > 0.0);
    CHECK_NEAR(affinity, degreeAffinity(index(ratio), c), 1e-12);
    CHECK_NEAR(affinity, degreeAffinity(c, index(ratio.mirror())), 1e-12);
    last = affinity;
  }
}

// The paths of the diamond each keep one of its harmonic identities: two of its notes p/q that are joined have the p or the q in
// common, though the affinity knows only the interval between them. The fourth and the fifth, a 9/8 apart, are the exception.
TEST(degree_graph_joins_diamond_notes_that_share_an_identity) {
  const auto ratios = scaleGamutIndices(Scale::DIAMOND);
  auto places = [&](std::size_t at) {
    std::vector<std::pair<int, int>> out;
    for (int p : {1, 3, 5, 7}) {
      for (int q : {1, 3, 5, 7}) {
        if (Ratio{p, q}.reduced() == gamut::kExtendedDiamond[ratios[at]].ratio) out.emplace_back(p, q);
      }
    }
    return out;
  };
  for (auto & edge : degreeEdges(ratios, 2)) {
    const Ratio interval = (gamut::kExtendedDiamond[ratios[edge.b]].ratio / gamut::kExtendedDiamond[ratios[edge.a]].ratio).reduced();
    bool shared = false;
    for (auto [p, q] : places(edge.a)) {
      for (auto [r, t] : places(edge.b)) shared = shared || p == r || q == t;
    }
    CHECK(shared != (interval == Ratio{9, 8}));
  }
}

TEST(chord_movement_is_the_same_both_ways_and_whole_to_itself) {
  const auto nodes = structures(degreesOf(otonal()));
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
  const auto degrees = degreesOf(otonal());
  // C E G A♯↑ to F A C D♯: the C stays.
  const auto fourth = movement(altoOf(degrees, "C"), altoOf(degrees, "F"));
  CHECK(fourth.kept == 1);
  CHECK_NEAR(fourth.root, 1.0, 1e-9);
  CHECK(fourth.cents > 0.0);
}

// The paths of the utonal scale are the otonal ones between the reciprocals.
TEST(degree_graph_of_the_utonal_scale_is_the_mirror_of_the_otonal) {
  auto pathsOf = [](Scale scale, bool mirrored) {
    const auto ratios = scaleGamutIndices(scale);
    std::set<std::pair<std::size_t, std::size_t>> out;
    for (auto & edge : degreeEdges(ratios, 2)) {
      auto a = ratios[edge.a], b = ratios[edge.b];
      if (mirrored) a = gamut::kExtendedDiamond[a].mirror, b = gamut::kExtendedDiamond[b].mirror;
      out.emplace(std::min(a, b), std::max(a, b));
    }
    return out;
  };
  CHECK(pathsOf(Scale::OTONAL, true) == pathsOf(Scale::UTONAL, false));
  CHECK(pathsOf(Scale::DIAMOND, true) == pathsOf(Scale::DIAMOND, false));
}

// Every pair a simple interval apart is joined, however many nearer notes either has, and in the scales that makes 27 paths.
TEST(degree_graph_joins_every_simple_interval) {
  auto index = [](Ratio ratio) {
    const auto at = std::find_if(gamut::kExtendedDiamond.begin(), gamut::kExtendedDiamond.end(), [&](const GamutNote & note) { return note.ratio == ratio; });
    CHECK(at != gamut::kExtendedDiamond.end());
    return static_cast<std::size_t>(at - gamut::kExtendedDiamond.begin());
  };
  const std::set<Ratio> simple = {{3, 2}, {4, 3}, {5, 4}, {8, 5}, {7, 4}, {8, 7}, {9, 8}, {16, 9}};
  for (auto kind : {Scale::OTONAL, Scale::UTONAL, Scale::DIAMOND}) {
    const auto ratios = scaleGamutIndices(kind);
    std::set<std::pair<std::size_t, std::size_t>> joined;
    for (auto & edge : degreeEdges(ratios, 2)) joined.emplace(edge.a, edge.b);
    for (std::size_t a = 0; a < ratios.size(); a++) {
      for (std::size_t b = a + 1; b < ratios.size(); b++) {
        const Ratio interval = (gamut::kExtendedDiamond[ratios[b]].ratio / gamut::kExtendedDiamond[ratios[a]].ratio).reduced();
        if (simple.contains(interval)) CHECK(joined.contains({a, b}));
      }
    }
    if (kind != Scale::DIAMOND) CHECK(joined.size() == 27);
    if (kind != Scale::OTONAL) continue;
    auto place = [&](Ratio ratio) { return static_cast<std::size_t>(std::find(ratios.begin(), ratios.end(), index(ratio)) - ratios.begin()); };
    for (auto [low, high] : std::vector<std::pair<Ratio, Ratio>>{{{1, 1}, {9, 8}}, {{4, 3}, {3, 2}}, {{5, 3}, {15, 8}}}) CHECK(joined.contains({place(low), place(high)}));
  }
}

TEST(degree_graph_each_degree_is_joined_to_its_nearest) {
  const auto nodes = scaleGamutIndices(Scale::OTONAL);
  const auto edges = degreeEdges(nodes, 2);
  CHECK(edges.size() < nodes.size() * (nodes.size() - 1) / 4);
  for (std::size_t n = 0; n < nodes.size(); n++) {
    double best = 0.0, shown = 0.0;
    int joined = 0;
    for (std::size_t other = 0; other < nodes.size(); other++) {
      if (other != n) best = std::max(best, degreeAffinity(nodes[n], nodes[other]));
    }
    for (auto & edge : edges) {
      CHECK(edge.a < edge.b);
      if (edge.a != n && edge.b != n) continue;
      joined++;
      shown = std::max(shown, edge.affinity);
    }
    CHECK(joined >= 2);
    CHECK_NEAR(shown, best, 1e-9);
  }
  CHECK(degreeEdges({}, 2).empty());
}

// Many pairs are equally near: neither their order nor rounding chooses among them.
TEST(degree_graph_paths_do_not_depend_on_the_order_of_the_degrees) {
  for (auto kind : {Scale::OTONAL, Scale::UTONAL, Scale::DIAMOND}) {
    auto paths = [](const std::vector<std::size_t> & ratios) {
      std::set<std::pair<std::size_t, std::size_t>> out;
      for (auto & edge : degreeEdges(ratios, 2)) out.emplace(std::min(ratios[edge.a], ratios[edge.b]), std::max(ratios[edge.a], ratios[edge.b]));
      return out;
    };
    auto ratios = scaleGamutIndices(kind);
    const auto forward = paths(ratios);
    std::reverse(ratios.begin(), ratios.end());
    CHECK(paths(ratios) == forward);
    std::rotate(ratios.begin(), ratios.begin() + 5, ratios.end());
    CHECK(paths(ratios) == forward);
  }
}

TEST(degree_graph_every_degree_can_be_reached) {
  for (auto kind : {Scale::OTONAL, Scale::UTONAL, Scale::DIAMOND}) {
    const auto nodes = scaleGamutIndices(kind);
    const auto edges = degreeEdges(nodes, 2);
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

TEST(chord_movement_a_voice_goes_as_far_as_the_movement_says) {
  for (int key : {0, 9}) {
    const ScaleChords scale(Scale::OTONAL, Tuning::EDO53, key);
    const auto nodes = structures(degreesOf(scale));
    const int middle = 5 * 53;
    const RootedChord * before = nullptr;
    std::vector<int> sounding;
    // Round the chords several times: the voices never leave the middle, and always make the chord.
    for (std::size_t i = 0; i < 40; i++) {
      const auto & node = nodes[(i * 3) % nodes.size()];
      const auto notes = voicedAfter(scale, before, sounding, node, middle, key);
      CHECK(notes.size() == node.notes.size());
      for (std::size_t n = 0; n < notes.size(); n++) {
        CHECK(scale.matches(notes[n], node.notes[n]));
        CHECK(notes[n] > middle - 2 * 53 && notes[n] < middle + 3 * 53);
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
  RootedChord x{{a}, "", Direction::UPWARD, a};
  RootedChord y{{b}, "", Direction::UPWARD, b};
  const auto m = movement(x, y);
  CHECK(m.kept == 0);
  CHECK_NEAR(m.cents, (Ratio{225, 224}).cents(), 1e-8);
  CHECK_NEAR(m.largest, m.cents, 1e-8);
  CHECK(m.smooth > 0.95);
  CHECK(m.score < 1.0);
}

TEST(chord_movement_all_components_are_reciprocal) {
  auto mirror = [](RootedChord node) {
    for (auto & note : node.notes) note = gamut::kExtendedDiamond[note].mirror;
    node.root = gamut::kExtendedDiamond[node.root].mirror;
    node.direction = node.direction == Direction::UPWARD ? Direction::DOWNWARD : Direction::UPWARD;
    return node;
  };
  const auto degrees = degreesOf(otonal());
  const auto nodes = structures(degrees);
  for (const auto & a : nodes)
    for (const auto & b : nodes) {
      const auto up = movement(a, b), down = movement(mirror(a), mirror(b));
      CHECK(up.kept == down.kept);
      CHECK_NEAR(up.cents, down.cents, 1e-8);
      CHECK_NEAR(up.largest, down.largest, 1e-8);
      CHECK_NEAR(up.root, down.root, 1e-8);
      CHECK_NEAR(up.structure, down.structure, 1e-8);
      CHECK_NEAR(up.score, down.score, 1e-8);
    }
  const auto same_shape = movement(altoOf(degrees, "C"), altoOf(degrees, "F"));
  CHECK_NEAR(same_shape.structure, 1.0, 1e-9);
  CHECK_NEAR(same_shape.root, 1.0, 1e-9);
}

TEST(degree_graph_does_not_depend_on_the_song_key) {
  const auto c = degreesOf(otonal());
  const ScaleChords transposed(Scale::OTONAL, Tuning::EDO53, 9);
  const auto d = degreesOf(transposed);
  CHECK(c.size() == d.size());
  for (std::size_t i = 0; i < std::min(c.size(), d.size()); ++i) {
    CHECK(c[i].ratio == d[i].ratio);
    CHECK(c[i].tenor.notes == d[i].tenor.notes && c[i].tenor.direction == d[i].tenor.direction);
    CHECK(c[i].alto.has_value() == d[i].alto.has_value());
    const auto & at_c = c[i].alto;
    const auto & at_d = d[i].alto;
    if (at_c && at_d) CHECK(at_c->notes == at_d->notes && at_c->direction == at_d->direction);
  }
}
