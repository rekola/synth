#pragma once

#include "Chords.h"
#include "PatternView.h"

#include <cstddef>
#include <optional>
#include <set>
#include <vector>

class Song;

// Which degrees of the scale the notes of a song are on (the degrees and their graph are in DegreeGraph.h).
namespace chords {

struct SoundingNote {
  int value = 0;
  std::size_t ratio = 0; // gamut index
};

// The degree (gamut index) whose anchored chord, in either direction, accounts for the notes. Rules in order, each deciding only
// between those the ones before leave equal: the fewest notes the chord lacks; a lowest note below middle C that is the degree itself; the degree
// `current`, so that a melody within its chord does not move it; any lowest note that is the degree; the fewest notes of the
// chord missing; the direction the degree's key plays. None where no degree accounts for any note.
std::optional<std::size_t> degreeOf(const ScaleChords & scale, const std::vector<SoundingNote> & notes, std::optional<std::size_t> current = std::nullopt);

// The notes of a pattern that sound at a row, each held until its column's next note or OFF. Those the scale's chords
// cannot have are left out.
std::vector<SoundingNote> soundingNotes(const ScaleChords & scale, const PatternView & pattern, int row);

// Whether the track's notes are in the song's own tuning, and so on its degrees.
bool playsDegrees(const Song & song, int track_id);

// The degrees the song goes through: in each scene, its clips played together from their start, and in the arrangement's own notes.
std::set<std::size_t> degreesUsed(const Song & song, const ScaleChords & scale);

} // namespace chords
