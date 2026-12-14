#include "ChordPlayer.h"

#include "../Controller.h"
#include "../model/Chords.h"
#include "../model/Song.h"

#include <algorithm>
#include <memory>

using std::make_unique;
static_assert(ChordPlayer::kMaxWidth == chords::kMaxSize + 1);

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
  controller_.getPlaybackEventQueue().push(make_unique<PlaybackControlEvent>(PlaybackControlEvent::PLAY_NOTE, controller_.getActiveBufferName(), track_id, column, note, constants::DEFAULT_NOTE_ON_VELOCITY));
}

void ChordPlayer::stopNote(int track_id, int column) {
  controller_.getPlaybackEventQueue().push(make_unique<PlaybackControlEvent>(PlaybackControlEvent::STOP_NOTE, controller_.getActiveBufferName(), track_id, column));
}

bool ChordPlayer::columnInUse(int track_id, int column) const {
  for (auto & [key, held] : held_) {
    if (held.track_id == track_id && held.column == column) return true;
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

void ChordPlayer::press(int key, int track_id, int first_column, int note, std::optional<std::size_t> ratio, bool release_reported, bool root_only, int bass_track_id) {
  if (!controller_.isMonitoring(track_id)) return;
  if (root_only || !completes(track_id)) {
    int column = freeColumn(track_id, first_column);
    playNote(track_id, column, note);
    if (release_reported) {
      Held h{track_id, column};
      h.root = root_only;
      h.note = note;
      h.ratio = ratio;
      h.order = next_order_++;
      held_[key] = h;
    }
    return;
  }
  endAudition();
  stopBody();
  auto & song = controller_.getSong();
  auto track = song.getMasterTrack().getChildByInternalId(track_id);
  if (!track) return;
  chords::ScaleChords scale(song.getScale(), song.getTuningForTrack(*track), song.getKey(), song.getBorrowedChords());
  // The lowest root held is the chord's bass; it has sounded and stays as it is.
  // On two tracks the bass is on the other one: it never takes part in the chord, which keeps its own root.
  const int bass_track = bass_track_id >= 0 ? bass_track_id : track_id;
  const Held * root = nullptr;
  for (auto & [k, h] : held_) {
    if (h.root && h.track_id == bass_track && (!root || h.note < root->note)) root = &h;
  }
  std::map<int, std::size_t> known;
  if (ratio) known[note] = *ratio;
  // With the bass on the same track the cursor's first column is the bass column and the chord has the others.
  const int size = bass_track == track_id ? width_ - 1 : width_;
  chords::Result result;
  if (size <= 1) {
    result.status = chords::Status::NO_SCALE; // one column: the note as played
  } else if (root) {
    if (root->ratio) known[root->note] = *root->ratio;
    result = chords::completeOver(scale, root->note, note, size, known);
  } else {
    result = chords::complete(scale, {note}, size, known);
  }
  std::vector<int> values;
  if (result.status == chords::Status::OK) {
    auto & chord = result.chords[0];
    controller_.log(chord.name);
    for (auto value : chord.notes) {
      // A chord note is the bass only at exactly its pitch, and only on the bass's own track.
      if (!root || bass_track != track_id || value != root->note) values.push_back(value);
    }
  } else {
    if (result.status == chords::Status::NO_CHORD) controller_.log("No chord of the scale contains these notes");
    if (result.status == chords::Status::NO_CHORD_OVER_BASS) controller_.log(result.message);
    values.push_back(note); // no chord to make: the note as played
  }
  std::sort(values.begin(), values.end());
  body_.track_id = track_id;
  body_.key = key;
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
  }
  held_.clear();
  for (auto column : body_.columns) stopNote(body_.track_id, column);
  body_ = Body();
  arpeggio_ = Arpeggio();
  endAudition();
}
