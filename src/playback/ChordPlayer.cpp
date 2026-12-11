#include "ChordPlayer.h"

#include "../Controller.h"
#include "../model/Chords.h"
#include "../model/Song.h"

#include <algorithm>
#include <memory>

using std::make_unique;
static_assert(ChordPlayer::kMaxWidth == 6);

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
  if (play_.open && play_.track_id == track_id) {
    if (std::find(play_.voices.begin(), play_.voices.end(), column) != play_.voices.end()) return true;
    if (std::find(play_.added.begin(), play_.added.end(), column) != play_.added.end()) return true;
  }
  return audition_.active && audition_.track_id == track_id && std::find(audition_.columns.begin(), audition_.columns.end(), column) != audition_.columns.end();
}

int ChordPlayer::freeColumn(int track_id, int from) const {
  int column = from;
  while (columnInUse(track_id, column)) column++;
  return column;
}

void ChordPlayer::press(int key, int track_id, int first_column, int note, std::optional<std::size_t> ratio, bool release_reported, bool root_only) {
  if (!controller_.isMonitoring(track_id)) return;
  if (root_only || !completes(track_id)) {
    // A root starts the next beat: the chord before it, whose keys may still be down, ends as a chord.
    if (root_only && play_.open) {
      if (play_.pending) apply();
      for (auto column : play_.added) stopNote(play_.track_id, column);
      for (auto & [k, h] : held_) h.in_chord = false;
      play_ = Play();
    }
    int column = freeColumn(track_id, first_column);
    playNote(track_id, column, note);
    if (release_reported) {
      Held h{track_id, column};
      h.root = root_only;
      h.note = note;
      h.ratio = ratio;
      held_[key] = h;
    }
    return;
  }
  endAudition();
  auto & s = play_;
  if (s.open && (s.track_id != track_id || s.hold != release_reported)) s = Play();
  if (!s.open) {
    s = Play();
    s.open = true;
    s.hold = release_reported;
    s.track_id = track_id;
    s.column = first_column;
    s.width = width_;
    // A root key still down is the chord's lowest note: it has sounded already and is not played again.
    if (release_reported) {
      for (auto & [k, h] : held_) {
        if (!h.root || h.in_chord || h.track_id != track_id) continue;
        h.in_chord = true;
        s.held++;
        s.given.push_back(h.note);
        s.bass = h.note;
        s.voice_of[h.note] = h.column;
        if (h.ratio) s.ratios[h.note] = *h.ratio;
      }
    }
  }
  // A root held under the chord key: the chord is decided at once, over the root, and the key's own
  // note is never sounded by itself.
  if (s.bass >= 0 && s.hold && s.given.size() == 1 && s.given[0] == s.bass) {
    if (note != s.bass) {
      s.given.push_back(note);
      s.silent.push_back(note);
      if (ratio) s.ratios[note] = *ratio;
      Held h{track_id, -1};
      h.in_chord = true;
      held_[key] = h;
      s.held++;
    }
    apply();
    return;
  }
  if (std::find(s.given.begin(), s.given.end(), note) != s.given.end()) return;
  s.given.push_back(note);
  if (ratio) s.ratios[note] = *ratio;
  int voice = freeColumn(track_id, s.column);
  s.voice_of[note] = voice;
  playNote(track_id, voice, note);
  if (s.hold) {
    Held h{track_id, voice};
    h.in_chord = true;
    held_[key] = h;
    s.held++;
  } else {
    s.voices.push_back(voice);
  }
  s.pending = true;
  s.deadline = std::chrono::steady_clock::now() + kCompletionInterval;
}

void ChordPlayer::release(int key) {
  auto it = held_.find(key);
  if (it == held_.end()) return;
  if (it->second.column >= 0) stopNote(it->second.track_id, it->second.column);
  bool in_chord = it->second.in_chord;
  held_.erase(it);
  // The last key of a chord lets go: a completion still to come is made now.
  if (in_chord && play_.open && play_.hold && --play_.held <= 0) {
    if (play_.pending) apply();
    for (auto column : play_.added) stopNote(play_.track_id, column);
    play_ = Play();
  }
}

