#ifndef _CHORDS_H_
#define _CHORDS_H_

#include "Scale.h"
#include "Tuning.h"

#include <cstddef>
#include <map>
#include <optional>
#include <string>
#include <vector>

// The chords of the otonal, utonal and diamond scales: each degree's ordered
// list, the names, and the completion of played notes to a chord. No other scale
// has chords. Notes are identified by their ratio (an index into the extended
// diamond, gamut::kExtendedDiamond), never by name: four spellings name a
// different ratio in each scale.
namespace chords {

enum class Kind { HARMONIC_SEVENTH,
                  SUBHARMONIC_SEVENTH,
                  MAJOR_SEVENTH,
                  SEVEN_SHARP_NINE,
                  MAJOR,
                  MINOR,
                  HARMONIC_NINTH,
                  SUBHARMONIC_HARMONIC_NINTH,
                  MAJOR_NINTH,
                  SUBHARMONIC_MAJOR_NINTH,
                  SEVEN_SHARP_NINE_FIFTH,
                  SUBHARMONIC_SEVEN_SHARP_NINE_FIFTH,
                  SEVENTH_SUS2,
                  SUBHARMONIC_SEVENTH_SUS2,
                  SUBHARMONIC_SEVEN_SHARP_NINE };

// Which note a chord is built from. An upward chord (its proportion in whole
// numbers, 4:5:6:7) has its notes above its lowest note; a downward chord (the
// subharmonic form of an upward one, 1/4:1/5:1/6:1/7) has them below its top note.
enum class Direction { UPWARD,
                       DOWNWARD };

// The direction of a kind of chord: the subharmonic form of an upward kind is downward, so
// the minor triad (A C E hangs from E) is.
Direction directionOf(Kind kind);

// The most notes a chord has.
constexpr int kMaxSize = 6;

struct Entry {
  std::vector<std::size_t> notes; // gamut indices, upward from the degree (notes[0])
  Kind kind = Kind::MAJOR;
  std::size_t root = 0; // the gamut note the chord is named after
};

inline bool hasChords(Scale scale) {
  return scale == Scale::OTONAL || scale == Scale::UTONAL || scale == Scale::DIAMOND;
}

// A degree's chords, in order; empty for a note that is no degree of the scale.
// In the two diamond scales a note has the chords of its own side first (a note
// of both, the otonal ones before the utonal ones), then the chords that take
// notes from both.
// `size` 4 (or less) is the list of chords of two to four notes, 5 the
// five-note chords.
// With `borrowed`, otonal and utonal also have the chords that take notes from the other
// scale (division.h): every chord whose notes are all in the scale or borrowed, with at
// least one borrowed note.
const std::vector<Entry> & degreeChords(Scale scale, std::size_t gamut_index, int size = 4, bool borrowed = false);

// The name of a triad whose other two notes are these ratios above its lowest
// (both within the octave, ascending), if it has one.
std::optional<std::string> triadName(Ratio second, Ratio third);

// The song's scale as its tuning holds it. A scale note is held when its
// nearest step is its own; of two notes sharing a step the nearer has it, and
// a chord with the other is not offered.
class ScaleChords {
 public:
  // `key` is a note value of which only the pitch class counts (-1 reads as C).
  // With `borrowed` (otonal and utonal only) the notes of the division's chords that the scale lacks
  // are available as notes of chords, each on a key no note of the scale has.
  ScaleChords(Scale scale, Tuning tuning, int key, bool borrowed = false);

  bool hasChords() const { return edo_ > 0; }
  // For otonal and utonal, the other one of the two on the same tuning and key: where a note the
  // scale lacks gets its chords from. Empty for any other scale.
  std::optional<ScaleChords> otherSide() const;
  // The gamut note a note value is: the scale's own, else the other side's (otonal and utonal).
  std::optional<std::size_t> noteAt(int note_value) const;
  // The scale whose lists these are.
  Scale lists() const { return scale_; }
  int edo() const { return edo_; }
  // The scale note a note value is, if any.
  std::optional<std::size_t> degreeOf(int note_value) const;
  // Steps above the tonic, 0 to edo - 1.
  int stepOf(std::size_t gamut_index) const;
  // Whether the scale has this gamut note on its key.
  bool holds(std::size_t gamut_index) const;
  // Whether the gamut note is one the scale borrows (and `borrowed` is on).
  bool isBorrowed(std::size_t gamut_index) const;
  // The degree's chords whose notes the tuning all holds.
  std::vector<const Entry *> chordsOf(std::size_t gamut_index, int size = 4) const;
  // A scale note's name, without an octave: the gamut's spelling on C, the
  // tuning's name for its key elsewhere.
  std::string noteName(std::size_t gamut_index) const;
  // "C harmonic seventh", "F harmonic seventh from D♯", "F harmonic ninth from C".
  std::string chordName(const Entry & entry) const;

