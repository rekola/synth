#include "model/PitchGlideDuration.h"
#include "ChordPlayer.h"

#include "../Controller.h"
#include "../model/Chords.h"
#include "../model/LeafTrack.h"
#include "../model/InstrumentTrack.h"
#include "../model/JustIntonation.h"
#include "../model/Song.h"

#include <algorithm>
#include <memory>
#include <utility>

using std::make_unique;

std::optional<Tuning> ChordPlayer::tuningOf(int track_id) const {
  auto & song = controller_.getSong();
  if (track_id == kPreviewTrack) return song.getTuning();
  auto track = song.getMasterTrack().getChildByInternalId(track_id);
  if (!track) return std::nullopt;
  return song.getTuningForTrack(*track);
}

bool ChordPlayer::playsNotes(int track_id) const {
  if (track_id == kPreviewTrack || isStack(track_id)) return true;
  auto track = controller_.getSong().getMasterTrack().getChildByInternalId(track_id);
  return track && (track->getType() == TrackType::INSTRUMENT_CONTROL || track->getType() == TrackType::PERCUSSION_CONTROL);
}

bool ChordPlayer::isStack(int track_id) const {
  return track_id != kPreviewTrack && controller_.getCurrentSong() && ChordStack::of(controller_.getSong(), track_id).has_value();
}

int ChordPlayer::widthOf(int track_id) const {
  // The library preview has no cursor and always reaches the Alto.
  if (track_id == kPreviewTrack || track_id == listening_) return chords::kAltoWidth;
  return isStack(track_id) ? chords::kAltoWidth : 1;
}

int ChordPlayer::keyWidth(int track_id, bool shifted) const {
  const int width = widthOf(track_id);
  return width <= 1 || shifted ? width : chords::kTenorWidth;
}

bool ChordPlayer::completes(int track_id) const {
  if (track_id == kPreviewTrack) return !preview_instrument_.empty();
  if (!isStack(track_id)) return false;
  auto tuning = tuningOf(track_id);
  return tuning && *tuning != Tuning::PERCUSSION;
}

bool ChordPlayer::silencedChild(int track_id, int child_id) const {
  if (child_id == track_id) return false;
  auto child = dynamic_cast<const LeafTrack *>(controller_.getSong().getMasterTrack().getChildByInternalId(child_id));
  return child && child->getMonitor() == LeafTrack::Monitor::OFF;
}

std::optional<double> ChordPlayer::correctionForRatio(int track_id, std::optional<std::size_t> ratio) const {
  if (!ratio) return std::nullopt;
  const auto tuning = tuningOf(track_id);
  const auto gamut = scaleGamut(controller_.getSong().getScale());
  if (!tuning || edoStepsFor(*tuning) <= 0 || *ratio >= gamut.size()) return std::nullopt;
  return gamut[*ratio].ratio.correctionCents(edoStepsFor(*tuning));
}

ChordPlayer::Together::Together(ChordPlayer & player) : player_(player) {
  if (player_.gathering_++ == 0) player_.controller_.beginTakeGesture();
}
ChordPlayer::Together::~Together() { player_.sendGathered(); }

void ChordPlayer::send(std::unique_ptr<PlaybackControlEvent> event) {
  if (gathering_ > 0)
    gathered_.push_back(std::move(event));
  else
    controller_.sendNoteEvent(std::move(event));
}

void ChordPlayer::sendGathered() {
  if (--gathering_ > 0) return;
  controller_.endTakeGesture();
  if (gathered_.empty()) {
    gathered_degree_.reset();
    return;
  }
  std::vector<std::unique_ptr<PlaybackControlEvent>> events;
  for (std::size_t i = 0; i < gathered_.size(); i++) {
    gathered_[i]->setMoreFollows(i + 1 < gathered_.size());
    events.push_back(std::move(gathered_[i]));
  }
  gathered_.clear();
  controller_.sendNoteEvents(std::move(events), std::exchange(gathered_degree_, std::nullopt));
}

void ChordPlayer::gatherDegree(int track_id, const chords::ScaleChords & scale, int note, std::optional<std::size_t> ratio) {
  gathered_degree_.reset();
  if (const Held * root = lowestRoot(track_id)) {
    if (!root->shifted) return;
    note = root->note;
    ratio = root->ratio;
  }
  gathered_degree_ = ratio ? ratio : scale.noteAt(note);
}

void ChordPlayer::sendNote(int track_id, int column, int note, int velocity, bool recorded, std::optional<double> correction, double delay) {
  if (track_id == kPreviewTrack) {
    // Prepared here, on the UI thread, as the single-note preview does.
    auto & provider = controller_.getInstrumentProvider();
    std::shared_ptr<Track> instrument = provider.tryGetByLiteralName(preview_instrument_);
    if (!instrument) instrument = provider.resolvePath(preview_instrument_);
    controller_.prewarmInstrumentForPreview(instrument.get(), note);
    auto event = make_unique<PlaybackControlEvent>(PlaybackControlEvent::PREVIEW_COLUMN_NOTE, preview_instrument_, note, velocity, column);
    event->setStartDelay(delay);
    if (correction) event->setTuningCorrection(*correction);
    send(std::move(event));
    return;
  }
  const auto cell = noteColumnOf(controller_.getSong(), track_id, column);
  if (recorded && track_id != listening_ && cell.first != track_id) controller_.recordTakeNote(cell.first, cell.second, note, velocity, correction); // a group take
  if (silencedChild(track_id, cell.first)) return;
  auto event = make_unique<PlaybackControlEvent>(PlaybackControlEvent::PLAY_NOTE, controller_.getCurrentSongName(), cell.first, cell.second, note, velocity);
  event->setStartDelay(delay);
  if (correction) event->setTuningCorrection(*correction);
  send(std::move(event));
}

