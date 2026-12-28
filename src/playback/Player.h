#ifndef _PLAYER_H_
#define _PLAYER_H_

#include "PlaybackControlEvent.h"
#include "PlaybackEvent.h"
#include "BufferDirectory.h"
#include "StatePreparer.h"
#include "../state/SongState.h"
#include "../state/VoiceState.h"
#include "../ambisonic/MixerType.h"
#include "../dsp/RecordingRingBuffer.h"
#include "../dsp/MonoFifo.h"
#include "../dsp/Metronome.h"
#include "../model/RhythmPatternLibrary.h"

#include <chrono>
#include <deque>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

class Controller;
class AudioAPI;
class Song;
class Instrument;
class Track;

class CallbackStats;

class Player {
 public:
  Player(ChannelConfiguration channel_config, Controller * controller)
    : channel_config_(channel_config), controller_(controller),
      threshold_ring_buffer_(static_cast<int>(kThresholdRingBufferSeconds * channel_config.getAudioOutSampleRate())),
      metronome_click_(channel_config.getAudioOutSampleRate()) { }

  void handlePlaybackControlEvent(PlaybackControlEvent & ev);

  // Tests: states built on a thread of their own, as play() does, with `delay_ms` added to each build (the
  // events that need one wait in deferred_events_, in order, and processDeferred() runs them once it is ready).
  void prepareStatesOffThreadForTest(Notifier & wake, int delay_ms) {
    prepare_delay_ms_ = delay_ms;
    preparer_ = std::make_unique<StatePreparer>(wake);
  }
  void queueEventForTest(std::unique_ptr<PlaybackControlEvent> event) { handleQueuedEvent(std::move(event)); }
  void processDeferredForTest() { processDeferred([] { return false; }); }
  template <typename Pause>
  void processDeferredForTest(Pause pause) { processDeferred(pause); }
  size_t deferredEventsForTest() const { return deferred_events_.size(); }
  void setPrepareDelayForTest(int delay_ms) { prepare_delay_ms_ = delay_ms; }

  // Test-only introspection - the actual real-time render loop (play())
  // never calls this. -1 when `name` has no live SongState (whether it's
  // never been touched or only has a pending_positions_ entry); otherwise
  // that state's own current absolute row.
  int getLiveStatePosition(const std::string & name) const {
    auto it = live_states_.find(name);
    return it == live_states_.end() ? -1 : it->second->getAbsolutePosition();
  }

  // Same shape as getLiveStatePosition() above, for that state's own
  // getPositionEditSeq() - what Controller::receivePlaybackSnapshot()
  // actually compares against its own per-buffer local_position_edit_seq_
  // to detect a stale snapshot (see Controller.h's own comment).
  int getLiveStatePositionEditSeq(const std::string & name) const {
    auto it = live_states_.find(name);
    return it == live_states_.end() ? -1 : it->second->getPositionEditSeq();
  }

  // Test-only, same "not used by play() itself" caveat as the two above -
  // lets a test drive a buffer's own live SongState through further
  // renderBlock() calls directly (voice release/reclaim needs real render
  // blocks to progress, not just the note-on/off event that starts it),
  // something neither getLiveStatePosition() nor getLiveStatePositionEditSeq()
  // exposes a way to do. nullptr when `name` has no live SongState yet.
  SongState * getLiveStateForTest(const std::string & name) {
    auto it = live_states_.find(name);
    return it == live_states_.end() ? nullptr : it->second.get();
  }

  // Test-only, same caveat as the others above - every voice
  // renderPreview() is currently carrying (preview_note_voice_, if any,
  // plus every entry in preview_voices_). What proves a retrigger
  // (PREVIEW_NOTE/PREVIEW_RHYTHM) actually lets the previous occupant
  // finish its own release tail instead of destroying it outright - see
  // preview_note_voice_'s own comment - without needing to tell an
  // audible click apart from a legitimately fast/percussive attack by
  // ear: right after a retrigger, before renderPreview() has run even
  // once, the old and new voice both still count.
  size_t getPreviewVoiceCountForTest() const {
    return preview_voices_.size() + preview_columns_.size() + (preview_note_voice_ ? 1 : 0);
  }

  // Test-only: how many notes this player has started in total, previews
  // included - tells when a preview hit actually fired, which a voice count
  // can't (voices also expire).
  int getStartedNoteCountForTest() const { return live_note_counter_; }

  void play(AudioAPI & audio);
  std::unique_ptr<PlaybackEvent> createPlaybackEvent(const std::string & buffer_name, const Song & song, const SongState & state);

