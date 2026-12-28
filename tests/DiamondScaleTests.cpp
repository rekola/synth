#include "TestFramework.h"

#include "../src/model/Chords.h"
#include "../src/model/Note.h"
#include "../src/model/Song.h"
#include "../src/playback/KeyboardNotes.h"

#include <algorithm>
#include <map>
#include <set>
#include <string>
#include <vector>

using namespace chords;
using namespace ratio_literals;

namespace {

const int kC = 5 * 53; // C-4 in 53-EDO
const int kA = 39;

// A key's note, which the test says the key gives.
KeyboardNote noteOf(int id, Scale scale, int song_key = 0, Tuning tuning = Tuning::EDO53) {
  auto note = keyToNote(id, tuning, scale, song_key, 4);
  CHECK(note.has_value());
  return note.value_or(KeyboardNote{});
}

std::size_t index(Ratio ratio) {
  for (std::size_t i = 0; i < gamut::kExtendedDiamond.size(); i++) {
    if (gamut::kExtendedDiamond[i].ratio == ratio) return i;
  }
  CHECK(false);
  return 0;
}

std::set<std::size_t> setOf(std::initializer_list<Ratio> ratios) {
  std::set<std::size_t> out;
  for (auto ratio : ratios) out.insert(index(ratio));
  return out;
}

// The keys of a tuning a scale's notes lie on, ascending.
std::vector<int> keysOf(Scale scale, Tuning tuning = Tuning::EDO53, int key = 0) {
  Song song(tuning, key);
  song.setScale(scale);
  auto window = song.getScaleDegreesWindow(0, 100);
  std::vector<int> out;
  for (auto value : window) {
    if (value >= key + edoStepsFor(tuning)) break;
    out.push_back(value - key);
  }
  return out;
}

// The seventh chords a scale offers, each once, as sets of gamut notes with their roots.
struct Seventh {
  std::set<std::size_t> notes;
  std::size_t root;
  Kind kind;
};
std::vector<Seventh> sevenths(const ScaleChords & chords) {
  std::vector<Seventh> out;
  for (std::size_t d = 0; d < gamut::kExtendedDiamond.size(); d++) {
    for (auto entry : chords.chordsOf(d)) {
      if (entry->kind != Kind::HARMONIC_SEVENTH && entry->kind != Kind::SUBHARMONIC_SEVENTH) continue;
      std::set<std::size_t> notes(entry->notes.begin(), entry->notes.end());
      bool seen = std::any_of(out.begin(), out.end(), [&](const Seventh & s) { return s.notes == notes; });
      if (!seen) out.push_back({notes, entry->root, entry->kind});
    }
  }
  return out;
}

} // namespace

TEST(the_diamond_scale_is_named_and_has_its_ratios) {
  CHECK(scaleFromString(to_string(Scale::DIAMOND)) == Scale::DIAMOND);
  CHECK(scaleLabel(Scale::DIAMOND) == "Diamond");
  // There is no extended diamond scale.
  CHECK(scaleFromString("extended-diamond") == Scale::NONE);
  std::vector<Ratio> diamond;
  for (auto i : scaleGamutIndices(Scale::DIAMOND)) diamond.push_back(gamut::kExtendedDiamond[i].ratio);
  CHECK((diamond == std::vector<Ratio>{1 / 1_r, 8 / 7_r, 7 / 6_r, 6 / 5_r, 5 / 4_r, 4 / 3_r, 7 / 5_r, 10 / 7_r, 3 / 2_r, 8 / 5_r, 5 / 3_r, 12 / 7_r, 7 / 4_r}));
  auto names = scaleDegreeNames(Scale::DIAMOND);
  CHECK((names == std::vector<std::string_view>{"C", "E𝄫", "D♯", "E♭", "E", "F", "F♯↑", "G♭↓", "G", "A♭", "A", "B𝄫", "A♯↑"}));
}

TEST(the_diamond_step_view_steps_through_13_keys) {
  CHECK(keysOf(Scale::DIAMOND).size() == 13);
  CHECK(keysOf(Scale::DIAMOND, Tuning::EDO31).size() == 13);
  Song song(Tuning::EDO53, -1);
  song.setScale(Scale::DIAMOND);
  auto window = song.getScaleDegreesWindow(0, 14);
  CHECK(window[13] == 53);
  CHECK(std::is_sorted(window.begin(), window.end()));
}