void ChordPlayer::glideNote(int track_id, int column, int note, int duration_code, std::optional<double> correction) {
  if (track_id == kPreviewTrack) {
    auto event = make_unique<PlaybackControlEvent>(PlaybackControlEvent::PREVIEW_COLUMN_GLIDE, preview_instrument_, column, note, duration_code);
    if (correction) event->setTuningCorrection(*correction);
    send(std::move(event));
    return;
  }
  const auto cell = noteColumnOf(controller_.getSong(), track_id, column);
  // The recorder and the audio thread receive the very same duration code.
  if (track_id != listening_ && cell.first != track_id) controller_.recordTakeNote(cell.first, cell.second, note, constants::DEFAULT_NOTE_ON_VELOCITY, correction, duration_code);
  if (silencedChild(track_id, cell.first)) return; // the player would strike a silent column's glide as a note
  auto event = make_unique<PlaybackControlEvent>(PlaybackControlEvent::GLIDE_NOTE, controller_.getCurrentSongName(), cell.first, cell.second, note, duration_code, constants::DEFAULT_NOTE_ON_VELOCITY);
  if (correction) event->setTuningCorrection(*correction);
  send(std::move(event));
}

int ChordPlayer::hammerLeaf(int track_id, int column) const {
  return track_id == kPreviewTrack ? track_id : noteColumnOf(controller_.getSong(), track_id, column).first;
}

std::map<int, int> ChordPlayer::hammerCodes(int track_id, const std::vector<HammerPitch> & pitches, std::optional<hammer::PitchMotion::Time> when) const {
  const auto & song = controller_.getSong();
  const auto tuning = tuningOf(track_id).value_or(song.getTuning());
  const int edo = std::max(1, edoStepsFor(tuning));
  const auto corrections = just_intonation::scaleCorrectionsFor(tuning, song.getScale(), song.getKey());
  const auto now = when.value_or(controller_.now());
  auto cents = [&](int note, std::optional<std::size_t> ratio) {
    auto correction = correctionForRatio(track_id, ratio);
    if (!correction) correction = corrections.forNote(note);
    return 1200.0 * note / edo + Note::quantizeTuningCorrection(correction.value_or(0.0)).value_or(0.0);
  };
  auto profile = [&](int leaf) -> PitchArticulation {
    if (leaf == kPreviewTrack) {
      auto & provider = controller_.getInstrumentProvider();
      std::shared_ptr<Track> instrument = provider.tryGetByLiteralName(preview_instrument_);
      if (!instrument) instrument = provider.resolvePath(preview_instrument_);
      return instrument ? instrument->pitchArticulation() : PitchArticulation{};
    }
    const auto * track = song.getMasterTrack().getChildByInternalId(leaf);
    const auto * inst_track = dynamic_cast<const InstrumentTrack *>(track);
    if (inst_track) {
      const auto * instrument = song.getInstrumentPool().getByIndex(inst_track->getInstrumentId());
      if (instrument) return instrument->pitchArticulation();
    }
    return {};
  };
  // Work out all distances before changing any estimate. One duration
  // per leaf (not per note) keeps choral/chord motion coordinated and
  // preserves the existing effect-column model.
  std::map<int, double> furthest;
  struct Motion { int leaf; double from, to; };
  std::vector<Motion> motions;
  for (const auto & pitch : pitches) {
    const int leaf = hammerLeaf(track_id, pitch.column);
    const double from = *pitch.motion ? (*pitch.motion)->at(now) : cents(pitch.from, pitch.from_ratio);
    const double to = cents(pitch.to, pitch.to_ratio);
    furthest[leaf] = std::max(furthest[leaf], std::fabs(to - from));
    motions.push_back({leaf, from, to});
  }
  std::map<int, int> codes;
  for (const auto & [leaf, distance] : furthest)
    codes[leaf] = hammer::articulationCode(profile(leaf), distance);
  for (size_t i = 0; i < pitches.size(); ++i) {
    const auto & motion = motions[i];
    *pitches[i].motion = hammer::PitchMotion{motion.from, motion.to, now, codes.at(motion.leaf)};
  }
  return codes;
}

void ChordPlayer::playNote(int track_id, int column, int note, std::optional<double> correction, int percent) {
  sendNote(track_id, column, note, velocityOf(percent), true, correction);
}

void ChordPlayer::stopNote(int track_id, int column, bool recorded) {
  if (track_id == kPreviewTrack) {
    send(make_unique<PlaybackControlEvent>(PlaybackControlEvent::PREVIEW_COLUMN_STOP, "", column));
    return;
  }
  const auto cell = noteColumnOf(controller_.getSong(), track_id, column);
  if (recorded && track_id != listening_ && cell.first != track_id) controller_.recordTakeOff(cell.first, cell.second);
  send(make_unique<PlaybackControlEvent>(PlaybackControlEvent::STOP_NOTE, controller_.getCurrentSongName(), cell.first, cell.second));
}

bool ChordPlayer::columnInUse(int track_id, int column) const {
  if (raised_key_ >= 0 && raised_.track_id == track_id && std::find(raised_.extra.begin(), raised_.extra.end(), column) != raised_.extra.end()) return true;
  for (auto & [key, held] : held_) {
    if (held.track_id == track_id && held.column == column && !held.silent) return true;
    if (held.track_id == track_id && std::find(held.extra.begin(), held.extra.end(), column) != held.extra.end()) return true;
  }
  for (auto * line : {&bass_line_, &chord_line_}) {
    if (line->track_id != track_id) continue;
    for (auto & slot : line->slots) {
      if (slot.column == column) return true;
    }
  }
  if (body_.track_id == track_id && std::find(body_.columns.begin(), body_.columns.end(), column) != body_.columns.end()) return true;
  return audition_.active && audition_.track_id == track_id && std::find(audition_.columns.begin(), audition_.columns.end(), column) != audition_.columns.end();
}

int ChordPlayer::freeColumn(int track_id, int from) const {
  int column = from;
  const int step = voiceStep(track_id);
  while (columnInUse(track_id, column)) column += step;
  return column;
}

// Ends the body's notes and forgets which key held it.
void ChordPlayer::stopBody() {
  for (auto column : body_.columns) stopNote(body_.track_id, column);
  // Notes recorded but let go before they sounded end too.
  for (auto column : body_.taken) {
    if (std::find(body_.columns.begin(), body_.columns.end(), column) != body_.columns.end()) continue;
    const auto cell = noteColumnOf(controller_.getSong(), body_.track_id, column);
    controller_.recordTakeOff(cell.first, cell.second);
  }
  if (auto it = held_.find(body_.key); it != held_.end()) it->second.body = false;
  body_ = Body();
}

