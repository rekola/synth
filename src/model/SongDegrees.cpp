#include "SongDegrees.h"

#include "Song.h"

#include <algorithm>
#include <array>
#include <map>
#include <tuple>

namespace chords {

namespace {

constexpr int kMiddleOctave = 5; // of note values: C4 is five octaves up

// The rows before and after a position that are looked at for its degree.
constexpr int kRowsBefore = 64, kRowsAfter = 32;
// A low note this long is a bass; a shorter one may be a broken chord's.
constexpr int kBassRows = 4;

// What a way through the chords costs. A note by itself that a chord lacks costs less than going to another and back, so a
// passing note moves nothing, while two notes or a chord struck together do. One that rings on from before costs least: it may be the last chord's.
constexpr int kMove = 2, kLacksAlone = 2, kLacksStruck = 5, kLacksHeld = 1, kLacksBass = 5;

// A chord anchored on a degree.
struct Reading {
  std::vector<std::size_t> notes;
  bool other = false; // one of the other scale's
};
struct Candidate {
  std::size_t degree;
  std::vector<Reading> readings;
};

// The degrees of the scale and then those only the other one has, with the chords of both on each.
std::vector<Candidate> candidatesOf(Scale scale) {
  std::vector<Candidate> out;
  auto add = [&](Scale from) {
    for (auto degree : scaleGamutIndices(from)) {
      auto at = std::find_if(out.begin(), out.end(), [&](const Candidate & c) { return c.degree == degree; });
      if (at == out.end()) at = out.insert(out.end(), {degree, {}});
      for (auto & chord : anchoredChords(from, degree)) {
        const bool known = std::any_of(at->readings.begin(), at->readings.end(), [&](const Reading & r) { return r.notes == chord.notes; });
        if (!known) at->readings.push_back({std::move(chord.notes), from != scale});
      }
      if (at->readings.empty()) at->readings.push_back({{degree}, from != scale}); // it anchors nothing: the note alone
    }
  };
  add(scale);
  if (scale == Scale::OTONAL) add(Scale::UTONAL);
  if (scale == Scale::UTONAL) add(Scale::OTONAL);
  return out;
}

struct PlayedNote {
  SoundingNote note;
  int from = 0; // rows
  std::optional<int> until;
};

// What sounds from a row until the next.
struct Moment {
  int at = 0;
  std::vector<std::size_t> notes; // indices of the notes
};

// The notes of patterns played together, in rows from their positions.
class Timeline {
 public:
  Timeline(const ScaleChords & scale, const std::vector<PlayedPattern> & patterns, int first, int last) {
    struct Part {
      std::map<int, std::vector<Note>> notes;
      std::vector<std::optional<std::size_t>> columns;
    };
    std::vector<Part> parts;
    std::map<int, std::vector<std::pair<std::size_t, const std::vector<Note> *>>> events; // no notes: the part ends
    parts.reserve(patterns.size());                                                       // `events` points into it
    for (auto & played : patterns) {
      const auto index = parts.size();
      const auto & notes = parts.emplace_back(Part{played.pattern.getNotesByRow(), {}}).notes;
      if (notes.empty()) continue;
      const int length = played.length > 0 ? played.length : notes.rbegin()->first + 1;
      // On past the last row, to know how long its notes are.
      for (int start = -played.row; start < last + kBassRows; start += length) {
        for (auto & [row, struck] : notes) {
          if (row < length) events[start + row].push_back({index, &struck});
        }
        if (played.looping) continue;
        events[start + length].push_back({index, nullptr});
        break;
      }
    }
    auto sound = [&](int at) {
      Moment moment{at, {}};
      for (auto & part : parts) {
        for (auto & note : part.columns) {
          if (note) moment.notes.push_back(*note);
        }
      }
      if (!moment.notes.empty()) moments_.push_back(std::move(moment));
    };
    bool begun = false;
    for (auto & [row, struck] : events) {
      if (!begun && row > first) sound(first); // what was struck before it
      begun = begun || row >= first;
      for (auto & [index, notes] : struck) play(scale, parts[index].columns, notes, row);
      if (row >= first && row < last) sound(row);
    }
  }

  const std::vector<Moment> & moments() const { return moments_; }
  const PlayedNote & note(std::size_t index) const { return notes_[index]; }