  // OutlineView's own audition path - both a single Library-instrument
  // note (PlaybackControlEvent::PREVIEW_NOTE/PREVIEW_STOP) and a whole
  // looping Library rhythm pattern (PREVIEW_RHYTHM/PREVIEW_STOP) render
  // through here, combined into one buffer and mixed into the shared
  // Mixer every block by play()'s own poll loop, right alongside every
  // live buffer's own SongState (see that call site). Public, not private,
  // so a test can drive it directly the same way getLiveStateForTest()
  // lets a test drive a real buffer's SongState - play() itself is the
  // only other caller. Reclaims each voice once its release tail finishes
  // (VoiceState::isActive() false), the same as InstrumentTrackState::
  // clearFinishedVoices() does for a real track's own voices; returns a
  // zero-channel, correctly frame-sized AudioBuffer while nothing is
  // previewing, safe to Mixer::accumulate() unconditionally either way.
  AudioBuffer renderPreview(int frames);

  // Live input monitoring's two halves (see monitoring_): queues one
  // captured block, and hands one block of it to each monitoring
  // SampleTrack of the active buffer, fading out any other buffer's.
  // Public for the same reason as renderPreview().
  void pushMonitoredInput(const AudioBuffer & data, int block_frames);
  void feedMonitoredInput(SongState * active_state, const std::string & active_buffer_name, int block_frames);

private:
 // The open buffers as the UI last published them (Controller::acquireBufferDirectory()):
 // looked up here without a lock, stable until the next refreshDirectory().
 void refreshDirectory();
 Song * songNamed(const std::string & name) const { return directory_ ? directory_->find(name) : nullptr; }
 const std::string & activeBufferName() const { return directory_ ? directory_->active : empty_name_; }
 const BufferDirectory * directory_ = nullptr;
 std::string empty_name_;

 // One live SongState per buffer that's actually made sound (see the
 // per-buffer editing/playback-state plan's Part B) - not one per open
 // buffer (a buffer merely opened or switched to but never actually
 // played/auditioned/edited has no entry at all, see stateFor()'s own
 // comment), and no longer a single global one either. Every entry here
 // is rendered and accumulated into the shared Mixer every block,
 // unconditionally; only playing_buffer_name_ below says which one's own
 // pattern-scheduler is allowed to auto-advance. Kept alive for as long
 // as the buffer stays open (never torn down just because it stops being
 // active or playing - a release tail must keep sounding), dropped only
 // on BUFFER_KILLED.
 std::unordered_map<std::string, std::unique_ptr<SongState>> live_states_;
 // The last snapshot sent per buffer (signature, sent at all).
 std::unordered_map<std::string, std::pair<uint64_t, bool>> last_snapshot_signature_;
 // How long the active buffer has been silent by structure, see play().
 long silent_frames_ = 0;

 // Which live_states_ entry (empty when nothing is playing) actually has
 // its pattern position auto-advanced each block. A single name, not a
 // per-SongState flag each one carries independently - "at most one
 // playing buffer" is then true by construction (there's exactly one
 // name to compare against), not something that has to be kept
 // consistent across N separate flags (see the plan's own reasoning).
 std::string playing_buffer_name_;

