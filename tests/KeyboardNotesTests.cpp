#include "TestFramework.h"

#include "../src/model/Chords.h"
#include "../src/playback/KeyboardNotes.h"
#include "../src/model/Note.h"
#include "../src/model/JustIntonation.h"

#include <algorithm>
#include <set>
#include <string>

namespace {
cellui::Input key(int id) {
  return cellui::Input(id, 0, 0, false, false, false, false, cellui::Input::Kind::PRESS);
}
}  // namespace

TEST(keyboard_notes_31edo_utonal) {
  CHECK(keyToMidiNote(key('q'), Tuning::EDO31, Scale::UTONAL) == "C");
  CHECK(keyToMidiNote(key('1'), Tuning::EDO31, Scale::UTONAL) == "D♭↓");
  CHECK(rootKeyName('s', Scale::UTONAL) == "D↓");
  CHECK(keyToMidiNote(key('e'), Tuning::EDO31, Scale::UTONAL) == "E♭");
}

// All sixteen notes of otonal and utonal are on keys, and every key plays a note of
// the scale (or the octave above one), in the spelling the scale uses.
TEST(keyboard_notes_otonal_and_utonal_have_a_key_for_each_note) {
  for (auto scale : {Scale::OTONAL, Scale::UTONAL}) {
    auto names = scaleDegreeNames(scale);
    std::set<std::string> played;
    for (int id = 32; id < 256; id++) {
      std::string name(keyNoteName(id, Tuning::EDO31, scale));
      if (name.empty()) continue;
      while (!name.empty() && name.back() == '\'') name.pop_back();
      CHECK(std::find(names.begin(), names.end(), name) != names.end());
      played.insert(name);
    }
    CHECK(played.size() == 16);
    CHECK(played == std::set<std::string>(names.begin(), names.end()));
  }
  // The number row has the notes the q row lacks in rising order.
  const std::vector<std::pair<Scale, std::vector<const char *>>> rows = {
      {Scale::OTONAL, {"D♭↓", "D", "D𝄪", "F↓", "F𝄪", "G𝄪", "B♭", "B"}},
      {Scale::UTONAL, {"D♭↓", "D↓", "F𝄫", "G𝄫", "A𝄫", "A♭↑", "B♭↓", "B"}}};
  for (auto & [scale, row] : rows) {
    for (std::size_t i = 0; i < row.size(); i++) CHECK(keyToMidiNote(key('1' + static_cast<int>(i)), Tuning::EDO53, scale) == row[i]);
    // 9 and 0 begin the next octave. + has no note, nor has it with Shift.
    CHECK(keyToMidiNote(key('9'), Tuning::EDO53, scale) == std::string(row[0]) + "'");
    CHECK(keyToMidiNote(key('0'), Tuning::EDO53, scale) == std::string(row[1]) + "'");
    for (char unassigned : {'+', '?'}) CHECK(keyNoteName(unassigned, Tuning::EDO53, scale).empty());
  }
  // The dead key ´ has no note.
  CHECK(keyToMidiNote(key(0xB4), Tuning::EDO53, Scale::OTONAL).empty());
  CHECK(keyToMidiNote(key(0xB4), Tuning::EDO53, Scale::UTONAL).empty());
  // Every note is a different key of 53-EDO.
  for (auto scale : {Scale::OTONAL, Scale::UTONAL}) {
    std::set<int> keys;
    for (int id = 32; id < 256; id++) {
      std::string name(keyNoteName(id, Tuning::EDO53, scale));
      if (name.empty()) continue;
      while (name.back() == '\'') name.pop_back();
      keys.insert(Note::stringToKey(Tuning::EDO53, name) - Note::stringToKey(Tuning::EDO53, "C"));
    }
    CHECK(keys.size() == 16);
  }
}

