#pragma once

#include <chrono>
#include <cstddef>
#include <map>
#include <optional>
#include <vector>

class Controller;

// Sounds notes played from any source (a computer key, a pad, MIDI) without
// writing them. With a chord width above one the keys played together are
// completed to a chord of the scale, which is named and sounds as a quick
// arpeggio. Owned by the Controller and ticked once per UI frame, so it works
// whatever widget or UI has the input.
class ChordPlayer {
 public:
  static constexpr int kMaxWidth = 6;
  static constexpr std::chrono::milliseconds kCompletionInterval{40};
  static constexpr std::chrono::milliseconds kAuditionTime{600};
  // The gap between the notes of a completion: just enough to break their phases.
  static constexpr std::chrono::milliseconds kArpeggioStep{6};

  explicit ChordPlayer(Controller & controller) : controller_(controller) {}

  // The number of note columns a chord is completed to; one plays notes as played.
  int width() const { return width_; }
  void setWidth(int width);
  // Whether a note on the track is completed to a chord (the width is above one and the track is pitched).
  bool completes(int track_id) const;

  // A key goes down: the note sounds, and with a wide width the keys played together are completed.
  // `key` names it for release(); `release_reported`: a release will follow, else the note stops by itself.
  // `root_only` sounds the note alone whatever the width.
  void press(int key, int track_id, int first_column, int note, std::optional<std::size_t> ratio, bool release_reported, bool root_only = false);
  bool holds(int key) const { return held_.count(key) != 0; }
  void release(int key);
  // Applies a completion that is due and ends what has sounded long enough.
  void tick();
  bool active() const { return play_.pending || audition_.active || !arpeggio_.values.empty() || !held_.empty(); }
  // A note column of the track sounding for this player.
  bool columnInUse(int track_id, int column) const;
  // Ends everything it sounds.
  void stopAll();

 private:
  struct Held {
    int track_id;
    int column;
    bool root = false;     // a root key's note (`root_only`): a chord key played with it joins it
    bool in_chord = false; // counted among the keys of the open chord
    int note = 0;
    std::optional<std::size_t> ratio;
  };
  struct Play {
    bool open = false;
    bool hold = false;    // releases are reported
    bool pending = false; // the completion is still to come
    int track_id = -1;
    int column = 0;
    int width = 1;
    int held = 0;
    int bass = -1; // a root key held under the chord: the chord is voiced over it
    std::vector<int> silent; // given notes never sounded by themselves: the chord was decided at once
    std::vector<int> given;
    std::map<int, std::size_t> ratios;
    std::map<int, int> voice_of;
    std::vector<int> voices; // sounding with no release to end them
    std::vector<int> added;  // the completion's own notes, held while a key is, ended with the last
    std::chrono::steady_clock::time_point deadline;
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
    std::vector<int> values; // still to sound, rising
    std::chrono::steady_clock::time_point next;
    std::chrono::steady_clock::duration interval{};
  };

  int freeColumn(int track_id, int from) const;
  void playNote(int track_id, int column, int note);
  void stopNote(int track_id, int column);
  void apply();
  void playArpeggio(std::chrono::steady_clock::time_point now);
  void endAudition();

  Controller & controller_;
  int width_ = 1;
  std::map<int, Held> held_; // by key, for those whose release is reported
  Play play_;
  Audition audition_;
  Arpeggio arpeggio_;
};