 // Target row (and how many MOVE_POSITION/SET_POSITION events have
 // contributed to it) for a buffer that has no live_states_ entry yet -
 // see handlePlaybackControlEvent()'s own comment on why those two event
 // types deliberately never call stateFor(). Row navigation while
 // stopped is not a sound-producing event, so it must not be what gives
 // a buffer its permanent, forever-rendered SongState - the per-buffer
 // editing/playback-state plan's own stated intent, which this restores
 // (a real gap between that intent and what the code actually did, not
 // just a theoretical one - see MOVE_POSITION's own comment). Applied to
 // the real SongState the moment stateFor() actually constructs one for
 // this buffer (via some later, genuinely sound-producing event), so
 // "hit Play after moving the cursor around in a buffer that's never
 // made a sound yet" still starts from the right row. `edit_seq` counts
 // every such event while stateless, not just the latest one - stamped
 // onto the freshly-constructed SongState's own getPositionEditSeq()
 // (SongState::setPositionWithEditSeq(), not the plain setPosition() a
 // live buffer's own row navigation uses) so it starts already
 // reflecting every edit Controller's own per-buffer edit counter
 // (Controller::local_position_edit_seq_) already knows about, instead
 // of always resetting to 1 regardless of how many navigation events
 // actually preceded the buffer's first sound - confirmed as a real
 // regression (a buffer navigated many times before ever being played
 // showed a frozen playhead/info line once playback started, since
 // Controller's own edit counter had already run far ahead of the
 // freshly-built SongState's).
 struct PendingPosition {
   int row;
   int edit_seq; };
  std::unordered_map<std::string, PendingPosition> pending_positions_;
  // Prepare scene launches one event at a time. Only the end makes the
  // launch targets, settings and transport start visible to the sequencer.
  struct SceneLaunch {
    int track_id, target, seq;
  };
  std::string batch_buffer_;
  std::deque<SceneLaunch> batch_launches_;
  std::unique_ptr<PlaybackControlEvent> batch_scene_, batch_play_;
  bool batch_committed_ = false;
  void handleQueuedEvent(std::unique_ptr<PlaybackControlEvent> event);
  bool dispatchEvent(std::unique_ptr<PlaybackControlEvent> & event);
  bool commitSceneBatch(const std::string & buffer);
  // Work from the front in place. If the head still needs a state, the
  // rest remain behind it without visiting or copying the whole backlog.
  template <typename Pause>
  void processDeferred(const Pause & pause) {
    for (bool together = false; !deferred_events_.empty() && (together || !pause());) {
      together = deferred_events_.front()->moreFollows();
      if (!dispatchEvent(deferred_events_.front())) break;
      deferred_events_.pop_front();
    }
  }
  // Events that need a state still being built, in the order they came, and the buffers being built (the loop's
  // thread only). Only play() builds off-thread; handlePlaybackControlEvent() called directly builds in line.
  std::deque<std::unique_ptr<PlaybackControlEvent>> deferred_events_;
  std::unordered_map<std::string, uint64_t> preparing_; // buffer -> the ticket its state was asked for under
  uint64_t next_ticket_ = 0;
  int prepare_delay_ms_ = 0; // tests only
  bool event_deferred_ = false;
  std::unique_ptr<StatePreparer> preparer_;
  SongState * readyState(const std::string & name, const Song & song);
  SongState & adoptState(const std::string & name, std::unique_ptr<SongState> state);

  // Get-or-creates buffer `name`'s own live SongState against `song`,
  // constructing and initializing a fresh one the first time any event
  // ever actually targets this buffer - see PlaybackControlEvent::
  // getBufferName(). This is deliberately the *only* place a SongState
  // gets constructed: merely switching which buffer is active in the UI
  // never reaches Player at all any more (no event fires), and neither
  // does plain row navigation while stopped (MOVE_POSITION/SET_POSITION
  // deliberately bypass this - see handlePlaybackControlEvent()'s own
  // comment and pending_positions_ above), so a buffer that's been opened
  // and even scrolled through, but never actually played or auditioned,
  // stays with no live SongState at all, however many such buffers are
  // open.
  SongState & stateFor(const std::string & name, const Song & song);

  // Shared tail of PREVIEW_NOTE/PREVIEW_POOL_NOTE (PlaybackControlEvent.h)
  // - both resolve `instrument` differently (a name lookup vs. an exact
  // pool-slot Track) but otherwise start/retrigger preview_note_voice_
  // identically, including the fastRelease()-into-preview_voices_
  // retrigger handling preview_note_voice_'s own doc comment describes.
  void startPreviewNote(const Track * instrument, Tuning tuning, int note_value, int velocity, double cents);

  ChannelConfiguration channel_config_;
  // Totals the buffered tracks' late chunks over every live buffer into the
  // stats, and says so once in a while when there are new ones.
  void reportRenderLateness(CallbackStats & stats, size_t block_frames);
  uint64_t late_chunks_reported_ = 0;
  bool workers_described_ = false;
  long frames_since_late_report_ = 0;
  int block_frames_ = 0; // the device's callback size, once play() runs
  Controller * controller_;
  bool terminate_ = false;
  bool mixer_changed_ = false;
  // Set by play() for the duration of the loop, so handlePlaybackControlEvent()
  // can reach the device (SET_CAPTURE_DEVICE/SET_PLAYBACK_DEVICE).
  AudioAPI * audio_ = nullptr;
  // A device switch replaced poll descriptors; play() rebuilds its poll set.
  bool devices_changed_ = false;
  // play()'s own poll loop - the previous iteration's Controller::
  // isRecording(), compared against the current one to detect recording
  // actually engaging (see play()'s own comment on why this is where the
  // round-trip latency measurement happens, exactly once per take).
  bool was_recording_ = false;

