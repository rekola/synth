#ifndef _PATTERNBLOCKOPS_H_
#define _PATTERNBLOCKOPS_H_

#include "../dsp/NoiseGenerator.h"
#include "../model/Note.h"
#include "../model/Command.h"
#include "BarGrid.h"
#include "JustIntonation.h"
#include "Tuning.h"

#include <functional>
#include <string>
#include <vector>

class Song;
class Clip;
class PatternGrid;
class PatternView;

struct PatternBlockCell {
  std::vector<Note> notes;
  Command command;
  int note_offset = 0; // for note-column-scoped cells: which note column `notes[0]` is
};

// [row_offset][track_offset], row-major within the copied rectangle.
using PatternBlock = std::vector<std::vector<PatternBlockCell> >;

// Captures notes and effect command for each (row, track) in the inclusive
// range [row_lo, row_hi] x track_ids[track_lo..track_hi]. Rows are raw;
// `grid` maps each to the Pattern row that actually holds it (a shorter
// Pattern repeats - Pattern.h's own getEffectiveRow() comment), so a
// range straddling a repeat reads back what's actually playing rather
// than blank, unreachable rows. The same goes for every function here.
PatternBlock copyPatternBlock(const PatternGrid & grid, int row_lo, int row_hi,
			     const std::vector<int> & track_ids, int track_lo, int track_hi);

// Clears notes and effect command for the same range.
void clearPatternBlock(PatternGrid & grid, int row_lo, int row_hi,
		       const std::vector<int> & track_ids, int track_lo, int track_hi);

// Writes `block` into `grid` starting at (target_row, track_ids[target_track]),
// clipping any cells whose target row or track falls outside [0, num_rows)/
// track_ids bounds.
void pastePatternBlock(PatternGrid & grid, const PatternBlock & block, int num_rows,
		       int target_row, const std::vector<int> & track_ids, int target_track);

// What a just-intonation correction is measured from: the song's EDO and key
// (Song::getKey(), a full note value of which only the pitch class counts) and
// `scale`, the corrections of its scale's gamut (empty for a scale with no
// gamut: nothing is tuned).
struct IntonationContext {
  Tuning tuning = Tuning::EDO12;
  int key = 0;
  just_intonation::ScaleCorrections scale;
};

// The song's own context: its EDO, key and scale's gamut.
IntonationContext intonationContextOf(const Song & song);

// A note just played into `track_id` (recorded or typed): a note whose key has
// a gamut note gets its correction, so it plays back as it sounded live. Any
// other note is left untuned.
void tuneNewNote(const Song & song, int track_id, Note & note);

// The note columns a track's notes use anywhere in the song (its background
// and its clips): the widest row. 0 for a track with no notes.
int usedNoteColumns(const Song & song, int track_id);

// How many pitched notes an apply touched, how many of those had another fx that
// the correction replaced, and how many it left untuned because their
// correction needs more than the coarse command's 255 cents.
struct TuningSummary {
  int notes = 0;
  int replaced = 0;
  int untuned = 0;
};

// Transposes (up if `up`, else down) every note in the same range, except
// any track `is_percussion` reports true for. A percussion track's
// Note::getValue() selects which drum sound plays (a MIDI key), not a
// pitch - transposing it would silently swap to a different, unrelated
// drum instead of "transposing" anything, so those tracks are skipped
// entirely within the range rather than shifting their notes.
// With `retune`, a note tuned as its key is in the scale gets the correction of
// its new key. One with another correction, chosen for it (a borrowed chord note
// on a key the scale's own note has), keeps that; a note without one is left
// untuned.
void transposePatternBlock(PatternGrid & grid, int row_lo, int row_hi,
			   const std::vector<int> & track_ids, int track_lo, int track_hi, bool up,
			   const std::function<bool(int track_id)> & is_percussion,
			   const IntonationContext * retune = nullptr);

// How far humanize moves a note: its velocity by up to +-`velocity` (kept
// within 1..127, so a note never turns into an off) and its delay later by
// up to `delay` (0..255 of a row; a delay can't be negative, so the shift
// only ever pushes a note late).
struct HumanizeAmount {
  int velocity = 12;
  int delay = 32;
};