TEST(keyboard_notes_scale_with_the_edo_per_octave) {
  Note edo_31_a(keyToMidiNote(key('q'), Tuning::EDO31, Scale::OTONAL), Tuning::EDO31);
  Note edo_31_b(keyToMidiNote(key('o'), Tuning::EDO31, Scale::OTONAL), Tuning::EDO31);

  Note edo_53_a(keyToMidiNote(key('q'), Tuning::EDO53, Scale::OTONAL), Tuning::EDO53);
  Note edo_53_b(keyToMidiNote(key('o'), Tuning::EDO53, Scale::OTONAL), Tuning::EDO53);

  CHECK(edo_31_b.getValue() - edo_31_a.getValue() == 31);
  CHECK(edo_53_b.getValue() - edo_53_a.getValue() == 53);
}

// The drum keys are the Launchpad's 4x4 rack: notes 36-51, left to right and
// then bottom to top, on the z, a, q and 1 rows.
TEST(keyboard_drums_are_the_launchpad_rack) {
  const char keys[] = "zxcvasdfqwer1234";
  for (int i = 0; i < 16; i++) {
    Note note(keyToMidiNote(key(keys[i]), Tuning::PERCUSSION, Scale::NONE), Tuning::PERCUSSION);
    CHECK(note.getValue() == 36 + i);
  }
  CHECK(keyToMidiNote(key('5'), Tuning::PERCUSSION, Scale::NONE) == "");
  CHECK(keyToMidiNote(key('b'), Tuning::PERCUSSION, Scale::NONE) == "");
}

// The Pythagorean scales run in ascending order on q..p; Phrygian tonos has ten
// degrees, so B↑ is on p, and the seven-degree modes continue with the tonic and
// second an octave up.
TEST(keyboard_pythagorean_scales_are_on_the_q_row) {
  auto names = scaleDegreeNames(Scale::PHRYGIAN_TONOS);
  CHECK(names.size() == 10);
  std::string row = "qwertyuiop";
  for (size_t i = 0; i < row.size() && i < names.size(); i++) {
    CHECK(std::string(keyToMidiNote(key(row[i]), Tuning::EDO53, Scale::PHRYGIAN_TONOS)) == std::string(names[i]));
  }
  CHECK(std::string(keyToMidiNote(key('p'), Tuning::EDO53, Scale::PHRYGIAN_TONOS)) == "B↑");
  CHECK(std::string(keyToMidiNote(key('z'), Tuning::EDO53, Scale::PHRYGIAN_TONOS)).empty());
  CHECK(std::string(keyToMidiNote(key('u'), Tuning::EDO53, Scale::KITMUM)) == "B♭↓");
  CHECK(std::string(keyToMidiNote(key('i'), Tuning::EDO53, Scale::KITMUM)) == "C'");
  CHECK(std::string(keyToMidiNote(key('o'), Tuning::EDO53, Scale::KITMUM)) == "D'");
  CHECK(std::string(keyToMidiNote(key('p'), Tuning::EDO53, Scale::KITMUM)).empty());
}

// Rāst's seven degrees, with the tonic and second an octave up, are on q..o.
TEST(keyboard_rast_is_on_the_q_row) {
  const char * expected[] = {"C", "D", "E𝄳", "F", "G", "A", "B𝄳", "C'", "D'"};
  std::string row = "qwertyuio";
  for (size_t i = 0; i < row.size(); i++) {
    CHECK(std::string(keyToMidiNote(key(row[i]), Tuning::EDO24, Scale::RAST)) == expected[i]);
  }
  CHECK(std::string(keyToMidiNote(key('z'), Tuning::EDO24, Scale::RAST)).empty());
  CHECK(std::string(keyToMidiNote(key('p'), Tuning::EDO24, Scale::RAST)).empty());
}

namespace {
// A key's note, in a song of the given key (53-EDO pitch class), at an octave.
KeyboardNote noteAt(int id, Scale scale, int song_key, int octave = 4, Tuning tuning = Tuning::EDO53) {
  auto note = keyToNote(id, tuning, scale, song_key, octave);
  CHECK(note.has_value());
  return note.value_or(KeyboardNote{});
}
constexpr int kA = 39; // A in 53-EDO, steps above C
} // namespace

