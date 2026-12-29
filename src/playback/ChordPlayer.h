#pragma once

#include "../model/ChordStack.h"
#include "../model/Chords.h"
#include "../model/Hammer.h"
#include "PlaybackControlEvent.h"

#include <chrono>
#include <cstddef>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

class Controller;

// Sounds notes played from any source (a computer key, a pad, MIDI) without
// writing them. A root key sounds its note as played. With a chord width above
// one a body key is completed at once to a chord of the scale, named, voiced over
// the root held, and sounding as a minimal arpeggio; a later body key replaces
// the body, and a root never changes it. Owned by the Controller and ticked once
// per UI frame, so it works whatever widget or UI has the input.
class ChordPlayer {
 public:
  static constexpr std::chrono::milliseconds kAuditionTime{600};
  // The gap between the notes of a body: just enough to break their phases.
  static constexpr std::chrono::milliseconds kArpeggioStep{6};

  explicit ChordPlayer(Controller & controller) : controller_(controller) {}

  // The track id of keys that sound a library instrument by name (Library > Instruments) instead of a track. Its notes go to
  // the preview voices, by column; keys are completed, shifted and hammered on as on a track, at the Alto's width whatever the
  // cursor's: a chord key sounds its Tenor, with Shift its Alto.
  static constexpr int kPreviewTrack = -2;
  // The instrument kPreviewTrack sounds (the library's own name); empty for none.
  void setPreviewInstrument(std::string name) { preview_instrument_ = std::move(name); }
  const std::string & previewInstrument() const { return preview_instrument_; }

  // How a hammer moves a chord: each voice to the nearest note of the new chord (on), or every note as far as the root (off).
  bool voiceLeading() const { return voice_leading_; }
  void setVoiceLeading(bool on) { voice_leading_ = on; }
  // While one lives, what is played goes to the audio thread as one when the last ends: a chord's notes are never
  // split between two blocks, however slow the UI thread is.
  class Together {
   public:
    explicit Together(ChordPlayer & player);
    ~Together();
    Together(const Together &) = delete;
    Together & operator=(const Together &) = delete;

   private:
    ChordPlayer & player_;
  };
  // The velocity a percent of the default one.
  static int velocityOf(int percent);
  // Whether a note on the track is completed to a chord: on a pitched group with a chord stack.
  bool completes(int track_id) const;