 private:
  void play(const ScaleChords & scale, std::vector<std::optional<std::size_t>> & columns, const std::vector<Note> * struck, int row) {
    if (struck && columns.size() < struck->size()) columns.resize(struck->size());
    for (std::size_t i = 0; i < (struck ? struck->size() : columns.size()); i++) {
      if (struck && (!(*struck)[i].isDefined() || (*struck)[i].isAftertouch())) continue;
      auto & column = columns[i];
      if (column) notes_[*column].until = row;
      column.reset();
      if (!struck || !(*struck)[i].isNoteOn()) continue;
      const Note & note = (*struck)[i];
      const auto correction = note.hasTuningCorrection() ? std::optional(note.getTuningCorrectionCents()) : std::nullopt;
      if (auto ratio = scale.noteAt(note.getValue(), correction)) {
        column = notes_.size();
        notes_.push_back({{note.getValue(), *ratio}, row, std::nullopt});
      }
    }
  }

  std::vector<PlayedNote> notes_;
  std::vector<Moment> moments_;
};

// Smaller is better, member by member: the notes left out and the moves, the moves alone, the chords of the other scale, the lowest notes that
// are not the degree, the moves made before a note asks for one, the notes of the chords missing, and the directions the
// degrees' keys do not play.
using Cost = std::array<int, 7>;

Cost operator+(const Cost & a, const Cost & b) {
  Cost out;
  for (std::size_t i = 0; i < out.size(); i++) out[i] = a[i] + b[i];
  return out;
}

// A degree's chord, which the song may be on.
struct State {
  std::size_t degree;
  std::vector<std::size_t> notes;
  bool other;
  int direction; // its place among the degree's chords
};

std::vector<State> statesOf(Scale scale) {
  std::vector<State> out;
  for (auto & [degree, readings] : candidatesOf(scale)) {
    for (int i = 0; auto & reading : readings) out.push_back({degree, reading.notes, reading.other, i++});
  }
  return out;
}

std::size_t cheapest(const std::vector<Cost> & costs) { return static_cast<std::size_t>(std::min_element(costs.begin(), costs.end()) - costs.begin()); }

// The degree of each moment of the best way through them, with the row it begins; the moments no degree has a note of are left out.
std::vector<std::pair<int, std::size_t>> degreesOver(const ScaleChords & scale, const Timeline & timeline, std::optional<std::size_t> current) {
  const auto states = statesOf(scale.lists());
  const std::size_t count = states.size();
  std::vector<Cost> costs(count, Cost{});
  if (current) {
    for (std::size_t c = 0; c < count; c++) costs[c][0] = states[c].degree == *current ? 0 : kMove;
  }
  std::vector<int> rows;
  std::vector<std::vector<std::size_t>> before; // for each moment and state, the state it came from
  for (auto & moment : timeline.moments()) {
    std::map<std::size_t, bool> ratios; // whether each is struck now
    const PlayedNote * lowest = nullptr;
    for (auto index : moment.notes) {
      const auto & played = timeline.note(index);
      auto & struck = ratios[played.note.ratio];
      struck = struck || played.from == moment.at;
      if (!lowest || played.note.value < lowest->note.value) lowest = &played;
    }
    const bool bass = lowest->note.value < kMiddleOctave * scale.edo() && (!lowest->until || *lowest->until - lowest->from >= kBassRows);
    bool known = false;
    std::vector<Cost> own(count);
    std::vector<bool> lacks_struck(count); // a note that begins now
    for (std::size_t c = 0; c < count; c++) {
      const auto & state = states[c];
      int lacks = 0, present = 0;
      for (auto & [ratio, struck] : ratios) {
        if (std::find(state.notes.begin(), state.notes.end(), ratio) != state.notes.end()) {
          present++;
          continue;
        }
        if (struck) lacks_struck[c] = true;
        lacks += ratios.size() == 1 ? kLacksAlone : (struck ? kLacksStruck : kLacksHeld);
      }
      known = known || present > 0;
      const bool on_lowest = lowest->note.ratio == state.degree;
      own[c] = {lacks + (bass && !on_lowest ? kLacksBass : 0), 0, state.other, !on_lowest, 0, static_cast<int>(state.notes.size()) - present, state.direction};
    }
    if (!known) continue;
    // The best state to come from, for a move: one without a reason is the worse.
    std::vector<Cost> leaving(count);
    for (std::size_t c = 0; c < count; c++) leaving[c] = costs[c] + Cost{rows.empty() ? 0 : kMove, 1, 0, 0, !lacks_struck[c], 0, 0};
    const auto nearest = cheapest(leaving);
    auto & from = before.emplace_back(count);
    for (std::size_t c = 0; c < count; c++) {
      from[c] = leaving[nearest] < costs[c] ? nearest : c;
      costs[c] = std::min(costs[c], leaving[nearest]) + own[c];
    }
    rows.push_back(moment.at);
  }
  std::vector<std::pair<int, std::size_t>> out(rows.size());
  auto c = cheapest(costs);
  for (std::size_t i = rows.size(); i-- > 0; c = before[i][c]) out[i] = {rows[i], states[c].degree};
  return out;
}

} // namespace

std::optional<std::size_t> degreeOf(const ScaleChords & scale, const std::vector<SoundingNote> & notes, std::optional<std::size_t> current) {
  if (!scale.hasChords() || notes.empty()) return std::nullopt;
  std::set<std::size_t> ratios;
  for (auto & note : notes) ratios.insert(note.ratio);
  const auto lowest = *std::min_element(notes.begin(), notes.end(), [](const auto & a, const auto & b) { return a.value < b.value; });
  const bool bass = lowest.value < kMiddleOctave * scale.edo();

  // Smaller is better, member by member.
  using Rank = std::tuple<std::size_t, bool, bool, bool, bool, std::size_t, std::size_t>;
  std::optional<std::pair<Rank, std::size_t>> best;
  for (auto & [degree, readings] : candidatesOf(scale.lists())) {
    const bool on_lowest = lowest.ratio == degree;
    for (std::size_t i = 0; i < readings.size(); i++) {
      const auto & chord = readings[i].notes;
      const auto present = static_cast<std::size_t>(std::count_if(chord.begin(), chord.end(), [&](std::size_t note) { return ratios.contains(note); }));
      if (present == 0) continue;
      const Rank rank{ratios.size() - present, !(bass && on_lowest), degree != current, readings[i].other, !on_lowest, chord.size() - present, i};
      if (!best || rank < best->first) best = {rank, degree};
    }
  }
  return best ? std::optional(best->second) : std::nullopt;
}

std::optional<std::size_t> degreeAt(const ScaleChords & scale, const std::vector<PlayedPattern> & patterns, std::optional<std::size_t> current) {
  if (!scale.hasChords()) return std::nullopt;
  std::optional<std::size_t> out;
  for (auto & [row, degree] : degreesOver(scale, Timeline(scale, patterns, -kRowsBefore, kRowsAfter), current)) {
    if (row <= 0) out = degree;
  }
  return out;
}

bool playsDegrees(const Song & song, int track_id) {
  const auto * track = song.getMasterTrack().getChildByInternalId(track_id);
  return track && song.getTuningForTrack(*track) == song.getTuning();
}

std::set<std::size_t> degreesUsed(const Song & song, const ScaleChords & scale) {
  std::set<std::size_t> out;
  if (!scale.hasChords()) return out;
  auto collect = [&](const std::vector<PlayedPattern> & patterns) {
    int rows = 0;
    for (auto & played : patterns) {
      const auto notes = played.pattern.getNotesByRow();
      if (!notes.empty()) rows = std::max(rows, played.length > 0 ? played.length : notes.rbegin()->first + 1);
    }
    for (auto & [row, degree] : degreesOver(scale, Timeline(scale, patterns, 0, rows), std::nullopt)) out.insert(degree);
  };
  std::vector<int> tracks;
  for (int track_id : song.getPlayableTrackIds()) {
    if (playsDegrees(song, track_id)) tracks.push_back(track_id);
  }
  for (std::size_t scene = 0; scene < static_cast<std::size_t>(song.getUsedSceneCount()); scene++) {
    std::vector<PlayedPattern> clips_played;
    for (int track_id : tracks) {
      const auto clips = song.getClips(track_id);
      if (scene < clips.size() && !clips[scene].hasSample()) clips_played.push_back({clips[scene].getLeafPattern(), 0, clips[scene].getLength(), clips[scene].isLooping()});
    }
    collect(clips_played);
  }
  std::vector<PlayedPattern> arrangement;
  for (int track_id : tracks) {
    if (auto pattern = song.getArrangement().findPattern(track_id)) arrangement.push_back({pattern});
  }
  collect(arrangement);
  return out;
}

} // namespace chords
