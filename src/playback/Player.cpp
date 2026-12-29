#include <cstdio>
#include "Player.h"
#include "CallbackStats.h"
#include "../util/RtAudit.h"
#include "../util/Retire.h"
#include "../audio/AudioAPI.h"
#include "../Controller.h"
#include "../util/Logger.h"
#include "../instruments/GenericInstrument.h"

#include "LogEvent.h"
#include "PlaybackEvent.h"
#include "RecordEvent.h"
#include "RecordingLatencyEvent.h"
#include "ThresholdRecordingTriggeredEvent.h"
#include "PlaybackControlEvent.h"
#include "AudioBlockEvent.h"
#include "VisualizationThread.h"

#include "../ambisonic/MixerFactory.h"
#include "../state/LeafTrackState.h"
#include "../state/InstrumentTrackState.h"
#include "../state/SampleTrackState.h"
#include "../model/NoteCoordinate.h"
#include "../model/Clip.h"

#include <algorithm>
#include <future>
#include <thread>
#include <cmath>
#include <fmt/format.h>

using namespace std;

namespace {
// A glide heard live takes its rate for as many rows as it needs to land; a recorded one is carried on by `G00` rows.
constexpr int kLiveGlideRows = 64;

// Self-contained (not TreeNode::decibelsToGain(), only reachable from
// TreeNode<Derived> subclasses - VoiceState/TrackState, neither of which
// Player is) - the same "each file keeps its own small dB helper"
// convention Controller.cpp's own dbToLinear() already uses for an
// identical reason.
float dbToLinear(float db) { return db > -100.0f ? powf(10.0f, db * 0.05f) : 0.0f; }

}

class EventLogger : public Logger {
 public:
  EventLogger(Controller * _controller) : controller(_controller) {}

  void log(std::string s) override {
    controller->postToUIFromAudioThread(LogEvent(std::move(s)));
  }

private:
 Controller * controller;
};

// A buffer's SongState, ready to render: the whole track tree is built here, not left to the first block (a
// plain lookup of a track's state, as an event makes, does not create one). Run by the thread that prepares
// states; `reader_slot` is that thread's way of reading the song's content.
static std::unique_ptr<SongState>
buildState(const Song & song, const ChannelConfiguration & config, const Controller::RenderBuffering & buffering, int block_frames, size_t reader_slot) {
  // A live engine: a clip that needs stretching waits for a thread that builds it, not the callback or a worker.
  ChannelConfiguration live_config = config;
  live_config.setAsyncSampleVariants(true);
  auto state = std::make_unique<SongState>(live_config);
  state->initialize(song, reader_slot);
  state->setBackgroundBusEffects(true);
  if (buffering.threads > 0 && block_frames > 0) {
    // The lead is a whole number of blocks: the tracks are rendered a block at a time.
    const int lead = (std::max(buffering.lead_frames, block_frames) + block_frames - 1) / block_frames * block_frames;
    state->setBuffered(true);
    state->setRenderAhead(lead);
    state->setRenderWorkers(buffering.threads);
  }
  auto content = song.readContent(reader_slot);
  for (auto & track : content->tracks->master->getChildren()) track->getState(*state, state->getSongStructure());
  return state;
}

// Takes a built state into the buffers that are live. Row navigation while the buffer had no state parked its
// target row (and how many such events contributed to it) in pending_positions_: applied now, with the
// position's edit count caught up to however many edits preceded it.
SongState &
Player::adoptState(const std::string & name, std::unique_ptr<SongState> state) {
  auto pending_it = pending_positions_.find(name);
  if (pending_it != pending_positions_.end()) {
    state->setPositionWithEditSeq(pending_it->second.row, pending_it->second.edit_seq);
    pending_positions_.erase(pending_it);
  }
  auto & ref = *state;
  live_states_.emplace(name, std::move(state));
  return ref;
}

SongState &
Player::stateFor(const string & name, const Song & song) {
  auto it = live_states_.find(name);
  if (it != live_states_.end()) return *it->second;
  return adoptState(name, buildState(song, channel_config_, controller_->getRenderBuffering(), block_frames_, 0));
}

// The loop's way of getting a buffer's state: built on the preparing thread, so a first use costs the audio
// thread nothing. Null while it is being built (the event waits; see deferred_events_).
SongState *
Player::readyState(const std::string & name, const Song & song) {
  auto it = live_states_.find(name);
  if (it != live_states_.end()) return it->second.get();
  if (!preparer_) return &stateFor(name, song);
  auto ticket_it = preparing_.find(name);
  if (ticket_it == preparing_.end()) {
    if (!directory_) return nullptr;
    auto entry = directory_->songs.find(name);
    if (entry == directory_->songs.end()) return nullptr;
    ticket_it = preparing_.emplace(name, ++next_ticket_).first;
    preparer_->request(ticket_it->second, [song_ref = entry->second, config = channel_config_, buffering = controller_->getRenderBuffering(), frames = block_frames_, delay = prepare_delay_ms_] {
      if (delay > 0) std::this_thread::sleep_for(std::chrono::milliseconds(delay));
      return buildState(*song_ref, config, buffering, frames, 1);
    });
  }
  auto built = preparer_->take(ticket_it->second);
  if (!built) return nullptr;
  preparing_.erase(ticket_it);
  return &adoptState(name, std::move(built));
}

void Player::reportRenderLateness(CallbackStats & stats, size_t block_frames) {
  CallbackStats::RenderReport report;
  size_t slot = 0;
  int lead_frames = 0;
  for (auto & [name, state] : live_states_) {
    lead_frames = std::max(lead_frames, state->getRenderAhead());
    report.late_chunks += state->lateChunks();
    report.late_recovered += state->lateRecovered();
    report.worker_overflows += state->workerOverflows();
    auto times = state->workerTimes();
    report.worker_chunks += times.chunks;
    report.worker_over_quarter_lead += times.turnaround_over_quarter_lead;
    report.worker_over_half_lead += times.turnaround_over_half_lead;
    report.worker_render_total_ns += times.render_total_ns;
    report.worker_render_max_ns = std::max(report.worker_render_max_ns, times.render_max_ns);
    report.worker_turnaround_max_ns = std::max(report.worker_turnaround_max_ns, times.turnaround_max_ns);
    report.realtime_tracks += state->realtimeTracksInBlock();
    report.realtime_total_ns += state->realtimeTotalNs();
    report.realtime_max_ns = std::max(report.realtime_max_ns, state->realtimeMaxNs());
    for (auto & [id, late] : state->latenessByTrack()) {
      if (late.holes || late.recovered) stats.setTrackLateness(slot++, id, late.holes, late.recovered);
    }
  }
  const auto rate = channel_config_.getAudioOutSampleRate();
  if (rate > 0) report.lead_ms = 1000.0 * lead_frames / rate;
  stats.setRenderReport(report);
  // How the workers got scheduled, once, as the audio thread's own is reported at start.
  if (!workers_described_) {
    for (auto & [name, state] : live_states_) {
      auto description = state->describeWorkers();
      if (description.empty()) continue;
      controller_->postToUIFromAudioThread(LogEvent(std::move(description)));
      workers_described_ = true;
      break;
    }
  }
  frames_since_late_report_ += static_cast<long>(block_frames);
  // Once in a while, never more than every few seconds of sound.
  if (report.late_chunks > late_chunks_reported_ && frames_since_late_report_ >= 5L * rate) {
    controller_->postToUIFromAudioThread(LogEvent(fmt::format(
        "Render workers were late {} time(s) (a gap in a track's sound; {} more were late but in time): raise --render-lead (now {} frames) or --render-threads",
        report.late_chunks - late_chunks_reported_, report.late_recovered, controller_->getRenderBuffering().lead_frames)));
    late_chunks_reported_ = report.late_chunks;
    frames_since_late_report_ = 0;
  }
}

void Player::refreshDirectory() { directory_ = controller_->acquireBufferDirectory(); }

namespace {
std::optional<double> liveCorrection(const just_intonation::ScaleCorrections & scale, int note, std::optional<double> explicit_cents) {
  const auto cents = explicit_cents ? explicit_cents : scale.forNote(note);
  return cents ? Note::quantizeTuningCorrection(*cents) : std::nullopt;
}
}

