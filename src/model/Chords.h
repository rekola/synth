#ifndef _CHORDS_H_
#define _CHORDS_H_

#include "Scale.h"
#include "Tuning.h"

#include <array>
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
                  SUBHARMONIC_SEVEN_SHARP_NINE,
                  MINOR_SEVENTH,
                  MINOR_NINTH,
                  SUBHARMONIC_MINOR_NINTH,
                  SEPTIMAL_MINOR_NINTH,
                  SUBHARMONIC_SEPTIMAL_MINOR_NINTH,
                  HARMONIC_FIFTEENTH,
                  SUBHARMONIC_FIFTEENTH };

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
// five-note chords, 6 the six-note ones.
// With `borrowed`, otonal and utonal also have the chords that take notes from the other
// scale (division.h): every chord whose notes are all in the scale or borrowed, with at
// least one borrowed note.
const std::vector<Entry> & degreeChords(Scale scale, std::size_t gamut_index, int size = 4, bool borrowed = false);

// The name of a triad whose other two notes are these ratios above its lowest
// (both within the octave, ascending), if it has one.
std::optional<std::string> triadName(Ratio second, Ratio third);

// The song's scale as its tuning holds it. A scale note is held when its
// nearest step is its own; of two notes sharing a step the nearer has it.
// This describes the scale's default pitches. The opposite-side fallback
// may supply a different exact pitch whose explicit correction is carried by
// the authored cell or note-on event, without retuning any sounding voices.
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
  int key() const { return key_; }
  // The scale note a note value is, if any.
  std::optional<std::size_t> degreeOf(int note_value) const;
  // Steps above the tonic, 0 to edo - 1.
  int stepOf(std::size_t gamut_index) const;
  // Whether the scale has this gamut note on its key.
  bool holds(std::size_t gamut_index) const;
  bool matches(int note_value, std::size_t gamut_index) const;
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
  bool triad = false;   // exactly three notes, and a triad of the library: its own run of three, a three-note chord, or a named triad of a longer one
  Kind kind = Kind::MAJOR; // the library chord it was read from (a run of ratios has none)
  bool seventh = false; // a harmonic or subharmonic seventh chord (or a run of one): it may have a Soprano
  std::vector<std::size_t> whole; // every note of the chord as the list has it, before it is cut to the width (empty for a run)
};

