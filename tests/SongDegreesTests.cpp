#include "TestFramework.h"

#include "../src/model/SongDegrees.h"
#include "../src/model/Gamut.h"
#include "../src/model/InstrumentTrack.h"
#include "../src/model/Song.h"

#include <algorithm>
#include <memory>
#include <optional>
#include <set>
#include <vector>

using namespace chords;

namespace {

std::size_t indexOf(Ratio ratio) {
  for (std::size_t i = 0; i < gamut::kExtendedDiamond.size(); i++) {
    if (gamut::kExtendedDiamond[i].ratio == ratio) return i;
  }
  CHECK(false);
  return 0;
}

const ScaleChords & otonal() {
  static const ScaleChords scale(Scale::OTONAL, Tuning::EDO53, 0);
  return scale;
}

// Ratios above C in an octave (C4 is octave 5 of the note values).
SoundingNote sounding(Ratio ratio, int octave) {
  const auto index = indexOf(ratio);
  return {octave * 53 + otonal().stepOf(index), index};
}

int noteValue(Ratio ratio, int octave) { return sounding(ratio, octave).value; }

} // namespace

TEST(degree_of_a_chord_is_its_anchor_in_either_direction) {
  const auto c = indexOf(Ratio(1, 1));
  const std::vector<SoundingNote> harmonic = {sounding(Ratio(1, 1), 5), sounding(Ratio(5, 4), 5), sounding(Ratio(3, 2), 5), sounding(Ratio(7, 4), 5)};
  CHECK(degreeOf(otonal(), harmonic) == c);
  CHECK(degreeOf(otonal(), harmonic, indexOf(Ratio(3, 2))) == c); // wherever the song was before
  // D B♭ G hangs from D.
  CHECK(degreeOf(otonal(), {sounding(Ratio(3, 2), 5), sounding(Ratio(9, 5), 5), sounding(Ratio(9, 8), 6)}) == indexOf(Ratio(9, 8)));
  CHECK(!degreeOf(otonal(), {}));
}

TEST(degree_stays_for_a_melody_within_its_chord_and_moves_with_the_bass) {
  const auto c = indexOf(Ratio(1, 1)), g = indexOf(Ratio(3, 2));
  CHECK(degreeOf(otonal(), {sounding(Ratio(3, 2), 5)}, c) == c);
  CHECK(degreeOf(otonal(), {sounding(Ratio(3, 2), 3)}, c) == g);
  CHECK(degreeOf(otonal(), {sounding(Ratio(3, 2), 5)}) == g); // nothing before it: the note itself
}

namespace {
// A song of one track, whose arrangement is written note by note.
struct OneTrack {
  Song song;
  int id;
  OneTrack() {
    song.setTuning(Tuning::EDO53);
    song.setScale(Scale::OTONAL);
    auto track = std::make_unique<InstrumentTrack>(0);
    id = track->getInternalId();
    song.addTrack(std::move(track));
  }
  auto pattern() { return song.getArrangement().patternFor(id); }
  void write(int row, int column, std::size_t ratio, int value) {
    Note note(value);
    note.setTuningCorrection(gamut::kExtendedDiamond[ratio].ratio.correctionCents(53));
    pattern().setNote(row, column, note);
  }
  // A chord whose notes are `apart` rows from each other, in one column or in one each, on its root's bass or on none.
  void chord(int row, const std::vector<std::size_t> & notes, int apart, bool one_column, bool bass) {
    if (bass) write(row, 7, notes[0], 3 * 53 + otonal().stepOf(notes[0]));
    for (std::size_t i = 0; i < notes.size(); i++) {
      write(row + static_cast<int>(i) * apart, one_column ? 0 : static_cast<int>(i), notes[i], 5 * 53 + otonal().stepOf(notes[i]));
    }
  }
  std::optional<std::size_t> at(int row, std::optional<std::size_t> current = std::nullopt) { return degreeAt(otonal(), {PlayedPattern{pattern(), row}}, current); }
};
} // namespace

TEST(degree_holds_a_note_until_the_columns_next_note_or_off) {
  OneTrack f;
  const auto c = indexOf(Ratio(1, 1)), g = indexOf(Ratio(3, 2));
  CHECK(!f.at(0));
  f.chord(4, anchoredChords(Scale::OTONAL, c).front().notes, 0, false, true);
  f.chord(20, anchoredChords(Scale::OTONAL, g).front().notes, 0, false, true);
  CHECK(!f.at(0));
  CHECK(f.at(4) == c);
  CHECK(f.at(19) == c);
  CHECK(f.at(20) == g);
}

// The chords of the other scale, in a song of this one.
TEST(degree_of_a_chord_of_the_other_scale_is_its_own_anchor) {
  int others = 0;
  for (std::size_t root = 0; root < gamut::kExtendedDiamond.size(); root++) {
    if (otonal().contains(root) || !isRoot(Scale::OTONAL, root)) continue;
    others++;
    const auto chord = anchoredChords(Scale::OTONAL, root).front().notes;
    std::vector<SoundingNote> notes;
    for (auto note : chord) notes.push_back({5 * 53 + otonal().stepOf(note), note});
    if (chord.size() == 4) CHECK(degreeOf(otonal(), notes) == root);
    notes.push_back({3 * 53 + otonal().stepOf(root), root});
    CHECK(degreeOf(otonal(), notes) == root);
    OneTrack f;
    f.chord(0, chord, 0, false, true);
    CHECK(f.at(0) == root);
    CHECK(degreesUsed(f.song, otonal()) == std::set{root});
  }
  CHECK(others > 0);
}

