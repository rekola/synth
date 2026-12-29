#include "TestFramework.h"

#include "../src/model/SongDegrees.h"
#include "../src/model/Gamut.h"
#include "../src/model/InstrumentTrack.h"
#include "../src/model/Song.h"

#include <memory>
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

TEST(sounding_notes_last_until_the_columns_next_note_or_off) {
  Song song;
  song.setTuning(Tuning::EDO53);
  song.setScale(Scale::OTONAL);
  auto track = std::make_unique<InstrumentTrack>(0);
  const int id = track->getInternalId();
  song.addTrack(std::move(track));
  auto pattern = song.getArrangement().patternFor(id);
  pattern.setNote(0, 0, Note(noteValue(Ratio(1, 1), 5)));
  pattern.setNote(0, 1, Note(noteValue(Ratio(5, 4), 5)));
  pattern.setNote(4, 0, Note::off());
  pattern.setNote(8, 1, Note(noteValue(Ratio(3, 2), 5)));
  auto ratiosAt = [&](int row) {
    std::vector<std::size_t> out;
    for (auto & note : soundingNotes(otonal(), pattern, row)) out.push_back(note.ratio);
    return out;
  };
  CHECK((ratiosAt(3) == std::vector{indexOf(Ratio(1, 1)), indexOf(Ratio(5, 4))}));
  CHECK((ratiosAt(7) == std::vector{indexOf(Ratio(5, 4))}));
  CHECK((ratiosAt(8) == std::vector{indexOf(Ratio(3, 2))}));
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