std::vector<ChordPlayer::Ended> ChordPlayer::endRaised() {
  std::vector<Ended> ended;
  if (raised_key_ < 0) return ended;
  for (auto column : raised_.extra) {
    stopNote(raised_.track_id, column);
    ended.push_back({column, raised_.take_step});
  }
  raised_key_ = -1;
  raised_ = Held{};
  return ended;
}

std::vector<ChordPlayer::Ended> ChordPlayer::endBassTenors(int track_id) {
  std::vector<Ended> ended;
  auto end = [&](int column, int step) {
    stopNote(track_id, column);
    ended.push_back({column, step});
  };
  Line line;
  if (bass_line_.active() && bass_line_.shifted && bass_line_.track_id == track_id) std::swap(line, bass_line_);
  int step = -1;
  for (auto & key : line.keys) {
    if (auto it = held_.find(key.key); it != held_.end()) step = std::max(step, it->second.take_step);
  }
  for (auto & slot : line.slots) {
    if (slot.column >= 0) end(slot.column, step);
  }
  for (auto & [key, held] : held_) {
    if (held.track_id != track_id || !held.shifted) continue;
    const bool in_line = std::any_of(line.keys.begin(), line.keys.end(), [k = key](const LineKey & l) { return l.key == k; });
    for (auto column : held.extra) {
      if (!in_line) end(column, held.take_step);
    }
    held.extra.clear();
    held.extra_values.clear();
    held.root = false;
  }
  return ended;
}

std::vector<ChordPlayer::Ended> ChordPlayer::endChord(int track_id) {
  std::vector<Ended> ended;
  if (body_.track_id != track_id) return ended;
  for (auto column : body_.taken) ended.push_back({column, body_.take_step});
  if (chord_line_.active() && chord_line_.track_id == track_id) {
    // The body is what the line has moved.
    for (auto & slot : chord_line_.slots) {
      if (slot.column < 0) continue;
      stopNote(track_id, slot.column);
      if (body_.take_step >= 0) ended.push_back({slot.column, body_.take_step});
    }
    if (auto it = held_.find(body_.key); it != held_.end()) it->second.body = false;
    body_ = Body();
    chord_line_ = Line();
  } else {
    stopBody();
  }
  return ended;
}

void ChordPlayer::recordEnds(int track_id, const std::vector<Ended> & ended) {
  if (track_id == listening_ || !isStack(track_id)) return;
  const int step = controller_.takeStep(track_id);
  for (auto & e : ended) {
    if (e.step < 0 || e.step == step) continue; // on one row the new notes take the place of the old
    const auto cell = noteColumnOf(controller_.getSong(), track_id, e.column);
    controller_.recordTakeOff(cell.first, cell.second);
  }
}

bool ChordPlayer::altoSupplies(int track_id, const chords::Column & closing) const {
  if (!closing || !body_.shifted || body_.track_id != track_id || held_.count(body_.key) == 0) return false;
  if (chord_line_.active() && chord_line_.track_id == track_id) {
    return !chord_line_.slots.empty() && chord_line_.slots[0].value == std::optional<int>(closing->value) && chord_line_.slots[0].ratio == std::optional<std::size_t>(closing->ratio);
  }
  if (body_.slots.empty()) return false;
  const auto & anchor = body_.slots[0];
  return anchor && anchor->value == closing->value && anchor->ratio == closing->ratio;
}

const ChordPlayer::Held * ChordPlayer::lowestRoot(int track_id) const {
  const Held * root = nullptr;
  for (auto & [key, held] : held_) {
    if (held.root && held.track_id == track_id && (!root || std::make_pair(held.shifted, held.note) < std::make_pair(root->shifted, root->note))) root = &held;
  }
  return root;
}

std::vector<int> ChordPlayer::altoTakenNow(int track_id) const {
  if (!body_.shifted || body_.track_id != track_id || body_.take_step < 0 || body_.take_step != controller_.takeStep(track_id)) return {};
  return body_.taken;
}

int ChordPlayer::velocityOf(int percent) {
  return std::max(1, constants::DEFAULT_NOTE_ON_VELOCITY * percent / 100);
}

// Sounds a bass key's Tenor with it, in place of the one it had: each note a little after the one before it.
void ChordPlayer::playTenor(Held * bass, const chords::Tenor & tenor, int track_id, int first_column) {
  playStack(bass, tenor.columns, std::vector<chords::Spread>(tenor.spread.begin(), tenor.spread.end()), track_id, first_column);
}

// The same for any notes: a column the spreads do not reach follows the last by a step.
void ChordPlayer::playStack(Held * bass, const std::vector<chords::Column> & columns, const std::vector<chords::Spread> & spreads, int track_id, int first_column) {
  const Together together(*this);
  std::vector<int> values;
  for (auto & note : columns) {
    if (note) values.push_back(note->value);
  }
  if (bass && values == bass->extra_values) return; // what sounds already is the Tenor
  if (bass) {
    for (auto column : bass->extra) {
      stopNote(track_id, column);
    }
    bass->extra.clear();
    bass->extra_values = values;
  }
  std::vector<int> taken;
  std::vector<Controller::TakeVoice> recorded;
  const bool stack = isStack(track_id);
  for (size_t i = 0; i < columns.size(); i++) {
    if (!columns[i]) continue;
    int column = freeColumn(track_id, stack ? first_column + static_cast<int>(i) : first_column);
    while (std::find(taken.begin(), taken.end(), column) != taken.end()) column = freeColumn(track_id, column + voiceStep(track_id));
    taken.push_back(column);
    chords::Spread spread{0.0, 100};
    if (i < spreads.size()) {
      spread = spreads[i];
    } else if (!spreads.empty()) {
      spread.seconds = spreads.back().seconds + 0.006 * static_cast<double>(i + 1 - spreads.size());
    }
    const auto correction = correctionForRatio(track_id, columns[i]->ratio);
    sendNote(track_id, column, columns[i]->value, velocityOf(spread.percent), false, correction, spread.seconds); // recorded with its chord
    recorded.push_back({column, columns[i]->value, velocityOf(spread.percent), spread.seconds, correction});
    if (bass) bass->extra.push_back(column);
  }
  if (!stack || track_id == listening_) return;
  const int step = controller_.recordTakeChord(track_id, recorded, true, altoTakenNow(track_id));
  if (bass) bass->take_step = step;
}