void
Player::startPreviewNote(const Track * instrument, Tuning tuning, int note_value, int velocity, double cents) {
  Note note(note_value, velocity);
  // Whatever was already occupying this slot gets its own natural
  // stopNote() release and moved into preview_voices_ to finish its own
  // tail, rather than just destroyed outright (a hard cut) or
  // fastRelease()'d (measured to leave an audible dropout for a
  // slow-attack instrument) - see preview_note_voice_'s own comment on
  // Player.h for the full reasoning/measurement.
  // live_note_counter_ stands in for a real NoteCoordinate's absolute_row
  // here too, same reasoning as the real live PLAY_NOTE case below (a
  // preview note has no authored position either).
  if (preview_note_voice_) {
    preview_note_voice_->stopNote();
    preview_voices_.push_back(std::move(preview_note_voice_));
  }
  preview_note_voice_ = instrument->playNote(channel_config_, SphericalPosition{}, SpatialMode::AUTO, tuning, static_cast<float>(std::exp2(cents / 1200.0)),
                                              note.getVelocityAsFloat(), note.getValue(), SendLevels{},
                                              NoteCoordinate(-1, live_note_counter_++, 0));
}

// The frames from now to the start of an event's note.
static int delayFrames(const PlaybackControlEvent & ev, const ChannelConfiguration & config) {
  return static_cast<int>(std::lround(ev.getStartDelay() * config.getAudioOutSampleRate()));
}