TEST(the_diamond_layout_gives_the_thirteen_notes_on_thirteen_keys_and_no_other) {
  const std::vector<Ratio> ratios = {1 / 1_r, 8 / 7_r, 7 / 6_r, 6 / 5_r, 5 / 4_r, 4 / 3_r, 7 / 5_r, 10 / 7_r, 3 / 2_r, 8 / 5_r, 5 / 3_r, 12 / 7_r, 7 / 4_r};
  const std::string order = "q2w3ert6y7u8i";
  CHECK(order.size() == ratios.size());
  int previous = -1;
  for (std::size_t i = 0; i < order.size(); i++) {
    auto note = noteOf(order[i], Scale::DIAMOND);
    CHECK(gamut::kExtendedDiamond[note.gamut_index].ratio == ratios[i]);
    CHECK(note.value > previous); // rising
    previous = note.value;
  }
  std::set<char> used(order.begin(), order.end());
  used.insert('o');
  for (int id = 32; id < 127; id++) {
    bool gives = keyToNote(id, Tuning::EDO53, Scale::DIAMOND, 0, 4).has_value();
    CHECK(gives == (used.count(static_cast<char>(id)) > 0));
  }
  CHECK(noteOf('o', Scale::DIAMOND).value == kC + 53);
  std::set<int> values;
  for (auto id : order) values.insert(noteOf(id, Scale::DIAMOND, 0, Tuning::EDO31).value);
  CHECK(values.size() == 13);
  for (auto id : order) {
    auto in_c = noteOf(id, Scale::DIAMOND);
    auto in_a = noteOf(id, Scale::DIAMOND, kA);
    CHECK(in_a.value - in_c.value == kA);
    CHECK_NEAR(in_a.correction_cents, in_c.correction_cents, 1e-9);
  }
}

TEST(the_diamond_has_exactly_eight_seventh_chords_and_no_chord_outside_its_13_notes) {
  auto found = sevenths(ScaleChords(Scale::DIAMOND, Tuning::EDO53, 0));
  std::vector<std::set<std::size_t>> expected = {
      setOf({1 / 1_r, 5 / 4_r, 3 / 2_r, 7 / 4_r}),
      setOf({4 / 3_r, 5 / 3_r, 1 / 1_r, 7 / 6_r}),
      setOf({1 / 1_r, 7 / 6_r, 7 / 5_r, 7 / 4_r}),
      setOf({8 / 7_r, 4 / 3_r, 8 / 5_r, 1 / 1_r}),
      setOf({12 / 7_r, 1 / 1_r, 6 / 5_r, 3 / 2_r}),
      setOf({8 / 7_r, 10 / 7_r, 12 / 7_r, 1 / 1_r}),
      setOf({8 / 5_r, 1 / 1_r, 6 / 5_r, 7 / 5_r}),
      setOf({10 / 7_r, 5 / 3_r, 1 / 1_r, 5 / 4_r}),
  };
  CHECK(found.size() == 8);
  for (auto & chord : expected) {
    CHECK(std::any_of(found.begin(), found.end(), [&](const Seventh & s) { return s.notes == chord; }));
  }
  std::set<std::size_t> notes13;
  for (auto i : scaleGamutIndices(Scale::DIAMOND)) notes13.insert(i);
  ScaleChords chords(Scale::DIAMOND, Tuning::EDO53, 0);
  for (std::size_t d = 0; d < gamut::kExtendedDiamond.size(); d++) {
    for (int size : {4, 5}) {
      for (auto entry : chords.chordsOf(d, size)) {
        CHECK(notes13.count(d) > 0);
        for (auto note : entry->notes) CHECK(notes13.count(note) > 0);
      }
    }
  }
  CHECK(sevenths(ScaleChords(Scale::DIAMOND, Tuning::EDO31, 0)).size() == 8);
}

