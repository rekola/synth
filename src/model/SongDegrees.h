#pragma once

#include "Chords.h"
#include "PatternView.h"

#include <cstddef>
#include <optional>
#include <set>
#include <vector>

class Song;

// Which degrees the notes of a song are on (the degrees and their graph are in DegreeGraph.h): those of its scale and, in an otonal
// or utonal song, those of the other one, whose chords it may have too.
namespace chords {

struct SoundingNote {
  int value = 0;
  std::size_t ratio = 0; // gamut index
};

// The degree (gamut index) whose anchored chord, in either direction, accounts for the notes that sound together. Rules in order, each deciding only
// between those the ones before leave equal: the fewest notes the chord lacks; a lowest note below middle C that is the degree itself; the degree
// `current`, so that a melody within its chord does not move it; the song's scale before the other; any lowest note that is the degree; the fewest notes of the
// chord missing; the direction the degree's key plays. None where no degree accounts for any note.
std::optional<std::size_t> degreeOf(const ScaleChords & scale, const std::vector<SoundingNote> & notes, std::optional<std::size_t> current = std::nullopt);

// A pattern and the row it plays. It is `length` rows, over again where it loops; 0 is as long as its notes.
struct PlayedPattern {
  PatternView pattern;
  int row = 0;
  int length = 0;
  bool looping = false;
};
// The degree the patterns, played together, are on at their rows, each note held until its column's next note or OFF. The notes before and
// after decide it with those that sound, so that a chord played one note after another is one degree from its first note: of all the ways
// through the degrees, the one that leaves the fewest notes out for the fewest moves. `current` is where the song was before.
// None before the first note.
std::optional<std::size_t> degreeAt(const ScaleChords & scale, const std::vector<PlayedPattern> & patterns, std::optional<std::size_t> current = std::nullopt);

// Whether the track's notes are in the song's own tuning, and so on its degrees.
bool playsDegrees(const Song & song, int track_id);

// The degrees the song goes through, found as degreeAt() does: in each scene, its clips played together from their start, and in the arrangement's own notes.
std::set<std::size_t> degreesUsed(const Song & song, const ScaleChords & scale);

} // namespace chords