  // Loudness-threshold-armed recording (Controller::isThresholdArmed()) -
  // audio-thread-only state, the same ownership boundary was_recording_/
  // the latency measurement above already established for this class's
  // own cross-thread concerns.
  static constexpr float kThresholdRingBufferSeconds = 0.5f;
  // -40dB: comfortably above a quiet room's own noise floor, comfortably
  // below a real, deliberate attack - a starting point tuned by ear, not
  // measured, the same "no manual/user-configurable constant yet" scope
  // the round-trip latency figure above already accepted for a comparable
  // concern (unlike that one, though, this is genuinely performance/
  // source-dependent, so a future per-song/per-take knob is a plausible
  // low-risk follow-up once this ships and gets used for real).
  static constexpr float kThresholdRecordTriggerDB = -40.0f;
  // Sized in the constructor's own initializer list (from the constructor
  // parameter, not channel_config_ - a plain in-class default here would
  // depend on channel_config_ already being constructed purely by
  // declaration-order accident, fragile against a future reordering of
  // this class's own members).
  RecordingRingBuffer threshold_ring_buffer_;
  // The previous iteration's Controller::isThresholdArmed(), same
  // false->true/true->false edge-detection idiom as was_recording_ above -
  // a fresh arm (false->true) resets threshold_ring_buffer_ so an earlier,
  // temporally-discontinuous arm cycle's own leftover content can never
  // bleed into a later one's own drain().
  bool was_threshold_armed_ = false;

  // Live input monitoring (SET_TRACK_MONITORING): per buffer, the
  // SampleTracks whose audio input should be heard. Capture runs while
  // the active buffer has any; each captured block goes through
  // monitor_fifo_ to the next playback block, which hands it to each of
  // those tracks (SampleTrackState::setMonitorInput()).
  std::unordered_map<std::string, std::unordered_set<int>> monitoring_;
  dsp::MonoFifo monitor_fifo_;
  std::vector<float> monitor_block_;
  // The previous iteration's "the active buffer monitors something" -
  // part of play()'s capture-enable edge, like was_recording_.
  bool was_monitoring_ = false;
  // SET_METRONOME: clicks on the active buffer's beats while it plays.
  bool metronome_on_ = false;
  dsp::Metronome metronome_click_;
  // Queues a click for each beat row the playing `state` starts within the
  // next `frames` frames.
  void scheduleMetronome(const SongState & state, int frames);
  AudioBuffer renderMetronome(int frames);

  // Live input's round-trip latency (PlaybackInfo::setRoundTripLatency()),
  // remeasured a few times a second while capture runs - often enough to
  // follow a real change, rarely enough that the figure shown doesn't
  // flicker with every block's own queue depth.
  static constexpr int kLatencyUpdateIntervalMs = 250;
  // Control work before a due block may take this share of the period (the rest waits one block).
  static constexpr int kControlBudgetDivisor = 4;
  int latency_frames_ = -1;
  bool latency_nominal_ = false;
  int latency_countdown_ = 0;
  // Latched true the instant this arm cycle's own trigger actually fires,
  // cleared on the next false->true edge above - without it, every
  // capture block still above threshold after the first one would fire
  // its own duplicate trigger, since Controller::isThresholdArmed() won't
  // actually flip false until the UI thread processes the resulting event
  // a few iterations later.
  bool threshold_triggered_this_arm_cycle_ = false;

  // Stands in for a live PLAY_NOTE's own NoteCoordinate absolute_row (see
  // handlePlaybackControlEvent()'s own comment) - a live note has no
  // authored song position to build a real one from. Deliberately
  // process-lifetime monotonic, never reset: live performance was never a
  // reproducibility target in the first place (see NoteCoordinate.h), so
  // this only needs to keep successive/simultaneous live notes decorrelated
  // from each other, not to reproduce any particular value run to run.
  int live_note_counter_ = 0;