void ChordPlayer::sayBass(std::string text) {
  if (!said_) said_ = Said();
  said_->bass = std::move(text);
  said_->due = controller_.now() + kSettleTime;
}

void ChordPlayer::sayChord(std::string text, std::function<std::string()> refine) {
  if (!said_) said_ = Said();
  said_->chord = std::move(text);
  said_->has_chord = true;
  said_->refine = std::move(refine);
  said_->due = controller_.now() + kSettleTime;
}

// The name of the chord a key made, over the lowest root held now.
std::string ChordPlayer::chordStatus(int track_id, int note, std::optional<std::size_t> ratio, bool shifted) const {
  auto & song = controller_.getSong();
  auto tuning = tuningOf(track_id);
  if (!tuning) return "";
  chords::ScaleChords scale(song.getScale(), *tuning, song.getKey());
  const Held * root = lowestRoot(track_id);
  if (!root) return "";
  std::map<int, std::size_t> known;
  if (ratio) known[note] = *ratio;
  if (root->ratio) known[root->note] = *root->ratio;
  auto levels = chords::chordLevels(scale, root->note, note, keyWidth(track_id, shifted), known);
  if (shifted && widthOf(track_id) == chords::kTenorWidth && levels.message.empty()) levels.message = chords::kNoAlto;
  if (levels.status != chords::Status::OK) return "";
  return levels.message.empty() ? levels.chord.name : levels.chord.name + " (" + levels.message + ")";
}

void ChordPlayer::press(int key, int track_id, int first_column, int note, std::optional<std::size_t> ratio, bool release_reported, bool root_only, bool shifted, bool strikes) {
  if (lower_due_) lowerChord();
  strike(key, track_id, first_column, note, ratio, release_reported, root_only, shifted, strikes, !strikes);
}

bool ChordPlayer::raise() {
  const Together together(*this);
  if (lower_due_) {
    lower_due_.reset(); // still up
    return true;
  }
  // A held chord key is the one that moves, and a pad has no Shift.
  int key = chord_line_.active() ? chord_line_.keys.back().key : body_.key;
  if (auto it = held_.find(key); key >= 0 && it != held_.end()) {
    if (body_.shifted || it->second.strikes) return false;
    const auto ratio = chord_line_.active() ? chord_line_.keys.back().ratio : body_.ratio;
    const Held held = it->second;
    // On the step the Tenor was recorded at, the Alto takes its place.
    if (body_.take_step >= 0 && body_.take_step == controller_.takeStep(held.track_id)) controller_.clearTakeTenor(held.track_id);
    strike(key, held.track_id, held.first_column, held.note, ratio, true, false, true, false, false);
    if (body_.key == key && body_.shifted) raised_chord_ = key;
    return true;
  }
  const Held * bass = nullptr;
  for (auto & [k, held] : held_) {
    if (!held.root || held.shifted || held.strikes || !chorded(held.track_id) || (bass && held.order < bass->order)) continue;
    bass = &held;
    key = k;
  }
  if (!bass || raised_key_ == key) return false;
  auto & song = controller_.getSong();
  const auto tuning = tuningOf(bass->track_id);
  if (!tuning) return false;
  const int track_id = bass->track_id;
  chords::ScaleChords scale(song.getScale(), *tuning, song.getKey());
  std::map<int, std::size_t> known;
  if (bass->ratio) known[bass->note] = *bass->ratio;
  const auto levels = chords::shiftedBassLevels(scale, bass->note, widthOf(track_id), known);
  if (levels.status != chords::Status::OK || levels.upper.size() < 2) return false;
  auto ended = endRaised();
  for (auto & e : endBassTenors(track_id)) ended.push_back(e);
  sayBass(levels.chord.name);
  const std::vector<chords::Column> columns(levels.upper.begin() + 1, levels.upper.end());
  const auto degree = bass->ratio ? bass->ratio : scale.noteAt(bass->note);
  report(track_id, true, degree, levels.chord.name, columns);
  raised_key_ = key;
  raised_ = Held{track_id, -1};
  playStack(&raised_, columns, {levels.spread.begin() + std::min<std::ptrdiff_t>(1, static_cast<std::ptrdiff_t>(levels.spread.size())), levels.spread.end()}, track_id, bass->first_column + chords::kBassColumns);
  gathered_degree_ = degree;
  recordEnds(track_id, ended);
  return true;
}

bool ChordPlayer::lower() {
  const Together together(*this);
  if (raised_key_ >= 0) {
    endRaised();
    return true;
  }
  if (raised_chord_ < 0) return false;
  if (!lower_due_) lower_due_ = controller_.now() + hammer::kReleaseTogether;
  return true;
}

void ChordPlayer::lowerChord() {
  const Together together(*this);
  lower_due_.reset();
  const int key = chord_line_.active() ? chord_line_.keys.back().key : body_.key;
  auto it = held_.find(key);
  if (key < 0 || key != raised_chord_ || it == held_.end()) return;
  const auto ratio = chord_line_.active() ? chord_line_.keys.back().ratio : body_.ratio;
  const Held held = it->second;
  strike(key, held.track_id, held.first_column, held.note, ratio, true, false, false, false, false);
}