  // A key goes down: the note sounds as played (`root_only`, or any note when no chord is made),
  // or is the body of a chord that sounds at once. `key` names it for release().
  // `release_reported`: a release will follow, else the note stops by itself.
  // `strikes`: a pad's key. It strikes its notes though another key of its kind is held, where a key would hammer them on, and
  // no key hammers from it.
  // In a take on the group a chord is recorded whole when its key goes down, on one row.
  void press(int key, int track_id, int first_column, int note, std::optional<std::size_t> ratio, bool release_reported, bool root_only = false, bool shifted = false, bool strikes = false);
  bool holds(int key) const { return held_.count(key) != 0; }
  // Shift went down after its keys. What is held plays its own note a register up: the chord key's Alto in place of its Tenor,
  // or, with no chord key down, the newest bass key's Tenor over its Bass. That Tenor ends with the key, or when another key is
  // pressed, so a chord key pressed with the same Shift has the bass alone under it. Whether something was raised.
  bool raise();
  // Shift went up: what raise() moved goes back. The chord key plays its Tenor again, a bass key is left with its Bass alone.
  // Keys pressed with Shift already down stay where they are. The chord key waits a moment: Shift let go together with it plays
  // nothing more. Whether something was raised.
  bool lower();
  // The (track, note column) pairs a held key sounds in.
  std::vector<std::pair<int, int>> soundingCells(int key) const;
  void release(int key);
  // What a bass key and a chord key say on the status line. They are said together after a moment, so keys pressed almost at
  // once give one message, the chord's name over the bass (`refine` reads it again when the moment is up and says nothing if the
  // chord has gone); a key pressed alone is said then.
  static constexpr std::chrono::milliseconds kSettleTime{80};
  void sayBass(std::string text);
  void sayChord(std::string text, std::function<std::string()> refine = {});
  // Plays what is due, ends what has sounded long enough and says what has settled.
  void tick();
  bool active() const { return audition_.active || !timed_.empty() || !held_.empty() || said_.has_value(); }
  // A note column of the track sounding for this player.
  bool columnInUse(int track_id, int column) const;
  // Sounds a chord given as its notes, all together, in place of one sounded so before: for kChordTime, or `held` until
  // releaseChord(). On a stack the notes are in the columns of the register, in their order, so the track that has the register
  // plays them. To hear it, nothing is written or recorded.
  // `degree` is the one it is a chord of (LiveNotes::chordDegree()).
  // False where the track is not one that plays notes of the song's tuning (percussion, an effect, a group with no instrument).
  bool soundChord(int track_id, chords::Register at, const std::vector<chords::Placed> & notes, bool held = false, std::optional<std::size_t> degree = std::nullopt);
  void releaseChord();
  // Ends it at once, held or not.
  void stopChord();
  static constexpr std::chrono::milliseconds kChordTime{1500};
  // What a key has made the listened track sound, hammered on or off included.
  struct Sounding {
    bool bass = false;
    bool over_chord = false;          // a bass key with a chord key held over it
    std::optional<std::size_t> ratio; // the key's own note in the gamut
    std::string name;                 // "C harmonic fifth"
    std::vector<std::size_t> notes;   // gamut indices of what sounds, each once
    std::vector<int> values;          // the note value of each: the first, where one sounds in two octaves
  };
  // Keys pressed on the track are completed as the library preview's are, whether or not it is a group or monitored, and
  // nothing of them is recorded. Where no release is reported a key lets go by itself. False where the track is not one
  // that plays notes of the song's tuning.
  bool listenOn(int track_id, std::function<void(const Sounding &)> observer);
  // Ends everything it sounds and listens no more.
  void stopListening();
  // Ends everything it sounds.
  void stopAll();
  // A note in a column of a track; on a group track, a column of its chord stack, sounded by the child that column is.
  // On a group a running take records it, unless it is only to be heard (`recorded` false).
  // It starts `delay` seconds after the audio thread takes it; stopNote() before then forgets it.
  void sendNote(int track_id, int column, int note, int velocity, bool recorded = true, std::optional<double> correction = std::nullopt, double delay = 0.0);
  void stopNote(int track_id, int column, bool recorded = true);
  void glideNote(int track_id, int column, int note, int duration_code, std::optional<double> correction = std::nullopt);
  // Resolve the instrument policy once per actual leaf track, with one
  // YG duration for all its continuing voices. A negative code is a strike.
  struct HammerPitch {
    int column;
    int from, to;
    std::optional<std::size_t> from_ratio, to_ratio;
    std::optional<hammer::PitchMotion> * motion;
  };
  std::map<int, int> hammerCodes(int track_id, const std::vector<HammerPitch> & pitches, std::optional<hammer::PitchMotion::Time> when = std::nullopt) const;
  int hammerLeaf(int track_id, int column) const;
  // Whether the track is a group with a chord stack.
  bool isStack(int track_id) const;
  // Whether the player sounds a note sent to the track: an instrument, percussion, or a group through its chord stack.
  bool playsNotes(int track_id) const;
  // The columns a chord is made over on the track: a stack's eight, one anywhere else.
  int widthOf(int track_id) const;
  // The width a chord key writes at. On a stack it is the Alto, with Shift the Alto and the Soprano; elsewhere its Tenor without
  // Shift, with Shift the Alto.
  int keyWidth(int track_id, bool shifted) const;
  // Where the next voice of the same note column goes: a column of its own, on a stack still in the same child.
  int voiceStep(int track_id) const { return isStack(track_id) ? ChordStack::kVoiceStride : 1; }