void
Player::handlePlaybackControlEvent(PlaybackControlEvent & ev) {
  refreshDirectory(); // also entered directly, not only from the loop
  switch (ev.getType()) {
  case PlaybackControlEvent::TERMINATE:
    terminate_ = true;
    return;

  case PlaybackControlEvent::MIXER_CHANGED:
    mixer_changed_ = true;
    return;

  case PlaybackControlEvent::SET_METRONOME:
    metronome_on_ = ev.getParameter1() != 0;
    return;

  case PlaybackControlEvent::SET_CAPTURE_DEVICE:
  case PlaybackControlEvent::SET_PLAYBACK_DEVICE: {
    if (!audio_) return;
    EventLogger logger(controller_);
    bool capture = ev.getType() == PlaybackControlEvent::SET_CAPTURE_DEVICE;
    // Controller refuses this up front, but a take can begin between that
    // check and this event; the stream in use must not be swapped.
    if (capture && (was_recording_ || was_threshold_armed_ || was_monitoring_)) {
      logger.log("Can't change the capture device while recording or monitoring");
      return;
    }
    auto & name = ev.getBufferName();
    bool ok = capture ? audio_->setCaptureDevice(name, logger) : audio_->setPlaybackDevice(name, logger);
    if (ok) {
      logger.log(string(capture ? "Capture" : "Playback") + " device: " + (name.empty() ? "system default" : name));
      devices_changed_ = true;
    }
  }
    return;

  case PlaybackControlEvent::PREVIEW_NOTE:
    {
      // buffer_name is repurposed to carry the instrument's own literal/
      // taxonomy name here (see PlaybackControlEvent.h's own doc comment)
      // - resolved the same two-step way GenericInstrument::prepare()
      // resolves an authored `from=` (literal name first, then taxonomy
      // path), deliberately with no default-instrument fallback: a name
      // that fails to resolve previews silence rather than substituting
      // the wrong sound.
      auto & provider = controller_->getInstrumentProvider();
      std::shared_ptr<Track> instrument = provider.tryGetByLiteralName(ev.getBufferName());
      if (!instrument) instrument = provider.resolvePath(ev.getBufferName());
      auto * song = songNamed(activeBufferName());
      const Tuning tuning = isKitPath(ev.getBufferName()) ? Tuning::PERCUSSION : song ? song->readContent()->scalars.tuning : Tuning::EDO31;
      if (instrument && song) {
        const auto content = song->readContent();
        const double cents = tuning == Tuning::PERCUSSION ? 0.0 : liveCorrection(content->scalars.scale_corrections, ev.getParameter1(), ev.getTuningCorrection()).value_or(0.0);
        startPreviewNote(instrument.get(), tuning, ev.getParameter1(), ev.getParameter2(), cents);
      }
    }
    return;

  case PlaybackControlEvent::PREVIEW_COLUMN_NOTE:
    {
      auto & provider = controller_->getInstrumentProvider();
      std::shared_ptr<Track> instrument = provider.tryGetByLiteralName(ev.getBufferName());
      if (!instrument) instrument = provider.resolvePath(ev.getBufferName());
      auto * song = songNamed(activeBufferName());
      if (!instrument || !song) return;
      // A note already in the column ends by its own release.
      if (auto it = preview_columns_.find(ev.getParameter3()); it != preview_columns_.end()) {
        it->second.voice->markReleased();
        it->second.voice->stopNote();
        if (!it->second.voice->isWaiting()) preview_voices_.push_back(std::move(it->second.voice));
        preview_columns_.erase(it);
      }
      Note note(ev.getParameter1(), ev.getParameter2());
      const auto content = song->readContent();
      const auto tuning = content->scalars.tuning;
      const double cents = liveCorrection(content->scalars.scale_corrections, note.getValue(), ev.getTuningCorrection()).value_or(0.0);
      auto voice = instrument->playNote(channel_config_, SphericalPosition{}, SpatialMode::AUTO, tuning, static_cast<float>(std::exp2(cents / 1200.0)),
                                        note.getVelocityAsFloat(), note.getValue(), SendLevels{}, NoteCoordinate(-1, live_note_counter_++, ev.getParameter3()));
      if (voice) {
        voice->setFramesToStart(delayFrames(ev, channel_config_));
        PreviewColumn column;
        voice->setPitchGlideBase(getFrequencyFor(tuning, note.getValue()), cents);
        column.voice = std::move(voice);
        column.tuning = tuning;
        column.instrument_name = ev.getBufferName();
        preview_columns_[ev.getParameter3()] = std::move(column);
      }
    }
    return;

  case PlaybackControlEvent::PREVIEW_COLUMN_GLIDE: {
    // Same voice-owned target, rate and landing boundary as a track's Gxx.
    std::string instrument_name = ev.getBufferName();
    if (auto it = preview_columns_.find(ev.getParameter1()); it != preview_columns_.end()) {
      auto & column = it->second;
      if (instrument_name.empty()) instrument_name = column.instrument_name;
      const int code = ev.getParameter3();
      auto * song = songNamed(activeBufferName());
      const int edo = edoStepsFor(column.tuning);
      const int row_samples = song ? channel_config_.getSampleInterval(song->readContent()->scalars.tempo) : 0;
      const double correction = song ? liveCorrection(song->readContent()->scalars.scale_corrections, ev.getParameter2(), ev.getTuningCorrection()).value_or(0.0) : 0.0;
      if (code > 0 && edo > 0 && row_samples > 0 &&
          column.voice->retargetPitchGlide(getFrequencyFor(column.tuning, ev.getParameter2()), correction, ev.getParameter2(),
                                          static_cast<double>(code) / 16.0 * 1200.0 / edo / row_samples,
                                          row_samples * kLiveGlideRows, code == 0xFF)) return;
    }
    // No held voice or it cannot bend: use the same ordinary note-on path.
    PlaybackControlEvent strike(PlaybackControlEvent::PREVIEW_COLUMN_NOTE, std::move(instrument_name), ev.getParameter2(),
                                constants::DEFAULT_NOTE_ON_VELOCITY, ev.getParameter1());
    if (auto correction = ev.getTuningCorrection()) strike.setTuningCorrection(*correction);
    handlePlaybackControlEvent(strike);
    return;
  }

  case PlaybackControlEvent::PREVIEW_COLUMN_STOP:
    if (auto it = preview_columns_.find(ev.getParameter1()); it != preview_columns_.end()) {
      it->second.voice->markReleased();
      it->second.voice->stopNote();
      if (!it->second.voice->isWaiting()) preview_voices_.push_back(std::move(it->second.voice));
      preview_columns_.erase(it);
    }
    return;

  case PlaybackControlEvent::PREVIEW_POOL_NOTE:
    {
      // OutlineView's own Song > Instruments row audition - unlike
      // PREVIEW_NOTE above, resolves the exact pool slot by index
      // (parameter1) rather than re-resolving a name, so a slot's own
      // generator overrides/custom Oscillator parameters sound exactly as
      // the song itself would play them, not the provider's generic entry
      // for whatever name that slot happens to be resolved `from`.
      auto * song = songNamed(activeBufferName());
      if (!song) return;
      auto content = song->readContent();
      auto instrument = content->tracks->pool->getByIndex(ev.getParameter1());
      if (instrument) {
        const double cents = liveCorrection(content->scalars.scale_corrections, ev.getParameter2(), ev.getTuningCorrection()).value_or(0.0);
        startPreviewNote(instrument, content->scalars.tuning, ev.getParameter2(), ev.getParameter3(), cents);
      }
    }
    return;

  case PlaybackControlEvent::PREVIEW_RHYTHM:
    // Retriggering (even the same name again) always restarts cleanly
    // from row 0. Whatever was still ringing from a previous rhythm
    // preview gets fastRelease()'d (same reasoning/fix as
    // preview_note_voice_'s own retrigger handling above - a hard cut
    // truncates mid-waveform, an audible click) and left right where it
    // is in preview_voices_ to finish its own tail - reclaimed the usual
    // way, by renderPreview()'s own isActive() check, once it actually
    // does. findRhythmPattern() misses silently (null) for an
    // unrecognized name, same as PREVIEW_NOTE's own unresolved-instrument
    // case - nothing left to schedule, not a crash.
    preview_rhythm_pattern_ = findRhythmPattern(ev.getBufferName());
    preview_rhythm_frame_ = 0;
    for (auto & voice : preview_voices_) voice->fastRelease();
    if (preview_rhythm_pattern_) {
      // The same "kit" a real PercussionTrack's own default kit resolves
      // to (InstrumentPool::prepare()'s own GenericInstrument) - a
      // throwaway instance reuses that exact literal/path/generic-default
      // fallback chain (GenericInstrument::prepare()) rather than
      // duplicating it here, and works even for a brand new buffer whose
      // own InstrumentPool was never prepare()'d at all.
      auto kit = make_unique<GenericInstrument>();
      kit->setFrom("kit");
      kit->prepare(controller_->getInstrumentProvider());
      preview_rhythm_instrument_ = std::move(kit);
    } else {
      preview_rhythm_instrument_.reset();
    }
    return;

  case PlaybackControlEvent::PREVIEW_STOP:
    // Universal stop - releases whichever kind of preview (or both) is
    // currently active, the same key (OutlineView's own 'a') for either.
    if (preview_note_voice_) preview_note_voice_->stopNote();
    preview_rhythm_pattern_ = nullptr;
    for (auto & voice : preview_voices_) voice->stopNote();
    for (auto & [column, sounding] : preview_columns_) {
      sounding.voice->markReleased();
      sounding.voice->stopNote();
      if (!sounding.voice->isWaiting()) preview_voices_.push_back(std::move(sounding.voice));
    }
    preview_columns_.clear();
    return;

  case PlaybackControlEvent::BUFFER_KILLED:
    // Drops this buffer's own live SongState, if it had one - also stops
    // it automatically if it happened to be the playing buffer, simply by
    // no longer existing to render at all, rather than needing a separate
    // STOP first. Also drops any still-pending row (see
    // pending_positions_'s own comment) - a killed buffer has no state
    // left to ever apply it to.
    if (auto preparing = preparing_.find(ev.getBufferName()); preparing != preparing_.end()) {
      if (preparer_) preparer_->forget(preparing->second);
      preparing_.erase(preparing);
    }
    if (auto killed = live_states_.extract(ev.getBufferName()); !killed.empty()) retire::later(std::move(killed.mapped())); // its workers are joined elsewhere
    pending_positions_.erase(ev.getBufferName());
    monitoring_.erase(ev.getBufferName());
    if (playing_buffer_name_ == ev.getBufferName()) playing_buffer_name_.clear();
    return;

  case PlaybackControlEvent::BUFFER_RENAMED:
    {
      // Rekeys (rather than drops and lazily recreates) so a still-live
      // SongState's voices/release tail survive the rename intact, the
      // same as any other buffer switch. A still-pending row (buffer never
      // made a sound yet) needs the same rekeying, or it'd silently apply
      // to nothing once a state is eventually created under the new name.
      auto it = live_states_.find(ev.getBufferName());
      if (it != live_states_.end()) {
	auto node = live_states_.extract(it);
	node.key() = ev.getNewBufferName();
	live_states_.insert(std::move(node));
      }
      auto pending_it = pending_positions_.find(ev.getBufferName());
      if (pending_it != pending_positions_.end()) {
	auto node = pending_positions_.extract(pending_it);
	node.key() = ev.getNewBufferName();
	pending_positions_.insert(std::move(node));
      }
      if (auto preparing = preparing_.find(ev.getBufferName()); preparing != preparing_.end()) {
        auto node = preparing_.extract(preparing);
        node.key() = ev.getNewBufferName();
        preparing_.insert(std::move(node));
      }
      auto monitoring_it = monitoring_.find(ev.getBufferName());
      if (monitoring_it != monitoring_.end()) {
	auto node = monitoring_.extract(monitoring_it);
	node.key() = ev.getNewBufferName();
	monitoring_.insert(std::move(node));
      }
      if (playing_buffer_name_ == ev.getBufferName()) playing_buffer_name_ = ev.getNewBufferName();
    }
    return;

  case PlaybackControlEvent::MOVE_POSITION:
  case PlaybackControlEvent::SET_POSITION:
    {
      // Deliberately never goes through stateFor() (unlike every other
      // event type below) - row navigation while stopped (see
      // PatternEditor's "Row navigation while stopped" comment) fires on
      // essentially every cursor keystroke in the pattern editor, for
      // whichever buffer is currently active, played or not. Letting that
      // lazily construct (and thus permanently register into
      // live_states_, rendered every block forever - see live_states_'s
      // own comment) a live SongState for a buffer that's never actually
      // made a sound would give every merely-scrolled-through buffer in a
      // session its own always-on send-bus processing - real waste on the
      // audio thread, and the opposite of the per-buffer editing/
      // playback-state plan's own stated intent. If this buffer already
      // has a live SongState (it's actually made sound before), update
      // its position directly, same as always; otherwise just remember
      // the target row in pending_positions_ - stateFor() applies it the
      // moment some later, genuinely sound-producing event actually
      // constructs the state.
      if (!songNamed(ev.getBufferName())) return;

      auto it = live_states_.find(ev.getBufferName());
      int base;
      if (it != live_states_.end()) {
	base = it->second->getAbsolutePosition();
      } else {
	auto pending_it = pending_positions_.find(ev.getBufferName());
	base = pending_it != pending_positions_.end() ? pending_it->second.row : 0;
      }

      // Mirrors Controller::moveEditPosition()/setEditPosition()'s own
      // clamp on the UI-thread side - both derive the same result
      // independently from the same (unclamped) delta_rows/absolute_row
      // rather than one side trusting a value computed by the other
      // across the thread boundary.
      int new_pos = Song::clampArrangementRow(ev.getType() == PlaybackControlEvent::MOVE_POSITION ? base + ev.getParameter1() : ev.getParameter1());

      if (it != live_states_.end()) {
	it->second->setPosition(new_pos);
      } else {
	// edit_seq counts this event too (see pending_positions_'s own
	// comment on Player.h), not just the row itself.
	auto & pending = pending_positions_[ev.getBufferName()];
	pending.row = new_pos;
	pending.edit_seq++;
      }
    }
    return;

  default:
    break;
  }

  // Every remaining event type targets one specific buffer - resolve its
  // Song and lazily get-or-create its own live SongState (see stateFor()'s
  // own comment) before dispatching on the actual action. A buffer that's
  // since been killed (a race between this event being pushed and it
  // actually being processed) simply has no Song to resolve any more -
  // drop the event rather than act on a buffer that no longer exists.
  auto * song_ptr = songNamed(ev.getBufferName());
  if (!song_ptr) return;
  auto & song = *song_ptr;
  auto * state_ptr = readyState(ev.getBufferName(), song);
  if (!state_ptr) {
    event_deferred_ = true;
    return;
  }
  auto & state = *state_ptr;

  switch (ev.getType()) {
  case PlaybackControlEvent::PLAY_NOTE:
  case PlaybackControlEvent::NOTE_PRESSURE:
    {
      auto track_id = ev.getParameter1();
      auto column = ev.getParameter2();
      auto midi_note = ev.getParameter3();
      auto midi_velocity = ev.getParameter4();

      auto content = song.readContent();
      auto track = content->tracks->master->getChildByInternalId(track_id);
      if (track && (track->getType() == TrackType::INSTRUMENT_CONTROL ||
		    track->getType() == TrackType::PERCUSSION_CONTROL
		    )) {
        const bool is_note_on = ev.getType() == PlaybackControlEvent::PLAY_NOTE;
        auto tuning = track->getType() == TrackType::PERCUSSION_CONTROL ? Tuning::PERCUSSION : content->scalars.tuning;
        Note note(midi_note, midi_velocity);

        // A live note has no authored row to build a real NoteCoordinate from -
        // live_note_counter_ (this Player's own, advanced once per live note-on)
        // stands in for absolute_row instead, so InstrumentVoice can still derive
        // a decorrelated start phase for it the same way a pattern note's real
        // coordinate does.
        // A note of a just scale sounds at its exact ratio, as it is written.
        NoteOverride note_override;
        note_override.live = true;
        if (is_note_on && tuning != Tuning::PERCUSSION) {
          // The correction a recorded note would be written with.
          if (auto written = liveCorrection(content->scalars.scale_corrections, note.getValue(), ev.getTuningCorrection())) {
            note_override.has_detune = true;
            note_override.detune_cents = static_cast<float>(*written);
          }
        }
        // A track that is not in the realtime set joins it, so the next note is not a lead late.
        if (is_note_on) state.noteLiveInput(track->getInternalId());
        NoteCoordinate coordinate(state.getSongStructure().getOrdinalFor(*track), is_note_on ? live_note_counter_++ : 0, column);
        float pressure = velocity::toFloat(midi_velocity);
        const int delay = delayFrames(ev, state.getChannelConfiguration());
        // On the track's own thread, with the pool it renders with: getInstrumentSource() is
        // the same per-render() resolution pattern notes use, so a live note
        // resolves its instrument exactly as a pattern note would.
        state.onTrack<InstrumentTrackState>(track->getInternalId(), &*content->tracks->pool,
                                            [=](InstrumentTrackState & track_state, const InstrumentPool * pool) {
                                              auto instrument = track_state.getInstrumentSource(*pool);
                                              if (!instrument) return;
                                              if (is_note_on)
                                                track_state.noteOn(column, *instrument, tuning, note.getVelocityAsFloat(), note.getValue(), coordinate, note_override, delay);
                                              else
                                                track_state.notePressure(column, pressure);
                                            });
      }
    }
    break;

    case PlaybackControlEvent::GLIDE_NOTE: {
      auto track_id = ev.getParameter1();
      auto column = ev.getParameter2();
      auto midi_note = ev.getParameter3();
      auto code = ev.getParameter4();
      auto midi_velocity = ev.getParameter5();
      auto content = song.readContent();
      auto track = content->tracks->master->getChildByInternalId(track_id);
      if (track && track->getType() == TrackType::INSTRUMENT_CONTROL) {
        auto tuning = content->scalars.tuning;
        Note note(midi_note, midi_velocity);
        NoteOverride note_override;
        note_override.live = true;
        if (auto written = liveCorrection(content->scalars.scale_corrections, note.getValue(), ev.getTuningCorrection())) {
          note_override.has_detune = true;
          note_override.detune_cents = static_cast<float>(*written);
        }
        NoteOverride glide = note_override;
        const int edo = edoStepsFor(tuning);
        const int row_samples = state.rowSamples();
        if (code > 0 && edo > 0 && row_samples > 0) {
          // The rate of a 0Gxx row, kept for the row the command would have had.
          glide.has_glide = true;
          glide.glide_cents_per_frame = static_cast<float>(code) / 16.0f * 1200.0f / static_cast<float>(edo) / static_cast<float>(row_samples);
          // Held until it lands: a glide of several rows takes the rate for as long as it needs.
          glide.glide_frames = row_samples * kLiveGlideRows;
          glide.glide_instant = code == 0xFF;
        }
        state.noteLiveInput(track->getInternalId());
        NoteCoordinate coordinate(state.getSongStructure().getOrdinalFor(*track), live_note_counter_++, column);
        state.onTrack<InstrumentTrackState>(track->getInternalId(), &*content->tracks->pool,
                                            [=](InstrumentTrackState & track_state, const InstrumentPool * pool) {
                                              if (glide.has_glide && track_state.glideNote(column, tuning, note.getValue(), glide)) return;
                                              auto instrument = track_state.getInstrumentSource(*pool);
                                              if (!instrument) return;
                                              track_state.noteOn(column, *instrument, tuning, note.getVelocityAsFloat(), note.getValue(), coordinate, note_override);
                                            });
      }
    } break;

  case PlaybackControlEvent::QUEUE_LAUNCH:
    state.queueLaunch(ev.getParameter1(), ev.getParameter2(), ev.getParameter3());
    break;

  case PlaybackControlEvent::QUEUE_SCENE_CHANGE:
    state.queueSceneChange(ev.getParameter1(), {ev.getParameter2() / 100, ev.getParameter2() % 100}, (ev.getParameter3() & 1) != 0, (ev.getParameter3() & 2) != 0, ev.getParameter4(), ev.getParameter5() - 1);
    break;

  case PlaybackControlEvent::SET_PERFORMANCE:
    state.setPerformance(ev.getParameter1(), static_cast<PerformanceEffect>(ev.getParameter2()), ev.getParameter3());
    break;

  case PlaybackControlEvent::SHIFT_LIVE_POSITION:
    state.shiftLive(ev.getParameter1(), ev.getParameter2());
    break;

  case PlaybackControlEvent::BATCH_BEGIN:
  case PlaybackControlEvent::BATCH_END:
    break; // handled by handleQueuedEvent()

  case PlaybackControlEvent::SILENCE_LIVE:
    state.silenceLive(ev.getParameter1());
    break;

  case PlaybackControlEvent::PLAY:
    // Demotes whatever was previously the playing buffer (if a different
    // one) to audition-only rather than tearing it down - its own
    // SongState simply stops advancing its pattern position/scheduling
    // new notes (mirroring the STOP case below), exactly like
    // SongState::renderBlock()'s own isPlaying()-gated block already does
    // for any stopped buffer, so a release tail or held note there keeps
    // sounding uninterrupted, still rendered every block down in play()
    // below.
    if (!playing_buffer_name_.empty() && playing_buffer_name_ != ev.getBufferName()) {
      auto old_it = live_states_.find(playing_buffer_name_);
      if (old_it != live_states_.end()) {
        old_it->second->setIsPlaying(false);
        old_it->second->silenceLive(-1);
      }
    }
    playing_buffer_name_ = ev.getBufferName();
    state.setIsPlaying(true);
    break;

  case PlaybackControlEvent::STOP:
    if (playing_buffer_name_ == ev.getBufferName()) playing_buffer_name_.clear();
    state.setIsPlaying(false);
    // Only a pause: launched clips, queued changes and taken-over tracks
    // all stay, and play resumes them where they were.
    break;

  case PlaybackControlEvent::CLEAR_VOICES:
    state.retireTrackState(ev.getParameter1());
    break;

  case PlaybackControlEvent::STOP_NOTE: {
    auto column = ev.getParameter2();
    state.onTrack<InstrumentTrackState>(ev.getParameter1(), [=](InstrumentTrackState & t) { t.noteOff(column); });
  } break;

  case PlaybackControlEvent::STOP_ALL_NOTES:
    {
      // stopAllVoices()'s own whole-track natural release, for a caller
      // (Launchpad Live View's "stop this track") with no single
      // column to target the way STOP_NOTE above has - dynamic_cast to the
      // shared LeafTrackState base, not InstrumentTrackState, since Live
      // view's "stop this track" reaches a SampleTrack's own clip the same
      // uniform way it reaches every other track type.
      state.onTrack<LeafTrackState>(ev.getParameter1(), [](LeafTrackState & t) { t.stopAllVoices(); });
    }
    break;

  case PlaybackControlEvent::CHANNEL_PRESSURE:
    {
    float pressure = ev.getParameter2() / 127.0f;
    state.onTrack<InstrumentTrackState>(ev.getParameter1(), [=](InstrumentTrackState & t) { t.applyRealChannelPressure(pressure); });
    }
    break;

  case PlaybackControlEvent::SET_RECORDING_MUTE:
    state.setRecordingMuted(ev.getParameter1() != 0);
    break;

  // SET_TRACK_MUTED/SOLO/SEND_A/SEND_B/SEND_MAIN/AZIMUTH all dynamic_cast to
  // the shared LeafTrackState base, not InstrumentTrackState - every leaf
  // track type (a SampleTrack included) has its own mute/solo/sends/pan,
  // resolved from the model-layer LeafTrack the same uniform way regardless
  // of what actually produces its voices (see Controller.cpp's own
  // asLeafTrack()).
  case PlaybackControlEvent::SET_TRACK_MUTED:
    {
    bool on = ev.getParameter2() != 0;
    state.onTrack<LeafTrackState>(ev.getParameter1(), [=](LeafTrackState & t) { t.setMuted(on); });
    }
    break;

  case PlaybackControlEvent::SET_TRACK_SOLO:
    {
    bool on = ev.getParameter2() != 0;
    state.onTrack<LeafTrackState>(ev.getParameter1(), [=](LeafTrackState & t) { t.setSolo(on); });
    }
    break;

    case PlaybackControlEvent::SET_REALTIME_TRACK:
      state.wantRealtimeTrack(ev.getParameter1(), ev.getParameter2() != 0);
      break;

    case PlaybackControlEvent::SET_TRACK_MONITORING: {
      auto & tracks = monitoring_[ev.getBufferName()];
      if (ev.getParameter2() != 0) {
        tracks.insert(ev.getParameter1());
      } else {
        tracks.erase(ev.getParameter1());
        state.onTrack<SampleTrackState>(ev.getParameter1(), [](SampleTrackState & t) { t.stopMonitoring(); });
      }
    }
    break;

  // The master has no state node of its own; its sends are the song's
  // own levels (SongState::setMasterSendMain()'s comment).
  case PlaybackControlEvent::SET_TRACK_SEND_A:
    {
      if (ev.getParameter1() == song.readContent()->tracks->master->getInternalId()) {
        state.setMasterSendA(ev.getParameter2() / 1000.0f);
        break;
      }
      float level = ev.getParameter2() / 1000.0f;
      state.onTrack<LeafTrackState>(ev.getParameter1(), [=](LeafTrackState & t) { t.setSendA(level); });
    }
    break;

  case PlaybackControlEvent::SET_TRACK_SEND_B:
    {
      if (ev.getParameter1() == song.readContent()->tracks->master->getInternalId()) {
        state.setMasterSendB(ev.getParameter2() / 1000.0f);
        break;
      }
      float level = ev.getParameter2() / 1000.0f;
      state.onTrack<LeafTrackState>(ev.getParameter1(), [=](LeafTrackState & t) { t.setSendB(level); });
    }
    break;

  case PlaybackControlEvent::SET_TRACK_SEND_MAIN:
    {
      if (ev.getParameter1() == song.readContent()->tracks->master->getInternalId()) {
        state.setMasterSendMain(ev.getParameter2() / 1000.0f);
        break;
      }
      float level = ev.getParameter2() / 1000.0f;
      state.onTrack<LeafTrackState>(ev.getParameter1(), [=](LeafTrackState & t) { t.setSendMain(level); });
    }
    break;

  case PlaybackControlEvent::SET_TRACK_AZIMUTH:
    {
    float degrees = ev.getParameter2() / 10.0f;
    state.onTrack<LeafTrackState>(ev.getParameter1(), [=](LeafTrackState & t) { t.setAzimuth(degrees); });
    }
    break;

    case PlaybackControlEvent::SET_TRACK_ELEVATION: {
      float degrees = ev.getParameter2() / 10.0f;
      state.onTrack<LeafTrackState>(ev.getParameter1(), [=](LeafTrackState & t) { t.setElevation(degrees); });
    } break;

    case PlaybackControlEvent::SET_TRACK_DISTANCE: {
      float meters = ev.getParameter2() / 1000.0f;
      state.onTrack<LeafTrackState>(ev.getParameter1(), [=](LeafTrackState & t) { t.setDistance(meters); });
    } break;

  // parameter2 is the target in tenths of a dB, parameter3 a duration in
  // milliseconds (Controller::glideTrackSendA()/etc.'s own fixed-point
  // encoding - see PlaybackControlEvent.h's own comment on why dB, not
  // linear gain, this time) - the duration converted to frames here via
  // this buffer's own real sample rate, since LeafTrackState::
  // glideSendA()/etc. (and the ValueRamp underneath) only ever deal in
  // frame counts, not wall-clock time.
  case PlaybackControlEvent::GLIDE_TRACK_SEND_A:
    {
    int frames = static_cast<int>(std::lround((ev.getParameter3() / 1000.0f) * state.getChannelConfiguration().getAudioOutSampleRate()));
    float target = ev.getParameter2() / 10.0f;
    state.onTrack<LeafTrackState>(ev.getParameter1(), [=](LeafTrackState & t) { t.glideSendA(target, frames); });
    }
    break;

  case PlaybackControlEvent::GLIDE_TRACK_SEND_B:
    {
    int frames = static_cast<int>(std::lround((ev.getParameter3() / 1000.0f) * state.getChannelConfiguration().getAudioOutSampleRate()));
    float target = ev.getParameter2() / 10.0f;
    state.onTrack<LeafTrackState>(ev.getParameter1(), [=](LeafTrackState & t) { t.glideSendB(target, frames); });
    }
    break;

  case PlaybackControlEvent::GLIDE_TRACK_SEND_MAIN:
    {
    int frames = static_cast<int>(std::lround((ev.getParameter3() / 1000.0f) * state.getChannelConfiguration().getAudioOutSampleRate()));
    float target = ev.getParameter2() / 10.0f;
    state.onTrack<LeafTrackState>(ev.getParameter1(), [=](LeafTrackState & t) { t.glideSendMain(target, frames); });
    }
    break;

  case PlaybackControlEvent::GLIDE_TRACK_AZIMUTH:
    {
    int frames = static_cast<int>(std::lround((ev.getParameter3() / 1000.0f) * state.getChannelConfiguration().getAudioOutSampleRate()));
    float target = ev.getParameter2() / 10.0f;
    state.onTrack<LeafTrackState>(ev.getParameter1(), [=](LeafTrackState & t) { t.glideAzimuth(target, frames); });
    }
    break;

  default:
    break; // TERMINATE/MIXER_CHANGED/BUFFER_KILLED/BUFFER_RENAMED/PREVIEW_* handled above
  }
}