void ChordPlayer::strike(int key, int track_id, int first_column, int note, std::optional<std::size_t> ratio, bool release_reported, bool root_only, bool shifted, bool strikes, bool hammers) {
  const Together together(*this);
  const bool preview = track_id == kPreviewTrack;
  const bool listened = track_id == listening_;
  if (!preview && !listened && !controller_.isMonitoring(track_id)) return;
  auto & song = controller_.getSong();
  auto tuning = tuningOf(track_id);
  if (!tuning) return;
  const auto stack = preview ? std::nullopt : ChordStack::of(song, track_id);
  if (stack && !chords::hasChords(song.getScale())) {
    controller_.log("A chord stack plays in an otonal, utonal or diamond scale");
    return;
  }
  if (listened && !release_reported) {
    // No release will come: the key lets go by itself, and the one before it now.
    for (auto & [other, until] : timed_) release(other);
    timed_.clear();
    timed_[key] = controller_.now() + kAuditionTime;
    release_reported = true;
  }
  if (stack && !root_only && !ratio && !chords::ScaleChords(song.getScale(), *tuning, song.getKey()).noteAt(note)) {
    controller_.log("No note of the scale's gamut"); // nothing sounds in the place of what does
    return;
  }
  auto raised = endRaised();
  if (release_reported && chorded(track_id) && hammers && hammerOn(key, track_id, first_column, note, ratio, root_only, shifted)) return;
  if (!release_reported) {
    // Nothing reports a release: no key is held, so a line cannot be.
    bass_line_ = Line();
    chord_line_ = Line();
  }
  if (root_only || !chorded(track_id)) {
    int column = freeColumn(track_id, first_column);
    // Shift moves a bass key up to its Tenor: the Bass itself does not sound.
    const bool tenor_key = root_only && shifted && chorded(track_id) && widthOf(track_id) >= chords::kTenorWidth;
    // A Bass is humanized as the first note of a stack is.
    const int percent = root_only && chorded(track_id) ? chords::humanize({chords::StackRole::FIRST}).front().percent : 100;
    if (!tenor_key) playNote(track_id, column, note, correctionForRatio(track_id, ratio), percent);
    Held h{track_id, column};
    h.first_column = first_column;
    h.root = root_only;
    h.strikes = strikes;
    h.note = note;
    h.ratio = ratio;
    h.order = next_order_++;
    h.slots = {note};
    h.slot_ratios = {ratio};
    // Shift gives the Tenor and its closing note.
    if (tenor_key) {
      chords::ScaleChords scale(song.getScale(), *tuning, song.getKey());
      std::map<int, std::size_t> known;
      if (ratio) known[note] = *ratio;
      auto levels = chords::shiftedBassLevels(scale, note, widthOf(track_id), known);
      if (levels.status == chords::Status::OK) {
        const bool supplied = altoSupplies(track_id, levels.upper.back());
        auto ended = endBassTenors(track_id);
        ended.insert(ended.end(), raised.begin(), raised.end());
        if (!supplied) {
          endAudition();
          for (auto & e : endChord(track_id)) ended.push_back(e);
        }
        sayBass(levels.chord.name);
        report(track_id, true, ratio, levels.chord.name, {levels.upper.begin() + 1, levels.upper.end()});
        h.shifted = true;
        h.silent = true;
        h.column = first_column;
        h.slots.clear();
        h.slot_ratios = {std::nullopt};
        h.slots.push_back(std::nullopt); // the Bass column: nothing sounds there
        for (size_t i = 1; i < levels.upper.size(); i++) {
          const auto & upper_note = levels.upper[i];
          h.slots.push_back(upper_note ? std::optional<int>(upper_note->value) : std::nullopt);
          h.slot_ratios.push_back(upper_note ? std::optional<std::size_t>(upper_note->ratio) : std::nullopt);
        }
        std::vector<chords::Column> columns(levels.upper.begin() + 1, levels.upper.end());
        if (supplied) {
          columns.pop_back();
          h.slots.pop_back();
          h.slot_ratios.pop_back();
        }
        std::vector<chords::Spread> spreads(levels.spread.size() > 1 ? levels.spread.begin() + 1 : levels.spread.end(), levels.spread.end());
        Held * target = nullptr;
        if (release_reported) {
          held_[key] = h;
          target = &held_[key];
        }
        playStack(target, columns, spreads, track_id, first_column + chords::kBassColumns);
        gatherDegree(track_id, scale, note, ratio);
        recordEnds(track_id, ended);
        return;
      }
    }
    if (tenor_key) playNote(track_id, column, note, correctionForRatio(track_id, ratio), percent); // no Tenor: the Bass sounds
    if (root_only && chorded(track_id)) {
      chords::ScaleChords scale(song.getScale(), *tuning, song.getKey());
      if (auto at = ratio ? ratio : scale.noteAt(note)) {
        sayBass(scale.noteName(*at));
        report(track_id, true, at, scale.noteName(*at), {chords::Placed{note, *at}});
      }
    }
    if (release_reported) held_[key] = h;
    return;
  }
  chords::ScaleChords scale(song.getScale(), *tuning, song.getKey());
  raised_chord_ = -1;
  lower_due_.reset();
  endAudition();
  auto ended = shifted ? std::vector<Ended>() : endBassTenors(track_id);
  ended.insert(ended.end(), raised.begin(), raised.end());
  if (shifted && !raised.empty() && raised.front().step >= 0 && raised.front().step == controller_.takeStep(track_id)) controller_.clearTakeTenor(track_id);
  for (auto & e : endChord(track_id)) ended.push_back(e);
  stopBody(); // one held on another track
  // The lowest root held is the chord's bass; it has sounded and stays as it is.
  const Held * root = lowestRoot(track_id);
  std::map<int, std::size_t> known;
  if (ratio) known[note] = *ratio;
  if (root && root->ratio) known[root->note] = *root->ratio;
  auto levels = chords::chordLevels(scale, root ? std::optional<int>(root->note) : std::nullopt, note, keyWidth(track_id, shifted), known);
  if (shifted && widthOf(track_id) == chords::kTenorWidth && levels.message.empty()) levels.message = chords::kNoAlto;
  // At a width of three the chord key's Tenor is spread: the lower note first, the higher softer and a little later.
  struct Voice {
    int value;
    chords::Spread spread;
    int column;
    std::size_t ratio;
  };
  std::vector<Voice> voices;
  for (size_t i = levels.from; i < levels.to && i < levels.upper.size(); i++) {
    if (auto & column = levels.upper[i]) voices.push_back({column->value, i < levels.spread.size() ? levels.spread[i] : chords::Spread(), first_column + levels.first + static_cast<int>(i), column->ratio});
  }
  std::sort(voices.begin(), voices.end(), [](const Voice & a, const Voice & b) { return a.value < b.value; });
  std::vector<int> values;
  for (auto & voice : voices) values.push_back(voice.value);
  if (levels.status == chords::Status::OK) {
    sayChord(levels.chord.name, [this, track_id, note, ratio, shifted] { return chordStatus(track_id, note, ratio, shifted); });
  } else if (levels.status == chords::Status::NO_CHORD) {
    sayChord(levels.message);
  }
  if (auto at = ratio ? ratio : scale.noteAt(note)) {
    const auto to = std::min(levels.to, levels.upper.size());
    std::vector<chords::Column> written;
    for (size_t i = levels.from; i < to; i++) written.push_back(levels.upper[i]);
    report(track_id, false, at, levels.status == chords::Status::OK ? levels.chord.name : scale.noteName(*at), written);
  }
  gatherDegree(track_id, scale, note, ratio);
  body_.track_id = track_id;
  body_.key = key;
  body_.slots.clear();
  for (size_t i = levels.from; i < levels.to && i < levels.upper.size(); i++) {
    body_.slots.push_back(levels.upper[i]);
  }
  body_.shifted = shifted;
  body_.ratio = ratio;
  body_.note = note;
  body_.first_column = stack ? first_column + levels.first : first_column;
  // The notes start in the audio thread's time, not a UI frame's: each is sent now with its own delay.
  const bool spread = !levels.spread.empty();
  std::vector<Controller::TakeVoice> sounds;
  for (std::size_t i = 0; i < voices.size(); i++) {
    const auto & voice = voices[i];
    const double seconds = spread ? voice.spread.seconds : std::chrono::duration<double>(kArpeggioStep).count() * static_cast<double>(i);
    sounds.push_back({stack ? freeColumn(track_id, voice.column) : -1, voice.value, spread ? velocityOf(voice.spread.percent) : constants::DEFAULT_NOTE_ON_VELOCITY, seconds, correctionForRatio(track_id, voice.ratio)});
  }
  if (stack) {
    // A note with no closing note moves no anchor of an Alto.
    const bool lone = !shifted && !levels.closes();
    if (!listened && lone) {
      std::vector<int> columns;
      for (auto & e : ended) {
        if (e.step >= 0 && e.step == controller_.takeStep(track_id)) columns.push_back(e.column);
      }
      controller_.clearTakeForLoneNote(track_id, columns);
    }
    if (!listened) body_.take_step = controller_.recordTakeChord(track_id, sounds, !shifted && !lone);
    if (body_.take_step >= 0) {
      for (const auto & sound : sounds) body_.taken.push_back(sound.column);
    }
    recordEnds(track_id, ended);
  }
  if (release_reported) {
    Held h{track_id, -1};
    h.first_column = first_column;
    h.body = true;
    h.strikes = strikes;
    h.note = note;
    held_[key] = h;
  } else {
    double last = 0.0;
    for (const auto & sound : sounds) last = std::max(last, sound.seconds);
    audition_.active = true;
    audition_.track_id = track_id;
    audition_.until = controller_.now() + std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(last)) + kAuditionTime;
    body_ = Body();
  }
  for (const auto & sound : sounds) {
    const int column = freeColumn(track_id, stack ? sound.column : first_column);
    sendNote(track_id, column, sound.value, sound.velocity, false, sound.correction, sound.seconds);
    (release_reported ? body_.columns : audition_.columns).push_back(column);
  }
}