enum class Status {
  OK,
  NO_SCALE,           // the scale has no chords
  NOT_A_DEGREE,       // the lowest given note is not a note of the scale
  NOTHING_TO_ADD,     // as many given notes as the chord may have, or more
  NO_CHORD,           // no chord of the degree contains every given note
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
// other of the two, so a played out-of-scale note still completes. A downward chord is written with a single given note as its top note,
// the others added below that (the nearest first when cut to `size`). The lowest given note is the degree; every chord of its list that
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

// The cursor is a stack of four registers, from the bottom the Bass (one column), the Tenor (two), the Alto (four) and the
// Soprano (three: its anchor and the notes a larger chord adds), and a column of its own for the Soprano's closing note. The Bass is the bass key's note two octaves below the keyboard's octave K, the Tenor on the same note at
// K - 1; the Alto is on the chord key's note at K, the Soprano on it at K + 1. An upward register fills the octave above its
// anchor, a downward one hangs in the octave below it, written falling from the anchor. The closing note of a Tenor or an Alto
// is the anchor of the next register up (the same note an octave higher), written in the first column of that register
// where it is not used.
constexpr int kBassColumns = 1;
constexpr int kTenorColumns = 2;
constexpr int kAltoColumns = 4;
constexpr int kSopranoAdded = 2;                   // the notes a larger chord adds to the Alto
constexpr int kSopranoColumns = 1 + kSopranoAdded; // the Soprano: its anchor (the Alto's closing note) and the notes added
constexpr int kClosingColumns = 1;
constexpr int kTriadColumns = 3;                         // the Alto's columns of a triad
constexpr int kAltoFirst = kBassColumns + kTenorColumns; // the first Alto column, counted from the Bass column
constexpr int kSopranoFirst = kAltoFirst + kAltoColumns; // the first Soprano column
constexpr int kSopranoWidth = kSopranoFirst + kSopranoColumns + kClosingColumns; // the Soprano's closing note has a column of its own at the end
constexpr int kMaxUpperColumns = kAltoColumns + kSopranoColumns + kClosingColumns;
// The cursor covers whole registers, with the column of a closing note and the triad as exceptions, so it has five widths and no others, of which the editor offers the first four.
constexpr int kTenorWidth = kBassColumns + kTenorColumns + kClosingColumns;                 // Bass, Tenor, the column of the Tenor's closing note
constexpr int kTriadWidth = kBassColumns + kTenorColumns + kTriadColumns + kClosingColumns; // Bass, Tenor, a triad, the column of its closing note
constexpr int kAltoWidth = kAltoFirst + kAltoColumns + kClosingColumns;                     // Bass, Tenor, Alto, the column of the Alto's closing note
constexpr std::array<int, 5> kCursorWidths = {1, kTenorWidth, kTriadWidth, kAltoWidth, kSopranoWidth};
// The widest cursor the editor offers: the Soprano is off for now, so widening stops at the Alto.
constexpr int kMaxCursorWidth = kAltoWidth;
// The largest width not above `width` (1 below the first).
int cursorWidthOrBelow(int width);

// The columns of a cursor of a width. `lower` is where a chord key starts, after the columns of the bass key's Bass (and
// from seven its Tenor). `upper` is what a chord key writes: the key's note alone at one, the Tenor and the column of its
// closing note at four, then the Alto (a triad and its closing note at seven; the Alto and the Alto's closing note at
// eight) and, at the widest, the Alto, the Soprano and its closing note.
struct CursorColumns {
  int lower = 0;
  int upper = 1;
};
CursorColumns cursorColumns(int width);

// How the notes of a stack of the Bass and the Tenor (or of a Tenor alone) start so that they do not fuse into one tone, and
// do not repeat exactly: each starts a random few milliseconds after the one before, from the lowest up, and the higher the
// softer, each with a velocity of its own near a share of the played one. Drawn once, when an entry is made, and written
// in the delay and velocity columns. The ranges are the first guesses.
constexpr double kStaggerMinSeconds = 0.004;
constexpr double kStaggerMaxSeconds = 0.010;
constexpr int kFirstPercent = 100;     // the first note's velocity share, in percent of the played one
constexpr int kFirstJitter = 3;        // plus or minus
constexpr int kLowerTenorPercent = 85; // the lower Tenor note's
constexpr int kUpperTenorPercent = 75; // the higher one's (and the closing note's)
constexpr int kTenorJitter = 5;        // plus or minus
struct Spread {
  double seconds = 0.0; // the start, after the first note's
  int percent = 100;    // of the played velocity
};
// What a note of a stack is, for the share of velocity it gets.
enum class StackRole { FIRST,
                       LOWER_TENOR,
                       UPPER_TENOR };
// The spread of a stack whose notes are given lowest first. The first note starts on the row; each later one starts
// kStaggerMinSeconds to kStaggerMaxSeconds after the one before it.
std::vector<Spread> humanize(const std::vector<StackRole> & roles);
// Seeds the random source that humanize() draws from (a test's, for repeatable entries).
void seedHumanizer(unsigned seed);

struct Placed {
  int value = 0;
  std::size_t ratio = 0;
};
// A column of a level: a note, or empty where the scale lacks it.
using Column = std::optional<Placed>;

// A Tenor: two columns written from the anchor (an upward one rising to the fifth above it, a downward one falling to the fifth
// below it), the name, and for each column its spread, the lowest note starting first.
struct Tenor {
  std::vector<Column> columns; // empty with a bass the scale does not hold
  bool downward = false;
  std::string name;               // "C harmonic fifth", "E subharmonic fifth", or the note's name where the scale lacks the fifth
  Column closing;                 // the anchor an octave up, which closes a stack whose highest level is the Tenor
  Spread bass;                    // the bass key's own note: on the row, within a few percent of the played velocity (a bass key's Tenor only)
  std::array<Spread, 3> spread{}; // each column's and the closing note's: the lowest note first
};

// The Soprano of an Alto (its notes and their gamut notes, falling or rising from the key) and a chord of the library that has all
// of them: the four columns after the Alto, the Soprano's anchor (the key's note at K + 1, the Alto's closing note), the notes the
// chord adds to the Alto (an upward chord's in the lowest octave above the Alto and each above the one before, a downward
// chord's hanging from the anchor, the nearest first; one empty column where the chord adds one) and the Soprano's closing note
// (the key's note at K + 2). Empty where the chord lacks a note of the Alto.
std::vector<Column> sopranoOf(const ScaleChords & scale, const std::vector<int> & alto_notes, const std::vector<std::size_t> & alto_ratios, bool downward, const Completion & chord, int key_note, std::size_t key_ratio);

struct Levels {
  Status status = Status::NO_SCALE;
  std::string message;        // a status to show with the name (no larger chord, a register the cursor does not reach), or why there is none
  Completion chord;           // what the levels were read from (empty with no chord)
  std::vector<Column> upper;  // the columns written, from `first` columns after the Bass column
  std::vector<Spread> spread; // each column's spread where the notes are humanized; empty otherwise
  std::size_t from = 0;       // the columns of `upper` that are written: from here ...
  std::size_t to = 0;         // ... up to here (the others are left as they are)
  int first = 0;              // the column of upper[0], counted from the Bass column
  // The closing note: the column of `upper` that holds it, or -1. It is written only where the register it is borrowed from
  // (the columns after `closing_from` up to `closing_to`, counted from the Bass column: a note alone in the first column is an earlier closing note and is replaced) holds no note.
  int closing = -1;
  int closing_from = 0;
  int closing_to = 0;
};

// The Tenor a bass key writes, decided when it is pressed and never changed after: the bass an octave up and an exact fifth
// (or its inversion) from the preferred Alto. If the preferred Alto has no power pair, prefer a same-size Alto containing
// one, or a standalone power pair if no suitable Alto exists. At the triad width retain the triad's own partner only.
// A note the scale lacks is an empty column.
Tenor bassTenor(const ScaleChords & scale, int bass, const std::map<int, std::size_t> & known = {}, int width = kMaxCursorWidth);

// The Tenor of a bass key pressed under a held chord: with the chord's kind if the bass is the chord's fundamental
// (every note of the chord is in the bass's series: for an upward chord on R, the bass is R or R divided by 3, 5 or 7;
// for a downward chord one of its four notes), else as bassTenor().
Tenor bassTenorUnder(const ScaleChords & scale, int bass, const Completion * chord, const std::map<int, std::size_t> & known = {}, int width = kMaxCursorWidth);

// What a chord key writes at a width of the cursor. Over a bass (`bass`, if one is held) none if the bass and the key's note
// are not at an interval of the gamut (the key's note alone, Status::NO_CHORD_OVER_BASS).
// - Four: the key's Tenor, of the kind its own first chord has (four columns, no bass): the bass does not decide it, and
//   the closing note, the key's note an octave above the Tenor's anchor.
// - Seven: the key's triad: its own run of three where the scale has it, else a major or minor triad the key is the root of,
//   else its first three-note chord; and its closing note, the key's note at K + 1.
// - Eight and eleven: the Alto, of the key's four-note chords the first that has the kind the bass committed to
//   (bassTenor()) and has the bass as its fundamental, the usual order deciding among them (a chord the key owns, then a
//   chord no key gives first, then plain before suspended and sharp-nine, then the list's); else the chord it gives with no
//   bass. Then the Alto's closing note, the key's note at K + 1.
// - With `shifted` (Shift held) at eleven the key also writes the Soprano: the Alto's closing note as its anchor, the notes
//   the first larger chord adds (the Alto's own ninth, else the first other five-note chord of the library, six-note
//   chords last), and the Soprano's own closing note, the key's note at K + 2; the name is that chord's. With none, the
//   Alto and its closing note, and the message says so. Where the cursor does not reach the register Shift adds, the
//   message says that.
Levels chordLevels(const ScaleChords & scale, std::optional<int> bass, int key_note, int width, const std::map<int, std::size_t> & known = {}, bool shifted = false);

// What the status says of a chord key pressed with Shift where the cursor stops short of the Alto it moves up to (empty otherwise).
constexpr const char * kNoAlto = "The cursor does not reach the Alto";

// The notes a key hammered on gives to the register the key before it wrote: `count` columns (an empty one where the new key's
// chord has no note, or is shorter). Shift is the first key's, the new key's own is ignored. `name` is the chord's, for the status.
struct Hammered {
  bool ok = false;
  std::string name;
  std::vector<Column> columns;
};
Hammered hammeredBass(const ScaleChords & scale, int bass, bool shifted, int width, const std::map<int, std::size_t> & known, size_t count);
Hammered hammeredChord(const ScaleChords & scale, std::optional<int> bass, int key_note, bool shifted, int width, const std::map<int, std::size_t> & known, size_t count);

// What a bass key writes at a width of the cursor with Shift: the Bass and the Tenor (of the kind the bass commits to, or
// of the chord held when there is one) and the Tenor's closing note, in the columns from the Bass column on. Nothing at a width of one.
// Without Shift a bass key writes the Bass alone.
Levels shiftedBassLevels(const ScaleChords & scale, int bass, const Completion * chord, int width, const std::map<int, std::size_t> & known = {});

} // namespace chords

#endif