void
Player::pushMonitoredInput(const AudioBuffer & data, int block_frames) {
  if (data.numberOfFrames() <= 0) return;
  auto block = static_cast<size_t>(block_frames);
  if (monitor_fifo_.capacity() < 8 * block) monitor_fifo_.setCapacity(8 * block);
  monitor_fifo_.push(data.getChannelData(0), static_cast<size_t>(data.numberOfFrames()));
  // A couple of blocks of slack absorb capture/playback jitter; any more
  // is audible latency, so the oldest input is dropped.
  monitor_fifo_.trimTo(2 * block);
}

void
Player::feedMonitoredInput(SongState * active_state, const std::string & active_buffer_name, int block_frames) {
  monitor_block_.resize(static_cast<size_t>(block_frames));
  for (auto & [ name, tracks ] : monitoring_) {
    if (tracks.empty()) continue;
    if (name == active_buffer_name) {
      if (!active_state) continue;
      // One block of input, shared by every monitoring track.
      monitor_fifo_.pull(monitor_block_.data(), monitor_block_.size());
      for (auto track_id : tracks) {
        // On the callback the input is as live as the track; a worker has its own copy,
        // appended to the track's stream when its chunk is rendered.
        const bool live = active_state->isRealtimeTrackNow(track_id);
        if (active_state->runsInCallback(track_id)) {
          active_state->onTrack<SampleTrackState>(track_id, [this, live](SampleTrackState & t) { t.setMonitorInput(monitor_block_.data(), static_cast<int>(monitor_block_.size()), live); });
        } else {
          active_state->onTrack<SampleTrackState>(track_id, [block = monitor_block_](SampleTrackState & t) { t.setMonitorInput(block.data(), static_cast<int>(block.size())); });
        }
      }
    } else {
      // Only the active buffer hears the input; another buffer's tracks
      // fade out until it's active again.
      auto state_it = live_states_.find(name);
      if (state_it == live_states_.end()) continue;
      for (auto track_id : tracks) state_it->second->onTrack<SampleTrackState>(track_id, [](SampleTrackState & t) { t.stopMonitoring(); });
    }
  }
}