// A harmonic seventh is named by its lowest note, a subharmonic seventh by its top note.
TEST(seventh_chords_are_named_by_their_root) {
  ScaleChords chords(Scale::DIAMOND, Tuning::EDO53, 0);
  auto name_of = [&](std::set<std::size_t> notes) {
    for (std::size_t d = 0; d < gamut::kExtendedDiamond.size(); d++) {
      for (auto entry : chords.chordsOf(d)) {
        if (std::set<std::size_t>(entry->notes.begin(), entry->notes.end()) == notes && entry->notes[0] == entry->root) return chords.chordName(*entry);
      }
    }
    return std::string("none");
  };
  CHECK(name_of(setOf({10 / 7_r, 5 / 3_r, 1 / 1_r, 5 / 4_r})) == "E subharmonic seventh");
  CHECK(name_of(setOf({1 / 1_r, 7 / 6_r, 7 / 5_r, 7 / 4_r})) == "A♯↑ subharmonic seventh");
  CHECK(name_of(setOf({8 / 7_r, 4 / 3_r, 8 / 5_r, 1 / 1_r})) == "C subharmonic seventh");
  CHECK(name_of(setOf({8 / 5_r, 1 / 1_r, 6 / 5_r, 7 / 5_r})) == "A♭ harmonic seventh");
  CHECK(name_of(setOf({1 / 1_r, 5 / 4_r, 3 / 2_r, 7 / 4_r})) == "C harmonic seventh");
}

// The diamond's Altos are the sevenths its notes anchor (a tie goes to the harmonic direction). The six notes that anchor none have
// no Alto: a larger chord they are in belongs to another note.
TEST(a_diamond_note_has_the_alto_that_extends_its_tenor_or_none) {
  ScaleChords chords(Scale::DIAMOND, Tuning::EDO53, 0);
  auto offered = [&](Ratio ratio) {
    const int value = kC + chords.stepOf(index(ratio));
    return complete(chords, {value}, 4, {{value, index(ratio)}}).chords;
  };
  auto first = [&](Ratio ratio) {
    const auto all = offered(ratio);
    return all.empty() || !all.front().preferred ? std::string() : all.front().name;
  };
  CHECK(first(1 / 1_r) == "C harmonic seventh");
  CHECK(first(4 / 3_r) == "F harmonic seventh");
  CHECK(first(5 / 4_r) == "E subharmonic seventh");
  CHECK(first(3 / 2_r) == "G subharmonic seventh");
  CHECK(first(8 / 5_r) == "A♭ harmonic seventh");
  // The chords of the library that hold the others are still offered to pick from.
  const std::vector<std::pair<Ratio, std::string>> held = {
      {12 / 7_r, "C subharmonic 7♯9 from B𝄫"},
      {7 / 6_r, "C 7♯9 from D♯"},
      {6 / 5_r, "A♭ major seventh from E♭"},
      {5 / 3_r, "F major seventh from A"},
      {7 / 5_r, "A♯↑ subharmonic 7♯9 from F♯↑"},
      {10 / 7_r, "E𝄫 7♯9 from G♭↓"},
  };
  for (const auto & [ratio, name] : held) {
    const auto all = offered(ratio);
    CHECK(first(ratio).empty());
    CHECK(std::any_of(all.begin(), all.end(), [&](const Completion & chord) { return chord.name == name; }));
    CHECK(std::none_of(all.begin(), all.end(), [](const Completion & chord) { return chord.preferred; }));
  }
  std::size_t altos = 0;
  for (auto degree : scaleGamutIndices(Scale::DIAMOND)) {
    const int value = kC + chords.stepOf(degree);
    const auto alto = chordLevels(chords, std::nullopt, value, kAltoWidth, {{value, degree}});
    if (alto.status != Status::OK) continue;
    altos++;
    // The Alto holds the whole Tenor of the degree.
    const auto tenor = chordLevels(chords, std::nullopt, value, kTenorWidth, {{value, degree}});
    CHECK(tenor.chord.ratios.size() == 2);
    for (auto note : tenor.chord.ratios) CHECK(std::count(alto.chord.ratios.begin(), alto.chord.ratios.end(), note) == 1);
  }
  CHECK(altos == 7);
  // The tritones have no fifth in the diamond, so they have no Tenor.
  CHECK(anchoredChords(Scale::DIAMOND, index(7 / 5_r)).empty());
  CHECK(anchoredChords(Scale::DIAMOND, index(10 / 7_r)).empty());
}
