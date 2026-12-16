#include "ChordPlayer.h"

#include "../Controller.h"
#include "../model/Chords.h"
#include "../model/Song.h"

#include <algorithm>
#include <memory>

using std::make_unique;

void ChordPlayer::setWidth(int width) {
  width_ = chords::cursorWidthOrBelow(std::clamp(width, 1, kMaxWidth));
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

int ChordPlayer::velocityOf(int percent) {
  return std::max(1, constants::DEFAULT_NOTE_ON_VELOCITY * percent / 100);
}

void ChordPlayer::playLater(int track_id, int column, int note, int velocity, double seconds) {
  const auto at = std::chrono::steady_clock::now() + std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(seconds));
  later_.push_back({at, track_id, column, note, velocity});
}

void ChordPlayer::cancelLater(int track_id, int column) {
  later_.erase(std::remove_if(later_.begin(), later_.end(), [&](const Later & l) { return l.track_id == track_id && l.column == column; }), later_.end());
}

// Sounds a bass key's Tenor with it, in place of the one it had: each note a little after the one before it.
void ChordPlayer::playTenor(Held * bass, const chords::Tenor & tenor, int track_id, int first_column) {
  playStack(bass, tenor.columns, std::vector<chords::Spread>(tenor.spread.begin(), tenor.spread.end()), track_id, first_column);
}

// The same for any notes: a column the spreads do not reach follows the last by a step.
void ChordPlayer::playStack(Held * bass, const std::vector<chords::Column> & columns, const std::vector<chords::Spread> & spreads, int track_id, int first_column) {
  std::vector<int> values;
  for (auto & note : columns) {
    if (note) values.push_back(note->value);
  }
  if (bass && values == bass->extra_values) return; // what sounds already is the Tenor
  if (bass) {
    for (auto column : bass->extra) {
      cancelLater(track_id, column);
      stopNote(track_id, column);
    }
    bass->extra.clear();
    bass->extra_values = values;
  }
  std::vector<int> taken;
  for (size_t i = 0; i < columns.size(); i++) {
    if (!columns[i]) continue;
    int column = freeColumn(track_id, first_column);
    while (std::find(taken.begin(), taken.end(), column) != taken.end()) column = freeColumn(track_id, column + 1);
    taken.push_back(column);
    chords::Spread spread{0.0, 100};
    if (i < spreads.size()) {
      spread = spreads[i];
    } else if (!spreads.empty()) {
      spread.seconds = spreads.back().seconds + 0.006 * static_cast<double>(i + 1 - spreads.size());
    }
    playLater(track_id, column, columns[i]->value, velocityOf(spread.percent), spread.seconds);
    if (bass) bass->extra.push_back(column);
  }
}

void ChordPlayer::sayBass(std::string text) {
  if (!said_) said_ = Said();
  said_->bass = std::move(text);
  said_->due = std::chrono::steady_clock::now() + kSettleTime;
}

void ChordPlayer::sayChord(std::string text, std::function<std::string()> refine) {
  if (!said_) said_ = Said();
  said_->chord = std::move(text);
  said_->has_chord = true;
  said_->refine = std::move(refine);
  said_->due = std::chrono::steady_clock::now() + kSettleTime;
}

// The name of the chord a key made, over the lowest root held now.
std::string ChordPlayer::chordStatus(int track_id, int note, std::optional<std::size_t> ratio, bool shifted) const {
  auto & song = controller_.getSong();
  auto track = song.getMasterTrack().getChildByInternalId(track_id);
  if (!track) return "";
  chords::ScaleChords scale(song.getScale(), song.getTuningForTrack(*track), song.getKey(), song.getBorrowedChords());
  const Held * root = nullptr;
  for (auto & [k, h] : held_) {
    if (h.root && h.track_id == track_id && (!root || h.note < root->note)) root = &h;
  }
  if (!root) return "";
  std::map<int, std::size_t> known;
  if (ratio) known[note] = *ratio;
  if (root->ratio) known[root->note] = *root->ratio;
  auto levels = chords::chordLevels(scale, root->note, note, width_, known, shifted);
  if (levels.status != chords::Status::OK) return "";
  return levels.message.empty() ? levels.chord.name : levels.chord.name + " (" + levels.message + ")";
}