 private:
  // Whether `child_id`, a track of group `track_id`, is switched not to monitor: it stays silent under its group's keys.
  bool silencedChild(int track_id, int child_id) const;
  struct Held {
    int track_id;
    int column;           // -1 for a body key: its notes are the body's
    int first_column = 0; // the one the key was pressed for
    bool root = false;    // a root key's note
    bool body = false;    // the key whose chord sounds while it is held
    int note = 0;
    std::optional<std::size_t> ratio;
    int order = 0;
    std::vector<int> extra;        // a bass key's Tenor: columns sounding with it
    std::vector<int> extra_values; // and the notes sounding in them
    bool strikes = false;          // a pad's
    bool shifted = false;
    bool silent = false;                   // a bass key with Shift: its Tenor sounds, the Bass does not
    int take_step = -1;                    // the step a take has recorded its Tenor at
    std::vector<std::optional<int>> slots; // a bass key: the note of each column of its register, empty where the scale lacks it
    std::vector<std::optional<std::size_t>> slot_ratios; // the corresponding initial tuning corrections
  };
  struct Body {
    int track_id = -1;
    int key = -1;
    std::vector<int> columns; // sounding with the key
    std::vector<int> taken;   // the stack's columns a take has recorded it in
    int take_step = -1;       // and the step it did
    int first_column = 0;
    std::vector<chords::Column> slots; // the note of each column of its register, empty where the scale lacks it
    bool shifted = false;
    std::optional<std::size_t> ratio;
    int note = 0;
  };
  // Hammering: a key pressed while one of its kind is held moves the sounding notes to its own, and releasing the newest moves them
  // back to the one before it. A line is made when the first hammer-on comes, from the key that was held.
  struct Slot {
    std::optional<int> value;
    int column = -1; // where it sounds
    std::optional<std::size_t> ratio; // of the value
    std::optional<hammer::PitchMotion> motion = std::nullopt;
  };
  struct LineKey {
    int key;
    int note;
    std::optional<std::size_t> ratio;
  };
  struct Line {
    int track_id = -1;
    int first_column = 0;
    bool shifted = false;
    std::optional<int> root;   // the note the notes are moved from, once one has been hammered
    std::vector<LineKey> keys; // in the order pressed
    std::vector<Slot> slots;
    std::optional<LineKey> back; // where the notes go back to, once the release is known not to be of all the keys
    std::chrono::steady_clock::time_point back_due;
    bool active() const { return !keys.empty(); }
  };
  struct Audition {
    bool active = false;
    bool recorded = true;
    bool held = false; // until it is released, not for a time
    int track_id = -1;
    std::vector<int> columns;
    std::chrono::steady_clock::time_point until;
  };
  void lowerChord();
  // press(), hammering on only where `hammers`.
  void strike(int key, int track_id, int first_column, int note, std::optional<std::size_t> ratio, bool release_reported, bool root_only, bool shifted, bool strikes, bool hammers);
  int freeColumn(int track_id, int from) const;
  // The tuning a track's notes are in; none where the track is gone.
  std::optional<Tuning> tuningOf(int track_id) const;
  void playNote(int track_id, int column, int note, std::optional<double> correction = std::nullopt, int percent = 100); // of the default velocity
  std::optional<double> correctionForRatio(int track_id, std::optional<std::size_t> ratio) const;
  void stopBody();
  // One Tenor sounds on a track, whichever way it was entered: a new one ends the one before it, its notes still to sound
  // included, and its key, still down, has no more say. What was ended: the stack's column and the step a take recorded it at.
  struct Ended {
    int column;
    int step;
  };
  std::vector<Ended> endBassTenors(int track_id);
  // Ends the Tenor raise() put over a held Bass.
  std::vector<Ended> endRaised();
  // The same for the chord a chord key holds, hammered or not.
  std::vector<Ended> endChord(int track_id);
  // The offs of what was ended, once the row has been cleared for the new notes.
  void recordEnds(int track_id, const std::vector<Ended> & ended);
  // Whether the Alto held on the track has this very note, value and ratio, in its first column: it is then the closing note of a
  // Tenor entered with it.
  bool altoSupplies(int track_id, const chords::Column & closing) const;
  // The columns the held Alto was recorded in on the row recorded now: a Tenor it supplies leaves them.
  std::vector<int> altoTakenNow(int track_id) const;
  // The lowest root held, a Bass before the anchor of a bass key's Tenor.
  const Held * lowestRoot(int track_id) const;
  void playTenor(Held * bass, const chords::Tenor & tenor, int track_id, int first_column);
  void playStack(Held * bass, const std::vector<chords::Column> & columns, const std::vector<chords::Spread> & spreads, int track_id, int first_column);
  void send(std::unique_ptr<PlaybackControlEvent> event);
  void sendGathered();
  void endAudition();
  bool hammerOn(int key, int track_id, int first_column, int note, std::optional<std::size_t> ratio, bool root_only, bool shifted);
  bool startLine(Line & line, bool bass, int track_id, bool shifted);
  void hammerTo(Line & line, bool bass, const LineKey & target);
  bool releaseLine(int key);
  void markTopBass(const Line & line);

  struct Said {
    std::chrono::steady_clock::time_point due;
    std::string bass;
    std::string chord;
    bool has_chord = false;
    std::function<std::string()> refine;
  };
  std::string chordStatus(int track_id, int note, std::optional<std::size_t> ratio, bool shifted) const;
  bool canSound(int track_id) const; // a track that plays notes of the song's tuning
  // Whether a key's note on the track is completed: completes(), or the track listened to.
  bool chorded(int track_id) const { return track_id == listening_ || completes(track_id); }
  void report(int track_id, bool bass, std::optional<std::size_t> ratio, const std::string & name, const std::vector<chords::Column> & columns) const;
  Controller & controller_;
  std::string preview_instrument_;
  static constexpr int kNotListening = -1;
  int listening_ = kNotListening;
  std::function<void(const Sounding &)> observer_;
  std::map<int, std::chrono::steady_clock::time_point> timed_; // keys that let go by themselves, and when
  std::optional<Said> said_;
  bool voice_leading_ = true;
  int next_order_ = 0;
  std::map<int, Held> held_; // by key, for those whose release is reported
  int raised_key_ = -1;      // the bass key whose Tenor raise() sounds, -1 for none
  Held raised_{};            // that Tenor
  int raised_chord_ = -1;    // the chord key raise() moved to its Alto, -1 for none
  std::optional<std::chrono::steady_clock::time_point> lower_due_; // when it moves back, once Shift is up
  Body body_;
  Audition audition_;
  int gathering_ = 0; // the Togethers alive
  std::vector<std::unique_ptr<PlaybackControlEvent>> gathered_;
  std::optional<std::size_t> gathered_degree_; // LiveNotes::chordDegree() of them
  // Says which degree's key the chord being gathered is of. A held bass key is under it: a Bass is no part of the key's chord,
  // and a bass key's Tenor is its lowest.
  void gatherDegree(int track_id, const chords::ScaleChords & scale, int note, std::optional<std::size_t> ratio);
  Line bass_line_, chord_line_;
};
