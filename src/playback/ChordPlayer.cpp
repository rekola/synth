#include "ChordPlayer.h"

#include "../Controller.h"
#include "../model/Chords.h"
#include "../model/Song.h"

#include <algorithm>
#include <memory>

using std::make_unique;

void ChordPlayer::setWidth(int width) {
  width_ = std::clamp(width, 1, kMaxWidth);
}

bool ChordPlayer::completes(int track_id) const {
  if (width_ <= 1) return false;
  auto & song = controller_.getSong();
  auto track = song.getMasterTrack().getChildByInternalId(track_id);
  return track && song.getTuningForTrack(*track) != Tuning::PERCUSSION;
}

void ChordPlayer::playNote(int track_id, int column, int note) {
  controller_.getPlaybackEventQueue().push(make_unique<PlaybackControlEvent>(PlaybackControlEvent::PLAY_NOTE, controller_.getCurrentSongName(), track_id, column, note, constants::DEFAULT_NOTE_ON_VELOCITY));
}

void ChordPlayer::stopNote(int track_id, int column) {
  controller_.getPlaybackEventQueue().push(make_unique<PlaybackControlEvent>(PlaybackControlEvent::STOP_NOTE, controller_.getCurrentSongName(), track_id, column));
}

bool ChordPlayer::columnInUse(int track_id, int column) const {
  for (auto & [key, held] : held_) {
    if (held.track_id == track_id && held.column == column) return true;
    if (held.track_id == track_id && std::find(held.extra.begin(), held.extra.end(), column) != held.extra.end()) return true;
  }
  if (body_.track_id == track_id && std::find(body_.columns.begin(), body_.columns.end(), column) != body_.columns.end()) return true;
  return audition_.active && audition_.track_id == track_id && std::find(audition_.columns.begin(), audition_.columns.end(), column) != audition_.columns.end();
}

int ChordPlayer::freeColumn(int track_id, int from) const {
  int column = from;
  while (columnInUse(track_id, column)) column++;
  return column;
}

// Ends the body's notes and forgets which key held it.
void ChordPlayer::stopBody() {
  for (auto column : body_.columns) stopNote(body_.track_id, column);
  if (arpeggio_.with_key) arpeggio_ = Arpeggio();
  if (auto it = held_.find(body_.key); it != held_.end()) it->second.body = false;
  body_ = Body();
}

// Sounds a bass key's Mid with it, in place of the one it had.
void ChordPlayer::playMid(Held & bass, const std::vector<chords::Column> & mid, int track_id, int first_column) {
  std::vector<int> values;
  for (auto & note : mid) {
    if (note) values.push_back(note->value);
  }
  if (values == bass.extra_values) return; // what sounds already is the Mid
  for (auto column : bass.extra) stopNote(track_id, column);
  bass.extra.clear();
  bass.extra_values = values;
  for (auto & note : mid) {
    if (!note) continue;
    int column = freeColumn(track_id, first_column);
    playNote(track_id, column, note->value);
    bass.extra.push_back(column);
  }
}