// Randomizes velocity and delay of every sounding note in the same range.
// Offs and aftertouch are left alone. Percussion included: only the
// feel changes, not which drum plays.
void humanizePatternBlock(PatternGrid & grid, int row_lo, int row_hi,
			  const std::vector<int> & track_ids, int track_lo, int track_hi,
			  const HumanizeAmount & amount, NoiseGenerator & rng);

// Single-track, note-column-scoped siblings of the above: operate on just
// notes [note_lo, note_hi] of one track, leaving other note columns and the
// track's effect Command untouched (PatternEditor's SelectionScope::
// NOTE_COLUMN - mixing a note-column selection with the effect column
// escalates to a whole-track operation instead, so there's no
// include-the-command variant of this family any more).
PatternBlock copyPatternBlockNotes(const PatternGrid & grid, int row_lo, int row_hi,
				   int track_id, int note_lo, int note_hi);
void clearPatternBlockNotes(PatternGrid & grid, int row_lo, int row_hi,
			    int track_id, int note_lo, int note_hi);
// `is_percussion`: same reasoning as transposePatternBlock() above, but a
// plain bool here (not a predicate) since this operates on exactly one
// already-known track_id, not a range.
void transposePatternBlockNotes(PatternGrid & grid, int row_lo, int row_hi,
				int track_id, int note_lo, int note_hi, bool up, bool is_percussion,
				const IntonationContext * retune = nullptr);
void humanizePatternBlockNotes(PatternGrid & grid, int row_lo, int row_hi,
			       int track_id, int note_lo, int note_hi,
			       const HumanizeAmount & amount, NoiseGenerator & rng);
// Sets the just-intonation correction (JustIntonation.h) of every pitched
// note in the range, replacing whatever fx it held; a note already tuned to a
// ratio of the gamut keeps that ratio, which need not be its key's own, and one
// that needs no correction gets +00, which marks it as tuned. The correction is the fine
// command (sixteenths of a cent) where it fits, else the coarse one (whole
// cents), never clamped. Offs, aftertouch and any
// track `is_percussion` reports true for (there is no pitch to correct) are
// skipped. Nothing is written when the context's scale has no gamut.
TuningSummary applyJustIntonationBlock(PatternGrid & grid, int row_lo, int row_hi,
				       const std::vector<int> & track_ids, int track_lo, int track_hi,
				       const IntonationContext & context,
				       const std::function<bool(int track_id)> & is_percussion);
TuningSummary applyJustIntonationBlockNotes(PatternGrid & grid, int row_lo, int row_hi,
					    int track_id, int note_lo, int note_hi,
					    const IntonationContext & context, bool is_percussion);
// Removes the tuning correction (whatever produced it) from every note in
// the range, leaving its other fx alone. Returns how many notes had one.
int clearTuningCorrectionBlock(PatternGrid & grid, int row_lo, int row_hi,
			       const std::vector<int> & track_ids, int track_lo, int track_hi);
int clearTuningCorrectionBlockNotes(PatternGrid & grid, int row_lo, int row_hi,
				    int track_id, int note_lo, int note_hi);

// The same operations over a part of the song. SCENES is every clip's
// pattern, placed or not; ARRANGEMENT is every track's background pattern and
// the clips some instance places. A clip is one pattern however often it is
// placed, so it is acted on once. Callers open the Song::Edit.
enum class SongScope { SCENES,
                       ARRANGEMENT };