void Player::scheduleMetronome(const SongState & state, int frames) {
  if (!metronome_on_ || !state.isPlaying()) return;
  int interval = channel_config_.getSampleInterval(state.getTempo());
  if (interval <= 0) return;
  // A row starts at frame 0 when the position sits on a row boundary,
  // otherwise once the current row has played out.
  int row = state.getAbsolutePosition();
  int sample_pos = state.getSamplePos();
  int frame = 0;
  if (sample_pos > 0) {
    frame = interval - sample_pos;
    row++;
  }
  for (; frame < frames; frame += interval, row++) {
    auto bars = state.barsAt(row);
    auto in_bar = bars.rowInBar(row);
    if (in_bar % bars.beatRows() == 0) metronome_click_.addClick(frame, in_bar == 0);
  }
}

AudioBuffer
Player::renderMetronome(int frames) {
  bool active = metronome_click_.isActive();
  AudioBuffer data(active ? channel_config_.numberOfChannels() : 0, false, false, frames);
  if (!active) return data;
  data.zero();
  // Folds into W only, like any other mono source.
  metronome_click_.render(data.getChannelData(0), frames);
  return data;
}

AudioBuffer
Player::renderPreview(int frames) {
  refreshDirectory();
  vector<AudioBuffer> rendered;

  if (preview_note_voice_) {
    rendered.push_back(preview_note_voice_->render(frames));
    if (!preview_note_voice_->isActive()) preview_note_voice_.reset(); // release tail (if any) has fully finished
  }

  for (auto it = preview_columns_.begin(); it != preview_columns_.end(); ) {
    auto & column = it->second;
    const int wait = std::min(frames, column.voice->framesToStart());
    column.voice->setFramesToStart(column.voice->framesToStart() - wait);
    // A landing inside this callback must hold the target for its remainder.
    // Assemble the chunks at their real offsets, including a delayed attack.
    std::vector<std::pair<int, AudioBuffer>> chunks;
    for (int pos = wait; pos < frames && column.voice->isActive();) {
      const int count = column.voice->pitchGlideChunkSize(frames - pos);
      column.voice->advanceOwnedPitchGlide(count);
      chunks.emplace_back(pos, column.voice->render(count));
      pos += count;
    }
    if (chunks.size() == 1 && wait == 0 && chunks.front().second.numberOfFrames() == frames) {
      rendered.push_back(std::move(chunks.front().second));
    } else if (!chunks.empty()) {
      AudioFlags metadata;
      bool has_main = false;
      for (auto & [pos, sound] : chunks) {
        metadata |= sound.metadata();
        has_main = has_main || sound.hasChannel(Channel::Main);
      }
      AudioBuffer block(has_main ? channel_config_.numberOfChannels() : 0, metadata, frames);
      block.zero();
      for (auto & [pos, sound] : chunks) block.assignNamed(sound, pos);
      rendered.push_back(std::move(block));
    }
    if (column.voice->isActive() || column.voice->isWaiting()) ++it;
    else it = preview_columns_.erase(it);
  }

  if (preview_rhythm_pattern_) {
    // Re-derived every block, not cached at PREVIEW_RHYTHM time - so a
    // live tempo change while a rhythm is previewing is reflected
    // immediately, the same as any other tempo-driven playback.
    auto * song = songNamed(activeBufferName());
    auto interval = song ? channel_config_.getSampleInterval(song->readContent()->scalars.tempo) : 0;
    auto loop_frames = interval * preview_rhythm_pattern_->length;
    if (loop_frames > 0 && preview_rhythm_instrument_) {
      for (auto & hit : preview_rhythm_pattern_->hits) {
        // The rhythm's own swing, not the song's: a preview sounds the same
        // in any song.
        auto hit_frame = static_cast<int>((static_cast<float>(hit.row) + swing::offsetRows(hit.row, preview_rhythm_pattern_->swing)) * static_cast<float>(interval)) % loop_frames;
        // How far ahead hit_frame is from the current loop position,
        // wrapping around the loop boundary - fires the moment that
        // distance is less than this block's own frame count,
        // correctly handling a hit whose scheduled frame is behind
        // preview_rhythm_frame_ in absolute terms but still ahead of
        // it once the loop wraps.
        auto ahead = (hit_frame - preview_rhythm_frame_ + loop_frames) % loop_frames;
        if (ahead < frames) {
          Note note(hit.note, hit.velocity);
          auto voice = preview_rhythm_instrument_->playNote(channel_config_, SphericalPosition{}, SpatialMode::AUTO, Tuning::PERCUSSION, 1.0f,
                                                            note.getVelocityAsFloat(), note.getValue(), SendLevels{},
                                                            NoteCoordinate(-1, live_note_counter_++, 0));
          if (voice) preview_voices_.push_back(std::move(voice)); // none when the kit is unresolved
        }
      }
      preview_rhythm_frame_ = (preview_rhythm_frame_ + frames) % loop_frames;
    }
  }

  for (auto it = preview_voices_.begin(); it != preview_voices_.end(); ) {
    rendered.push_back((*it)->render(frames));
    if ((*it)->isActive()) ++it;
    else it = preview_voices_.erase(it); // release tail (if any) has fully finished
  }

  bool has_main = false;
  AudioFlags metadata;
  for (auto & s : rendered) {
    has_main = has_main || s.hasChannel(Channel::Main);
    metadata |= s.metadata();
  }
  metadata.set(AudioFlag::Solo, false);
  AudioBuffer data(has_main ? channel_config_.numberOfChannels() : 0, metadata, frames);
  data.zero();
  for (auto & s : rendered) data.mixNamed(s);
  return data;
}