void ChordPlayer::press(int key, int track_id, int first_column, int note, std::optional<std::size_t> ratio, bool release_reported, bool root_only, int bass_track_id, bool shifted) {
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
    // Shift adds the Tenor and its closing note to the Bass, read under the body held.
    if (root_only && shifted && !split && completes(track_id) && width_ >= chords::kTenorWidth) {
      chords::ScaleChords scale(song.getScale(), song.getTuningForTrack(*track), song.getKey(), song.getBorrowedChords());
      std::map<int, std::size_t> known;
      if (ratio) known[note] = *ratio;
      const bool under_body = body_.track_id == track_id && !body_.chord.notes.empty();
      auto levels = chords::shiftedBassLevels(scale, note, under_body ? &body_.chord : nullptr, width_, known);
      if (levels.status == chords::Status::OK) {
        sayBass(levels.chord.name);
        std::vector<chords::Column> columns(levels.upper.begin() + 1, levels.upper.end());
        std::vector<chords::Spread> spreads(levels.spread.size() > 1 ? levels.spread.begin() + 1 : levels.spread.end(), levels.spread.end());
        Held * target = nullptr;
        if (release_reported) {
          held_[key] = h;
          target = &held_[key];
        }
        playStack(target, columns, spreads, track_id, first_column + chords::kBassColumns);
        return;
      }
    }
    if (root_only && completes(track_id)) {
      chords::ScaleChords scale(song.getScale(), song.getTuningForTrack(*track), song.getKey(), song.getBorrowedChords());
      if (auto at = ratio ? ratio : scale.noteAt(note)) sayBass(scale.noteName(*at));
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
  auto levels = chords::chordLevels(scale, root ? std::optional<int>(root->note) : std::nullopt, note, width_, known, shifted);
  // At a width of three the chord key's Tenor is spread: the lower note first, the higher softer and a little later.
  struct Voice {
    int value;
    chords::Spread spread;
  };
  std::vector<Voice> voices;
  for (size_t i = levels.from; i < levels.to && i < levels.upper.size(); i++) {
    if (auto & column = levels.upper[i]) voices.push_back({column->value, i < levels.spread.size() ? levels.spread[i] : chords::Spread()});
  }
  std::sort(voices.begin(), voices.end(), [](const Voice & a, const Voice & b) { return a.value < b.value; });
  std::vector<int> values;
  for (auto & voice : voices) values.push_back(voice.value);
  if (levels.status == chords::Status::OK) {
    sayChord(levels.chord.name, [this, track_id, note, ratio, shifted] { return chordStatus(track_id, note, ratio, shifted); });
  } else {
    if (levels.status == chords::Status::NO_CHORD) sayChord("No chord of the scale contains these notes");
    if (levels.status == chords::Status::NO_CHORD_OVER_BASS) sayChord(levels.message);
  }
  body_.track_id = track_id;
  body_.key = key;
  body_.chord = levels.status == chords::Status::OK ? levels.chord : chords::Completion();
  arpeggio_ = Arpeggio();
  arpeggio_.track_id = track_id;
  arpeggio_.from_column = first_column;
  arpeggio_.values = values;
  arpeggio_.next = std::chrono::steady_clock::now();
  if (!levels.spread.empty()) {
    for (auto & voice : voices) {
      arpeggio_.times.push_back(arpeggio_.next + std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(voice.spread.seconds)));
      arpeggio_.velocities.push_back(velocityOf(voice.spread.percent));
    }
  }
  if (release_reported) {
    Held h{track_id, -1};
    h.body = true;
    h.note = note;
    held_[key] = h;
    arpeggio_.with_key = true;
  } else {
    audition_.active = true;
    audition_.track_id = track_id;
    audition_.until = (arpeggio_.times.empty() ? arpeggio_.next + kArpeggioStep * static_cast<int>(values.size()) : *std::max_element(arpeggio_.times.begin(), arpeggio_.times.end())) + kAuditionTime;
    body_ = Body();
  }
  playArpeggio(arpeggio_.next);
}

void ChordPlayer::release(int key) {
  auto it = held_.find(key);
  if (it == held_.end()) return;
  if (it->second.column >= 0) stopNote(it->second.track_id, it->second.column);
  for (auto column : it->second.extra) {
    cancelLater(it->second.track_id, column);
    stopNote(it->second.track_id, column);
  }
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
  while (!arpeggio_.values.empty() && now >= (arpeggio_.times.empty() ? arpeggio_.next : arpeggio_.times.front())) {
    int column = freeColumn(arpeggio_.track_id, arpeggio_.from_column);
    controller_.getPlaybackEventQueue().push(make_unique<PlaybackControlEvent>(PlaybackControlEvent::PLAY_NOTE, controller_.getCurrentSongName(), arpeggio_.track_id, column, arpeggio_.values.front(),
                                                                               arpeggio_.velocities.empty() ? constants::DEFAULT_NOTE_ON_VELOCITY : arpeggio_.velocities.front()));
    (arpeggio_.with_key ? body_.columns : audition_.columns).push_back(column);
    arpeggio_.values.erase(arpeggio_.values.begin());
    if (!arpeggio_.times.empty()) {
      arpeggio_.times.erase(arpeggio_.times.begin());
      arpeggio_.velocities.erase(arpeggio_.velocities.begin());
      continue;
    }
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
  while (!later_.empty()) {
    auto due = std::find_if(later_.begin(), later_.end(), [&](const Later & l) { return now >= l.at; });
    if (due == later_.end()) break;
    controller_.getPlaybackEventQueue().push(make_unique<PlaybackControlEvent>(PlaybackControlEvent::PLAY_NOTE, controller_.getCurrentSongName(), due->track_id, due->column, due->note, due->velocity));
    later_.erase(due);
  }
  if (audition_.active && now >= audition_.until) endAudition();
  if (said_ && now >= said_->due) {
    // The chord over the bass held now, else what the keys said.
    std::string text = said_->has_chord ? said_->chord : said_->bass;
    if (said_->has_chord && said_->refine) {
      if (auto refined = said_->refine(); !refined.empty()) text = refined;
    }
    said_.reset();
    controller_.logNotes(text);
  }
}

void ChordPlayer::stopAll() {
  said_.reset();
  later_.clear();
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
