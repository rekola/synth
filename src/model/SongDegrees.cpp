#include "SongDegrees.h"

#include "Song.h"

#include <algorithm>
#include <map>
#include <tuple>

namespace chords {

namespace {

constexpr int kMiddleOctave = 5; // of note values: C4 is five octaves up

// What sounds in each note column of a track.
class NoteColumns {
 public:
  void play(const ScaleChords & scale, const std::vector<Note> & notes) {
    if (columns_.size() < notes.size()) columns_.resize(notes.size());
    for (std::size_t i = 0; i < notes.size(); i++) {
      const Note & note = notes[i];
      if (!note.isDefined() || note.isAftertouch()) continue;
      columns_[i].reset();
      if (!note.isNoteOn()) continue;
      const auto correction = note.hasTuningCorrection() ? std::optional(note.getTuningCorrectionCents()) : std::nullopt;
      if (auto ratio = scale.noteAt(note.getValue(), correction)) columns_[i] = SoundingNote{note.getValue(), *ratio};
    }
  }
  void appendTo(std::vector<SoundingNote> & out) const {
    for (auto & note : columns_) {
      if (note) out.push_back(*note);
    }
  }

 private:
  std::vector<std::optional<SoundingNote>> columns_;
};

// Patterns that play together from row 0, one to a track.
class PatternStack {
 public:
  // `length` rows, over again where it loops; 0 is as long as its notes.
  void add(const PatternView & pattern, int length, bool looping) {
    auto notes = pattern.getNotesByRow();
    if (notes.empty()) return;
    if (length <= 0) length = notes.rbegin()->first + 1;
    rows_ = std::max(rows_, length);
    parts_.push_back({std::move(notes), length, looping});
  }
  void collectDegrees(const ScaleChords & scale, std::set<std::size_t> & out) const {
    std::map<int, std::vector<std::pair<std::size_t, const std::vector<Note> *>>> events;
    for (std::size_t i = 0; i < parts_.size(); i++) {
      const auto & part = parts_[i];
      for (int start = 0; start < rows_; start += part.length) {
        for (auto & [row, notes] : part.notes) {
          if (row < part.length && start + row < rows_) events[start + row].push_back({i, &notes});
        }
        if (!part.looping) break;
      }
    }
    std::vector<NoteColumns> columns(parts_.size());
    std::optional<std::size_t> current;
    std::vector<SoundingNote> sounding;
    for (auto & [row, struck] : events) {
      for (auto & [part, notes] : struck) columns[part].play(scale, *notes);
      sounding.clear();
      for (auto & track : columns) track.appendTo(sounding);
      if (auto degree = degreeOf(scale, sounding, current)) {
        current = degree;
        out.insert(*degree);
      }
    }
  }

 private:
  struct Part {
    std::map<int, std::vector<Note>> notes;
    int length;
    bool looping;
  };
  std::vector<Part> parts_;
  int rows_ = 0;
};

} // namespace

std::optional<std::size_t> degreeOf(const ScaleChords & scale, const std::vector<SoundingNote> & notes, std::optional<std::size_t> current) {
  if (!scale.hasChords() || notes.empty()) return std::nullopt;
  std::set<std::size_t> ratios;
  for (auto & note : notes) ratios.insert(note.ratio);
  const auto lowest = *std::min_element(notes.begin(), notes.end(), [](const auto & a, const auto & b) { return a.value < b.value; });
  const bool bass = lowest.value < kMiddleOctave * scale.edo();

  // Smaller is better, member by member.
  using Rank = std::tuple<std::size_t, bool, bool, bool, std::size_t, std::size_t>;
  std::optional<std::pair<Rank, std::size_t>> best;
  for (auto degree : scaleGamutIndices(scale.lists())) {
    auto readings = anchoredChords(scale.lists(), degree);
    if (readings.empty()) readings.push_back({Direction::UPWARD, {degree}}); // it anchors nothing: the note alone
    for (std::size_t i = 0; i < readings.size(); i++) {
      const auto & chord = readings[i].notes;
      const auto present = static_cast<std::size_t>(std::count_if(chord.begin(), chord.end(), [&](std::size_t note) { return ratios.contains(note); }));
      if (present == 0) continue;
      const bool on_lowest = lowest.ratio == degree;
      const Rank rank{ratios.size() - present, !(bass && on_lowest), degree != current, !on_lowest, chord.size() - present, i};
      if (!best || rank < best->first) best = {rank, degree};
    }
  }
  return best ? std::optional(best->second) : std::nullopt;
}

std::vector<SoundingNote> soundingNotes(const ScaleChords & scale, const PatternView & pattern, int row) {
  NoteColumns columns;
  for (auto & [at, notes] : pattern.getNotesByRow()) {
    if (at > row) break;
    columns.play(scale, notes);
  }
  std::vector<SoundingNote> out;
  columns.appendTo(out);
  return out;
}

bool playsDegrees(const Song & song, int track_id) {
  const auto * track = song.getMasterTrack().getChildByInternalId(track_id);
  return track && song.getTuningForTrack(*track) == song.getTuning();
}

std::set<std::size_t> degreesUsed(const Song & song, const ScaleChords & scale) {
  std::set<std::size_t> out;
  if (!scale.hasChords()) return out;
  std::vector<int> tracks;
  for (int track_id : song.getPlayableTrackIds()) {
    if (playsDegrees(song, track_id)) tracks.push_back(track_id);
  }
  for (std::size_t scene = 0; scene < static_cast<std::size_t>(song.getUsedSceneCount()); scene++) {
    PatternStack stack;
    for (int track_id : tracks) {
      const auto clips = song.getClips(track_id);
      if (scene < clips.size() && !clips[scene].hasSample()) stack.add(clips[scene].getLeafPattern(), clips[scene].getLength(), clips[scene].isLooping());
    }
    stack.collectDegrees(scale, out);
  }
  PatternStack arrangement;
  for (int track_id : tracks) {
    if (auto pattern = song.getArrangement().findPattern(track_id)) arrangement.add(pattern, 0, false);
  }
  arrangement.collectDegrees(scale, out);
  return out;
}

} // namespace chords