// Q is the tonic whatever the key; each key lies its ratio above it.
TEST(keyboard_notes_give_ratios_above_the_tonic_in_any_key) {
  const int c = 5 * 53;
  for (int song_key : {0, kA, 9, 48}) {
    for (auto scale : {Scale::OTONAL, Scale::UTONAL}) {
      auto tonic = noteAt('q', scale, song_key);
      CHECK(tonic.value == c + song_key);
      CHECK_NEAR(tonic.correction_cents, 0.0, 1e-9);
      for (int id = 32; id < 127; id++) {
        auto in_c = keyToNote(id, Tuning::EDO53, scale, 0, 4);
        if (!in_c) continue;
        auto here = noteAt(id, scale, song_key);
        CHECK(here.value - tonic.value == in_c->value - c);
        CHECK_NEAR(here.correction_cents, in_c->correction_cents, 1e-9);
        CHECK(here.gamut_index == in_c->gamut_index);
      }
    }
  }
}

TEST(keyboard_notes_in_a_otonal_spell_the_ratios_above_a) {
  // 5/4 above A is C♯; 3/2 is E; 7/4 is G♯↑ (A + 43 steps).
  CHECK(Note::keyToString(Tuning::EDO53, noteAt('e', Scale::OTONAL, kA).value % 53) == "C♯");
  CHECK(Note::keyToString(Tuning::EDO53, noteAt('y', Scale::OTONAL, kA).value % 53) == "E");
  CHECK(Note::keyToString(Tuning::EDO53, noteAt('q', Scale::OTONAL, kA).value % 53) == "A");
  // The correction is the one of the ratio: 5/4 is 13.7 cents below its step.
  const double five_four = Ratio(5, 4).cents() - 17 * 1200.0 / 53;
  CHECK_NEAR(noteAt('e', Scale::OTONAL, kA).correction_cents, five_four, 1e-9);
  // The same key in utonal: 6/5 above A is C.
  CHECK(Note::keyToString(Tuning::EDO53, noteAt('e', Scale::UTONAL, kA).value % 53) == "C");
}

// A key sounds the exact ratio: the tuner's correction at the key's note, which
// is what a played note is given, equals the key's own.
TEST(keyboard_notes_sound_the_exact_ratio_in_any_key) {
  for (int song_key : {0, kA, 9, 48}) {
    for (auto scale : {Scale::OTONAL, Scale::UTONAL}) {
      auto corrections = just_intonation::scaleCorrectionsFor(Tuning::EDO53, scale, song_key);
      for (int id = 32; id < 127; id++) {
        auto note = keyToNote(id, Tuning::EDO53, scale, song_key, 4);
        if (!note) continue;
        auto held = corrections.forNote(note->value);
        CHECK(held.has_value());
        if (held) CHECK_NEAR(*held, note->correction_cents, 1e-9);
      }
    }
  }
}

// The octave is counted from the tonic: Q is the tonic in the current octave, the
// keys above it rise from there, and the octave keys are the tonic an octave up.
TEST(keyboard_notes_count_the_octave_from_the_tonic) {
  for (int octave : {3, 4, 6}) {
    auto q = noteAt('q', Scale::OTONAL, kA, octave);
    CHECK(q.value == (octave + 1) * 53 + kA);
    CHECK(noteAt('y', Scale::OTONAL, kA, octave).value - q.value == 31);
    CHECK(noteAt('o', Scale::OTONAL, kA, octave).value - q.value == 53);
    CHECK(noteAt('p', Scale::OTONAL, kA, octave).value - q.value == 53 + 12);
  }
}

// A layout that is fixed notes gives no ratio.
TEST(keyboard_notes_other_layouts_give_no_ratio) {
  CHECK(!keyToNote('z', Tuning::EDO53, Scale::MAJOR, kA, 4).has_value());
  CHECK(!keyToNote('q', Tuning::EDO53, Scale::ISARTUM, kA, 4).has_value());
  CHECK(!keyToNote('x', Tuning::PERCUSSION, Scale::NONE, 0, 4).has_value());
}