std::vector<std::pair<int, int>> ChordPlayer::soundingCells(int key) const {
  std::vector<std::pair<int, int>> cells;
  auto it = held_.find(key);
  if (it == held_.end()) return cells;
  const auto & held = it->second;
  auto add = [&](int track_id, int column) { cells.push_back(noteColumnOf(controller_.getSong(), track_id, column)); };
  if (held.column >= 0 && !held.silent) add(held.track_id, held.column);
  if (key == raised_key_) {
    for (auto column : raised_.extra) add(raised_.track_id, column);
  }
  for (auto column : held.extra) add(held.track_id, column);
  if (held.body && body_.key == key) {
    for (auto column : body_.columns) add(body_.track_id, column);
  }
  return cells;
}

void ChordPlayer::release(int key) {
  const Together together(*this);
  if (key == raised_key_) endRaised();
  if (key == raised_chord_) {
    raised_chord_ = -1;
    lower_due_.reset();
  }
  if (releaseLine(key)) return;
  auto it = held_.find(key);
  if (it == held_.end()) return;
  if (it->second.column >= 0 && !it->second.silent) stopNote(it->second.track_id, it->second.column);
  for (auto column : it->second.extra) {
    stopNote(it->second.track_id, column);
  }
  bool body = it->second.body;
  held_.erase(it);
  // The body sounds as long as its key is down; a root's release leaves it alone.
  if (body && body_.key == key) stopBody();
}

void ChordPlayer::endAudition() {
  const Together together(*this);
  if (!audition_.active) return;
  for (auto column : audition_.columns) stopNote(audition_.track_id, column, audition_.recorded);
  audition_ = Audition();
}