void ChordPlayer::apply() {
  auto & song = controller_.getSong();
  auto & s = play_;
  s.pending = false;
  auto now = std::chrono::steady_clock::now();
  auto leave_to_audition = [&] {
    if (s.voices.empty()) return;
    audition_.active = true;
    audition_.track_id = s.track_id;
    audition_.columns.insert(audition_.columns.end(), s.voices.begin(), s.voices.end());
    audition_.until = std::max(audition_.until, now + kAuditionTime);
    s.voices.clear();
  };
  // A completion made again (another key came) replaces the one before.
  for (auto column : s.added) stopNote(s.track_id, column);
  s.added.clear();
  auto track = song.getMasterTrack().getChildByInternalId(s.track_id);
  if (!track) return;
  chords::ScaleChords scale(song.getScale(), song.getTuningForTrack(*track), song.getKey(), song.getBorrowedChords());
  auto result = chords::complete(scale, s.given, s.width, s.ratios);
  if (s.bass >= 0 && s.given.size() <= 2) {
    int other = s.given.size() == 1 ? s.bass : (s.given[0] == s.bass ? s.given[1] : s.given[0]);
    result = chords::completeOver(scale, s.bass, other, s.width, s.ratios);
  }
  if (result.status == chords::Status::NO_CHORD) controller_.log("No chord of the scale contains these notes");
  if (result.status != chords::Status::OK) {
    leave_to_audition();
    return;
  }
  auto & chord = result.chords[0];
  controller_.log(chord.name);

  // The played notes have sounded; the others of the chord follow as a quick arpeggio, lowest first.
  arpeggio_ = Arpeggio();
  arpeggio_.track_id = s.track_id;
  arpeggio_.from_column = s.column;
  for (auto value : chord.notes) {
    if (std::find(s.given.begin(), s.given.end(), value) == s.given.end() || std::find(s.silent.begin(), s.silent.end(), value) != s.silent.end()) arpeggio_.values.push_back(value);
  }
  std::sort(arpeggio_.values.begin(), arpeggio_.values.end());
  // A sounding pitch the chord does not use stops now.
  for (auto value : s.given) {
    auto voice = s.voice_of.find(value);
    if (std::find(s.silent.begin(), s.silent.end(), value) != s.silent.end()) continue;
    if (std::find(chord.notes.begin(), chord.notes.end(), value) == chord.notes.end() && voice != s.voice_of.end()) stopNote(s.track_id, voice->second);
  }
  arpeggio_.interval = kArpeggioStep;
  arpeggio_.next = now;
  audition_.active = true;
  audition_.track_id = s.track_id;
  audition_.until = now + arpeggio_.interval * static_cast<int>(arpeggio_.values.size()) + kAuditionTime;
  leave_to_audition();
  audition_.until = std::max(audition_.until, now + arpeggio_.interval * static_cast<int>(arpeggio_.values.size()) + kAuditionTime);
  playArpeggio(now);
}

void ChordPlayer::playArpeggio(std::chrono::steady_clock::time_point now) {
  while (!arpeggio_.values.empty() && now >= arpeggio_.next) {
    int column = freeColumn(arpeggio_.track_id, arpeggio_.from_column);
    playNote(arpeggio_.track_id, column, arpeggio_.values.front());
    // While a key is held the chord sounds as long as it does, not for the audition time.
    if (play_.open && play_.hold && play_.held > 0 && play_.track_id == arpeggio_.track_id)
      play_.added.push_back(column);
    else
      audition_.columns.push_back(column);
    arpeggio_.values.erase(arpeggio_.values.begin());
    arpeggio_.next += arpeggio_.interval;
  }
}

void ChordPlayer::endAudition() {
  if (!audition_.active) return;
  for (auto column : audition_.columns) stopNote(audition_.track_id, column);
  audition_ = Audition();
  arpeggio_ = Arpeggio();
}

void ChordPlayer::tick() {
  auto now = std::chrono::steady_clock::now();
  if (play_.open && play_.pending && now >= play_.deadline) {
    apply();
    if (!play_.hold) play_ = Play();
  }
  playArpeggio(now);
  if (audition_.active && now >= audition_.until) endAudition();
}

void ChordPlayer::stopAll() {
  for (auto & [key, held] : held_) stopNote(held.track_id, held.column);
  held_.clear();
  for (auto column : play_.voices) stopNote(play_.track_id, column);
  for (auto column : play_.added) stopNote(play_.track_id, column);
  play_ = Play();
  endAudition();
}