// Every chord key and every root key gives a note of the scale, so a supporting note is never a root from the keyboard,
// and both rows have all of them.
TEST(keyboard_notes_every_note_is_a_root) {
  for (auto scale : {Scale::OTONAL, Scale::UTONAL}) {
    const auto native = scaleGamutIndices(scale);
    std::set<std::size_t> chords, roots;
    for (int id = 32; id < 256; id++) {
      auto note = keyToNote(id, Tuning::EDO53, scale, 0, 4);
      if (note) (isRootKey(id, scale) ? roots : chords).insert(note->gamut_index);
    }
    CHECK(chords == std::set<std::size_t>(native.begin(), native.end()));
    CHECK(roots == chords);
  }
}

// Where two roots share a tempered key, each key of the keyboard still gives its own ratio, which its correction names.
TEST(keyboard_notes_keep_the_exact_ratio_of_roots_that_share_a_key) {
  for (auto tuning : {Tuning::EDO12, Tuning::EDO19, Tuning::EDO24, Tuning::EDO31, Tuning::EDO53}) {
    for (auto scale : {Scale::OTONAL, Scale::UTONAL}) {
      const chords::ScaleChords chords(scale, tuning, 0);
      std::set<std::size_t> entered;
      for (int id = 32; id < 127; id++) {
        const auto note = keyToNote(id, tuning, scale, 0, 4);
        if (!note) continue;
        const auto written = Note::quantizeTuningCorrection(note->correction_cents);
        CHECK(chords.noteAt(note->value, note->correction_cents) == note->gamut_index);
        CHECK(written && chords.noteAt(note->value, written) == note->gamut_index);
        entered.insert(note->gamut_index);
      }
      CHECK(entered.size() == 16);
    }
  }
}

// The row under the hand is the core and one tritone, in rising order.
TEST(keyboard_notes_the_q_row_is_the_core_with_the_principal_tritone) {
  auto ratio = [](int id, Scale scale) { return gamut::kExtendedDiamond[noteAt(id, scale, 0).gamut_index].ratio; };
  const std::string row = "qwertyui";
  for (auto scale : {Scale::OTONAL, Scale::UTONAL}) {
    const bool otonal = scale == Scale::OTONAL;
    const Ratio tritone = otonal ? Ratio{7, 5} : Ratio{10, 7};
    std::vector<Ratio> played, expected;
    for (char id : row) played.push_back(ratio(id, scale));
    for (auto r : gamut::core(otonal ? GamutSide::OTONAL : GamutSide::UTONAL)) {
      if (r == Ratio{3, 2}) expected.push_back(tritone);
      expected.push_back(r);
    }
    CHECK(played == expected);
  }
}

// The bottom row and the home row are the roots of the q row and the number row.
TEST(keyboard_notes_root_keys_mirror_the_chord_keys) {
  for (auto scale : {Scale::OTONAL, Scale::UTONAL}) {
    CHECK(rootKeyName('z', scale) == keyToMidiNote('q', Tuning::EDO53, scale));
    CHECK(rootKeyName('.', scale) == "C'");
    CHECK(rootKeyName('-', scale) == keyToMidiNote('p', Tuning::EDO53, scale));
    CHECK(rootKeyName('k', scale) == keyToMidiNote('8', Tuning::EDO53, scale));
    CHECK(rootKeyName('a', scale) == "D♭↓");
    CHECK(rootKeyName('g', scale) == keyToMidiNote('5', Tuning::EDO53, scale));
    CHECK(keyToMidiNote('z', Tuning::EDO53, scale).empty());
    CHECK(!isRootKey('q', scale));
  }
  CHECK(!isRootKey('z', Scale::DIAMOND));
  CHECK(rootKeyName('d', Scale::OTONAL) == "D𝄪");
  CHECK(rootKeyName('k', Scale::OTONAL) == "B");
  CHECK(rootKeyName('d', Scale::UTONAL) == "F𝄫");
  for (auto scale : {Scale::OTONAL, Scale::UTONAL}) {
    CHECK(rootKeyName('l', scale) == "D♭↓'");                                   // the root key of 9
    CHECK(rootKeyName(0xF6, scale) == (scale == Scale::OTONAL ? "D'" : "D↓'")); // ö, that of 0
    CHECK(rootKeyName(0xE4, scale).empty());                                    // ä
  }
  CHECK(rootKeyName('\'', Scale::OTONAL).empty());
  CHECK(rootKeyName('<', Scale::OTONAL).empty());
}