void Player::handleQueuedEvent(std::unique_ptr<PlaybackControlEvent> event) {
  if (!deferred_events_.empty() || !dispatchEvent(event)) deferred_events_.push_back(std::move(event));
}

bool Player::commitSceneBatch(const std::string & buffer) {
  if (batch_launches_.empty() && !batch_scene_ && !batch_play_) return true;
  if (auto * song = songNamed(buffer)) {
    auto * state = readyState(buffer, *song);
    if (!state) return false;
    if (batch_scene_) {
      const auto & ev = *batch_scene_;
      state->queueSceneChange(ev.getParameter1(), {ev.getParameter2() / 100, ev.getParameter2() % 100},
                              (ev.getParameter3() & 1) != 0, (ev.getParameter3() & 2) != 0,
                              ev.getParameter4(), ev.getParameter5() - 1);
    }
    for (const auto & launch : batch_launches_) state->queueLaunch(launch.track_id, launch.target, launch.seq);
    // PLAY targets this same buffer. Its state is already ready, so it
    // can start the transport here without entering the deferred queue.
    if (batch_play_) handlePlaybackControlEvent(*batch_play_);
  }
  batch_launches_.clear();
  batch_scene_.reset();
  batch_play_.reset();
  batch_committed_ = true;
  return true;
}

bool Player::dispatchEvent(std::unique_ptr<PlaybackControlEvent> & event) {
  const auto type = event->getType();
  if (type == PlaybackControlEvent::BATCH_BEGIN) {
    // ClipPlayer::launchScene sends one complete batch at a time. Batches do not nest.
    batch_buffer_ = event->getBufferName();
    return true;
  }
  if (type == PlaybackControlEvent::BATCH_END) {
    if (batch_buffer_ != event->getBufferName()) return true;
    if (!commitSceneBatch(batch_buffer_)) return false;
    batch_buffer_.clear();
    return true;
  }
  if (!batch_buffer_.empty() && batch_buffer_ == event->getBufferName()) {
    if (type == PlaybackControlEvent::QUEUE_LAUNCH) {
      batch_launches_.push_back({event->getParameter1(), event->getParameter2(), event->getParameter3()});
      return true;
    }
    if (type == PlaybackControlEvent::QUEUE_SCENE_CHANGE) {
      batch_scene_ = std::move(event);
      return true;
    }
    if (type == PlaybackControlEvent::PLAY) {
      batch_play_ = std::move(event);
      return true;
    }
  }
  event_deferred_ = false;
  handlePlaybackControlEvent(*event);
  return !event_deferred_;
}