void ChordPlayer::tick() {
  auto now = controller_.now();
  for (auto it = timed_.begin(); it != timed_.end();) {
    if (now < it->second) {
      ++it;
      continue;
    }
    release(it->first);
    it = timed_.erase(it);
  }
  if (lower_due_ && now >= *lower_due_) lowerChord();
  for (bool bass : {true, false}) {
    Line & line = bass ? bass_line_ : chord_line_;
    if (!line.back || now < line.back_due) continue;
    const LineKey target = *line.back;
    line.back.reset();
    if (line.active()) hammerTo(line, bass, target);
  }
  if (audition_.active && !audition_.held && now >= audition_.until) endAudition();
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

bool ChordPlayer::canSound(int track_id) const {
  auto tuning = tuningOf(track_id);
  return tuning && *tuning != Tuning::PERCUSSION && *tuning == controller_.getSong().getTuning() && playsNotes(track_id);
}

bool ChordPlayer::listenOn(int track_id, std::function<void(const Sounding &)> observer) {
  if (!canSound(track_id)) return false;
  if (listening_ != kNotListening && listening_ != track_id) stopListening();
  listening_ = track_id;
  observer_ = std::move(observer);
  return true;
}

void ChordPlayer::stopListening() {
  stopAll();
  listening_ = kNotListening;
  observer_ = nullptr;
}

void ChordPlayer::report(int track_id, bool bass, std::optional<std::size_t> ratio, const std::string & name, const std::vector<chords::Column> & columns) const {
  if (track_id != listening_ || !observer_) return;
  Sounding out;
  out.bass = bass;
  out.over_chord = bass && held_.count(body_.key) != 0 && body_.track_id == track_id;
  out.ratio = ratio;
  out.name = name;
  for (auto & column : columns) {
    if (column && std::find(out.notes.begin(), out.notes.end(), column->ratio) == out.notes.end()) {
      out.notes.push_back(column->ratio);
      out.values.push_back(column->value);
    }
  }
  observer_(out);
}

bool ChordPlayer::soundChord(int track_id, chords::Register at, const std::vector<chords::Placed> & notes, bool held, std::optional<std::size_t> degree) {
  const Together together(*this);
  if (!canSound(track_id)) return false;
  endAudition();
  stopBody();
  audition_.active = true;
  audition_.recorded = false;
  audition_.held = held;
  audition_.track_id = track_id;
  audition_.until = controller_.now() + kChordTime;
  gathered_degree_ = degree;
  const bool stack = isStack(track_id);
  for (std::size_t i = 0; i < notes.size(); i++) {
    const int column = freeColumn(track_id, stack ? chords::firstColumnOf(at) + static_cast<int>(i) : 0);
    sendNote(track_id, column, notes[i].value, constants::DEFAULT_NOTE_ON_VELOCITY, false, correctionForRatio(track_id, notes[i].ratio));
    audition_.columns.push_back(column);
  }
  return true;
}

void ChordPlayer::releaseChord() {
  if (audition_.held) endAudition();
}

void ChordPlayer::stopChord() {
  if (!audition_.recorded) endAudition(); // only soundChord()'s are not recorded
}

void ChordPlayer::stopAll() {
  const Together together(*this);
  said_.reset();
  timed_.clear();
  endRaised();
  raised_chord_ = -1;
  lower_due_.reset();
  // The notes hammering has moved to or started are in no held key's columns.
  for (auto * line : {&bass_line_, &chord_line_}) {
    for (auto & slot : line->slots) {
      const bool held = std::any_of(held_.begin(), held_.end(), [&](const auto & h) { return h.second.column == slot.column || std::count(h.second.extra.begin(), h.second.extra.end(), slot.column) != 0; });
      const bool body = std::count(body_.columns.begin(), body_.columns.end(), slot.column) != 0;
      if (slot.column >= 0 && !held && !body) stopNote(line->track_id, slot.column);
    }
  }
  bass_line_ = Line();
  chord_line_ = Line();
  for (auto & [key, held] : held_) {
    if (held.column >= 0 && !held.silent) stopNote(held.track_id, held.column);
    for (auto column : held.extra) stopNote(held.track_id, column);
  }
  held_.clear();
  for (auto column : body_.columns) stopNote(body_.track_id, column);
  body_ = Body();
  endAudition();
}

// Sets the keys of the bass line up so that only the newest is the chord's bass.
void ChordPlayer::markTopBass(const Line & line) {
  for (auto & key : line.keys) {
    if (auto it = held_.find(key.key); it != held_.end()) {
      it->second.root = key.key == line.keys.back().key;
      it->second.note = line.keys.back().note;
    }
  }
}

// The line a key joins: the held key of its kind, whose notes now sound in the line's slots. False where no key is held.
// A bass key with Shift enters a Tenor: it and a Bass are no line, and leave each other alone.
bool ChordPlayer::startLine(Line & line, bool bass, int track_id, bool shifted) {
  if (line.active()) return line.track_id == track_id && (!bass || line.shifted == shifted);
  if (bass) {
    const Held * base = nullptr;
    int base_key = -1;
    for (auto & [key, held] : held_) {
      if (held.root && !held.strikes && held.shifted == shifted && held.track_id == track_id && (!base || held.order < base->order)) {
        base = &held;
        base_key = key;
      }
    }
    if (!base) return false;
    line.track_id = track_id;
    line.shifted = base->shifted;
    line.first_column = base->column;
    line.keys = {{base_key, base->note, base->ratio}};
    size_t extra = 0;
    for (size_t i = 0; i < base->slots.size(); i++) {
      Slot slot;
      slot.value = base->slots[i];
      if (i < base->slot_ratios.size()) slot.ratio = base->slot_ratios[i];
      if (slot.value) slot.column = i == 0 ? base->column : (extra < base->extra.size() ? base->extra[extra++] : -1);
      line.slots.push_back(slot);
    }
    return true;
  }
  if (body_.key < 0 || body_.track_id != track_id || held_.count(body_.key) == 0 || held_.at(body_.key).strikes) return false;
  line.track_id = track_id;
  line.shifted = body_.shifted;
  line.first_column = body_.first_column;
  line.keys = {{body_.key, body_.note, body_.ratio}};
  // The body sounds lowest first, in the columns found for it.
  std::vector<size_t> order;
  for (size_t i = 0; i < body_.slots.size(); i++) {
    if (body_.slots[i]) order.push_back(i);
  }
  std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return body_.slots[a]->value < body_.slots[b]->value; });
  line.slots.assign(body_.slots.size(), Slot());
  for (size_t i = 0; i < body_.slots.size(); i++) {
    if (const auto & slot = body_.slots[i]) line.slots[i] = {slot->value, -1, slot->ratio};
  }
  for (size_t i = 0; i < order.size() && i < body_.columns.size(); i++) line.slots[order[i]].column = body_.columns[i];
  return true;
}

// A key pressed while one of its kind is held: its notes are not struck, the sounding ones glide to its chord.
bool ChordPlayer::hammerOn(int key, int track_id, int first_column, int note, std::optional<std::size_t> ratio, bool root_only, bool shifted) {
  shifted = shifted && widthOf(track_id) >= chords::kTenorWidth;
  Line & line = root_only ? bass_line_ : chord_line_;
  if (line.back) {
    const LineKey target = *line.back;
    line.back.reset();
    if (line.active()) hammerTo(line, root_only, target);
  }
  if (!startLine(line, root_only, track_id, shifted)) return false;
  endAudition();
  Held h{track_id, -1};
  h.first_column = first_column;
  h.root = root_only;
  h.shifted = root_only && line.shifted;
  h.silent = h.shifted;
  h.note = note;
  h.ratio = ratio;
  h.order = next_order_++;
  held_[key] = h;
  line.keys.push_back({key, note, ratio});
  hammerTo(line, root_only, line.keys.back());
  return true;
}