TuningSummary applyJustIntonationToSong(Song & song, SongScope scope);
int clearTuningCorrectionsInSong(Song & song, SongScope scope);
// Moves every pitched note a step. The key goes with them when no pitched
// note is left outside the scope (so notes keep their place against it and
// their corrections stay as they were); otherwise it stays, and tuned notes
// are retuned as transposePatternBlock() does.
void transposeSong(Song & song, SongScope scope, bool up);
// Gives every note of the song that carries a tuning correction (both scopes)
// a fresh one for the song's current scale and key, as when the scale changes;
// untuned notes stay untuned. Returns how many were retuned.
int retuneSong(Song & song);
// Changes the song's tuning, moving every pitched note to the new tuning's
// step nearest its pitch (its tuning correction counted) and the key to its
// nearest step; notes keep their intervals to the key. A tuned note keeps a
// correction, what is left between its new step and its old pitch. Both
// scopes; percussion is untouched. Returns how many notes moved.
int convertSongTuning(Song & song, Tuning to);
// One note moved from one tuning to another by pitch, as convertSongTuning()
// moves each: `from_anchor` (a note value in `from`) becomes `to_anchor` and
// the note keeps its interval to it. Unchanged for the same tuning,
// percussion, or aftertouch.
Note convertNoteTuning(const Note note, Tuning from, Tuning to, int from_anchor, int to_anchor);
// The step of `to` nearest a note value of `from`, by pitch above C.
int convertTuningAnchor(int value, Tuning from, Tuning to);
// The notes of one track of a copied block, or of a clip, moved to another
// tuning by pitch, anchored at C (C stays C), for pasting between songs in
// different tunings.
void convertBlockTuning(PatternBlock & block, size_t track_offset, Tuning from, Tuning to);
void convertClipTuning(Clip & clip, Tuning from, Tuning to);
void humanizePattern(PatternView pattern, const HumanizeAmount & amount, NoiseGenerator & rng);
void humanizeSong(Song & song, SongScope scope, const HumanizeAmount & amount, NoiseGenerator & rng);

// Merges `block` into `grid` starting at (target_row, track_id, target_note_offset),
// leaving note columns outside that range untouched (unlike pastePatternBlock,
// which replaces a cell's whole note vector).
void pastePatternBlockNotes(PatternGrid & grid, const PatternBlock & block, int num_rows,
			    int target_row, int track_id, int target_note_offset);

// Single-track, effect-Command-only siblings, for PatternEditor's
// SelectionScope::COMMAND (the cursor confined to just the effect column -
// no note data is read or written by any of these). Note::isDefined() etc.
// has no equivalent here since Command has no "empty" special case beyond
// its own default-constructed all-dashes value.
std::vector<Command> copyPatternBlockCommand(const PatternGrid & grid, int row_lo, int row_hi, int track_id);
void clearPatternBlockCommand(PatternGrid & grid, int row_lo, int row_hi, int track_id);
void pastePatternBlockCommand(PatternGrid & grid, const std::vector<Command> & block, int num_rows,
			      int target_row, int track_id);

// Extracts a track's own content from [row_lo, row_hi] into a new,
// standalone Clip - for `copy-to-clip`. Returns a whole Clip, not just a
// Pattern, for its id/name/loop/length (SongObject/Clip.h's own fields) -
// a bare Pattern has none of those. row_lo's own bar becomes the new Clip's row 0, so
// a selection that doesn't start on a bar boundary comes back
// front-padded (rest before the first real note) rather than shifting
// every note's phase-within-a-bar once the clip gets placed somewhere
// else later. The new Clip's own length (Clip::getLength(), not its leaf
// Pattern's - see Clip.h) is rounded up to the next whole bar past
// row_hi the same implicit way (back-padded) - a bar-aligned length is
// what lets a later placement land cleanly on the grid.
Clip extractClip(const PatternGrid & grid, int track_id, int row_lo, int row_hi, const BarGrid & bars);

// Row-only siblings of the copy/clear/paste families above, for
// PatternEditor's SelectionScope::LOCATOR - the song's locators
// (Song::getLocators()), keyed by row alone, so unlike every other family
// here there's no track_id/note range involved at all. Rows count from
// `first_row`, the song's own row the block starts at.
std::vector<std::string> copyPatternBlockLocators(const Song & song, int first_row, int row_lo, int row_hi);
void clearPatternBlockLocators(Song & song, int first_row, int row_lo, int row_hi);
void pastePatternBlockLocators(Song & song, int first_row, const std::vector<std::string> & block, int num_rows,
			       int target_row);

#endif