// Notes one after another are the chord they make, from the first of them, after another chord too. Only the notes at the change
// that both chords have may go to either.
TEST(degree_of_an_arpeggio_is_that_of_its_chord) {
  for (std::size_t root = 0; root < gamut::kExtendedDiamond.size(); root++) {
    if (!isRoot(Scale::OTONAL, root)) continue;
    const auto chord = anchoredChords(Scale::OTONAL, root).front().notes;
    if (chord.size() < 4) continue;
    for (int i = 0; i < 12; i++) {
      const auto before = indexOf(std::vector{Ratio(1, 1), Ratio(3, 2), Ratio(4, 3)}[static_cast<std::size_t>(i / 4)]);
      if (before == root) continue;
      const bool one_column = i & 1, bass = i & 2;
      const auto first = anchoredChords(Scale::OTONAL, before).front().notes;
      auto has = [](const std::vector<std::size_t> & notes, std::size_t note) { return std::find(notes.begin(), notes.end(), note) != notes.end(); };
      OneTrack f;
      for (int row : {0, 8}) f.chord(row, first, 2, one_column, bass);
      for (int row : {16, 24}) f.chord(row, chord, 2, one_column, bass);
      CHECK((degreesUsed(f.song, otonal()) == std::set{before, root}));
      for (int row = 0; row < 32; row++) {
        const auto found = f.at(row);
        const bool either = (row / 2 == 7 && has(chord, first.back())) ||
                            (row >= 16 && row < 24 && std::all_of(chord.begin(), chord.begin() + (row - 16) / 2 + 1, [&](std::size_t note) { return has(first, note); }));
        CHECK(found == (row < 16 ? before : root) || (either && (found == before || found == root)));
      }
    }
  }
}

// A melody's note of its own over a chord moves nothing.
TEST(degree_stays_for_a_passing_note) {
  OneTrack f;
  const auto c = indexOf(Ratio(1, 1));
  f.chord(0, anchoredChords(Scale::OTONAL, c).front().notes, 0, false, true);
  int row = 4;
  for (Ratio ratio : {Ratio(3, 2), Ratio(4, 3), Ratio(5, 4), Ratio(9, 8), Ratio(1, 1)}) {
    f.write(row, 5, indexOf(ratio), noteValue(ratio, 6));
    row += 2;
  }
  CHECK(degreesUsed(f.song, otonal()) == std::set{c});
}

// The notes a looping clip goes on to at its first row tell what the last ones begin.
TEST(degree_of_an_arpeggio_over_the_end_of_a_looping_clip) {
  OneTrack f;
  const auto c = indexOf(Ratio(1, 1)), g = indexOf(Ratio(3, 2));
  const auto chord = anchoredChords(Scale::OTONAL, g).front().notes;
  f.chord(4, anchoredChords(Scale::OTONAL, c).front().notes, 2, true, false);
  for (std::size_t i = 0; i < 4; i++) f.write(static_cast<int>(13 + i) % 16, 0, chord[i], 5 * 53 + otonal().stepOf(chord[i]));
  auto at = [&](int row, bool looping) { return degreeAt(otonal(), {PlayedPattern{f.pattern(), row, 16, looping}}); };
  CHECK(at(4, true) == c);
  CHECK(at(13, true) == g);
  CHECK(at(15, true) == g);
}

TEST(degrees_used_are_those_of_the_scenes_and_the_arrangement) {
  Song song;
  song.setTuning(Tuning::EDO53);
  song.setScale(Scale::OTONAL);
  std::vector<int> ids;
  for (int i = 0; i < 2; i++) {
    auto track = std::make_unique<InstrumentTrack>(i);
    ids.push_back(track->getInternalId());
    song.addTrack(std::move(track));
  }
  CHECK(degreesUsed(song, otonal()).empty());
  // One scene: a bass on C and then F, and over it the chord of each on the other track.
  auto bass = song.ensureClipAt(ids[0], 0), chord = song.ensureClipAt(ids[1], 0);
  for (auto clip : {bass, chord}) clip.setLength(16);
  int row = 0;
  for (Ratio root : {Ratio(1, 1), Ratio(4, 3)}) {
    bass.getLeafPattern().setNote(row, 0, Note(noteValue(root, 3)));
    int column = 0;
    for (Ratio member : {Ratio(1, 1), Ratio(5, 4), Ratio(3, 2)}) chord.getLeafPattern().setNote(row, column++, Note(noteValue((root * member).reduced(), 5)));
    row += 8;
  }
  CHECK((degreesUsed(song, otonal()) == std::set{indexOf(Ratio(1, 1)), indexOf(Ratio(4, 3))}));
  song.getArrangement().setNote(0, ids[0], 0, Note(noteValue(Ratio(9, 8), 3)));
  CHECK((degreesUsed(song, otonal()) == std::set{indexOf(Ratio(1, 1)), indexOf(Ratio(4, 3)), indexOf(Ratio(9, 8))}));
}
