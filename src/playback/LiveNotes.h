#pragma once

#include <cstddef>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

class PlaybackControlEvent;

// The notes keys, pads and previews sound now, as told by the events sent for them (Controller::sendNoteEvent()). What the
// sequencer plays is not in it. UI thread only.
class LiveNotes {
 public:
  // The track id of a library or pool instrument's preview, which is on no track.
  static constexpr int kPreview = -2;
  struct Note {
    int track_id = 0;
    int value = 0;
    std::optional<double> correction; // cents, where the event gave one
  };

  // `degree`: that of chordDegree(), where the event is of a chord with one.
  void apply(const PlaybackControlEvent & event, std::optional<std::size_t> degree = std::nullopt);

  // What sounded when the last note began, that note included: the chord last struck, also after its release.
  const std::vector<Note> & lastStruck() const { return struck_; }
  // Counts the notes begun, so that a new one is told from the same one still sounding.
  unsigned long long strikes() const { return strikes_; }
  // Counts the chords begun: a note is a new one's first where nothing else sounded.
  unsigned long long chords() const { return chords_; }
  // The degree (gamut index) whose key played the chord last struck, where one key did with no Bass of its own under it. The notes
  // alone do not tell it: a harmonic fifth and the subharmonic one of its upper note are the same two.
  std::optional<std::size_t> chordDegree() const { return chord_degree_; }
  // The track of the last note begun.
  int lastTrack() const { return last_track_; }

 private:
  void strike(int track_id, int column, int value, std::optional<double> correction, std::optional<std::size_t> degree);

  std::string buffer_;                           // whose tracks the notes are on
  std::map<std::pair<int, int>, Note> sounding_; // by track and note column
  std::vector<Note> struck_;
  unsigned long long strikes_ = 0;
  unsigned long long chords_ = 0;
  std::optional<std::size_t> chord_degree_;
  int last_track_ = 0;
};