void ChordPlayer::press(int key, int track_id, int first_column, int note, std::optional<std::size_t> ratio, bool release_reported, bool root_only, int bass_track_id) {
  if (!controller_.isMonitoring(track_id)) return;
  const bool split = bass_track_id >= 0;
  auto & song = controller_.getSong();
  auto track = song.getMasterTrack().getChildByInternalId(track_id);
  if (!track) return;
  if (root_only || !completes(track_id)) {
    int column = freeColumn(track_id, first_column);
    playNote(track_id, column, note);
    Held h{track_id, column};
    h.root = root_only;
    h.note = note;
    h.ratio = ratio;
    h.order = next_order_++;
    // With the bass on this track a cursor of seven columns or more gives it a Mid, read under the body held.
    if (root_only && !split && completes(track_id) && chords::cursorColumns(width_).lower > 1) {
      chords::ScaleChords scale(song.getScale(), song.getTuningForTrack(*track), song.getKey(), song.getBorrowedChords());
      std::map<int, std::size_t> known;
      if (ratio) known[note] = *ratio;
      const bool under_body = body_.track_id == track_id && !body_.chord.notes.empty();
      auto mid = chords::midOf(scale, note, body_.key_note, under_body ? &body_.chord : nullptr, known);
      if (release_reported) {
        held_[key] = h;
        playMid(held_[key], mid, track_id, first_column);
      } else {
        for (auto & m : mid) {
          if (m) playNote(track_id, freeColumn(track_id, first_column), m->value);
        }
      }
      return;
    }
    if (release_reported) held_[key] = h;
    return;
  }
  endAudition();
  stopBody();
  chords::ScaleChords scale(song.getScale(), song.getTuningForTrack(*track), song.getKey(), song.getBorrowedChords());
  // The lowest root held is the chord's bass; it has sounded and stays as it is.
  // On two tracks the bass is on the other one: it never takes part in the chord, which keeps its own root.
  const int bass_track = split ? bass_track_id : track_id;
  Held * root = nullptr;
  for (auto & [k, h] : held_) {
    if (h.root && h.track_id == bass_track && (!root || h.note < root->note)) root = &h;
  }
  std::map<int, std::size_t> known;
  if (ratio) known[note] = *ratio;
  if (root && root->ratio) known[root->note] = *root->ratio;
  // With the bass on the same track the cursor's first columns are the bass's and the chord has the others.
  const auto columns = chords::cursorColumns(width_);
  const int upper = split ? std::min(width_, chords::kMaxUpperColumns) : columns.upper;
  const bool with_mid = !split && columns.lower > 1;
  auto levels = chords::chordLevels(scale, root ? std::optional<int>(root->note) : std::nullopt, note, upper, with_mid, known);
  std::vector<int> values;
  for (auto & column : levels.upper) {
    if (column) values.push_back(column->value);
  }
  if (levels.status == chords::Status::OK) {
    controller_.log(levels.chord.name);
  } else {
    if (levels.status == chords::Status::NO_CHORD) controller_.log("No chord of the scale contains these notes");
    if (levels.status == chords::Status::NO_CHORD_OVER_BASS) controller_.log(levels.message);
  }
  // The bass's Mid is read under this chord now.
  if (root && with_mid) playMid(*root, levels.mid, bass_track, first_column);
  std::sort(values.begin(), values.end());
  body_.track_id = track_id;
  body_.key = key;
  body_.chord = levels.status == chords::Status::OK ? levels.chord : chords::Completion();
  body_.key_note = note;
  arpeggio_ = Arpeggio();
  arpeggio_.track_id = track_id;
  arpeggio_.from_column = first_column;
  arpeggio_.values = values;
  arpeggio_.next = std::chrono::steady_clock::now();
  if (release_reported) {
    Held h{track_id, -1};
    h.body = true;
    h.note = note;
    held_[key] = h;
    arpeggio_.with_key = true;
  } else {
    audition_.active = true;
    audition_.track_id = track_id;
    audition_.until = arpeggio_.next + kArpeggioStep * static_cast<int>(values.size()) + kAuditionTime;
    body_ = Body();
  }
  playArpeggio(arpeggio_.next);
}

void ChordPlayer::release(int key) {
  auto it = held_.find(key);
  if (it == held_.end()) return;
  if (it->second.column >= 0) stopNote(it->second.track_id, it->second.column);
  for (auto column : it->second.extra) stopNote(it->second.track_id, column);
  bool body = it->second.body;
  held_.erase(it);
  // The body sounds as long as its key is down; a root's release leaves it alone.
  if (body && body_.key == key) {
    for (auto column : body_.columns) stopNote(body_.track_id, column);
    if (arpeggio_.with_key) arpeggio_ = Arpeggio();
    body_ = Body();
  }
}

void ChordPlayer::playArpeggio(std::chrono::steady_clock::time_point now) {
  while (!arpeggio_.values.empty() && now >= arpeggio_.next) {
    int column = freeColumn(arpeggio_.track_id, arpeggio_.from_column);
    playNote(arpeggio_.track_id, column, arpeggio_.values.front());
    (arpeggio_.with_key ? body_.columns : audition_.columns).push_back(column);
    arpeggio_.values.erase(arpeggio_.values.begin());
    arpeggio_.next += kArpeggioStep;
  }
}

void ChordPlayer::endAudition() {
  if (!audition_.active) return;
  for (auto column : audition_.columns) stopNote(audition_.track_id, column);
  audition_ = Audition();
  if (!arpeggio_.with_key) arpeggio_ = Arpeggio();
}

void ChordPlayer::tick() {
  auto now = std::chrono::steady_clock::now();
  playArpeggio(now);
  if (audition_.active && now >= audition_.until) endAudition();
}

void ChordPlayer::stopAll() {
  for (auto & [key, held] : held_) {
    if (held.column >= 0) stopNote(held.track_id, held.column);
    for (auto column : held.extra) stopNote(held.track_id, column);
  }
  held_.clear();
  for (auto column : body_.columns) stopNote(body_.track_id, column);
  body_ = Body();
  arpeggio_ = Arpeggio();
  endAudition();
}