// The slots take the notes of `target`: the ones that sound glide, one with nothing to sound ends, one with nothing sounding starts.
void ChordPlayer::hammerTo(Line & line, bool bass, const LineKey & target) {
  const Together together(*this);
  auto & song = controller_.getSong();
  auto tuning = tuningOf(line.track_id);
  if (!tuning) return;
  chords::ScaleChords scale(song.getScale(), *tuning, song.getKey());
  std::map<int, std::size_t> known;
  if (target.ratio) known[target.note] = *target.ratio;
  chords::Hammered result;
  std::vector<Ended> ended;
  if (bass) {
    markTopBass(line);
    if (line.shifted) {
      const auto levels = chords::shiftedBassLevels(scale, target.note, widthOf(line.track_id), known);
      if (levels.status == chords::Status::OK && !altoSupplies(line.track_id, levels.upper.back())) {
        ended = endChord(line.track_id);
        line.slots.resize(std::max(line.slots.size(), levels.upper.size())); // the closing note the Alto had
      }
    }
    result = chords::hammeredBass(scale, target.note, line.shifted, widthOf(line.track_id), known, line.slots.size());
  } else {
    const Held * root = lowestRoot(line.track_id);
    if (root && root->ratio) known[root->note] = *root->ratio;
    result = chords::hammeredChord(scale, root ? std::optional<int>(root->note) : std::nullopt, target.note, false, keyWidth(line.track_id, line.shifted), known, line.slots.size());
  }
  if (!result.ok) return;
  gatherDegree(line.track_id, scale, target.note, target.ratio);
  (bass ? sayBass(result.name) : sayChord(result.name));
  report(line.track_id, bass, target.ratio, result.name, result.columns);
  std::vector<std::optional<int>> sounding, aimed;
  for (size_t i = 0; i < line.slots.size(); i++) {
    sounding.push_back(line.slots[i].value);
    {
      const auto & aim = result.columns[i];
      aimed.push_back(aim ? std::optional<int>(aim->value) : std::nullopt);
    }
  }
  // Voice leading sends each note to the nearest of the new chord; otherwise every note moves as far as the root.
  const int shift = target.note - line.root.value_or(line.keys.front().note);
  line.root = target.note;
  // The Bass column of a Tenor's line is not its own: no note is placed there.
  const std::ptrdiff_t own = bass && line.shifted ? chords::kBassColumns : 0;
  auto moves = hammer::planTransition(sounding, aimed, own, voice_leading_, shift);
  // Every note of the line is recorded anew: a line of Tenors (chord keys without Shift, bass keys with it) replaces as a Tenor does.
  if (isStack(line.track_id) && line.track_id != listening_ && bass == line.shifted) {
    auto keep = bass ? altoTakenNow(line.track_id) : std::vector<int>();
    for (auto & slot : line.slots) if (slot.value) keep.push_back(slot.column);
    controller_.clearTakeTenor(line.track_id, keep);
  }
  auto ratioAt = [&](int value) -> std::optional<std::size_t> {
    for (const auto & aim : result.columns)
      if (aim && aim->value == value) return aim->ratio;
    return std::nullopt;
  };
  auto correctionAt = [&](int value) -> std::optional<double> {
    for (const auto & aim : result.columns) if (aim && aim->value == value) return correctionForRatio(line.track_id, aim->ratio);
    return std::nullopt;
  };
  std::vector<HammerPitch> pitches;
  for (size_t i = 0; i < moves.size(); ++i) {
    auto & slot = line.slots[i];
    if (moves[i].glides())
      pitches.push_back({slot.column, *moves[i].from, *moves[i].to, slot.ratio, ratioAt(*moves[i].to), &slot.motion});
  }
  const auto codes = hammerCodes(line.track_id, pitches);
  for (size_t i = 0; i < moves.size(); i++) {
    auto & slot = line.slots[i];
    const int to = moves[i].to.value_or(0);
    if (moves[i].glides()) {
      const int code = codes.at(hammerLeaf(line.track_id, slot.column));
      if (code >= 0) glideNote(line.track_id, slot.column, to, code, correctionAt(to));
      else playNote(line.track_id, slot.column, to, correctionAt(to));
      slot.value = moves[i].to;
      slot.ratio = ratioAt(to);
    } else if (moves[i].ends()) {
      stopNote(line.track_id, slot.column);
      slot = Slot();
    } else if (moves[i].starts()) {
      std::vector<int> taken;
      for (auto & other : line.slots) taken.push_back(other.column);
      int column = freeColumn(line.track_id, isStack(line.track_id) ? line.first_column + static_cast<int>(i) : line.first_column);
      while (std::find(taken.begin(), taken.end(), column) != taken.end()) column = freeColumn(line.track_id, column + voiceStep(line.track_id));
      playNote(line.track_id, column, to, correctionAt(to));
      slot.value = moves[i].to;
      slot.ratio = ratioAt(to);
      slot.column = column;
    }
  }
  recordEnds(line.track_id, ended);
}

// A release of a key of a line: the newest, while one before it is held, moves the notes back; the last ends them.
bool ChordPlayer::releaseLine(int key) {
  for (bool bass : {true, false}) {
    Line & line = bass ? bass_line_ : chord_line_;
    auto at = std::find_if(line.keys.begin(), line.keys.end(), [&](const LineKey & k) { return k.key == key; });
    if (at == line.keys.end()) continue;
    const bool newest = at == line.keys.end() - 1;
    line.keys.erase(at);
    held_.erase(key);
    if (line.keys.empty()) {
      for (auto & slot : line.slots) {
        if (slot.column < 0) continue;
        stopNote(line.track_id, slot.column);
      }
      if (!bass) {
        body_ = Body();
      }
      line = Line();
    } else {
      // It waits a moment: all the keys let go at once make no hammer-off.
      if (newest && !line.back) line.back_due = controller_.now() + hammer::kReleaseTogether;
      if (newest || line.back) line.back = line.keys.back();
    }
    return true;
  }
  return false;
}
