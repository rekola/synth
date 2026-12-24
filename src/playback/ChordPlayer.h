#pragma once

#include "../model/ChordStack.h"
#include "../model/Chords.h"
#include "../model/Hammer.h"

#include <chrono>
#include <cstddef>
#include <functional>
#include <map>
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
  static constexpr int kMaxWidth = chords::kMaxCursorWidth;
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

  // The width of the cursor: one plays notes as played. Wider, a bass key sounds the Bass (and from six columns its
  // Tenor) and a chord key the Tenor and the closing note (four), a triad, the Alto (and the closing note), or with Shift the Soprano (see chords::chordLevels()); Shift adds the Tenor and its closing note to a bass key, and the Soprano to a chord key. Only the
  // widths of chords::kCursorWidths exist: another is the next one down.
  int width() const { return width_; }
  // How a hammer moves a chord: each voice to the nearest note of the new chord (on), or every note as far as the root (off).
  bool voiceLeading() const { return voice_leading_; }
  void setVoiceLeading(bool on) { voice_leading_ = on; }
  void setWidth(int width);
  // Sounds a note after `seconds` with the velocity, in a column the caller keeps; cancelLater() forgets one not yet sounded.
  void playLater(int track_id, int column, int note, int velocity, double seconds);
  void cancelLater(int track_id, int column);
  // The velocity a percent of the default one.
  static int velocityOf(int percent);
  // Whether a note on the track is completed to a chord (the width is above one and the track is pitched).
  bool completes(int track_id) const;

  // A key goes down: the note sounds as played (`root_only`, or any note when no chord is made),
  // or is the body of a chord that sounds at once. `key` names it for release(); a root held on
  // `bass_track_id` (the split's root track, else `track_id`) is the chord's bass.
  // `release_reported`: a release will follow, else the note stops by itself.
  void press(int key, int track_id, int first_column, int note, std::optional<std::size_t> ratio, bool release_reported, bool root_only = false, int bass_track_id = -1, bool shifted = false);
  bool holds(int key) const { return held_.count(key) != 0; }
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
  bool active() const { return audition_.active || !arpeggio_.values.empty() || !held_.empty() || !later_.empty() || said_.has_value(); }
  // A note column of the track sounding for this player.
  bool columnInUse(int track_id, int column) const;
  // Sounds a chord given as its notes, in place of one sounded so before, for kChordTime: to hear it, nothing is written.
  // False where the track is not one that plays notes of the song's tuning.
  bool soundChord(int track_id, std::vector<int> notes);
  static constexpr std::chrono::milliseconds kChordTime{1500};
  // Ends everything it sounds.
  void stopAll();
  // A note in a column of a track; on a group track, a column of its chord stack, sounded by the child that column is.
  void sendNote(int track_id, int column, int note, int velocity);
  void stopNote(int track_id, int column);
  void glideNote(int track_id, int column, int note, int code);
  // Whether the track is a group with a chord stack.
  bool isStack(int track_id) const;
  // The width chords are made at on the track: a stack's own, one on a track of a group, else the cursor's.
  int widthOf(int track_id) const;
  // The width a chord key writes at. On a stack it is the Alto, with Shift the Alto and the Soprano; elsewhere its Tenor without
  // Shift, with Shift the Alto, as far as the width reaches.
  int keyWidth(int track_id, bool shifted) const;
  // Where the next voice of the same note column goes: a column of its own, on a stack still in the same child.
  int voiceStep(int track_id) const { return isStack(track_id) ? ChordStack::kVoiceStride : 1; }

 private:
  // Whether `child_id`, a track of group `track_id`, is switched not to monitor: it stays silent under its group's keys.
  bool silencedChild(int track_id, int child_id) const;
  struct Held {
    int track_id;
    int column;           // -1 for a body key: its notes are the body's
    bool root = false;    // a root key's note
    bool body = false;    // the key whose chord sounds while it is held
    int note = 0;
    std::optional<std::size_t> ratio;
    int order = 0;
    std::vector<int> extra;        // a bass key's Tenor: columns sounding with it
    std::vector<int> extra_values; // and the notes sounding in them
    bool shifted = false;
    bool silent = false;                   // a bass key with Shift: its Tenor sounds, the Bass does not
    std::vector<std::optional<int>> slots; // a bass key: the note of each column of its register, empty where the scale lacks it
  };
  struct Body {
    int track_id = -1;
    int key = -1;
    std::vector<int> columns; // sounding with the key
    chords::Completion chord; // what the body was read from: a bass pressed under it reads its Tenor by it
    std::vector<std::optional<int>> slots; // the note of each column of its register, empty where the scale lacks it
    bool shifted = false;
    std::optional<std::size_t> ratio;
    int note = 0;
  };
  // Hammering: a key pressed while one of its kind is held moves the sounding notes to its own, and releasing the newest moves them
  // back to the one before it. A line is made when the first hammer-on comes, from the key that was held.
  struct Slot {
    std::optional<int> value;
    int column = -1; // where it sounds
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
    int track_id = -1;
    std::vector<int> columns;
    std::chrono::steady_clock::time_point until;
  };
  struct Arpeggio {
    int track_id = -1;
    int from_column = 0;
    bool with_key = false;   // the notes belong to the body, else to the audition
    std::vector<int> values; // still to sound, rising
    std::vector<int> columns;                                 // on a stack, the column each one is written in
    std::vector<std::chrono::steady_clock::time_point> times; // when each is due, where they are spread; else `next` and the step
    std::vector<int> velocities;                              // each one's, with `times`
    std::chrono::steady_clock::time_point next;
  };
  struct Later {
    std::chrono::steady_clock::time_point at;
    int track_id;
    int column;
    int note;
    int velocity;
  };

  int freeColumn(int track_id, int from) const;
  // The tuning a track's notes are in; none where the track is gone.
  std::optional<Tuning> tuningOf(int track_id) const;
  void playNote(int track_id, int column, int note);
  void stopBody();
  void playTenor(Held * bass, const chords::Tenor & tenor, int track_id, int first_column);
  void playStack(Held * bass, const std::vector<chords::Column> & columns, const std::vector<chords::Spread> & spreads, int track_id, int first_column);
  void playArpeggio(std::chrono::steady_clock::time_point now);
  void endAudition();
  bool hammerOn(int key, int track_id, int first_column, int note, std::optional<std::size_t> ratio, bool root_only, int bass_track_id);
  bool startLine(Line & line, bool bass, int track_id);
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
  Controller & controller_;
  std::string preview_instrument_;
  std::optional<Said> said_;
  int width_ = 1;
  bool voice_leading_ = true;
  int next_order_ = 0;
  std::map<int, Held> held_; // by key, for those whose release is reported
  Body body_;
  Audition audition_;
  Arpeggio arpeggio_;
  std::vector<Later> later_;
  Line bass_line_, chord_line_;
};