 private:
  Scale scale_;
  Tuning tuning_;
  int edo_ = 0;
  int key_ = 0;
  bool borrowed_ = false;
  std::vector<int> held_; // by step: gamut index, or -1
};

struct Completion {
  std::vector<int> notes; // note values, rising
  std::vector<std::size_t> ratios; // each note's gamut index, as `notes`
  std::string name;
  bool borrowed = false; // a note of it is borrowed from the other scale; the name says so
  std::size_t root = 0;  // the gamut note the chord is named after
  bool downward = false;
  bool altered = false; // a suspended or sharp-nine chord: after the plain ones where a key chooses among its chords
  bool seventh = false; // a harmonic or subharmonic seventh chord (or a run of one): it has a High level
  std::vector<std::size_t> whole; // every note of the chord as the list has it, before it is cut to the width (empty for a run)
};

enum class Status {
  OK,
  NO_SCALE,       // the scale has no chords
  NOT_A_DEGREE,   // the lowest given note is not a note of the scale
  NOTHING_TO_ADD, // as many given notes as the chord may have, or more
  NO_CHORD,       // no chord of the degree contains every given note
  NO_CHORD_OVER_BASS, // the bass and the key's note are not at an interval of the gamut (`Result::message` says which notes)
};

struct Result {
  Status status = Status::NO_SCALE;
  // The completion first, then the alternatives; no two alike.
  std::vector<Completion> chords;
  std::string message; // what the status line says for a status with no chord
};

// Completes the given notes (note values, in any order) to chords of `size`
// notes. A note the otonal or utonal scale lacks (and no `known` ratio names) has the chords of the
// other of the two, so a played out-of-scale note still completes. A downward chord is written with a single given note as its top note an
// octave above it, the others added below that (the nearest first when cut to `size`). The lowest given note is the degree; every chord of its list that
// contains the others, octaves ignored, gives one result: the given notes at
// their own octaves, and the chord's other notes, from its lowest upward,
// within the octave above the lowest given note, until there are `size`
// notes. A chord with fewer notes is not padded. Chords of `size` notes come
// first (five at most), then each smaller list down to the four-note one.
// `known` gives the ratio (gamut index) of a given note value that the caller
// knows, such as the key that played it; any other given note is the scale
// note its key holds.
Result complete(const ScaleChords & scale, std::vector<int> given, int size, const std::map<int, std::size_t> & known = {});

// The chord a key gives over a bass, which has a column of its own: never inverted or re-voiced for it.
// 1. The bass and the key's note must stand at an interval that is a ratio of the gamut, whatever their
//    octaves; if not there is no chord (NO_CHORD_OVER_BASS) and only the two notes are to sound.
// 2. A key that owns a chord gives it, as with no bass.
// 3. A key that owns none gives the first chord it belongs to that contains the bass (the whole chord counts,
//    before it is cut to `size`; among the chords the width asks for), else its usual first.
// The name ends "/ bass", left out where the bass is the root of an upward chord. With no ratio known
// for the bass, or the key, it is the chord of the key as it is.
Result completeOver(const ScaleChords & scale, int bass, int other, int size, const std::map<int, std::size_t> & known = {});

// Ends the chord's name with "/ bass", left out where the bass is the root of an upward chord. Nothing
// is added for a bass whose ratio is not known (`known`, else the scale's own note).
void nameOverBass(const ScaleChords & scale, Completion & chord, int bass, const std::map<int, std::size_t> & known = {});

// The columns of a cursor of a width, by level. A width of one is the key's note alone; two to six have a
// Bass column and the Chord and High levels in the others; seven and more add two Mid columns after the Bass.
struct CursorColumns {
  int lower = 0; // Bass, then the Mid columns
  int upper = 1; // the Chord, then the High
};
constexpr int kMaxCursorWidth = 13;
constexpr int kMidColumns = 2;
constexpr int kChordColumns = 4; // the Chord level's columns; the High follows
constexpr int kHighColumns = 6;
constexpr int kMaxUpperColumns = kChordColumns + kHighColumns;
CursorColumns cursorColumns(int width);

struct Placed {
  int value = 0;
  std::size_t ratio = 0;
};
// A column of a level: a note, or empty where the scale lacks it.
using Column = std::optional<Placed>;

struct Levels {
  Status status = Status::NO_SCALE;
  std::string message;
  Completion chord;          // what the Chord level was read from (empty with no chord)
  std::vector<Column> mid;   // kMidColumns, or none where the cursor has no Mid
  std::vector<Column> upper; // the Chord, then the High, as many as asked
};

// The Mid a bass key makes alone: the bass an octave up and its fifth (its fourth with `fourth`).
std::vector<Column> bassMid(const ScaleChords & scale, int bass, bool fourth, const std::map<int, std::size_t> & known = {});

// The Mid of a bass under a chord key's chord (`chord`, read from `key_note`); with no chord, as bassMid().
// Three cases, in one place: a bass that is the chord's fundamental has the Mid on itself (its fifth under an
// upward chord, its fourth under a downward one); another bass at an interval of the gamut from the key's note
// has the chord's own (the note the chord is named by, an octave below the Chord, with its fifth or fourth);
// a bass that is not at an interval of the gamut from the key's note has none.
std::vector<Column> midUnder(const ScaleChords & scale, int bass, int key_note, const Completion & chord, const std::map<int, std::size_t> & known = {});

// The Mid of a bass as an entry writes it: under `chord` (read from `key_note`) where there is one, else on the bass
// alone with the scale's own interval (the fifth, the fourth in utonal). A note the Chord level has is left out.
std::vector<Column> midOf(const ScaleChords & scale, int bass, int key_note, const Completion * chord, const std::map<int, std::size_t> & known = {});

// The levels a chord key gives over a bass (`bass`, if one is held), in `upper` columns (the Chord's four, then the
// High's six): the key's first chord at four columns whatever the width, and the High of that chord's root where it
// is a harmonic or subharmonic seventh chord. A note the scale lacks leaves its column empty. With `mid` the Mid is
// worked out too (a cursor of seven columns or more). Fewer than four columns is as complete() and completeOver() give.
Levels chordLevels(const ScaleChords & scale, std::optional<int> bass, int key_note, int upper, bool mid, const std::map<int, std::size_t> & known = {});

} // namespace chords

#endif