void
Player::play(AudioAPI & audio) {
  EventLogger logger(controller_);

  auto & event_queue = controller_->getPlaybackEventQueue();

  audio_ = &audio;
  block_frames_ = static_cast<int>(audio.getFrameCount());
  CallbackStats callback_stats;
  // States are built on a thread of their own while the loop runs.
  preparer_ = std::make_unique<StatePreparer>(event_queue.notifier());
  struct PreparerScope {
    Player & player;
    ~PreparerScope() {
      player.preparer_.reset();
      player.preparing_.clear();
    }
  } preparer_scope{*this};
  // The block size is fixed (a switch to a device that needs another is refused), but the queue a device holds is its own.
  auto describeDeviceTiming = [&] {
    const auto rate = static_cast<double>(channel_config_.getAudioOutSampleRate());
    callback_stats.setPeriod(static_cast<double>(audio.getFrameCount()) / rate);
    callback_stats.setRingTime(static_cast<double>(audio.getBufferFrames()) / rate);
  };
  describeDeviceTiming();

  std::future<std::unique_ptr<Mixer>> pending_mixer;
  auto mixer = createMixer(controller_->getChannelConfiguration(), controller_->getMixerType(), controller_->getUseLegacyBinaural(), controller_->getHrtf());
  // No eager SongState construction here (unlike the single-global-state_
  // design this replaced) - every buffer's own live SongState is now
  // constructed lazily by stateFor(), the first time an event actually
  // targets it (see Player.h's own comment) - there's nothing to seed
  // before the first event/block, and live_states_ starts genuinely empty.

  // Pushes one playback snapshot per currently-live buffer - the
  // multi-buffer generalization of the single `createPlaybackEvent(*song,
  // state_)` push this replaced, called at the same two points that one
  // was (right after draining queued control events, and right after
  // rendering a block) so every live buffer's own row/pattern/voice-count
  // stays fresh at the same cadence it always did.
  auto pushSnapshots = [this]() {
    for (auto & [ name, state ] : live_states_) {
      auto * song_ptr = songNamed(name);
      if (!song_ptr) continue; // shouldn't happen - BUFFER_KILLED already drops the entry synchronously; defensive only
      // A snapshot that repeats the last one tells the UI nothing: a paused
      // song with nothing changing sends none.
      auto event = createPlaybackEvent(name, *song_ptr, *state);
      auto signature = event->getInfo().signature();
      auto & last = last_snapshot_signature_[name];
      if (last.second && last.first == signature) continue;
      last = { signature, true };
      controller_->postToUIFromAudioThread(std::move(*event));
    }
  };

  while ( !terminate_ ) {
    refreshDirectory();
    bool recording = controller_->isRecording();
    bool threshold_armed = controller_->isThresholdArmed();
    // Captured before either of the two individual edges below update
    // their own was_*_ flag, so this reflects last iteration's combined
    // state - the rising/falling edge check just past the capture-enable
    // loop needs this, not either flag's own edge alone (recording can
    // begin while already threshold-armed, or vice versa, without capture
    // itself ever having stopped in between).
    bool capture_was_needed = was_recording_ || was_threshold_armed_ || was_monitoring_;
    auto monitoring_it = monitoring_.find(activeBufferName());
    bool monitoring = monitoring_it != monitoring_.end() && !monitoring_it->second.empty();
    if (!monitoring) monitor_fifo_.clear();
    was_monitoring_ = monitoring;

    // Round-trip recording-latency measurement, exactly once per take -
    // right on the false -> true edge of `recording`, before anything has
    // actually been captured yet (capture's own poll events are still
    // disabled below at this exact point, so no RecordEvent for this take
    // can have reached the UI thread before the RecordingLatencyEvent
    // pushed here does - see UI::handleRecordEvent()'s own comment on why
    // that ordering matters). Only meaningful while the transport is also
    // genuinely playing (AudioAPI::getPlaybackDelayFrames()/
    // getCaptureDelayFrames()'s own doc comment) - checked directly off
    // whichever SongState this same audio thread already treats as "the
    // active buffer" a little further below, not Controller::
    // getPlaybackInfo() (a UI-thread-owned snapshot this thread has no
    // business reading without synchronization).
    if (recording && !was_recording_) {
      auto active_it = live_states_.find(activeBufferName());
      if (active_it != live_states_.end() && active_it->second->isPlaying()) {
	auto latency_frames = audio.getPlaybackDelayFrames() + audio.getCaptureDelayFrames();
        controller_->postToUIFromAudioThread(RecordingLatencyEvent(latency_frames));
      }
    }
    was_recording_ = recording;

    // Loudness-threshold-armed recording (Controller::isThresholdArmed(),
    // a SampleTrack's own Record Arm) - the same false->true/true->false
    // edge idiom as `recording` above. A fresh arm resets the pre-roll
    // ring buffer (an earlier, temporally-discontinuous arm cycle's own
    // leftover content must never bleed into a later one's own drain())
    // and clears the "already triggered this cycle" latch.
    if (threshold_armed && !was_threshold_armed_) {
      threshold_ring_buffer_.reset();
      threshold_triggered_this_arm_cycle_ = false;
    }
    was_threshold_armed_ = threshold_armed;

    // Capture is entirely poll()-driven below (audio.record() only ever
    // runs once its own descriptor actually reports ready), but unlike
    // playback, an ALSA capture stream never produces anything to poll
    // ready *on* until it's been explicitly started (snd_pcm_start(),
    // inside AlsaAudio::startRecording() - see record()'s own comment on
    // why capture can't auto-start just by accumulating reads). Without
    // this call, nothing would ever start it: record() itself calls
    // startRecording(), but record() is only ever reached after poll()
    // already says the capture descriptor is ready, which never happens
    // for a stream that was never started - so call it directly here, on
    // the rising edge, before capture's own descriptor is even enabled
    // for polling below.
    bool capture_needed = recording || threshold_armed || monitoring;
    if (capture_needed && !capture_was_needed) audio.startRecording();
    else if (!capture_needed && capture_was_needed) audio.stopRecording();

    auto ready = audio.wait(event_queue.notifier(), capture_needed, 1000);
    // A new mixer (a decoder, its filters) is built on another thread and swapped in at a block boundary.
    if (pending_mixer.valid() && pending_mixer.wait_for(std::chrono::seconds(0)) == std::future_status::ready) mixer = pending_mixer.get();
    if (mixer_changed_ && !pending_mixer.valid()) {
      mixer_changed_ = false;
      pending_mixer = std::async(std::launch::async, [config = controller_->getChannelConfiguration(), type = controller_->getMixerType(), legacy = controller_->getUseLegacyBinaural(), hrtf = controller_->getHrtf()] {
        return createMixer(config, type, legacy, hrtf);
      });
    }
    refreshDirectory(); // the UI publishes a buffer's entry before any event for it
    if (ready.woken || !deferred_events_.empty()) {
      // Control work before a block that is due is bounded: what does not fit in the budget waits one block
      // (the queue stays raised, so the next wait returns at once), in order. With no block due it all runs.
      const auto control_began = std::chrono::steady_clock::now();
      const auto budget = std::chrono::nanoseconds(callback_stats.periodNs() / kControlBudgetDivisor);
      batch_committed_ = false;
      auto overBudget = [&] {
        return ready.playback && (batch_committed_ || std::chrono::steady_clock::now() - control_began > budget);
      };
      processDeferred(overBudget);
      for (bool together = false; together || !overBudget();) {
        auto event = event_queue.tryPop();
        if (!event) break;
        together = event->moreFollows(); // a chord's notes start in one block
        handleQueuedEvent(std::move(event));
      }
      // The block about to be written is reported on after it; a snapshot now would only delay it.
      if (!ready.playback) pushSnapshots();
      callback_stats.noteControl(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - control_began).count());
      if (devices_changed_) {
        // What was just reported ready belongs to the old device.
        devices_changed_ = false;
        describeDeviceTiming();
        continue;
      }
    }
          if (ready.playback) {
            rt_audit::Scope audit;
            callback_stats.begin();
            // Every live buffer's own SongState renders and accumulates into
            // the same shared `mixer` this block - a single mixer->reset()
            // here, not one per renderBlock() call (reset_mixer=false below),
            // since a later buffer's own reset would otherwise wipe out an
            // earlier one's already-accumulated output (see SongState::
            // renderBlock()'s own comment on the reset_mixer parameter).
            mixer->reset();
	    if (live_states_.empty()) {
	      // No live buffer this block (nothing has ever made a sound yet,
	      // or every buffer that once did has since been killed) - still
	      // need to give the mixer *a* correctly frame-sized accumulate()
	      // call, or its own internal accumulator stays at whatever shape
	      // it last had (reset() only zeroes existing content, it never
	      // resizes - see e.g. AmbisonicStereoMixer::accumulate()'s own
	      // comment, which is what actually establishes the frame count).
	      // Left unaccumulated, encode() below would hand back a stale or
	      // (at true startup) zero-frame master - indistinguishable from
	      // AudioBlockEvent.h's own empty-buffer shutdown sentinel, which
	      // gets VisualizationThread to mistake this ordinary silent block
	      // for its own termination signal and stop consuming its queue
	      // for the rest of the process (confirmed - the exact bug
	      // SongState::renderBlock()'s own per-track accumulate() call
	      // already had to guard against unconditionally, for the
	      // identical reason, before any of this multi-buffer support
	      // existed).
	      mixer->accumulate(AudioBuffer(0, false, false, audio.getFrameCount()));
	    }

            // The active buffer renders *first*, straight into the same
            // shared `mixer` every other live buffer accumulates into for the
            // real, true combined signal below - but its own raw ambisonic
            // contribution is snapshotted right after, while it's still the
            // only thing accumulated into `mixer` so far, purely for
            // AudioBlockEvent's own "one buffer, every scope" contract (see
            // its own comment) - this never touches how the real signal
            // itself is computed. Structurally empty (but still correctly
            // frame-sized) when the active buffer has no live SongState at
            // all yet.
            const auto & active_buffer_name = activeBufferName();
            // Structurally empty (no channels, still frame-sized) until the
            // active buffer's mixer accumulated something - see Mixer::getRawBus().
            AudioBuffer active_raw_bus(0, false, false, audio.getFrameCount());
            AudioBuffer active_aux_a(0, false, false, audio.getFrameCount()), active_aux_b(0, false, false, audio.getFrameCount());
            auto active_it = live_states_.find(active_buffer_name);
	    feedMonitoredInput(active_it == live_states_.end() ? nullptr : active_it->second.get(), active_buffer_name, audio.getFrameCount());
	    if (active_it != live_states_.end()) {
              auto * active_song = songNamed(active_buffer_name);
              if (active_song) { // defensive only - see pushSnapshots()'s own comment
                scheduleMetronome(*active_it->second, audio.getFrameCount());
                active_it->second->renderBlock(audio.getFrameCount(), *active_song, *mixer, false);
                active_raw_bus = mixer->getRawBus();
                active_aux_a = active_it->second->getAuxASum();
		active_aux_b = active_it->second->getAuxBSum();
	      }
	    }

	    for (auto & [ name, state ] : live_states_) {
	      if (name == active_buffer_name) continue; // already rendered above
              auto * song_ptr = songNamed(name);
              if (!song_ptr) continue; // shouldn't happen - see pushSnapshots()'s own comment
	      state->renderBlock(audio.getFrameCount(), *song_ptr, *mixer, false);
	    }

	    // OutlineView's own Library audition path (not tied to any buffer,
	    // so it never goes through live_states_ above) - accumulates
	    // straight into the same shared mixer, right alongside every real
	    // buffer's own output. Always frame-count-correct even with
	    // nothing previewing (see renderPreview()'s own comment), so this
	    // is safe to call unconditionally.
	    mixer->accumulate(renderPreview(audio.getFrameCount()));
	    mixer->accumulate(renderMetronome(audio.getFrameCount()));

	    mixer->setLimiterEnabled(active_it == live_states_.end() || active_it->second->limiterEnabled());
	    auto master = mixer->encode();
            callback_stats.writeBegin();
            audio.play(master, logger);
            callback_stats.writeEnd();

            // Measured right after the write, when the playback queue is at
            // its fullest. The playback stream runs continuously (silence
            // included), so its depth is valid whether or not the transport
            // plays; capture's is valid whenever capture runs.
            if (!capture_needed) {
	      latency_frames_ = -1;
	      latency_nominal_ = false;
	    } else if (--latency_countdown_ <= 0) {
	      auto frame_count = static_cast<int>(audio.getFrameCount());
	      latency_countdown_ = std::max(1, kLatencyUpdateIntervalMs * channel_config_.getAudioOutSampleRate() / (1000 * std::max(1, frame_count)));
	      auto measured = audio.getPlaybackDelayFrames() + audio.getCaptureDelayFrames();
	      // Both queues report 0 only when neither could be measured -
	      // fall back to what they were configured for, two periods each.
	      latency_nominal_ = measured <= 0;
	      latency_frames_ = latency_nominal_ ? 4 * frame_count : measured;
	      if (monitoring) latency_frames_ += static_cast<int>(monitor_fifo_.size());
	    }

	    pushSnapshots();

            // Hand off to VisualizationThread - its own dedicated thread,
            // decoupled from both this real-time audio thread and the UI
            // thread (see VisualizationThread.h and AudioBlockEvent.h for
            // what each field means and why). master is moved, not copied
            // (it's already this block's own independently-owned AudioBuffer,
            // straight from mixer->encode() above, and VisualizationThread
            // only reads it as the empty-buffer shutdown sentinel now, not
            // for any real analysis); active_raw_bus/active_aux_a/
            // active_aux_b are moved too - each already an independently-
            // owned local computed fresh above, not a reference into any
            // mixer's or SongState's own persistent state.
            // Silent blocks only until the scopes have settled: after that they
            // would wake the visualization thread for nothing.
            bool silent = !active_raw_bus.hasChannel(Channel::Main) && !active_aux_a.hasChannel(Channel::Main) && !active_aux_b.hasChannel(Channel::Main);
            silent_frames_ = silent ? silent_frames_ + static_cast<long>(audio.getFrameCount()) : 0;
            if (silent_frames_ <= static_cast<long>(VisualizationThread::kSettleSeconds + 1) * channel_config_.getAudioOutSampleRate()) {
              controller_->getVisualizationQueue().push(make_unique<AudioBlockEvent>(
                  move(master), move(active_raw_bus), move(active_aux_a), move(active_aux_b)));
            }
            reportRenderLateness(callback_stats, audio.getFrameCount());
            callback_stats.end(audio.xrunCount(), audio.captureOverrunCount());
            if (callback_stats.playbackXrunThisBlock()) {
              auto diagnosis = callback_stats.describeXrun();
              if (!diagnosis.empty()) controller_->postToUIFromAudioThread(LogEvent(std::move(diagnosis)));
            }
          }
          if (ready.capture) {
            // Only reported while capture is wanted - checking again anyway
            // keeps this branch correct on its own, without relying on that
            // as the only guard.
            // Feeds SampleTrackState::setInputLoudness() (same-thread, this
            // audio thread owns both Player and live_states_) so the VU
            // meter shows real input level while armed-and-waiting or
            // actually recording, not just once a voice starts playing back.
            auto updateInputLoudness = [this](const AudioBuffer & data) {
              const auto & buffer_name = activeBufferName();
              auto state_it = live_states_.find(buffer_name);
	      if (state_it == live_states_.end()) return;
              state_it->second->onTrack<SampleTrackState>(controller_->getRecordingTrackId(), [rms = data.calculateMainRMS()](SampleTrackState & t) { t.setInputLoudness(rms); });
            };

            if (!recording && !threshold_armed && !monitoring) continue;
            callback_stats.captureBegin();
            auto data = audio.record(logger);
	    if (monitoring) pushMonitoredInput(data, audio.getFrameCount());
	    if (recording) {
	      updateInputLoudness(data);
              controller_->postToUIFromAudioThread(RecordEvent(data));
            } else if (threshold_armed) {
	      updateInputLoudness(data);
	      threshold_ring_buffer_.push(data);
	      if (!threshold_triggered_this_arm_cycle_ && dbToLinear(kThresholdRecordTriggerDB) <= data.calculateMainRMS()) {
		threshold_triggered_this_arm_cycle_ = true;
		auto preroll = threshold_ring_buffer_.drain();

		// Backdated row: the transport's own position right
		// now, minus the pre-roll's own span converted to rows -
		// resolved here, directly against this same audio thread's
		// own live SongState (Controller::getPlaybackInfo() is a
		// UI-thread-owned snapshot this thread has no business
		// reading, same reasoning as the latency measurement above),
		// never written directly into Controller (which owns this
		// position - see ThresholdRecordingTriggeredEvent's own
		// comment). Falls
		// back to row 0 if this buffer somehow has no live state
		// yet - can't happen in practice (armThresholdRecording()'s
		// own auto-start already gave it one), stays defensive
		// rather than assuming.
		int row = 0;
                auto state_it = live_states_.find(activeBufferName());
                if (state_it != live_states_.end()) {
                  // The position as heard: the take starts where the player was.
                  auto view = state_it->second->heardView();
                  auto preroll_rows = channel_config_.framesToRows(preroll.numberOfFrames(), view.tempo);
                  row = std::max(0, view.absolute_pos - preroll_rows);
                }
                controller_->postToUIFromAudioThread(ThresholdRecordingTriggeredEvent(
                    controller_->getRecordingTrackId(), std::move(preroll), row));
              }
	    }
            callback_stats.captureEnd(audio.captureOverrunCount());
          }
  }
}