  // OutlineView's own instrument-audition path - a single ad hoc
  // VoiceState with no owning Track/buffer at all, unlike every other
  // note-producing event, which always resolves through
  // stateFor()/live_states_ above. Retriggering (a fresh PREVIEW_NOTE
  // while one is already sounding) hands this slot's own previous
  // occupant its ordinary stopNote() (its own authored release, not
  // fastRelease()'s compressed ~10ms one) and moves it into
  // preview_voices_ below to finish its own tail - a hard cut (just
  // destroying the old VoiceState outright) truncates its waveform
  // mid-cycle, an audible click. fastRelease() was tried first here,
  // matching InstrumentTrackState::retriggerVoices()'s own same-identity
  // reclaim - but that mechanism exists to bound real polyphony under
  // rapid retriggering in an actual performance, a concern this
  // single-slot preview context doesn't share (a handful of fading
  // preview voices is a bounded, harmless cost, never real voice
  // pileup). Measured directly: for a slow-attack instrument (PadSynth's
  // own choir/pad presets, ~0.4-0.5s attack), forcing the old voice's
  // level to collapse in 10ms while the new voice's own attack is still
  // barely audible left a real ~85% RMS dip for the first several tens
  // of milliseconds after every retrigger - not a genuine sample-level
  // discontinuity, but a real, audible dropout, easily mistaken for a
  // click, especially auditioning several presets in quick succession.
  // Using the old voice's own (typically much longer) natural release
  // instead means it stays near full level right through the new voice's
  // attack ramp, closing the gap entirely - confirmed by the same
  // measurement showing no dip at all once the old voice's identity
  // differs from the new one (retriggerVoices()'s own stopNote() branch).
  std::unique_ptr<VoiceState> preview_note_voice_;

  // OutlineView's own rhythm-pattern (Library > Rhythms) preview path - a
  // pointer into RhythmPatternLibrary.h's own function-local static table
  // (valid for the life of the process, see getRhythmPatternLibrary()'s
  // own doc comment), null while nothing is previewing. Unlike
  // preview_note_voice_ above, a rhythm genuinely needs real, concurrent
  // polyphony (a kick and a hi-hat landing on the same step are two
  // simultaneous voices, not one replacing the other) and a real
  // scheduler advancing it block by block (renderPreview()'s own body) -
  // there is no per-buffer SongState to lean on here, since the rhythm
  // isn't attached to any song/track at all until "Add to Song" actually
  // creates one. Retriggering (a fresh PREVIEW_RHYTHM while one is
  // already sounding) gives every currently-sounding hit the same
  // fastRelease() treatment preview_note_voice_'s own retrigger does,
  // rather than clearing preview_voices_ outright - same reasoning, same
  // fix for the same click.
  const RhythmPatternTemplate * preview_rhythm_pattern_ = nullptr;
  // Resolved once, when PREVIEW_RHYTHM starts (handlePlaybackControlEvent()),
  // not re-resolved every block - the same "kit" a real PercussionTrack's
  // own default kit resolves to (InstrumentPool::prepare()'s own
  // GenericInstrument, literal/path lookup falling back to the provider's
  // generic default instrument), reused here via a throwaway
  // GenericInstrument rather than duplicating that fallback chain inline.
  // Null exactly when preview_rhythm_pattern_ is (both set together).
  std::shared_ptr<Instrument> preview_rhythm_instrument_;
  // Current position within preview_rhythm_pattern_'s own loop, in
  // frames at the active song's tempo (renderPreview() re-derives the
  // loop's total frame length from this every block, via
  // ChannelConfiguration::getSampleInterval() - cheap, and correctly
  // reacts to a live tempo change mid-preview rather than latching a
  // stale one). Always kept within [0, loop length) - meaningless while
  // preview_rhythm_pattern_ is null.
  int preview_rhythm_frame_ = 0;
  // Every voice past its own "the one addressable slot" role: every
  // currently-sounding (or releasing) hit from preview_rhythm_pattern_ -
  // see its own comment on why a rhythm needs real polyphony, unlike
  // preview_note_voice_ - plus, once retriggered/stopped, a former
  // preview_note_voice_ occupant finishing its own release tail. Nothing
  // here needs individual addressing any more, just to keep rendering
  // until VoiceState::isActive() goes false (renderPreview()'s own
  // render-then-reclaim loop, which already tolerates a plain mix of
  // "just started" and "already releasing" entries).
  std::vector<std::unique_ptr<VoiceState>> preview_voices_;
  // The voices of PREVIEW_COLUMN_NOTE, by column: a chord's notes each end alone. One that ends moves to preview_voices_ to finish its release.
  struct PreviewColumn {
    std::unique_ptr<VoiceState> voice;
    int note = 0;                 // the note it started at: a glide's target is in cents from it
    Tuning tuning = Tuning::EDO31;
    double correction_cents = 0.0; // the correction of the attack, not of its latest glide target
    double cents_per_frame = 0.0; // the glide's rate while frames_left lasts
    int frames_left = 0;
  };
  std::map<int, PreviewColumn> preview_columns_;
};

#endif