std::unique_ptr<PlaybackEvent>
Player::createPlaybackEvent(const string & buffer_name, const Song & song, const SongState & state) {
  PlaybackInfo info;
  // The song as heard (a lead behind the sequencer with buffered tracks).
  auto view = state.heardView();
  info.setIsPlaying(view.playing);
  info.setOutSampleRate(state.getChannelConfiguration().getAudioOutSampleRate());
  info.setSampleInterval(state.getChannelConfiguration().getSampleInterval(view.tempo));
  info.setSamplePos(view.sample_pos);
  info.setAbsolutePos(view.absolute_pos);
  info.setPositionEditSeq(view.position_edit_seq);
  info.setLiveTracks(std::move(view.live_tracks));
  info.setLiveClock(view.live_clock);
  info.setLiveStartClock(view.live_start_clock);
  info.setLiveSeq(view.live_seq);
  info.setTempo(view.tempo);
  info.setRunningBars(view.running_bars);
  info.setSceneSeq(view.scene_seq);
  info.setSceneFollowSeq(view.scene_follow_seq);
  info.setSceneTempo(view.scene_tempo);
  info.setVoiceCount(state.getVoiceCount());
  info.setRoundTripLatency(latency_frames_, latency_nominal_);
  info.setAllocatedVoiceCount(state.getAllocatedVoiceCount());
  info.setGlobalPitchUnits(state.getGlobalPitchUnits());

  std::unordered_map<int, TrackInfo> effect_info;
  state.readTrackInfo(effect_info);
  effect_info[song.readContent()->tracks->master->getInternalId()] = TrackInfo(state.getMasterMeterValue() > 0.0f, state.takeMasterClipping(), state.getMasterMeterValue()).withFlags(state.takeMasterFlags());
  info.setTrackInfo(move(effect_info));

  std::unordered_map<int, std::vector<ActiveVoiceInfo> > active_voices;
  state.getAllActiveVoices(active_voices);
  info.setActiveVoices(move(active_voices));

  return make_unique<PlaybackEvent>(buffer_name, info);
}
