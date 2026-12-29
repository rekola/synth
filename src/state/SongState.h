#ifndef _SONGSTATE_H_
#define _SONGSTATE_H_

#include "model/PitchGlideDuration.h"
#include "../util/Retire.h"
#include "../model/Song.h"
#include "../model/ArrangementOps.h"
#include "TrackState.h"
#include "TrackSummary.h"
#include "ControlQueue.h"
#include "../playback/RenderWorkers.h"
#include "../model/InstrumentTrack.h"
#include "InstrumentTrackState.h"
#include "SampleTrackState.h"
#include "TrackGraft.h"
#include "RenderContext.h"
#include "LiveTrackInfo.h"
#include "../model/NoteCoordinate.h"
#include "../ambisonic/Mixer.h"
#include "../bus/SendBusProcessor.h"
#include "../bus/BusEffectRegistry.h"
#include "MemoryParameterSource.h"
#include "../model/SongStructure.h"
#include "../util/RenderProfile.h"
#include "../util/constants.h"
#include "../playback/PerformanceEffect.h"
#include "../playback/TrackFifo.h"
#include "PerformanceAudio.h"

#include <chrono>
#include <algorithm>
#include <deque>
#include <cmath>
#include <functional>
#include <memory>
#include <optional>
#include <map>
#include <unordered_map>
#include <utility>
#include <unordered_set>

class SongState : public TrackState {
 public:
  // Where a block's time goes, for the benchmark; unset (no clock reads) otherwise.
  struct RenderPhaseTimes {
    int64_t tracks_ns = 0; // rendering every track and summing them
    int64_t bus_ns = 0;    // the send bus
  };
  void setPhaseTimes(RenderPhaseTimes * times) { phase_times_ = times; }

  explicit SongState(ChannelConfiguration channel_config) : TrackState(channel_config), render_context_(channel_config), send_bus_(channel_config) { }
  ~SongState() override { workers_.reset(); }

  // Load-time slot instantiation: for each of Song's two slots (Song.h's
  // getBusSlot()/getBusSlotKind(), placeholder-sample-rate instances that
  // exist only to own their own parameters), construct a *fresh*,
  // correctly-sample-rated BusEffect via the registry and round-trip the
  // Song slot's parameters into it through a MemoryParameterSource -
  // deviation-only storeParameters() writes only what differs from that
  // type's own construction defaults, and loadParameters() falls back to
  // the (identical, since both were built from the same registry factory)
  // construction default for anything not written, so the round-trip is
  // exact without needing per-type dispatch here. Installed into
  // send_bus_ via setSlotEffect() - setBusEffectKind() below is this same
  // installation, minus the parameter round-trip, invoked again later at
  // runtime instead of only here at load time.
  // The master track's own send levels (Track::getSends()) - Send Main
  // scales the dry mix, Send A/B the send bus's two returns; see
  // renderBlock().
  void setMasterSendMain(float linear) { master_sends_.main = linear; }
  void setMasterSendA(float linear) { master_sends_.a = linear; }
  void setMasterSendB(float linear) { master_sends_.b = linear; }

  // The master track's output level - the song's dry mix plus the send
  // bus's returns, after the master's own levels - measured on the
  // omnidirectional W channel like every track's (TrackInfo).
  float getMasterMeterValue() const { return master_meter_value_; }
  // Whether the master clipped in any block since this was last asked (a snapshot is taken every several blocks,
  // and a clip is one block's: see TrackState::snapshotTrackInfo()).
  bool takeMasterClipping() const {
    bool clipped = master_clipped_since_snapshot_;
    master_clipped_since_snapshot_ = false;
    return clipped;
  }
  // The flags of everything that sounded in any block since this was last asked: the union of every
  // track's, since each block's tracks are summed into one buffer that carries them (see AudioFlags).
  AudioFlags takeMasterFlags() const {
    AudioFlags flags = master_flags_since_snapshot_;
    master_flags_since_snapshot_ = {};
    return flags;
  }

  void initialize(const Song & song, size_t reader_slot = 0) {
    auto content_reader = song.readContent(reader_slot);
    auto & scalars = content_reader->scalars;
    tempo_ = scalars.tempo;
    synced_song_tempo_ = tempo_;
    arrangement_bars_ = ArrangementBars(scalars.time_signature, content_reader->arrangement.getSignatureChanges());
    running_bars_ = scalars.running_bars;
    launch_quantization_ = scalars.launch_quantization;
    limiter_ = scalars.limiter;
    swing_ = scalars.swing;
    auto & tracks = *content_reader->tracks;
    master_sends_ = tracks.master->getSends();
    globalOp([bpm = tempo_](RenderContext & c) { c.setBpm(bpm); });
    song_structure_ = SongStructure(*tracks.master);
    structure_tracks_generation_ = tracks.generation;
    song_structure_version_ = song.getMajorVersion();
    track_contexts_.clear();
    rebuildContextOwners(*content_reader);

    // Floor-reflection parameters (ChannelConfiguration.h) - pushed into
    // this already-constructed instance's own stored copy the same way
    // main.cpp's setAudioOutSampleRate()/setAmbisonicOrder() calls
    // finalize a fresh one, since every playNote() call already threads
    // a ChannelConfiguration all the way down to voice construction.
    auto & mutable_config = getMutableChannelConfiguration();
    mutable_config.setEarHeight(scalars.ear_height);
    mutable_config.setFloorReflectionEnabled(scalars.floor_reflection_enabled);
    mutable_config.setFloorReflectionStrength(scalars.floor_reflection_strength);
    mutable_config.setGroundAbsorption(scalars.ground_absorption);

    int real_sample_rate = getChannelConfiguration().getAudioOutSampleRate();
    float row_duration = getChannelConfiguration().getRowDuration(tempo_);

    for (int slot = 0; slot < 2; slot++) {
      auto & wanted = tracks.bus[slot];
      auto effect = wanted.effect->isEnabled() ? makeBusEffect(wanted, real_sample_rate) : nullBusEffect();
      effect->setRowDuration(row_duration);
      send_bus_.setSlotEffect(slot, std::move(effect));
      bus_slots_[static_cast<size_t>(slot)] = {wanted.effect->isEnabled() ? wanted.node : 0, wanted.node, wanted.revision, nullptr};
    }
  }

  // A tempo edit while playing: everything derived from the tempo is
  // refreshed - the row length, the tempo sample
  // tracks read, and the bus effects' tempo-synced times. The row already
  // in flight just ends sooner or later (samplesUntilNextRow()); a sample
  // clip already sounding keeps the stretch it was triggered with.
  void applyTempo(int bpm, int frame = 0) {
    if (bpm <= 0 || bpm == tempo_) return;
    tempo_ = bpm;
    forEachContext([&](RenderContext & c) { c.addBpmChange(frame, static_cast<float>(tempo_)); });
    auto row_duration = getChannelConfiguration().getRowDuration(tempo_);
    for (int slot = 0; slot < 2; slot++) send_bus_.getSlotEffect(slot).setRowDuration(row_duration);
  }

  // The engine: a bus effect that has to be made is made on another thread and
  // heard when it is there, a few blocks later. Otherwise at once (offline, tests).
  void setBackgroundBusEffects(bool on) { background_bus_effects_ = on; }

  // Tests: the effect that is running in a slot.
  const BusEffect & getSlotEffectForTest(int slot) const { return send_bus_.getSlotEffect(slot); }

 private:
  // What runs in a slot of the send bus, by the document node and revision it was last brought in line with.
  struct RunningBusSlot {
    uint64_t live_node = 0; // the node the running effect was made for; 0 for none
    uint64_t node = 0, revision = 0;
    struct Making {
      std::atomic<bool> ready{false};
      uint64_t node = 0;
      std::unique_ptr<BusEffect> effect;
    };
    std::shared_ptr<Making> making;
  };
  std::array<RunningBusSlot, 2> bus_slots_;
  bool background_bus_effects_ = false;

  // An effect as the song has it, able to run at `sample_rate`.
  static std::unique_ptr<BusEffect> makeBusEffect(const CompiledTracks::BusSlot & slot, int sample_rate) {
    auto effect = findBusEffectDescriptor(slot.kind).factory(sample_rate);
    MemoryParameterSource params;
    slot.effect->storeParameters(params);
    effect->loadParameters(params);
    effect->prepare();
    return effect;
  }
  std::unique_ptr<BusEffect> nullBusEffect() const { return std::make_unique<NullBusEffect>(getChannelConfiguration().getAudioOutSampleRate()); }

  void replaceBusEffect(int slot, std::unique_ptr<BusEffect> effect) {
    effect->setRowDuration(getChannelConfiguration().getRowDuration(tempo_));
    send_bus_.replaceSlotEffect(slot, std::move(effect));
  }

  // Brings the send bus in line with the song: other settings of the effect that runs are glided to, another
  // effect takes its place. Whatever changed the song (a knob, a preset, undo) is seen here.
  void updateBus(const CompiledTracks & tracks) {
    for (int slot = 0; slot < 2; slot++) {
      auto & wanted = tracks.bus[slot];
      auto & running = bus_slots_[static_cast<size_t>(slot)];
      if (running.making) {
        if (!running.making->ready.load(std::memory_order_acquire)) continue;
        auto made = std::move(running.making);
        running.making = nullptr;
        if (made->node == wanted.node && wanted.effect->isEnabled() && !made->effect->needsNewInstance(*wanted.effect)) {
          made->effect->copyParameters(*wanted.effect); // edited while it was being made
          replaceBusEffect(slot, std::move(made->effect));
          running = {wanted.node, wanted.node, wanted.revision, nullptr};
        } else {
          retire::later(std::move(made));
        }
      }
      if (running.node == wanted.node && running.revision == wanted.revision) continue;
      const bool audible = wanted.effect->isEnabled() && wanted.kind != BusEffectKind::None;
      if (audible && (running.live_node != wanted.node || send_bus_.getSlotEffect(slot).needsNewInstance(*wanted.effect))) {
        const int sample_rate = getChannelConfiguration().getAudioOutSampleRate();
        if (background_bus_effects_) {
          auto making = std::make_shared<typename RunningBusSlot::Making>();
          making->node = wanted.node;
          running.making = making;
          retire::elsewhere([making, wanted, sample_rate] {
            making->effect = makeBusEffect(wanted, sample_rate);
            making->ready.store(true, std::memory_order_release);
          });
          continue;
        }
        replaceBusEffect(slot, makeBusEffect(wanted, sample_rate));
        running.live_node = wanted.node;
      } else if (audible) {
        send_bus_.getSlotEffect(slot).copyParameters(*wanted.effect);
      } else if (running.live_node != 0) {
        replaceBusEffect(slot, nullBusEffect());
        running.live_node = 0;
      }
      running.node = wanted.node;
      running.revision = wanted.revision;
    }
  }

 public:
  // The row's 0Vxy or 0Txy, the last one where it has several, or null.
  static const Command * wobbleCommand(const Pattern & pattern, int row, bool tremolo) {
    const Command * found = nullptr;
    for (auto & command : pattern.getCommandsAt(row))
      if (command.isDefined() && command.isValid() && (tremolo ? command.isTremolo() : command.isVibrato())) found = &command;
    return found;
  }

  // One row of a vibrato or tremolo. Its cycle began on the first of the run of
  // rows that carry the command, which is read back from the pattern, so it
  // sounds the same wherever playing started.
  void scheduleWobble(const Pattern & pattern, int row, int track_id, int frame_offset, bool tremolo) {
    constexpr int kLongestRun = 1024, kSpeedRows = 16;
    int first = row;
    while (first > 0 && row - first < kLongestRun && wobbleCommand(pattern, first - 1, tremolo)) first--;
    int speed = 0, depth = 0, sixteenths = 0;
    for (int r = first; r <= row; r++) {
      const Command * command = wobbleCommand(pattern, r, tremolo);
      if (!command) return;
      if (command->getWobbleSpeed()) speed = command->getWobbleSpeed();
      if (command->getWobbleDepth()) depth = command->getWobbleDepth();
      if (r < row) sixteenths = (sixteenths + speed) % kSpeedRows;
    }
    const int row_samples = getChannelConfiguration().getSampleInterval(tempo_);
    if (speed == 0 || depth == 0 || row_samples <= 0) return;
    const float scale = tremolo ? kMaxTremoloDecibels / 15.0f : kMaxVibratoCents / 15.0f;
    contextFor(track_id).addPendingWobble(track_id, frame_offset,
                                          {tremolo, static_cast<float>(depth) * scale, static_cast<double>(sixteenths) / kSpeedRows,
                                           static_cast<double>(speed) / kSpeedRows / row_samples, row_samples});
  }

  // Every command at `pattern_row` of `pattern`, for `track_id`, starting
  // `frame_offset` frames into this block. Every column at the row is
  // processed, not just one - a row can carry more than one
  // concurrently-recordable command (Pattern::setCommand(row,
  // command_column, Command)'s own comment).
  // `breaks_only` applies nothing but a pattern break - for a track
  // Live View has taken over, whose arrangement automation doesn't
  // apply while the song's flow still does.
  // `edo_steps` is the song tuning's steps per octave, the unit of 0Uxx/0Dxx.
  void applyRowCommands(const Pattern & pattern, int pattern_row, int track_id, int frame_offset, bool breaks_only = false, int edo_steps = 0) {
    for (auto & command : pattern.getCommandsAt(pattern_row)) {
      if (!command.isDefined() || !command.isValid()) continue;
      if (breaks_only && !command.isPatternBreak()) continue;
      if (command.isTempoSet()) {
        continue; // applied before the row's other commands (rowTempo())
        } else if (command.isPatternBreak()) {
          pending_break_ = true;
          pending_break_row_ = command.getBreakRow();
        } else if (command.isRetrigger()) {
          scheduleRetrigger(track_id, frame_offset, command.getRetriggerIntervalTicks(), command.getRetriggerVolumeCode());
        } else if (command.isPitchSlide()) {
          // The whole amount ramps over this row, whatever the tick count.
          // 00 repeats the track's last amount, in this command's direction.
          int code = slideCode(command, last_slide_codes_[track_id]);
          int row_samples = getChannelConfiguration().getSampleInterval(tempo_);
          if (edo_steps > 0 && row_samples > 0 && code != 0) {
            float cents = static_cast<float>(code) / 16.0f * 1200.0f / static_cast<float>(edo_steps);
            contextFor(track_id).addPendingPitchSlide(track_id, frame_offset, cents, row_samples);
          }
        } else if (command.isVibrato() || command.isTremolo()) {
          scheduleWobble(pattern, pattern_row, track_id, frame_offset, command.isTremolo());
        } else if (command.isGlobalPitchSlide()) {
          // The song's pitch offset, in sixteenths of a step; rows of several
          // tracks add up.
          int code = slideCode(command, last_global_slide_code_);
          int row_samples = getChannelConfiguration().getSampleInterval(tempo_);
          if (row_samples > 0 && code != 0) forEachContext([&](RenderContext & c) { c.addGlobalPitchSlide(frame_offset, static_cast<double>(code), row_samples); });
        } else if (command.isPitchGlide()) {
          // The effect column's glide applies to every note column; the notes
          // carry the targets (NoteOverride::has_glide). A rate sets them all;
          // G00 repeats what each column last had (the track's own when it
          // had none). The track default (-1) goes first so a column's own
          // rate overrides it.
          int row_samples = getChannelConfiguration().getSampleInterval(tempo_);
          auto & memory = last_glide_codes_[track_id];
          if (command.getPitchGlideCode() > 0) {
            for (auto & entry : memory) entry.second = command.getPitchGlideCode();
            memory[-1] = command.getPitchGlideCode();
          }
          if (edo_steps > 0 && row_samples > 0) {
            for (auto & [column, code] : memory) {
              if (code <= 0) continue;
              float cents_per_row = static_cast<float>(code) / 16.0f * 1200.0f / static_cast<float>(edo_steps);
              contextFor(track_id).addPendingPitchGlide(track_id, frame_offset, column, cents_per_row / static_cast<float>(row_samples), row_samples, code == 0xFF);
            }
          }
        } else if (command.isOvertoneGlide()) {
          // As 0Gxx: the notes carry the targets (NoteOverride::
          // has_overtone_glide); a rate sets every column's, H00 repeats each
          // column's own (the track's when it had none).
          int row_samples = getChannelConfiguration().getSampleInterval(tempo_);
          auto & memory = last_overtone_codes_[track_id];
          if (command.getOvertoneGlideCode() > 0) {
            for (auto & entry : memory) entry.second = command.getOvertoneGlideCode();
            memory[-1] = command.getOvertoneGlideCode();
          }
          if (row_samples > 0) {
            for (auto & [column, code] : memory) {
              if (code <= 0) continue;
              contextFor(track_id).addPendingOvertoneGlide(track_id, frame_offset, column, overtoneSharePerFrame(code, row_samples), row_samples, code == 0xFF);
            }
          }
        } else if (command.isAzimuthSlide()) {
          scheduleAzimuthSlide(track_id, frame_offset, command.getAzimuthSlidePerTick());
        } else if (command.isExtentSet()) {
          queueControl(track_id, frame_offset, RenderContext::TrackControl::Kind::SET_EXTENT, command.getExtentSetMeters());
        } else if (command.isVolumeSet()) {
          // 0Lxx/0Pxx: an absolute set on this row's own frame, reaching voices already sounding.
          queueControl(track_id, frame_offset, RenderContext::TrackControl::Kind::SET_SEND_MAIN, command.getSendSetLinear());
        } else if (command.isAzimuthSet()) {
          queueControl(track_id, frame_offset, RenderContext::TrackControl::Kind::SET_AZIMUTH, command.getAzimuthSetDegrees());
        } else if (command.isVolumeGlide() || command.isSendAGlide() || command.isSendBGlide() || command.isAzimuthGlide()) {
          // YMxy/YAxy/YBxy/YZxy: a recorded fader press's own wall-clock glide, started at this row's frame.
          using Kind = RenderContext::TrackControl::Kind;
          int glide_frames = static_cast<int>(std::lround(command.getGlideDurationSeconds() * getChannelConfiguration().getAudioOutSampleRate()));
          if (command.isVolumeGlide())
            queueControl(track_id, frame_offset, Kind::GLIDE_SEND_MAIN, command.getGlideTargetDb(), glide_frames);
          else if (command.isSendAGlide())
            queueControl(track_id, frame_offset, Kind::GLIDE_SEND_A, command.getGlideTargetDb(), glide_frames);
          else if (command.isSendBGlide())
            queueControl(track_id, frame_offset, Kind::GLIDE_SEND_B, command.getGlideTargetDb(), glide_frames);
          else
            queueControl(track_id, frame_offset, Kind::GLIDE_AZIMUTH, command.getAzimuthGlideTargetDegrees(), glide_frames);
        }
      }
  }

  void queueControl(int track_id, int frame, RenderContext::TrackControl::Kind kind, float value, int frames = 0) {
    if (dynamic_cast<LeafTrackState *>(getChildByInternalId(track_id))) contextFor(track_id).addPendingControl(track_id, frame, kind, value, frames);
  }

  // Named distinctly from TrackState::render's 3-arg overload (rather than
  // overloading render() itself), the same reasoning as InstrumentTrackState::
  // renderVoices - a different-shaped render() in a derived class hides
  // rather than overrides the base one, which -Woverloaded-virtual flags as
  // likely-accidental; giving it its own name makes the relationship (or
  // lack of one) explicit instead.
  // reset_mixer: true (the default, and every existing single-SongState
  // call site - tests, OfflineRenderer) resets `mixer` itself before
  // rendering into it, matching this method's own long-standing behavior.
  // Player.cpp's multi-buffer render loop passes false: `mixer` is shared
  // across every live buffer's own SongState that block (see the per-buffer
  // editing/playback-state plan's Part B), so only the caller's own single
  // reset() before the whole loop may run, or a later buffer's render
  // would wipe out an earlier one's.
  // Buffered tracks: each top-level track is rendered into its own TrackFifo at
  // the absolute sample position and the block is summed from what the FIFOs
  // hold at the playhead. Here the chunk is the block and it is rendered
  // synchronously in the same call, so the output equals the unbuffered one;
  // the workers will render a lead ahead instead.
  void setBuffered(bool on) {
    quiesceWorkers();
    buffered_ = on;
    playing_out_.clear();
    if (!on) {
      fifos_.clear();
      ahead_.clear();
      worker_owned_.clear();
      job_progress_.clear();
      lateness_.clear();
      carried_ops_.clear();
      control_queues_.clear();
      render_contexts_.clear();
      block_ops_.clear();
      block_op_seek_.clear();
      delayed_ops_.clear();
    }
  }
  bool isBuffered() const { return buffered_; }

  // Clears a track's voices by replacing its state (the top-level track it sits in; it is made again from the
  // song at the next block). The old state may be being rendered by a worker, so it is not destroyed here: it is
  // retired and goes once the jobs posted for it have finished. What those jobs write goes to the FIFO and
  // summary they were posted with, which the new state does not share.
  void retireTrackState(int track_id) {
    auto owner = context_owner_.find(track_id);
    const int top = owner == context_owner_.end() ? track_id : owner->second;
    auto released = releaseChild(top);
    if (!released) return;
    std::shared_ptr<JobProgress> progress;
    if (auto it = job_progress_.find(top); it != job_progress_.end()) progress = std::move(it->second);
    const uint64_t posted = progress ? progress->posted : 0;
    if (progress) progress->retired.store(true, std::memory_order_release);
    if (auto fifo = fifos_.find(top); fifo != fifos_.end()) {
      fifo->second->abandon();
      fifos_.erase(fifo);
    }
    summaries_.erase(top);
    control_queues_.erase(top);
    render_contexts_.erase(top);
    job_progress_.erase(top);
    worker_owned_.erase(top);
    ahead_.erase(top);
    lateness_.erase(top);
    data_expected_from_.erase(top);
    carried_ops_.erase(top);
    retire::later(std::move(released), [progress, posted] { return !progress || progress->done.load(std::memory_order_acquire) >= posted; });
  }

  // Render the buffered tracks on `threads` worker threads (0: on the calling
  // thread, as the synchronous driver does). Call before playing.
  void setRenderWorkers(int threads) {
    quiesceWorkers();
    workers_.reset();
    worker_owned_.clear();
    job_progress_.clear();
    carried_ops_.clear();
    if (threads > 0) workers_ = std::make_unique<RenderWorkers>(threads);
  }
  // Tests: after every block wait for the workers, so the result does not
  // depend on how fast they run.
  void setWorkersLockstep(bool on) { lockstep_ = on; }
  // Chunks a worker did not have in a FIFO by the time the playhead reached
  // them (a gap in that track's sound), and times the audio thread found a
  // worker's queue full. Both are what to tune the lead against.
  // Holes: chunks a worker had not delivered when the playhead reached them. A second
  // kind is a chunk that was due earlier than that and still had not come when the
  // block before it was read, so that block's tail was faded out (TrackFifo::read()'s
  // `faded_early`), but which came before its own span: `lateRecovered()`. Per track too.
  uint64_t lateChunks() const { return late_chunks_; }
  uint64_t lateRecovered() const { return late_recovered_; }
  struct TrackLateness {
    uint64_t holes = 0;
    uint64_t recovered = 0;
    bool faded_last = false; // the last read faded early: the next one says whether the chunk came in time
  };
  const std::unordered_map<int, TrackLateness> & latenessByTrack() const { return lateness_; }
  // What the workers' chunks cost, against the lead they have: the time from a job's start
  // to its chunk being filed (`render`), and from the audio thread posting it to that
  // (`turnaround`, which includes waiting for a worker busy with another track's chunk).
  struct WorkerTimes {
    uint64_t chunks = 0;
    int64_t render_total_ns = 0, render_max_ns = 0, turnaround_max_ns = 0;
    uint64_t turnaround_over_quarter_lead = 0, turnaround_over_half_lead = 0; // chunks that used that much of the lead
  };
  WorkerTimes workerTimes() const {
    WorkerTimes t;
    for (auto & [id, progress] : job_progress_) {
      t.chunks += progress->chunks.load(std::memory_order_relaxed);
      t.render_total_ns += progress->render_ns_total.load(std::memory_order_relaxed);
      t.render_max_ns = std::max(t.render_max_ns, progress->render_ns_max.load(std::memory_order_relaxed));
      t.turnaround_max_ns = std::max(t.turnaround_max_ns, progress->turnaround_ns_max.load(std::memory_order_relaxed));
      t.turnaround_over_quarter_lead += progress->over_quarter_lead.load(std::memory_order_relaxed);
      t.turnaround_over_half_lead += progress->over_half_lead.load(std::memory_order_relaxed);
    }
    return t;
  }
  // Blocks where a track going realtime found its worker still busy and the callback
  // held back from taking it over rather than wait.
  uint64_t lateHandovers() const { return handover_late_; }
  // Tests: how many seeks have cut the FIFOs.
  uint32_t transportEpochForTest() const { return epoch_; }
  // The callback's time on tracks rendered at the playhead (nanoseconds, summed over blocks, and the
  // worst block's), and how many such tracks the last block had.
  int64_t realtimeTotalNs() const { return realtime_total_ns_; }
  int64_t realtimeMaxNs() const { return realtime_max_ns_; }
  int realtimeTracksInBlock() const { return realtime_in_block_; }
  std::string describeWorkers() const { return workers_ ? workers_->describe() : std::string(); }
  uint64_t workerOverflows() const { return workers_ ? workers_->overflows() : 0; }
  // Tests: runs `job` on the worker that renders track `track_id`, ahead of the
  // jobs posted after it (a way to make that worker late).
  bool postToWorkerForTest(int track_id, std::function<void()> job) {
    return workers_ && workers_->post(track_id, std::move(job));
  }
  // The audio thread's way of changing what a worker may be using: waits until
  // every job posted so far has run. Not for the steady state.
  // Tests: a song-wide change made as the sequencer would, to count how often a context gets it.
  void globalOpForTest(std::function<void(RenderContext &)> f) { globalOp(std::move(f)); }
  void quiesceWorkers() {
    if (workers_) workers_->waitIdle();
  }

  // What a snapshot reports. With buffered tracks these come from what each
  // track's renderer last published, never from track state it may be
  // rendering; otherwise from the tracks themselves.
  int getVoiceCount() const override {
    if (!buffered_) return TrackState::getVoiceCount();
    int n = 0;
    bool any = false;
    for (auto & summary : latestSummaries()) {
      n += summary->voices;
      any = any || summary->active;
    }
    return n + (any ? 1 : 0);
  }
  int getAllocatedVoiceCount() const override {
    if (!buffered_) return TrackState::getAllocatedVoiceCount();
    int n = 1;
    for (auto & summary : latestSummaries()) n += summary->allocated_voices;
    return n;
  }
  void getAllActiveVoices(std::unordered_map<int, std::vector<ActiveVoiceInfo>> & out) const override {
    if (!buffered_) return TrackState::getAllActiveVoices(out);
    for (auto & summary : latestSummaries())
      for (auto & [id, voices] : summary->active_voices) out[id] = voices;
  }
  // Not an override (TrackState's is not virtual): the Player calls this one.
  void readTrackInfo(std::unordered_map<int, TrackInfo> & info) const {
    if (!buffered_) return getAllTrackInfo(info);
    for (auto & summary : latestSummaries())
      for (auto & [id, track_info] : summary->infos) info[id] = track_info;
  }
  // How far ahead of the playhead the tracks are rendered (the lead): the
  // output is the song delayed by it. Silence for the first `frames`.
  void setRenderAhead(int frames) {
    render_ahead_ = frames;
    refreshLeads();
  }
  int getRenderAhead() const { return render_ahead_; }

  // The realtime set: the top-level tracks rendered in the callback, at the playhead, because
  // live input may reach them (the others are rendered ahead into FIFOs). A track's own pattern
  // events are scheduled a lead later, so it stays in time with the rest; live notes reach it at
  // once. A track joins by moving to the playhead a block at a time, so it is realtime a lead
  // after it is wanted; until then a live note for it is queued as for any buffered track.
  // Track ids may be any: the top-level track each is, or sits under, is the one meant.
  //
  // The tracks that should be there now. One that stops being wanted stays for the hold time
  // (kRealtimeHoldSeconds) and for as long as a voice a live note started still sounds, so a
  // track does not flip back and forth; it then moves back to its worker.
  void setRealtimeTracks(const std::vector<int> & track_ids) {
    realtime_request_ = std::unordered_set<int>(track_ids.begin(), track_ids.end());
    resolveRealtimeTracks();
  }
  void wantRealtimeTrack(int track_id, bool wanted) {
    if (wanted)
      realtime_request_.insert(track_id);
    else
      realtime_request_.erase(track_id);
    resolveRealtimeTracks();
  }
  // The single-track rule, with no hold: exactly this track, or none (tests).
  void setRealtimeTrack(std::optional<int> track_id) {
    realtime_request_.clear();
    if (track_id) realtime_request_.insert(*track_id);
    resolveRealtimeTracks();
    for (auto it = realtime_entries_.begin(); it != realtime_entries_.end();) {
      if (it->second.wanted)
        ++it;
      else
        it = realtime_entries_.erase(it);
    }
    refreshLeads();
  }
  // A live note-on for `track_id` (the Player calls it for each). A track not in the set joins it
  // and is held as one that is no longer wanted: the note itself goes through onTrack(), so it is
  // heard a lead late this once, and the track is at the playhead for the next.
  void noteLiveInput(int track_id) {
    if (!buffered_) return;
    const int top = topLevelOf(track_id);
    auto it = realtime_entries_.find(top);
    if (it == realtime_entries_.end()) {
      realtime_entries_[top].keep_until = play_position_ + realtimeHoldFrames();
      refreshLeads();
    } else if (!it->second.wanted) {
      it->second.keep_until = std::max(it->second.keep_until, play_position_ + realtimeHoldFrames());
    }
  }
  static constexpr double kRealtimeHoldSeconds = 10.0;
  // Tests: a shorter (or no) hold.
  void setRealtimeHoldFrames(int64_t frames) { realtime_hold_override_ = frames; }
  // The top-level tracks in the set, those still moving to or from the playhead included.
  std::vector<int> getRealtimeTracks() const {
    std::vector<int> out;
    for (auto & [top, entry] : realtime_entries_) out.push_back(top);
    std::sort(out.begin(), out.end());
    return out;
  }
  int getRealtimeTrackCount() const { return static_cast<int>(realtime_entries_.size()); }
  // True when onTrack() runs now, in the calling (audio callback) thread,
  // so a caller can skip building what only a queued call needs.
  bool runsInCallback(int track_id) const { return !buffered_ || isRealtimeTrack(track_id); }
  // True when the track is a buffered one that the callback renders at the playhead.
  bool isRealtimeTrackNow(int track_id) const { return buffered_ && isRealtimeTrack(track_id); }

  // Runs `f(T&, pool)` on the state of track `track_id`: now when its tracks
  // are not buffered or it is the realtime track, else at the start of its
  // next chunk, by whoever renders it (so it is heard a lead later).
  // `f(T&, pool)`: `pool` is null where it is not at hand (the simple overload).
  template <typename T, typename F>
  void onTrack(int track_id, const InstrumentPool * pool, F f) {
    if (!buffered_ || isRealtimeTrack(track_id)) {
      if (auto * t = dynamic_cast<T *>(getChildByInternalId(track_id))) f(*t, pool);
      return;
    }
    auto owner = context_owner_.find(track_id);
    int top = owner == context_owner_.end() ? track_id : owner->second;
    auto & queue = control_queues_[top];
    if (!queue) queue = std::make_shared<ControlQueue>();
    queue->post([track_id, top, f](TrackState & top_state, const InstrumentPool * render_pool) {
      TrackState * state = track_id == top ? &top_state : top_state.getChildByInternalId(track_id);
      if (auto * t = dynamic_cast<T *>(state)) f(*t, render_pool);
    });
  }
  template <typename T, typename F>
  void onTrack(int track_id, F f) {
    onTrack<T>(track_id, nullptr, [f](T & t, const InstrumentPool *) { f(t); });
  }

  // See RenderContext::setScheduleLead().
  void setScheduleLead(int frames) {
    forEachContext([&](RenderContext & c) { c.setScheduleLead(frames); });
  }

  void renderBlock(int frames, const Song & song, Mixer & mixer, bool reset_mixer = true) {
    if (reset_mixer) mixer.reset();
    // The arrangement, clips and song-level values as of the last finished
    // edit, held for this whole block (Song::readContent()). Nothing here may
    // keep a pointer into it past the block.
    auto content_reader = song.readContent();
    const PlaybackContent & content = *content_reader;
    scheduleBlock(frames, song, content);
    renderScheduled(frames, content, mixer);
  }

  // Walks the rows this block covers and queues what they hold: note and
  // sample events and the control timelines in render_context_, the
  // scheduler's own state (tempo, scenes, launches). Touches no audio.
  void scheduleBlock(int frames, const Song & song, const PlaybackContent & content) {
    updateBus(*content.tracks);
    // Rebuilt whenever song.getMajorVersion() has moved on since the last
    // build, not just once in initialize() - adding/removing/reordering a
    // track while this SongState is already playing, or between a stop
    // and a resume, is ordinary usage, not an edge case. Keyed on
    // getMajorVersion() specifically, not getMinorVersion() - a note/command
    // edit alone must not trigger this.

    if (song_structure_version_ != song.getMajorVersion() || structure_tracks_generation_ != content.tracks->generation) {
      structure_tracks_generation_ = content.tracks->generation;
      song_structure_ = SongStructure(*content.tracks->master);
      song_structure_version_ = song.getMajorVersion();
      restructureTracks(*content.tracks, frames); // looks the old owners up, so before they are rebuilt
      rebuildContextOwners(content);
      swing_ = content.scalars.swing;
      launch_quantization_ = content.scalars.launch_quantization;
      limiter_ = content.scalars.limiter;
      arrangement_bars_ = ArrangementBars(content.scalars.time_signature, content.arrangement.getSignatureChanges());
      // Only a tempo the song itself changed is applied: a scene launch has
      // set this one ahead of the song's copy (queueSceneChange()), and an
      // unrelated edit mustn't put it back.
      if (content.scalars.tempo != synced_song_tempo_) {
        synced_song_tempo_ = content.scalars.tempo;
        applyTempo(synced_song_tempo_);
      }
    }

    ensureContexts();
    refreshLeads();

    // The tracks are those of the content read above: a track added after
    // it was published isn't heard until the next block, and the objects stay
    // valid for the whole block (the publisher frees displaced content on the
    // UI thread only, after this reader has moved on).
    //
    // SongState is itself a TrackState, and every top-level track is
    // registered as *its own* TreeNode child (getState() below - cheap
    // once cached, so doing this every block, not just once, is what
    // picks up a track added mid-playback) - so the inherited
    // renderChildren() further down sums them the same solo-aware way any
    // other multi-child node (a Group, an Effect with several children)
    // already sums its own, with no separate master-track state object
    // needed to own that relationship. Registered here, before the
    // scheduling loop below rather than right before renderChildren() -
    // the transition-detection stop for a non-SampleTrack
    // (dynamic_cast<InstrumentTrackState *>(getChildByInternalId(track_id))
    // below) is called synchronously, straight off that lookup, unlike an
    // ordinary note event or a SampleTrack clip start/stop (both queued
    // into render_context_, read back whenever their own track finally
    // renders, so neither cares when its child was actually created); a
    // track whose state doesn't exist yet at that lookup point would
    // otherwise silently skip the stop entirely.
    {
      const float standard_pitch = content.scalars.standard_pitch;
      const int edo_steps = edoStepsFor(content.scalars.tuning);
      // Every block, but a worker only needs to hear of a change.
      if (!buffered_ || !tuning_sent_ || standard_pitch != sent_standard_pitch_ || edo_steps != sent_edo_steps_ || !(content.scalars.scale_corrections == sent_scale_corrections_)) {
        tuning_sent_ = true;
        sent_standard_pitch_ = standard_pitch;
        sent_edo_steps_ = edo_steps;
        sent_scale_corrections_ = content.scalars.scale_corrections;
        auto scale = content.scalars.scale_corrections;
        globalOp([=](RenderContext & c) {
          c.setGlobalPitchTuning(standard_pitch, edo_steps);
          c.setScaleCorrections(scale);
        });
      }
    }
    if (arrangement_rescan_) {
      arrangement_rescan_ = false;
      seek_ops_ = std::exchange(seek_ops_pending_, false);
      rescanGlobalPitch(content);
      rescanTempo(content);
      seek_ops_ = false;
    }

    auto & track_snapshot = track_snapshot_;
    track_snapshot.clear();
    track_snapshot.reserve(content.tracks->master->getChildren().size());
    for (auto & track : content.tracks->master->getChildren()) track_snapshot.push_back(track.get());
    for (auto * track : track_snapshot) track->getState(*this, song_structure_);
    pushPerformance();

    // Set (never merely assigned - see below) the moment the transport
    // (re)starts (isPlaying() flips false -> true), and stays set across
    // as many renderBlock() calls as it takes to actually reach the next
    // real scheduling point (getSamplePos() == 0 below) - resuming
    // mid-row (sample_pos_ left wherever a mid-row pause landed, when the
    // cursor was never moved afterward - setPosition()/movePosition()
    // both reset it to 0, but a plain pause/resume in place does not) can
    // take more than one block to get there, especially against a real-
    // time engine's own small period size. A plain local recomputed fresh
    // from was_playing_ every call - the first, reverted shape here -
    // silently lost this obligation the instant a block boundary landed
    // before the next row did: was_playing_ had already latched to `true`
    // by the end of that same call, so the very next call's own
    // recomputation read `false` again, with nothing ever having
    // consumed the `true` in between. The SampleTrack scheduling below
    // uses this to force a fresh trigger, correctly offset into whatever
    // instance the playhead now lands in, regardless of whether this
    // SongState's own last-seen clip_index already happens to match (its
    // own comment has the full reasoning).
    if (isPlaying() && !was_playing_) {
      pending_resume_retrigger_ = true;
      live_start_clock_ = live_clock_;
    }
    // The mirror case: the very first call after the transport *stops*
    // (isPlaying() flips true -> false). A SampleTrack voice has no
    // pause-awareness of its own - only start/stop - so left alone it
    // would just keep sounding straight through the pause (every
    // TrackState keeps rendering regardless of isPlaying(), see this
    // method's own doc comment); a hard stop would click instead. Queued
    // through RenderContext at frame 0 of this block, the same short
    // natural release a superseding trigger already uses
    // (SampleTrackEvent's own comment) - unlike every other queued stop
    // here, there's no later, more-precise frame to land on: nothing
    // schedules while stopped, so "as soon as this is known" already is
    // frame 0. Unconditional over every SampleTrack rather than only
    // ones this SongState currently believes are active - stopVoices() is
    // a safe no-op against a voice that isn't sounding. Both of a SampleTrack's own voices
    // (SampleTrackState's own doc comment) get one each - the background
    // bed has no pause-awareness of its own either. Instrument voices are
    // left as they are, a launched clip's included.
    if (!isPlaying() && was_playing_) {
      for (int track_id : song_structure_.getOrderedTrackIds()) {
        auto track = content.tracks->master->getChildByInternalId(track_id);
        if (track && track->getType() == TrackType::SAMPLE) {
          contextFor(track_id).addPendingSampleStop(track_id, 0, false);
          contextFor(track_id).addPendingSampleStop(track_id, 0, true);
        }
      }
    }
    was_playing_ = isPlaying();

    if (isPlaying()) {
      // i only ever advances by a whole row's remaining samples: each row
      // starts on the exact frame the previous one ended.
      for (int i = 0; i < frames; ) {
	// recording_muted_: a live-hold recording session (Launchpad/
	// keyboard auto-play-while-held - see LaunchpadManager::
	// onRowAdvanced()/PatternEditor::onRowAdvanced() and their own
	// SET_RECORDING_MUTE push) still needs the transport genuinely
	// advancing rows in real time underneath (that's what makes the
	// whole-row-clear feature's timing correct), but must not let the
	// song's own already-recorded pattern content spawn new voices
	// while doing so - otherwise old, not-yet-cleared notes at rows
	// the playhead sweeps through get audibly triggered before the
	// UI thread's own (necessarily reactive, and thus slightly
	// delayed) clear catches up. Skipping just this scheduling step
	// leaves the position-advance logic below completely untouched,
	// and doesn't touch the entirely separate PLAY_NOTE/STOP_NOTE/
	// NOTE_PRESSURE path the live performance itself is heard
	// through - so recording mute is inaudible for anything the
	// player is actually doing, only for the song's own old content.
	if (getSamplePos() == 0) advanceLiveTracks(content, i);
        if (stop_after_scene_) {
          // The last scene has played through: the transport stops on this row.
          stop_after_scene_ = false;
          setIsPlaying(false);
          break;
        }
        if (getSamplePos() == 0 && !recording_muted_) {
	  // pending_resume_retrigger_ only actually describes the very first
	  // row scheduled after a (re)start - once one row here has
	  // consumed it, every later one (whether later in this same
	  // renderBlock() call, which can span more than one row - an
	  // offline render's own larger block size, or just a short row at
	  // a fast tempo - or in a later call entirely) is genuinely
	  // continuing forward playback, not resuming. Consumed into a
	  // per-row copy and cleared immediately so only this row ever sees
	  // it as true.
	  bool row_just_resumed_playback = pending_resume_retrigger_;
	  pending_resume_retrigger_ = false;

	  auto & arrangement = content.arrangement;
	  int row_idx = absolute_pos_;
	  // Anything but the row after the last one scheduled - a seek, a
	  // pattern break or a restart - lands mid-content.
	  bool position_jumped = row_idx != last_scheduled_row_ + 1;
	  last_scheduled_row_ = row_idx;

	  // Every track that has background content, an arrangement instance
	  // or a background bed - the arrangement layer can cover a track with
	  // no background Pattern of its own at all, so this is the union.
	  std::unordered_set<int> scheduled_track_ids;
	  for (auto & [ track_id, track_pattern ] : arrangement.getPatternsByTrack()) scheduled_track_ids.insert(track_id);
	  for (auto & [ track_id, track_instances ] : arrangement.getInstancesByTrack()) {
	    if (!track_instances.empty()) scheduled_track_ids.insert(track_id);
	  }
	  for (auto & [ track_id, background ] : arrangement.getSampleBackgroundsByTrack()) {
	    if (background.getBuffer()) scheduled_track_ids.insert(track_id);
	  }
	  // Tracks Live View has taken over play their launched clip
	  // (or nothing) instead of whatever the arrangement has here.
	  for (auto & [ track_id, live_track ] : live_tracks_) {
	    if (live_track.isTakenOver()) scheduled_track_ids.insert(track_id);
	  }

          // A ZTxx first, so every command of the row times itself by the
          // new row length.
          if (int bpm = rowTempo(content, row_idx, true); bpm > 0) applyTempo(bpm, i);

          for (auto track_id : scheduled_track_ids) {
            // What's actually active here: a real clip's own leaf Pattern,
            // read at the row relative to when that instance started
            // (wrapped by the clip's own length, not this track's
            // background Pattern's own - Clip.h's own comment on why those
            // are different fields now), if the arrangement layer covers
            // this row; this track's own background Pattern otherwise
            // (ArrangementOps.h's own resolveInstanceAt()). An explicit
            // stop ends the clips above it and leaves the track's own pattern
            // playing, as the pattern editor edits it there. None of this
            // applies to a SampleTrack's own background bed, handled
            // entirely separately below - it isn't part of this resolution
            // at all.
            const Pattern * active_pattern = nullptr;
	    bool from_clip = false; // active_pattern is a placed clip's own, not the background
	    int effective_row = row_idx;

	    // A taken-over track's launched clip counts its rows from its
	    // launch on the live clock; an arrangement instance from the
	    // row it was placed at.
	    auto live_it = live_tracks_.find(track_id);
	    bool taken_over = live_it != live_tracks_.end() && live_it->second.isTakenOver();
	    // Swing is keyed on the beat grid the row sits on: the transport row,
	    // or the live clock for a launched clip (launches land on bars, so
	    // the two agree) - never the clip's own row.
	    int swing_row = taken_over ? live_clock_ : row_idx;
	    ActiveInstance active{Arrangement::kStopInstance};
	    int rows_since_start = 0;
	    if (taken_over) {
	      if (live_it->second.clip_index >= 0) {
		active.clip_index = live_it->second.clip_index;
		rows_since_start = live_clock_ - live_it->second.launch_clock;
	      }
	    } else {
	      active = resolveInstanceAt(content, track_id, row_idx);
	      rows_since_start = row_idx - active.start_row;
	    }

	    bool is_sample_track = false;
	    {
	      auto track = content.tracks->master->getChildByInternalId(track_id);
	      is_sample_track = track && track->getType() == TrackType::SAMPLE;
	    }

	    // A SampleTrack's own background bed (Arrangement::
	    // getSampleBackgroundContent(), ArrangementOps.h's own
	    // mergeClipToBackground()) plays from row 0 on, entirely
	    // independent of whatever the clip/arrangement layer below
	    // resolves to at this row: real audio genuinely mixes, so a clip
	    // placed on top of the bed doesn't mask it the way an instance
	    // masks a note track's own background Pattern (SampleTrackState's
	    // own doc comment on why these are two separate, simultaneous
	    // voices rather than one masking the other). Tracked by comparing
	    // this row's resolved SampleContent pointer against the previous
	    // row's - identity, not value: the bed changes when it's replaced
	    // or the track is taken over.
	    if (is_sample_track) {
	      auto * background = taken_over ? nullptr : arrangement.getSampleBackgroundContent(track_id);
	      uint64_t background_identity = background ? background->identity() : 0;
	      auto last_it = last_background_by_track_.find(track_id);
	      uint64_t previous_background = last_it == last_background_by_track_.end() ? 0 : last_it->second;

	      if (previous_background && previous_background != background_identity) {
                contextFor(track_id).addPendingSampleStop(track_id, i, true);
              }
	      // Retriggered at this row's offset into the bed whenever playback
	      // lands here other than by advancing one row.
	      if (background && (background_identity != previous_background || position_jumped || row_just_resumed_playback)) {
		auto start_offset_frames = row_idx * getChannelConfiguration().getSampleInterval(tempo_);
                contextFor(track_id).addPendingSampleStart(track_id, i, *background, start_offset_frames, true);
              }
	      last_background_by_track_[track_id] = background_identity;
	    }

	    // The clip/arrangement layer - a real clip instance that was
	    // active as of the *previous* row this loop checked, and no
	    // longer is (a swap to a different clip, an explicit stop, or
	    // falling through to the background/silence) - fires the
	    // instrument's own natural release unconditionally, exactly once
	    // at the row termination actually lands on, rather than leaving
	    // whatever was sounding to ring out on its own indefinitely
	    // (correct only by accident for a clip whose own content happens
	    // to be short one-shots; wrong for anything sustained/looping -
	    // a looping clip has no natural end of its own to rely on at
	    // all). Redundant-safe against a clip whose own content already
	    // ends with an explicit note-off - firing this unconditionally
	    // costs nothing extra there. Queued through RenderContext at this
	    // row's own frame, for either track type, so the release lands on
	    // the exact sample the transition is due on, not wherever this
	    // row happens to fall in the current render block - and ahead of
	    // the row's own new notes, queued after it.
	    int previous_clip_index = Arrangement::kNoInstance;
	    {
	      auto last_it = last_active_clip_index_by_track_.find(track_id);
	      previous_clip_index = last_it == last_active_clip_index_by_track_.end() ? Arrangement::kNoInstance : last_it->second;
	      if (previous_clip_index >= 0 && previous_clip_index != active.clip_index) {
                if (is_sample_track)
                  contextFor(track_id).addPendingSampleStop(track_id, i, false);
                else
                  contextFor(track_id).addPendingStopAll(track_id, i);
                last_notes_.erase(track_id);
	      }
	      last_active_clip_index_by_track_[track_id] = active.clip_index;
	    }

	    if (active.clip_index >= 0) {
	      auto & clip = content.getClips(track_id)[static_cast<size_t>(active.clip_index)];

	      // A SampleTrack's own clip is raw audio, not a Pattern to read
	      // notes from - queued as a RenderContext start exactly on the
	      // row it becomes active (the transition-out stop above already
	      // covers ending it when something else supersedes it), and
	      // again on every later row that starts a new lap, for a
	      // looping clip - the same "a fresh voice each lap, not one
	      // voice looping internally" shape LaunchpadManager::
	      // fireOrTriggerClipStep() already uses for Live-View
	      // triggering (its own step % length == 0), mirrored here via
	      // the row grid instead of that clock's own step count. See
	      // SampleTrackState::triggerClip()'s own comment for why this is
	      // the right place for lap timing to live, not the voice itself.
	      if (is_sample_track) {
		auto loop_rows = clip.getLength() > 0 ? clip.getLength() : 1;
		// How far into the *current* lap this row actually is - 0 at
		// every ordinary trigger point (a fresh transition always
		// lands on the instance's own leading row; a new lap is
		// defined as landing exactly on a lap boundary), and only
		// ever nonzero when row_just_resumed_playback below is what's
		// really forcing this trigger: the playhead was positioned
		// (or simply left sitting) somewhere past the instance's own
		// leading row while stopped, and playback resumed without
		// ever passing back through that leading row.
		auto rows_into_lap = clip.isLooping() ? rows_since_start % loop_rows : rows_since_start;
		bool is_new_lap = clip.isLooping() && rows_since_start > 0 && rows_into_lap == 0;
		// row_just_resumed_playback forces a fresh trigger here too,
		// even when active.clip_index already equals
		// previous_clip_index - this SongState's own bookkeeping can't
		// tell "the transport has been sitting on this same active
		// instance the whole time it was stopped" apart from "nothing
		// was ever playing to begin with," and only the former should
		// actually start audio. Redundant-safe against a genuine
		// transition landing on the very same row a resume does -
		// stopVoices() inside triggerClip() below already handles
		// being called more than once.
		if (active.clip_index != previous_clip_index || is_new_lap || row_just_resumed_playback) {
		  auto start_offset_frames = rows_into_lap * getChannelConfiguration().getSampleInterval(tempo_);
		  // getMixedContent(), not getSampleContent() - an overdubbed
		  // clip triggered from the arrangement timeline has to sound
		  // every layer, the same composite SampleTrackState::
		  // triggerClip()'s own Live-View path already plays (see
		  // its own comment for why this is never computed here).
                  contextFor(track_id).addPendingSampleStart(track_id, i, clip.getMixedContent(), start_offset_frames, false);
                }

		// A one-shot clip's own real audio can outlast its length -
		// an explicit stop after its last row ends it there, a
		// release rather than a hard cut. A looping clip's next lap
		// supersedes whatever's still sounding instead.
		if (!clip.isLooping() && rows_since_start == loop_rows - 1) {
                  contextFor(track_id).addPendingSampleStop(track_id, i + getChannelConfiguration().getSampleInterval(tempo_), false);
                }
		continue;
	      }

	      active_pattern = &clip.getLeafPattern();
	      from_clip = true;
              effective_row = clipPatternRow(*active_pattern, rows_since_start, clip.getLength());
            } else if (active.clip_index == Arrangement::kNoInstance || (active.clip_index == Arrangement::kStopInstance && !taken_over)) {
              // A stop ends the clips above it; the track's own pattern plays on, as
              // the pattern editor edits it there. A taken-over track's silence is
              // not a stop and stays silent.
              auto it = arrangement.getPatternsByTrack().find(track_id);
	      if (it != arrangement.getPatternsByTrack().end()) {
		active_pattern = &it->second;
		effective_row = active_pattern->getEffectiveRow(row_idx, 0);
	      }
            }
            if (!active_pattern) continue;

	    auto & notes = active_pattern->getNotes(effective_row);
	    auto track = content.tracks->master->getChildByInternalId(track_id);
	    auto tuning = track && track->getType() == TrackType::PERCUSSION_CONTROL ? Tuning::PERCUSSION : content.scalars.tuning;

            // The row's own 0Gxx in the effect column (-1: none): a clip's own
            // wins over the track's background, as with every command.
            // The same for its 0Hxx and duration-based YGxx.
            int row_glide_raw = -1, row_overtone_raw = -1, row_duration = -1;
            {
              auto find_code = [](const Pattern & pattern, int pattern_row, bool overtone) {
                for (auto & command : pattern.getCommandsAt(pattern_row))
                  if (command.isDefined() && (overtone ? command.isOvertoneGlide() : command.isPitchGlide())) return command.getPitchGlideCode();
                return -1;
              };
              auto glide_background = arrangement.getPatternsByTrack().find(track_id);
              if (from_clip) row_duration = pitch_glide::rowCode(*active_pattern, effective_row);
              if (row_duration < 0 && !taken_over && glide_background != arrangement.getPatternsByTrack().end())
                row_duration = pitch_glide::rowCode(glide_background->second, glide_background->second.getEffectiveRow(row_idx, 0));
              for (bool overtone : {false, true}) {
                int & raw = overtone ? row_overtone_raw : row_glide_raw;
                if (from_clip) raw = find_code(*active_pattern, effective_row, overtone);
                if (raw < 0 && !taken_over && glide_background != arrangement.getPatternsByTrack().end()) raw = find_code(glide_background->second, glide_background->second.getEffectiveRow(row_idx, 0), overtone);
              }
            }

            for (size_t j = 0; j < notes.size(); j++) {
	      if (notes[j].isDefined()) {
		auto & note = notes[j];
                // A lost note or a lacuna has no pitch to sound, but notes did begin here, so it
                // ends the column's previous one as an OFF would, with the neutral lift.
                float velocity = note.isLost() || note.isLacuna() ? velocity::toFloat(constants::NEUTRAL_VELOCITY) : note.getVelocityAsFloat();
                auto delay_samples = int((note.getDelayAsFloat() + swing::offsetRows(swing_row, swing_)) * getChannelConfiguration().getSampleInterval(tempo_));
		int note_value = (note.isAftertouch() || note.isOff()) ? -1 : note.getValue();
		// The note's own fx is a command with an implicit leading 0.
		Command fx;
		NoteOverride note_override;
		if (note.hasTuningCorrection()) {
		  note_override.has_detune = true;
                  note_override.detune_cents = static_cast<float>(note.getTuningCorrectionCents()); // fine: hh/16, coarse: hh
                } else if (note.hasFx()) {
                  // An unset character reads as the command's own "-" placeholder.
                  std::string text = std::string("0") + std::string(note.getFx());
		  std::replace(text.begin(), text.end(), Note::kFxEmpty, '-');
		  if (fx.setData(text)) {
		    if (fx.isAzimuthSet()) { note_override.has_azimuth = true; note_override.azimuth = fx.getAzimuthSetDegrees(); }
		    else if (fx.isExtentSet()) { note_override.has_extent = true; note_override.extent = fx.getExtentSetMeters(); }
		  }
                }
                auto event_override = note_override;
                // A note column glides by its own fx (G04) or else the row's
                // 0Gxx; G00 repeats what the column last had. 0Hxx works the
                // same way. A note has one fx, which decides between the two;
                // with neither as its fx the row's 0Hxx goes before its 0Gxx.
                int own_glide = fx.isPitchGlide() ? fx.getPitchGlideCode() : -1;
                int own_overtone = fx.isOvertoneGlide() ? fx.getOvertoneGlideCode() : -1;
                const bool overtone_target = own_overtone >= 0 || (own_glide < 0 && row_overtone_raw >= 0);
                // Local G/H is an explicit column override. Otherwise YG
                // takes precedence over either legacy row target command.
                if (note.isNoteOn() && own_glide < 0 && own_overtone < 0 && row_duration >= 0) {
                  event_override.has_duration_glide = true;
                  event_override.duration_glide_frames = pitch_glide::frames(row_duration, getChannelConfiguration().getAudioOutSampleRate());
                } else if (note.isNoteOn() && overtone_target) {
                  int raw = own_overtone >= 0 ? own_overtone : row_overtone_raw;
                  int code = raw > 0 ? raw : rememberedCode(last_overtone_codes_, track_id, int(j));
                  if (own_overtone > 0) last_overtone_codes_[track_id][int(j)] = own_overtone;
                  int row_samples = getChannelConfiguration().getSampleInterval(tempo_);
                  if (code > 0 && row_samples > 0) {
                    event_override.has_overtone_glide = true;
                    event_override.overtone_per_frame = overtoneSharePerFrame(code, row_samples);
                    event_override.overtone_frames = std::max(1, row_samples - std::max(0, delay_samples));
                    event_override.overtone_instant = code == 0xFF;
                  }
                } else if (note.isNoteOn() && (own_glide >= 0 || row_glide_raw >= 0)) {
                  int raw = own_glide >= 0 ? own_glide : row_glide_raw;
                  int code = raw > 0 ? raw : rememberedCode(last_glide_codes_, track_id, int(j));
                  if (own_glide > 0) last_glide_codes_[track_id][int(j)] = own_glide;
                  int glide_edo = edoStepsFor(content.scalars.tuning);
                  int row_samples = getChannelConfiguration().getSampleInterval(tempo_);
                  if (code > 0 && glide_edo > 0 && row_samples > 0) {
                    event_override.has_glide = true;
                    event_override.glide_cents_per_frame = static_cast<float>(code) / 16.0f * 1200.0f / static_cast<float>(glide_edo) / static_cast<float>(row_samples);
                    event_override.glide_frames = std::max(1, row_samples - std::max(0, delay_samples));
                    event_override.glide_instant = code == 0xFF;
                  }
                }
                auto event_frame = i + delay_samples;
                if (note.isOff() || note.isLost() || note.isLacuna()) {
                  contextFor(track_id).addPendingOff(track_id, event_frame, static_cast<short>(j), tuning, velocity);
                  last_notes_[track_id].erase(int(j));
                } else if (note.isAftertouch()) {
                  contextFor(track_id).addPendingAftertouch(track_id, event_frame, static_cast<short>(j), tuning, velocity);
                } else {
                  contextFor(track_id).addPendingEvent(track_id, event_frame, static_cast<short>(j), tuning, velocity, note_value, NoteCoordinate(song_structure_.getOrdinalFor(track_id), row_idx, int(j)), event_override);
                }
                if (note.isNoteOn()) {
                  LastNote last { int(j), tuning, velocity, note_value, row_idx, note_override };
		  last_notes_[track_id][int(j)] = last;
		  if (fx.isRetrigger()) scheduleNoteRetrigger(track_id, i + delay_samples, last, fx.getRetriggerIntervalTicks(), fx.getRetriggerVolumeCode());
                }
              } else if (notes[j].hasFx()) {
                // A cell with only fx starts and stops no note; the fx acts on its
                // column: a glide rate (G00 repeats the column's last), or a
                // retrigger of the column's last note.
                std::string text = std::string("0") + std::string(notes[j].getFx());
                std::replace(text.begin(), text.end(), Note::kFxEmpty, '-');
                Command fx;
                if (fx.setData(text)) {
                  int row_samples = getChannelConfiguration().getSampleInterval(tempo_);
                  int glide_edo = edoStepsFor(content.scalars.tuning);
                  if (fx.isPitchGlide()) {
                    int code = fx.getPitchGlideCode() > 0 ? fx.getPitchGlideCode() : rememberedCode(last_glide_codes_, track_id, int(j));
                    if (fx.getPitchGlideCode() > 0) last_glide_codes_[track_id][int(j)] = code;
                    if (code > 0 && glide_edo > 0 && row_samples > 0) {
                      float cents_per_row = static_cast<float>(code) / 16.0f * 1200.0f / static_cast<float>(glide_edo);
                      contextFor(track_id).addPendingPitchGlide(track_id, i, int(j), cents_per_row / static_cast<float>(row_samples), row_samples, code == 0xFF);
                    }
                  } else if (fx.isOvertoneGlide()) {
                    int code = fx.getOvertoneGlideCode() > 0 ? fx.getOvertoneGlideCode() : rememberedCode(last_overtone_codes_, track_id, int(j));
                    if (fx.getOvertoneGlideCode() > 0) last_overtone_codes_[track_id][int(j)] = code;
                    if (code > 0 && row_samples > 0) contextFor(track_id).addPendingOvertoneGlide(track_id, i, int(j), overtoneSharePerFrame(code, row_samples), row_samples, code == 0xFF);
                  } else if (fx.isRetrigger()) {
                    auto remembered = last_notes_[track_id].find(int(j));
                    if (remembered != last_notes_[track_id].end()) scheduleNoteRetrigger(track_id, i, remembered->second, fx.getRetriggerIntervalTicks(), fx.getRetriggerVolumeCode());
                  }
                }
              }
            }

	    // Commands come from the track's own background pattern - one
	    // shared place regardless of which clip (if any) plays there, so
	    // recorded automation survives independent of clip placement -
	    // and then from a placed clip's own pattern, so a clip's own
	    // command wins where both set the same thing on the same row.
	    auto background_it = arrangement.getPatternsByTrack().find(track_id);
	    if (background_it != arrangement.getPatternsByTrack().end()) {
	      auto background_row = background_it->second.getEffectiveRow(row_idx, 0);
              applyRowCommands(background_it->second, background_row, track_id, i, taken_over, edoStepsFor(content.scalars.tuning));
            }
            if (from_clip) applyRowCommands(*active_pattern, effective_row, track_id, i, false, edoStepsFor(content.scalars.tuning));
          }
	}

        queueRowStart(i);

        auto remaining = samplesUntilNextRow();
	if (remaining <= 0) break; // a degenerate tempo - no rows to advance through
	if (i + remaining <= frames) {
	  i += remaining;
	  live_clock_++;
	  if (pending_break_) {
	    pending_break_ = false;
            jumpToNextBar(pending_break_row_);
          } else {
	    movePosition(1);
	  }
	} else {
	  // The next row boundary doesn't fall within this block - advance by
	  // however many samples are actually left in it (frames - i), not by
	  // a full `frames` again. Reusing `frames` here double-counted the
	  // `i` samples already consumed earlier in this same loop (e.g. by a
	  // previous row transition partway through the block), advancing
	  // sample_pos_ too far and drifting note timing later in the song -
	  // by design a row's sample-length is essentially never an exact
	  // multiple of the block size, so this fires on nearly every block
	  // that contains (or follows) a row transition.
	  moveForwardSamples(frames - i);
	  break;
	}
      }
    }
  }

  // Tells the renderers which row is under way from frame `frame`, and what each
  // track counts its rows from: what follows the song's position (the tracks'
  // modulators) reads it from there.
  void queueRowStart(int frame) {
    const int row_samples = getChannelConfiguration().getSampleInterval(tempo_);
    forEachContext([&](RenderContext & c) { c.addRowStart(frame, frame - sample_pos_, absolute_pos_, live_clock_, row_samples); });
    for (int track_id : song_structure_.getOrderedTrackIds()) {
      auto live = live_tracks_.find(track_id);
      const bool launched = live != live_tracks_.end() && live->second.isTakenOver() && live->second.clip_index >= 0;
      contextFor(track_id).setPhaseOrigin(track_id, frame, launched ? live->second.launch_clock : -1);
    }
  }

  // Renders the tracks from what scheduleBlock() queued, runs the send bus and
  // accumulates into `mixer`, then carries unconsumed events to the next block.
  void renderScheduled(int frames, const PlaybackContent & content, Mixer & mixer) {
    recordSequencerView(frames);
    // Unconditional, regardless of whether the song currently has any
    // instruments loaded (not guarded behind
    // !song.getInstrumentPool().getInstruments().empty() -
    // that guard used to skip this whole block, including every
    // mixer.accumulate() call below, whenever a song had zero instruments,
    // e.g. a freshly created song. Each track's own render() already
    // produces a correctly frame-sized (just channel-empty) buffer when it
    // has no valid instrument (InstrumentTrackState::render()), and
    // mixer.accumulate() already tolerates zero-channel input just fine
    // (AudioBuffer::mixNamed()) - so skipping the call entirely, rather
    // than just naturally accumulating nothing, was the actual bug: it left
    // the mixer's own internal accumulator buffer stuck at its pristine,
    // zero-frame construction-time state for the rest of the process,
    // since nothing else ever gives it a real frame count otherwise. Every
    // subsequent mixer.encode() call then produced a genuinely empty
    // (0-frame) master output every single block - indistinguishable from
    // AudioBlockEvent.h's own "empty buffer" terminate-sentinel convention,
    // so VisualizationThread mistook the very first-ever rendered block for
    // its own shutdown signal and stopped consuming its queue for the rest
    // of the process, which eventually deadlocked UI::start()'s own
    // shutdown push once its queue filled up - a real, reproducible
    // freeze-on-quit for any song with no instruments loaded (confirmed via
    // direct instrumentation, not guessed at).
    if (aux_a_sum_.numberOfFrames() != frames) {
      aux_a_sum_ = AudioBuffer(1, frames);
      aux_a_sum_.zero();
      aux_a_used_ = false;
    }
    if (aux_b_sum_.numberOfFrames() != frames) {
      aux_b_sum_ = AudioBuffer(1, frames);
      aux_b_sum_.zero();
      aux_b_used_ = false;
    }
    if (empty_aux_.numberOfFrames() != frames) empty_aux_ = AudioBuffer(0, false, false, frames);
    // The sums feed the send bus, which needs real zeros; they are only
    // written when a track sends, so only then is there anything to clear.
    if (aux_a_used_) aux_a_sum_.zero();
    if (aux_b_used_) aux_b_sum_.zero();
    aux_a_used_ = aux_b_used_ = false;

    // Every top-level track was already registered as *its own* TreeNode
    // child of this SongState above (track_snapshot's own comment) - the
    // inherited renderChildren() sums them the same solo-aware way any
    // other multi-child node (a Group, an Effect with several children)
    // already sums its own, with no separate master-track state object
    // needed to own that relationship. This is the "mixes all the
    // ambisonic channels from the child tracks" master was built for; the
    // master model track itself stays a purely structural fact (XML, the
    // pattern editor's column, addressability for its own effect-command
    // Pattern) with no mirrored state-tree node of its own to keep in
    // sync. As a side effect this also fixed solo never having been
    // enforced *across* top-level tracks - an old per-track loop here
    // once accumulated every one of them into `mixer` unconditionally,
    // bypassing renderChildren()'s solo handling entirely.
    auto phase_start = phase_times_ ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point();
    auto context_of = [&](int track_id) -> RenderContext & {
      render_profile::current = track_id; // for the benchmark's split of a track's time
      auto & context = contextFor(track_id);
      context.setTracks(content.tracks.get());
      return context;
    };
    auto data = buffered_ ? renderBuffered(frames, content.tracks) : renderChildren(frames, *content.tracks->pool, context_of, getChannelConfiguration());
    master_flags_since_snapshot_ |= data.flags();
    if (phase_times_) phase_times_->tracks_ns += std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - phase_start).count();
    // The master's Send Main scales the dry mix, not the aux sends feeding
    // the send bus - its returns have their own levels (below).
    scaleRegularChannels(data, master_sends_.main);
    // With a performance effect held on the master, the dry mix and the bus
    // returns are summed here and go through it together; otherwise each
    // goes straight to the mixer.
    const bool master_effects = masterPerformanceActive();
    if (!master_effects) mixer.accumulate(data);

    if (auto * a = data.getChannel(Channel::AuxA)) {
      auto dst = aux_a_sum_.getChannelData(0);
      for (int i = 0; i < frames; i++) dst[i] += a[i];
      aux_a_used_ = true;
    }
    if (auto * b = data.getChannel(Channel::AuxB)) {
      auto dst = aux_b_sum_.getChannelData(0);
      for (int i = 0; i < frames; i++) dst[i] += b[i];
      aux_b_used_ = true;
    }

    // The send bus's own output is always ambisonic-shaped (see
    // SendBusProcessor) and the top-level mixer is guaranteed to be one
    // too now (BasicMixer is retired) - so this is a plain, unconditional
    // accumulate, no decode step. The isAmbisonic() guard isn't really a
    // conceptual "is this truly ambisonic" question - it exists solely so
    // the one synthetic top-level MONO config a Compressor regression
    // test constructs directly (bypassing MixerFactory) skips the send
    // bus entirely, rather than handing a genuine 1-channel
    // ambisonic_channels_ buffer to encodeStereoAsPoints(), which asserts
    // out.numberOfChannels() >= 2 on shape alone.
    if (getChannelConfiguration().isAmbisonic()) {
      // Always processed, even when both sums are silent, so the shared
      // reverb tail/chorus modulation stay continuous across blocks (see
      // SendBusProcessor.h).
      auto bus_start = phase_times_ ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point();
      send_bus_.process(aux_a_sum_, aux_b_sum_, frames, master_sends_.a, master_sends_.b);
      if (phase_times_) phase_times_->bus_ns += std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - bus_start).count();
      if (send_bus_.isAudible() && !master_effects) mixer.accumulate(send_bus_.getBusAmbisonic());
    }

    if (master_effects) {
      const bool bus = getChannelConfiguration().isAmbisonic() && send_bus_.isAudible();
      const int regular = getChannelConfiguration().numberOfChannels();
      AudioBuffer mix(data.hasChannel(Channel::Main) || bus ? regular : 0, false, false, frames);
      mix.zero();
      for (int c = 0; c < mix.regularChannelCount(); c++) {
        float * dst = mix.getChannelData(c);
        if (data.hasChannel(Channel::Main)) {
          const float * src = data.getChannelData(c);
          for (int i = 0; i < frames; i++) dst[i] += src[i];
        }
        if (bus) {
          const float * src = send_bus_.getBusAmbisonic().getChannelData(c);
          for (int i = 0; i < frames; i++) dst[i] += src[i];
        }
      }
      masterPerformance(mix);
      mixer.accumulate(mix);
      measureMasterOutput(mix, frames, false);
    } else {
      measureMasterOutput(data, frames, true);
    }
    if (buffered_)
      render_context_.updateFrameOffset(-frames); // the queued entries went to the renderers' contexts
    else
      forEachContext([&](RenderContext & c) { c.updateFrameOffset(-frames); });
  }

#if 0
  int getTickInterval() const {
    return getSampleInterval() / 12;
  }
#endif
  
  bool isPlaying() const { return is_playing_; }
  void setIsPlaying(bool b) {
    if (is_playing_ && !b) globalOp([](RenderContext & c) { c.noteTransportJump(); });
    last_glide_codes_.clear();
    last_overtone_codes_.clear();
    last_slide_codes_.clear();
    is_playing_ = b;
  }

  // See render()'s own comment on recording_muted_'s use - set/cleared by
  // PlaybackControlEvent::SET_RECORDING_MUTE, pushed by LaunchpadManager/
  // PatternEditor alongside their own auto-play-while-held engage/
  // disengage (Controller::togglePlaying()) calls.
  void setRecordingMuted(bool b) { recording_muted_ = b; }

  // The playback position is a raw row count accumulated across however
  // long the previous song played; it means nothing against a different
  // song's (likely much shorter) pattern list, so it must be reset whenever
  // the underlying Song is swapped out from under this state.
  void resetPosition() {
    sample_pos_ = 0;
    absolute_pos_ = 0;
    arrangement_rescan_ = true;
  }

  int getAbsolutePosition() const { return absolute_pos_; }
  // The song's pitch offset (YUxx/YDxx) at the start of the next block, in
  // sixteenths of a step.
  double getGlobalPitchUnits() const { return render_context_.globalPitchUnits(0); }
  int getSamplePos() const { return sample_pos_; }
    
  void moveForwardSamples(int n = 1) {
    auto sinterval = getChannelConfiguration().getSampleInterval(tempo_);

    for (int i = 0; i < n; i++) {
      sample_pos_++;
      
      // >=, not ==: a tempo change can shorten the row below what has
      // already elapsed in it.
      if (sample_pos_ >= sinterval) {
	movePosition(1);
      }
    }
  }

  int samplesUntilNextRow() const {
    auto sinterval = getChannelConfiguration().getSampleInterval(tempo_);
    return sample_pos_ == 0 ? sinterval : std::max(1, sinterval - sample_pos_);
  }
  
  // The sequencer's own advance: not a position edit, so it never counts in getPositionEditSeq() (playing
  // rows would otherwise run the counter past the UI's, and no snapshot would ever be taken as stale).
  void movePosition(int n_rows) {
    sample_pos_ = 0;
    if (n_rows >= 0 || absolute_pos_ + n_rows >= 0) {
      absolute_pos_ += n_rows;
    } else {
      absolute_pos_ = 0;
    }
  }

  // Absolute counterpart to movePosition() above - jumps to an exact row
  // (PlaybackInfo::getAbsolutePosition()'s own units) regardless of
  // whatever absolute_pos_ has drifted to by the time this actually
  // processes. Needed anywhere a UI-thread snapshot decides "land one row
  // past what I just saw": that snapshot is already stale by some
  // unknown amount by the time this event reaches the audio thread (this
  // one keeps rendering in real time the whole time such an event is in
  // flight), so a *relative* movePosition(1) issued from the UI thread
  // moves relative to whatever position has since drifted to, not
  // relative to the row the UI thread actually saw - occasionally
  // landing a row or more further than intended. An absolute target
  // sidesteps that entirely. See LaunchpadManager/PatternEditor's own
  // auto-stop-after-recording code for the concrete case this fixed.
  void setPosition(int absolute_row) {
    dropRenderedAhead();
    seek_ops_ = true;
    moveSequencerTo(absolute_row);
    seek_ops_ = false;
    position_edit_seq_++;
  }

  // Same as setPosition() above, but stamps getPositionEditSeq() with an
  // exact externally-tracked value instead of merely incrementing by one -
  // used by Player::stateFor() to seed a freshly constructed SongState
  // with however many MOVE_POSITION/SET_POSITION control events already
  // accumulated for this buffer before it had a SongState at all (see
  // Player.h's pending_positions_ comment). A plain setPosition() there
  // would always stamp exactly 1 regardless of that count, leaving this
  // counter behind wherever Controller's own per-buffer edit counter
  // already was.
  void setPositionWithEditSeq(int absolute_row, int edit_seq) {
    dropRenderedAhead();
    seek_ops_ = true;
    moveSequencerTo(absolute_row);
    seek_ops_ = false;
    position_edit_seq_ = edit_seq;
  }

  // The sequencer's part of a jump: where it reads from next, with what it remembers of the
  // slides in flight forgotten and the song's tempo and pitch to be found again. What is
  // heard is the caller's business (a seek cuts what was rendered ahead; a pattern break,
  // being the song's own flow, does not).
  void moveSequencerTo(int absolute_row) {
    globalOp([](RenderContext & c) { c.noteTransportJump(); });
    last_glide_codes_.clear();
    last_overtone_codes_.clear();
    last_slide_codes_.clear();
    arrangement_rescan_ = true;
    sample_pos_ = 0;
    absolute_pos_ = absolute_row < 0 ? 0 : absolute_row;
  }

  // ZBxx (Command::isPatternBreak()): in place of movePosition(1) when the
  // row completes, go to row `row_in_bar` of the next bar (the bar's last
  // row at most). The live clock doesn't follow, so a launched clip
  // keeps its own place.
  // The song's pitch offset carries on through the jump, as through a loop.
  void jumpToNextBar(int row_in_bar) {
    auto next_bar = barsAt(absolute_pos_).nextBarStart(absolute_pos_);
    bool rescan = arrangement_rescan_;
    // Not a seek, and not a position anyone set: nothing rendered ahead is cut, the realtime
    // track's events are not dropped, and the edit sequence does not count it. But the jump's
    // changes are made where the sequencer is, a lead ahead of the realtime track: it gets them
    // when the break is heard, as a seek's.
    seek_ops_ = true;
    globalOp([](RenderContext & c) { c.keepGlobalPitchThroughJump(); });
    moveSequencerTo(next_bar + std::min(row_in_bar, barsAt(next_bar).barRows() - 1));
    seek_ops_ = false;
    arrangement_rescan_ = rescan;
  }

  // The song's pitch offset at absolute_pos_ as playing the arrangement from
  // row 0 would leave it (each row's YUxx/YDxx in full; pattern breaks and
  // Live View are not followed), with YU/YD's memory as it would be.
  void rescanGlobalPitch(const PlaybackContent & content) {
    last_global_slide_code_ = 0;
    double units = 0.0;
    if (!content.has_global_pitch_commands) {
      globalOp([units](RenderContext & c) { c.setGlobalPitchUnits(units); });
      return;
    }
    if (content.seek.covers(absolute_pos_)) {
      content.seek.pitchBefore(absolute_pos_, units, last_global_slide_code_);
      globalOp([units](RenderContext & c) { c.setGlobalPitchUnits(units); });
      return;
    }
    auto & arrangement = content.arrangement;
    std::unordered_set<int> track_ids;
    for (auto & [track_id, pattern] : arrangement.getPatternsByTrack()) track_ids.insert(track_id);
    for (auto & [track_id, instances] : arrangement.getInstancesByTrack())
      if (!instances.empty()) track_ids.insert(track_id);
    auto scan = [&](const Pattern & pattern, int row) {
      for (auto & command : pattern.getCommandsAt(row))
        if (command.isDefined() && command.isGlobalPitchSlide()) units += slideCode(command, last_global_slide_code_);
    };
    for (int row = 0; row < absolute_pos_; row++) {
      for (int track_id : track_ids) {
        auto background = arrangement.getPatternsByTrack().find(track_id);
        if (background != arrangement.getPatternsByTrack().end()) scan(background->second, background->second.getEffectiveRow(row, 0));
        auto active = resolveInstanceAt(content, track_id, row);
        if (active.clip_index < 0) continue;
        auto & clips = content.getClips(track_id);
        if (static_cast<size_t>(active.clip_index) >= clips.size()) continue;
        auto & clip = clips[static_cast<size_t>(active.clip_index)];
        auto & pattern = clip.getLeafPattern();
        scan(pattern, clipPatternRow(pattern, row - active.start_row, clip.getLength()));
      }
    }
    globalOp([units](RenderContext & c) { c.setGlobalPitchUnits(units); });
  }

  // The tempo playing the arrangement from row 0 to absolute_pos_ would
  // leave: the last tempo change or ZTxx before it, else the song's (pattern breaks and
  // Live View are not followed).
  void rescanTempo(const PlaybackContent & content) {
    int bpm = 0;
    if (content.has_tempo_commands && content.seek.covers(absolute_pos_)) {
      bpm = content.seek.tempoBefore(absolute_pos_);
    } else if (content.has_tempo_commands) {
      for (int row = 0; row < absolute_pos_; row++)
        if (int at = rowTempo(content, row, false); at > 0) bpm = at;
    }
    applyTempo(bpm > 0 ? bpm : content.scalars.tempo);
  }

  // The BPM a ZTxx at `row` of `pattern` sets (0: none); the last column wins.
  static int tempoAt(const Pattern & pattern, int row) { return seek_index::tempoInPattern(pattern, row); }

  // The BPM a ZTxx at `row` sets (0: none), read where the row's other
  // commands are: a track's background, then the clip it plays there - a
  // launched one on a track Live View has taken over when `live` (the
  // current row only), else the arrangement's. Of several tracks, the last
  // in song order wins.
  int rowTempo(const PlaybackContent & content, int row, bool live) const {
    auto & arrangement = content.arrangement;
    auto & track_ids = tempo_track_ids_;
    track_ids.clear();
    for (auto & [track_id, pattern] : arrangement.getPatternsByTrack()) track_ids.push_back(track_id);
    for (auto & [track_id, instances] : arrangement.getInstancesByTrack())
      if (!instances.empty()) track_ids.push_back(track_id);
    if (live)
      for (auto & [track_id, live_track] : live_tracks_)
        if (live_track.isTakenOver()) track_ids.push_back(track_id);
    std::sort(track_ids.begin(), track_ids.end(), [&](int a, int b) { return song_structure_.getOrdinalFor(a) < song_structure_.getOrdinalFor(b); });
    track_ids.erase(std::unique(track_ids.begin(), track_ids.end()), track_ids.end());

    // An arrangement tempo change at the row first; a ZTxx on the same row
    // then overrides it.
    int bpm = 0;
    if (auto change = arrangement.getTempoChanges().find(row); change != arrangement.getTempoChanges().end()) bpm = change->second;
    for (int track_id : track_ids) {
      auto background = arrangement.getPatternsByTrack().find(track_id);
      if (background != arrangement.getPatternsByTrack().end())
        if (int at = tempoAt(background->second, background->second.getEffectiveRow(row, 0)); at > 0) bpm = at;
      ActiveInstance active{Arrangement::kStopInstance};
      int rows_since_start = 0;
      auto live_it = live ? live_tracks_.find(track_id) : live_tracks_.end();
      if (live_it != live_tracks_.end() && live_it->second.isTakenOver()) {
        if (live_it->second.clip_index < 0) continue;
        active.clip_index = live_it->second.clip_index;
        rows_since_start = live_clock_ - live_it->second.launch_clock;
      } else {
        active = resolveInstanceAt(content, track_id, row);
        rows_since_start = row - active.start_row;
      }
      if (active.clip_index < 0) continue;
      auto & clips = content.getClips(track_id);
      if (static_cast<size_t>(active.clip_index) >= clips.size()) continue;
      auto & clip = clips[static_cast<size_t>(active.clip_index)];
      auto & pattern = clip.getLeafPattern();
      if (int at = tempoAt(pattern, clipPatternRow(pattern, rows_since_start, clip.getLength())); at > 0) bpm = at;
    }
    return bpm;
  }

  struct LastNote { int column; Tuning tuning; float velocity; int note_value; int row; NoteOverride note_override; };

  // What setPerformance() holds on a track.
  struct HeldPerformance {
    float duck_gain = 1.0f;
    float throw_a = 0.0f, throw_b = 0.0f;
    float orbit_turns_per_bar = 0.0f;
    PerformanceAudioTargets audio;
    bool isIdle() const { return duck_gain == 1.0f && throw_a == 0.0f && throw_b == 0.0f && orbit_turns_per_bar == 0.0f && audio.isIdle(); }
  };

  // Hands every held performance effect to its track, which glides to it;
  // a released one is handed over once more, as idle, and then forgotten.
  void pushPerformance() {
    if (performance_.empty()) return;
    const int row_frames = getChannelConfiguration().getSampleInterval(tempo_);
    const BarGrid bars = barsAt(absolute_pos_);
    PerformanceGrid grid;
    grid.sample_rate = getChannelConfiguration().getAudioOutSampleRate();
    grid.regular_channels = getChannelConfiguration().numberOfChannels();
    grid.row_frames = row_frames;
    grid.bar_frames = bars.barRows() * row_frames;
    grid.bar_phase = isPlaying() ? bars.rowInBar(absolute_pos_) * row_frames + sample_pos_ : -1;
    for (auto it = performance_.begin(); it != performance_.end();) {
      auto & held = it->second;
      if (it->first == performance::kMasterTarget) {
        master_duck_target_ = held.duck_gain;
        master_audio_.update(held.audio, grid);
      } else if (dynamic_cast<LeafTrackState *>(getChildByInternalId(it->first))) {
        float orbit_rate = grid.bar_frames > 0 ? held.orbit_turns_per_bar * 360.0f / static_cast<float>(grid.bar_frames) : 0.0f;
        // By value: with buffered tracks this runs on the track's renderer.
        onTrack<LeafTrackState>(it->first, [held_copy = held, grid, orbit_rate](LeafTrackState & track_state) {
          auto audio = held_copy.audio;
          track_state.setPerformanceTargets(held_copy.duck_gain, held_copy.throw_a, held_copy.throw_b, orbit_rate);
          track_state.updatePerformanceAudio(audio, grid);
        });
        held.audio.stutter_start = false;
        held.audio.shuffle_start = false;
      }
      if (held.isIdle())
        it = performance_.erase(it);
      else
        ++it;
    }
  }

  // The master's effects on the whole mix: the sound effects
  // (PerformanceAudio) and Duck.
  bool masterPerformanceActive() const {
    return !master_audio_.isOff() || master_duck_ != 1.0f || master_duck_target_ != 1.0f;
  }
  // The master's effects on the whole mix (regular channels only).
  void masterPerformance(AudioBuffer & mix) {
    master_audio_.process(mix);
    if (master_duck_ == 1.0f && master_duck_target_ == 1.0f) return;
    const float step = 1.0f / (performance::kRampSeconds * static_cast<float>(getChannelConfiguration().getAudioOutSampleRate()));
    const int frames = mix.numberOfFrames();
    for (int i = 0; i < frames; i++) {
      master_duck_ = master_duck_ < master_duck_target_ ? std::min(master_duck_target_, master_duck_ + step) : std::max(master_duck_target_, master_duck_ - step);
      for (int c = 0; c < mix.regularChannelCount(); c++) mix.getChannelData(c)[i] *= master_duck_;
    }
  }

  // 0Rxy (Command::isRetrigger()) - re-fires every note still playing on
  // the track every `interval_ticks` ticks across the row starting at
  // block-relative sample offset `row_start`, velocity per `volume_code`.
  // Same-id events retrigger the voice in place.
  void scheduleRetrigger(int track_id, int row_start, int interval_ticks, int volume_code) {
    auto it = last_notes_.find(track_id);
    if (it == last_notes_.end()) return;
    for (auto & [ column, last ] : it->second) scheduleNoteRetrigger(track_id, row_start, last, interval_ticks, volume_code);
  }

  // The same for one note, starting `row_start` samples into the block - what
  // a note's own Rxy fx does.
  void scheduleNoteRetrigger(int track_id, int row_start, const LastNote & last, int interval_ticks, int volume_code) {
    if (interval_ticks <= 0) return;
    int row_samples = getChannelConfiguration().getSampleInterval(tempo_);
    int tick_interval = std::max(1, row_samples / constants::TICKS_PER_ROW);
    float velocity = last.velocity;
    for (int tick = interval_ticks; tick < constants::TICKS_PER_ROW; tick += interval_ticks) {
      int offset = tick * tick_interval;
      if (offset >= row_samples) break;
      velocity = Command::retriggerVelocityStep(last.velocity, velocity, volume_code);
      if (velocity <= 0.0f) break;
      contextFor(track_id).addPendingEvent(track_id, row_start + offset, static_cast<short>(last.column), last.tuning, velocity, last.note_value,
                                           NoteCoordinate(song_structure_.getOrdinalFor(track_id), last.row, last.column), last.note_override);
    }
  }

  // YLxx/YRxx (Command::isAzimuthSlide()) - spreads constants::TICKS_PER_ROW
  // evenly-spaced nudges of `delta_per_tick` degrees across the row
  // currently starting at block-relative sample offset `row_start` (the
  // same block-relative numbering render()'s own note scheduling just
  // above already uses for its i+delay_samples offsets), each consumed by
  // InstrumentTrackState::render()'s chunked loop via RenderContext's
  // pending-azimuth-tick timeline. A tick landing beyond this block's own
  // remaining frames is simply carried forward by updateFrameOffset()
  // below, same as a note event scheduled near a block boundary already
  // is - so a command near the end of a block still applies all its
  // ticks, just spread across this call and the next.
  void scheduleAzimuthSlide(int track_id, int row_start, float delta_per_tick) {
    int row_samples = getChannelConfiguration().getSampleInterval(tempo_);
    int tick_interval = std::max(1, row_samples / constants::TICKS_PER_ROW);
    for (int tick = 1; tick <= constants::TICKS_PER_ROW; tick++) {
      int offset = tick * tick_interval;
      if (offset >= row_samples) break;
      contextFor(track_id).addPendingAzimuthTick(track_id, row_start + offset, delta_per_tick);
    }
  }

  // Bumped by every setPosition() call (never by the sequencer's own advance) - lets a PlaybackInfo
  // snapshot (see Player::createPlaybackEvent()) declare how many
  // position-editing control events it reflects. Controller::
  // moveEditPosition()/setEditPosition() (the sole callers that ever push
  // MOVE_POSITION/SET_POSITION - see their own comments) bump a matching
  // local counter and compare it against this value on every incoming
  // snapshot, so a snapshot generated by the audio thread's own periodic
  // per-block render (state_.renderBlock() runs on every audio callback
  // regardless of play state) *before* it got around to draining a
  // just-pushed control event can't clobber a more recent local prediction
  // with a stale one - without this, that stale snapshot briefly winning
  // the race (arriving at the UI thread after the local update) made the
  // pattern-editor cursor visibly jump back to the old row and then jump
  // forward again once a caught-up snapshot arrived.
  int getPositionEditSeq() const { return position_edit_seq_; }
  
  int getTempo() const { return tempo_; }

  // Raw, pre-send-bus-processing per-block sums (mono) - used by the UI's
  // raw-channel volume meter to show AuxA/AuxB levels before they're
  // folded into the shared reverb/chorus wet signal. Structurally empty (no
  // channels, still frame-sized) when no track sent anything this block.
  // Whether the song asks for the master limiter (the active buffer's decides, as the mix is one).
  bool limiterEnabled() const { return limiter_; }
  const AudioBuffer & getAuxASum() const { return aux_a_used_ ? aux_a_sum_ : empty_aux_; }
  const AudioBuffer & getAuxBSum() const { return aux_b_used_ ? aux_b_sum_ : empty_aux_; }

  // Rebuilt whenever song.getMajorVersion() has moved on since the last build
  // (see renderBlock()) - adding/removing/reordering a track while this
  // SongState is already playing, or between a stop and a resume, is
  // ordinary usage, not an edge case. Player.cpp's live-note dispatch
  // reuses this same instance rather than building its own, so a track's
  // live and pattern-driven NoteCoordinates always agree on its ordinal.
  const SongStructure & getSongStructure() const { return song_structure_; }

  // Live View: queues `target` for `track_id` - a clip index to launch,
  // LiveTrackInfo::kSilent to stop, kArrangement to follow the
  // arrangement again, or kNothingQueued to cancel - taking effect at the
  // start of the transport's next bar. `seq` is reported back in
  // getLiveSeq().
  void queueLaunch(int track_id, int target, int seq) {
    ::queueLaunch(live_tracks_, track_id, target);
    live_seq_ = std::max(live_seq_, seq);
  }
  // Live View: a launched scene's tempo (0: none) and time signature
  // (unset: none), or `clear_running` to hand the bars back to the song's,
  // taking effect with the clips - on the next bar, or at the first row
  // played when `immediate` (a stopped transport). The tempo is this
  // thread's own from then on and the signature's bars count from that row;
  // the UI mirrors both from the snapshot (getSceneSeq()). A new call
  // replaces one still waiting.
  // `scene` is the launched scene's index (-1: none), whose follow action
  // runs once it has played for its length. Any scene change, a manual
  // launch included, cancels the follow action still pending.
  void queueSceneChange(int tempo, TimeSignature signature, bool clear_running, bool immediate, int seq, int scene = -1) {
    pending_scene_ = {tempo > 0 || signature.isSet() || clear_running || scene >= 0, tempo, signature, clear_running, immediate, seq, scene};
    current_scene_ = -1;
    if (!pending_scene_.active) scene_seq_ = std::max(scene_seq_, seq);
  }
  int getSceneSeq() const { return scene_seq_; }
  // How many scenes a follow action has launched here.
  int getSceneFollowSeq() const { return scene_follow_seq_; }
  // The scene whose follow action is counting down (-1: none).
  int getCurrentScene() const { return current_scene_; }
  // The tempo the last scene change applied set (0: none) - what the UI
  // mirrors into the song, unlike a ZTxx's.
  int getSceneTempo() const { return scene_tempo_; }
  const RunningBars & getRunningBars() const { return running_bars_; }
  void setRunningBars(RunningBars running) { running_bars_ = running; }
  // The bars in force at `row` on this thread.
  BarGrid barsAt(int row) const { return ::barsAt(arrangement_bars_, running_bars_, row); }

  // A performance effect (PerformanceEffect.h) held on a track, at
  // `pressure` (0-127), or released (performance::kRelease). Never touches
  // the song: what is held lives here until it is released.
  void setPerformance(int track_id, PerformanceEffect effect, int pressure) {
    bool release = pressure < 0;
    auto & held = performance_[track_id];
    switch (effect) {
      case PerformanceEffect::DUCK:
        held.duck_gain = release ? 1.0f : performance::duckGain(pressure);
        break;
      case PerformanceEffect::THROW_A:
        held.throw_a = release ? 0.0f : 1.0f;
        break;
      case PerformanceEffect::THROW_B:
        held.throw_b = release ? 0.0f : 1.0f;
        break;
      case PerformanceEffect::ORBIT:
        held.orbit_turns_per_bar = release ? 0.0f : performance::orbitTurnsPerBar(pressure);
        break;
      case PerformanceEffect::STUTTER:
        holdRecording(held.audio.stutter_rows, held.audio.stutter_start, held.audio.stutter_delay, release ? 0.0f : performance::stutterSliceRows(pressure));
        break;
      case PerformanceEffect::SHUFFLE:
        holdRecording(held.audio.shuffle_rows, held.audio.shuffle_start, held.audio.shuffle_delay, release ? 0.0f : performance::shuffleSliceRows(pressure));
        break;
      case PerformanceEffect::ERODE:
        held.audio.erode = release ? -1.0f : performance::depth(pressure);
        break;
      case PerformanceEffect::SHATTER:
        held.audio.shatter = release ? -1.0f : performance::depth(pressure);
        break;
      case PerformanceEffect::CRUSH:
        held.audio.crush = release ? -1.0f : performance::depth(pressure);
        break;
      case PerformanceEffect::GATE:
        held.audio.gate_rows = release ? 0.0f : performance::gatePeriodRows(pressure);
        break;
      case PerformanceEffect::NONE:
        break;
    }
  }

  // Stutter and Shuffle: `rows` slices (0 released). A new one starts
  // recording on the next row, so its slices keep to the grid; with the
  // transport stopped there is no grid to wait for.
  void holdRecording(float & held_rows, bool & start, int & delay, float rows) {
    if (rows > 0.0f && held_rows == 0.0f) {
      start = true;
      delay = isPlaying() && getSamplePos() != 0 ? samplesUntilNextRow() : 0;
    }
    if (rows == 0.0f) start = false; // released before it started
    held_rows = rows;
  }

  // The length of a row in samples at the song's tempo, for a live glide.
  int rowSamples() const { return getChannelConfiguration().getSampleInterval(tempo_); }

  // Stops every launched clip now, releasing its voices, and forgets
  // everything queued - on a transport stop too (seq -1 for that).
  void silenceLive(int seq) {
    for (auto & [ track_id, live_track ] : live_tracks_) {
      if (live_track.clip_index >= 0) releaseLiveTrack(track_id, 0);
    }
    silenceLiveTracks(live_tracks_);
    current_scene_ = -1;
    live_seq_ = std::max(live_seq_, seq);
  }
  // Moves every launched clip's playhead by `delta` rows (a paused
  // transport's cursor move); same sequence number rule as above.
  void shiftLive(int delta, int seq) {
    shiftLiveTracks(live_tracks_, live_clock_, delta);
    // Resume at the start of the new row, not partway through the one
    // the pause landed in.
    sample_pos_ = 0;
    live_seq_ = std::max(live_seq_, seq);
  }
  const LiveTracks & getLiveTracks() const { return live_tracks_; }

  // What the sequencer reports of itself: position, tempo, running bars,
  // scene and live-clip state.
  struct SequencerView {
    bool playing = false;
    int sample_pos = 0, absolute_pos = 0, position_edit_seq = 0, tempo = 0;
    int live_clock = 0, live_start_clock = 0, live_seq = 0;
    int scene_seq = 0, scene_follow_seq = 0, scene_tempo = 0;
    RunningBars running_bars;
    LiveTracks live_tracks;
  };
  SequencerView currentView() const {
    SequencerView v;
    v.playing = is_playing_;
    v.sample_pos = sample_pos_;
    v.absolute_pos = absolute_pos_;
    v.position_edit_seq = position_edit_seq_;
    v.tempo = tempo_;
    v.live_clock = live_clock_;
    v.live_start_clock = live_start_clock_;
    v.live_seq = live_seq_;
    v.scene_seq = scene_seq_;
    v.scene_follow_seq = scene_follow_seq_;
    v.scene_tempo = scene_tempo_;
    v.running_bars = running_bars_;
    v.live_tracks = live_tracks_;
    return v;
  }
  // The sequencer as heard. With buffered tracks it is a lead ahead of the
  // sound (it schedules what is heard a lead later), so a position read from it
  // is too late for anyone playing to what they hear: this is the view the
  // sequencer had when it scheduled the block now being heard. What stamps
  // input (takes, notes written live) and what the screen follows read this,
  // not the sequencer's own.
  SequencerView heardView() const {
    if (!buffered_ || render_ahead_ <= 0 || views_.empty()) return currentView();
    const int64_t heard = play_position_ - render_ahead_;
    const SequencerView * best = &views_.front().second;
    for (auto & [position, view] : views_) {
      if (position > heard) break;
      best = &view;
    }
    return *best;
  }
  int getLiveClock() const { return live_clock_; }
  // The live clock when the transport last started.
  int getLiveStartClock() const { return live_start_clock_; }
  int getLiveSeq() const { return live_seq_; }

private:
  int tempo_ = 0;
  int swing_ = swing::kStraight;
  bool is_playing_ = false;
  bool recording_muted_ = false;
  int sample_pos_ = 0, absolute_pos_ = 0;
  int position_edit_seq_ = 0;
  // The notes still playing per track (last note-on per column), what 0Rxy retriggers.
  std::unordered_map<int, std::map<int, LastNote>> last_notes_; // track -> note column

  // 0Gxx's last rates per track and note column; key -1 is the track's own
  // (from the effect column). G00 repeats the column's, else the track's, and
  // does nothing with neither. A stop or seek forgets them.
  std::unordered_map<int, std::map<int, int>> last_glide_codes_;
  // 0Hxx's, the same way.
  std::unordered_map<int, std::map<int, int>> last_overtone_codes_;
  // 0Uxx/0Dxx's memory per track and YUxx/YDxx's for the song: the last
  // nonzero amount, shared by up and down.
  std::unordered_map<int, int> last_slide_codes_;
  int last_global_slide_code_ = 0;
  // Scratch kept between blocks and rows so the callback does not allocate for them.
  std::vector<const Track *> track_snapshot_;
  mutable std::vector<int> tempo_track_ids_;
  // A seek or restart: the song's pitch offset and the tempo are recomputed
  // from the arrangement before the next block plays (rescanGlobalPitch(),
  // rescanTempo()).
  bool arrangement_rescan_ = true;
  // The signed amount (sixteenths of a step) a slide command moves by,
  // remembering a nonzero one in `memory`.
  static int slideCode(const Command & command, int & memory) { return seek_index::slideAmount(command, memory); }
  // 0Hxx's `code` as a share of the whole change a frame, over a row of
  // `row_samples`.
  static float overtoneSharePerFrame(int code, int row_samples) {
    return static_cast<float>(code) / 16.0f / static_cast<float>(row_samples);
  }
  // A column's remembered rate in `codes` (last_glide_codes_ or
  // last_overtone_codes_), else its track's, else 0.
  static int rememberedCode(const std::unordered_map<int, std::map<int, int>> & codes, int track_id, int column) {
    auto track = codes.find(track_id);
    if (track == codes.end()) return 0;
    auto own = track->second.find(column);
    if (own != track->second.end()) return own->second;
    auto fallback = track->second.find(-1);
    return fallback == track->second.end() ? 0 : fallback->second;
  }
  // Performance effects held per track (setPerformance()).
  std::unordered_map<int, HeldPerformance> performance_;
  // Performance effects held on the master (masterPerformance()).
  PerformanceAudio master_audio_{0x6d617374u};
  float master_duck_ = 1.0f, master_duck_target_ = 1.0f;
  bool pending_break_ = false; // ZBxx seen on the row currently completing
  int pending_break_row_ = 0;
  // One context per top-level track, holding the timelines of the track and
  // everything under it, so a track can be rendered by whoever owns it, at its
  // own position. render_context_ is the template: it holds the song-wide
  // values (tempo, tuning, the song's pitch) and every change to them is
  // broadcast to all of the track contexts (forEachContext()).
  std::vector<std::shared_ptr<const TrackSummary>> latestSummaries() const {
    std::vector<std::shared_ptr<const TrackSummary>> out;
    for (auto & [id, board] : summaries_) {
      if (auto summary = board->take()) out.push_back(std::move(summary));
    }
    return out;
  }
  bool buffered_ = false;
  bool lockstep_ = false;
  int render_ahead_ = 0;
  // A seek: what was rendered ahead for the old position is dropped, the
  // playhead hears it fade out and the new position fade in a lead later.
  void dropRenderedAhead() {
    if (buffered_ && render_ahead_ > 0) seek_ops_pending_ = true;
    // A cursor moved while stopped changes nothing that is heard: nothing is being scheduled.
    if (!is_playing_) return;
    epoch_++;
    for (auto & left : playing_out_) left.fifo->cut(play_position_ + TrackFifo::kFadeFrames, epoch_);
    for (auto & [id, fifo] : fifos_) {
      fifo->cut(play_position_ + TrackFifo::kFadeFrames, epoch_);
      data_expected_from_[id] = play_position_ + aheadOf(id); // the first chunk of the new position
      lateness_[id].faded_last = false;
    }
    // The track the callback renders at the playhead has no FIFO to cut: what the sequencer queued
    // for it from the cut on belongs to the position the transport has left, so it is dropped (its
    // sounding voices ring on, as unbuffered, and live notes and monitored input are not touched).
    // The events of the new position come a lead later, as for every other track.
    for (int id : top_level_ids_) {
      if (aheadOf(id) != 0) continue;
      if (auto it = track_contexts_.find(id); it != track_contexts_.end()) it->second.dropQueuedFrom(TrackFifo::kFadeFrames);
      if (auto it = render_contexts_.find(id); it != render_contexts_.end()) it->second->dropQueuedFrom(TrackFifo::kFadeFrames);
    }
  }
  bool seek_ops_pending_ = false; // the next rescan's changes are a seek's
  bool seek_ops_ = false;         // globalOp() is being called for a seek or a pattern break
  // A seek's changes to the song-wide state, held for the realtime tracks until the
  // lead has passed: by the playhead they would come a lead before the events of the new position.
  std::unordered_map<int, std::vector<std::pair<int64_t, std::function<void(RenderContext &)>>>> delayed_ops_;

  uint64_t late_chunks_ = 0, late_recovered_ = 0;
  std::unordered_map<int, TrackLateness> lateness_;
  std::unordered_map<int, int64_t> data_expected_from_; // by track: where its FIFO is due to hold data
  uint32_t epoch_ = 0;        // counts seeks: what a FIFO holds from before one is cut
  int64_t play_position_ = 0; // absolute sample position of the block being rendered
  // What a job writes to is shared with it: dropping an entry here (a track removed, a FIFO made again for a new
  // block size) leaves a job already posted with the old object, which it fills and nobody reads.
  std::unordered_map<int, std::shared_ptr<TrackFifo>> fifos_;
  std::unordered_map<int, std::shared_ptr<TrackSummaryBoard>> summaries_;
  std::unordered_map<int, std::shared_ptr<ControlQueue>> control_queues_;
  TrackSummaryBoard & summaryFor(int id) {
    auto & board = summaries_[id];
    if (!board) board = std::make_shared<TrackSummaryBoard>();
    return *board;
  }
  // The realtime set (see setRealtimeTracks()): by top-level track.
  struct RealtimeEntry {
    bool wanted = false;    // the request names it
    int64_t keep_until = 0; // unless wanted: the playhead position before which it stays
  };
  std::unordered_map<int, RealtimeEntry> realtime_entries_;
  std::unordered_set<int> realtime_request_; // ids as asked for, which may be nested tracks
  int64_t realtime_hold_override_ = -1;
  int64_t realtimeHoldFrames() const {
    if (realtime_hold_override_ >= 0) return realtime_hold_override_;
    return static_cast<int64_t>(kRealtimeHoldSeconds * getChannelConfiguration().getAudioOutSampleRate());
  }
  int topLevelOf(int track_id) const {
    auto owner = context_owner_.find(track_id);
    return owner == context_owner_.end() ? track_id : owner->second;
  }
  // Brings the entries in line with the request: a track newly wanted is in, one no longer wanted
  // starts its hold.
  void resolveRealtimeTracks() {
    std::unordered_set<int> wanted;
    for (int id : realtime_request_) wanted.insert(topLevelOf(id));
    for (auto & [top, entry] : realtime_entries_) {
      const bool now = wanted.count(top) > 0;
      if (entry.wanted && !now) entry.keep_until = play_position_ + realtimeHoldFrames();
      entry.wanted = now;
    }
    for (int top : wanted) realtime_entries_[top].wanted = true;
    refreshLeads();
  }
  // Live voices a track holds, what keeps it in the set past its hold. Only for a track the callback
  // renders (a worker may be using the others).
  static int liveVoicesUnder(TrackState & track) {
    int n = 0;
    if (auto * leaf = dynamic_cast<LeafTrackState *>(&track)) n += leaf->liveVoiceCount();
    for (auto & [id, child] : track.getChildren()) n += liveVoicesUnder(*child);
    return n;
  }
  // At the start of a block: the tracks whose hold is over and that no live voice keeps leave the set.
  void expireRealtimeTracks() {
    bool changed = false;
    for (auto it = realtime_entries_.begin(); it != realtime_entries_.end();) {
      auto & [top, entry] = *it;
      bool leave = false;
      if (!entry.wanted && play_position_ >= entry.keep_until) {
        if (aheadOf(top) != 0 || worker_owned_.count(top)) {
          leave = true; // not there yet: nothing live can be sounding in it
        } else if (auto * track = getChildByInternalId(top)) {
          leave = liveVoicesUnder(*track) == 0;
        } else {
          leave = true; // the track is gone
        }
      }
      if (leave) {
        it = realtime_entries_.erase(it);
        changed = true;
      } else {
        ++it;
      }
    }
    if (changed) refreshLeads();
  }

  // True while the callback is the track's renderer at the playhead itself
  // (not while it is still moving towards or away from that).
  bool isRealtimeTrack(int track_id) const {
    const int top = topLevelOf(track_id);
    return realtime_entries_.count(top) && aheadOf(top) == 0;
  }
  // How far a track's render position is ahead of the playhead: the lead for a
  // buffered track, 0 for the realtime one. A change of which track is
  // realtime moves the two apart (or together) one block at a time, the
  // callback rendering extra frames or none, so nothing is cut or repeated.
  int targetAhead(int top) const { return realtime_entries_.count(top) ? 0 : render_ahead_; }
  int aheadOf(int top) const {
    auto it = ahead_.find(top);
    return it == ahead_.end() ? targetAhead(top) : it->second;
  }
  std::unordered_map<int, int> ahead_;
  // The sequencer's view after each block it scheduled, by the playhead
  // position the block ends at; kept for one lead (heardView()).
  std::deque<std::pair<int64_t, SequencerView>> views_;
  void recordSequencerView(int frames) {
    if (!buffered_ || render_ahead_ <= 0) {
      views_.clear();
      return;
    }
    const int64_t end = play_position_ + frames;
    views_.emplace_back(end, currentView());
    const int64_t heard = end - render_ahead_;
    while (views_.size() > 1 && views_[1].first <= heard) views_.pop_front();
  }
  std::unordered_set<int> worker_owned_; // tracks a worker may be rendering
  // Jobs posted for a track and jobs its worker has finished: the callback
  // takes a track's state back only when they are equal, never by waiting.
  struct JobProgress {
    uint64_t posted = 0;           // the audio thread only
    std::atomic<bool> retired{false};
    std::atomic<uint64_t> done{0}; // bumped by the worker at the end of a job
    // What the worker's jobs cost (WorkerTimes); written by the worker, read by the audio thread.
    std::atomic<uint64_t> chunks{0};
    std::atomic<int64_t> render_ns_total{0}, render_ns_max{0}, turnaround_ns_max{0};
    std::atomic<uint64_t> over_quarter_lead{0}, over_half_lead{0};
    bool finished() const { return done.load(std::memory_order_acquire) == posted; }
  };
  std::unordered_map<int, std::shared_ptr<JobProgress>> job_progress_;
  std::unordered_map<int, std::vector<std::function<void(RenderContext &)>>> carried_ops_; // by track: a dropped job's song-wide changes
  uint64_t handover_late_ = 0;
  // What the callback itself spent rendering tracks at the playhead (the realtime ones, and a
  // track on its way to or from there): summed, and the worst block's.
  int64_t realtime_block_ns_ = 0, realtime_total_ns_ = 0, realtime_max_ns_ = 0;
  int realtime_in_block_ = 0;
  // Buffered tracks are rendered at the moment the playhead is a lead before
  // where they sound; the realtime track is rendered at the playhead, so its
  // own events are scheduled a lead later to match.
  void refreshLeads() {
    if (!buffered_) return;
    for (auto & [id, context] : track_contexts_) context.setScheduleLead(render_ahead_ - aheadOf(id));
  }

  AudioBuffer renderFed(TrackState & child, int id, int frames, const CompiledTracks & tracks) {
    auto & context = feedRenderContext(id);
    context.setTracks(&tracks);
    render_profile::current = id;
    auto data = child.renderJoined(frames, *tracks.pool, context);
    context.updateFrameOffset(-frames);
    return data;
  }

  // Hands a track's block to its worker: the sequencer's queued entries
  // (moved out of its context), the song-wide changes, and what is needed to
  // render and file the chunk. The worker owns the track's state until
  // its jobs have run and the tree changes, or it is retired.
  void postToWorker(TrackState & child, int id, int frames, const std::shared_ptr<const CompiledTracks> & tracks,
                    const std::shared_ptr<const std::vector<std::function<void(RenderContext &)>>> & ops, const std::shared_ptr<TrackFifo> & fifo_ref) {
    std::shared_ptr<const std::vector<std::function<void(RenderContext &)>>> job_ops = ops;
    auto & queued = contextFor(id);
    auto entries = std::make_shared<RenderContext>(std::move(queued));
    queued = entries->withoutQueued();
    auto render_it = render_contexts_.find(id);
    if (render_it == render_contexts_.end()) render_it = render_contexts_.emplace(id, std::make_shared<RenderContext>(render_context_.withoutQueued())).first;
    std::shared_ptr<RenderContext> context = render_it->second;
    std::shared_ptr<ControlQueue> controls;
    if (auto queue = control_queues_.find(id); queue != control_queues_.end()) controls = queue->second;
    // Changes to the song-wide state that a job dropped for want of room carried: this one brings them.
    auto & carried = carried_ops_[id];
    if (!carried.empty()) {
      auto merged = std::make_shared<std::vector<std::function<void(RenderContext &)>>>(carried);
      if (ops) merged->insert(merged->end(), ops->begin(), ops->end());
      job_ops = merged;
    }
    const uint64_t control_limit = controls ? controls->posted() : 0; // the calls made for this chunk
    summaryFor(id);
    std::shared_ptr<TrackSummaryBoard> board = summaries_[id];
    TrackState * track = &child;
    std::shared_ptr<TrackFifo> out = fifo_ref;
    RenderWorkers * pool_of_workers = workers_.get();
    auto & progress = job_progress_[id];
    if (!progress) progress = std::make_shared<JobProgress>();
    std::shared_ptr<JobProgress> done_count = progress;
    const int64_t position = play_position_ + render_ahead_;
    const uint32_t epoch = epoch_;
    const auto posted_at = std::chrono::steady_clock::now();
    const int64_t lead_ns = static_cast<int64_t>(1e9 * render_ahead_ / std::max(1, getChannelConfiguration().getAudioOutSampleRate()));
    const bool posted = workers_->post(id, [=]() {
      // A replacement state no longer needs this job. A block-size change
      // also abandons the FIFO but keeps the state, so those jobs still
      // advance voices and controls before the new-size jobs arrive.
      if (done_count->retired.load(std::memory_order_acquire)) {
        done_count->done.fetch_add(1, std::memory_order_release);
        return;
      }
      const auto started = std::chrono::steady_clock::now();
      const InstrumentPool & pool = *tracks->pool;
      if (controls) {
        controls->drain(*track, pool, control_limit);
        if (controls->takeOverflow()) releaseAllVoices(*track); // a call was dropped: a release may have been
      }
      if (job_ops)
        for (auto & op : *job_ops) op(*context);
      context->takeQueuedFrom(*entries);
      context->setTracks(tracks.get());
      auto data = track->renderJoined(frames, pool, *context);
      context->updateFrameOffset(-frames);
      auto summary = track->summarize(id);
      const auto rendered = std::chrono::steady_clock::now();
      // The consumer frees slots as the playhead passes them; wait for one. Not while the consumer
      // itself waits for the workers to go idle (a track tree change): it cannot free any, so the
      // chunk is dropped, as a late one is.
      while (!out->abandoned() && out->queued() >= out->capacity() && !pool_of_workers->stopping() && !pool_of_workers->idleWanted()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
      if (!out->abandoned()) out->push(position, std::move(data), epoch);
      board->publish(std::move(summary));
      auto ns = [](auto from, auto to) { return std::chrono::duration_cast<std::chrono::nanoseconds>(to - from).count(); };
      const int64_t render_ns = ns(started, rendered), turnaround_ns = ns(posted_at, rendered);
      done_count->chunks.fetch_add(1, std::memory_order_relaxed);
      if (turnaround_ns > lead_ns / 4) done_count->over_quarter_lead.fetch_add(1, std::memory_order_relaxed);
      if (turnaround_ns > lead_ns / 2) done_count->over_half_lead.fetch_add(1, std::memory_order_relaxed);
      done_count->render_ns_total.fetch_add(render_ns, std::memory_order_relaxed);
      if (render_ns > done_count->render_ns_max.load(std::memory_order_relaxed)) done_count->render_ns_max.store(render_ns, std::memory_order_relaxed);
      if (turnaround_ns > done_count->turnaround_ns_max.load(std::memory_order_relaxed)) done_count->turnaround_ns_max.store(turnaround_ns, std::memory_order_relaxed);
      done_count->done.fetch_add(1, std::memory_order_release);
    });
    if (posted) {
      progress->posted++;
      carried.clear();
    } else {
      // Kept for the next job to apply first, in order; the chunk's queued events are dropped on
      // purpose (they cannot be put back at the right frames), and the notes they might have ended
      // are let go below.
      if (job_ops) carried = *job_ops;
      // The worker's queue is full, which takes a thousand chunks: this one is skipped, as
      // if it were late, and the notes its events may have ended are let go.
      auto & queue = control_queues_[id];
      if (!queue) queue = std::make_shared<ControlQueue>();
      queue->markOverflow();
    }
  }

  static void releaseAllVoices(TrackState & track) {
    if (auto * leaf = dynamic_cast<LeafTrackState *>(&track)) leaf->stopAllVoices();
    for (auto & [id, child] : track.getChildren()) releaseAllVoices(*child);
  }
  // The callback's own drain of a track's calls (when it, not a worker, renders the track).
  void drainControls(ControlQueue & queue, TrackState & track, const InstrumentPool & pool) {
    queue.drain(track, pool);
    if (queue.takeOverflow()) releaseAllVoices(track);
  }

  // Chunks that can be in flight: a lead's worth of blocks, twice over, and some.
  size_t fifoCapacity(int frames) const { return static_cast<size_t>(2 * (render_ahead_ / std::max(1, frames)) + 8); }
  // The block size changed (a device change): replace the FIFOs and let jobs
  // for the old size finish advancing their track without waiting to publish.
  void resizeFifos(int frames) {
    // A job posted for the old size fills the old FIFO, which nothing reads any more.
    for (auto & [id, fifo] : fifos_) {
      fifo->abandon();
      fifo = std::make_shared<TrackFifo>(fifoCapacity(frames));
      fifo->flush(play_position_ + aheadOf(id));
      data_expected_from_[id] = play_position_ + aheadOf(id);
    }
  }
  int fifo_frames_ = 0; // the block size the FIFOs are sized for
 public:
  // Tests: how many chunks a track's FIFO holds.
  size_t fifoCapacityForTest(int id) const {
    auto it = fifos_.find(id);
    return it == fifos_.end() ? 0 : it->second->capacity();
  }

 private:
  std::shared_ptr<TrackFifo> & fifoRefFor(int id, int frames, int64_t origin) {
    auto & fifo = fifos_[id];
    if (!fifo) {
      fifo = std::make_shared<TrackFifo>(fifoCapacity(frames));
      fifo->flush(origin);
      data_expected_from_[id] = origin;
    }
    return fifo;
  }
  TrackFifo & fifoFor(int id, int frames, int64_t origin) { return *fifoRefFor(id, frames, origin); }

  AudioBuffer renderBuffered(int frames, const std::shared_ptr<const CompiledTracks> & tracks) {
    const InstrumentPool & pool = *tracks->pool;
    if (fifo_frames_ != frames) {
      if (fifo_frames_ != 0) resizeFifos(frames);
      fifo_frames_ = frames;
    }
    block_serial_++;
    expireRealtimeTracks();
    realtime_block_ns_ = 0;
    realtime_in_block_ = 0;
    std::vector<AudioBuffer> heard;
    std::shared_ptr<const std::vector<std::function<void(RenderContext &)>>> ops;
    if (workers_ && !block_ops_.empty()) ops = std::make_shared<const std::vector<std::function<void(RenderContext &)>>>(block_ops_);
    for (auto it = summaries_.begin(); it != summaries_.end();) {
      if (std::any_of(getChildren().begin(), getChildren().end(), [&](auto & c) { return c.first == it->first; }))
        ++it;
      else
        it = summaries_.erase(it);
    }
    for (auto it = control_queues_.begin(); it != control_queues_.end();) {
      if (std::any_of(getChildren().begin(), getChildren().end(), [&](auto & c) { return c.first == it->first; }))
        ++it;
      else
        it = control_queues_.erase(it);
    }
    for (auto it = fifos_.begin(); it != fifos_.end();) {
      if (std::any_of(getChildren().begin(), getChildren().end(), [&](auto & c) { return c.first == it->first; }))
        ++it;
      else {
        it->second->abandon();
        it = fifos_.erase(it);
      }
    }
    for (auto it = ahead_.begin(); it != ahead_.end();) {
      if (std::any_of(getChildren().begin(), getChildren().end(), [&](auto & c) { return c.first == it->first; }))
        ++it;
      else {
        worker_owned_.erase(it->first);
        job_progress_.erase(it->first);
        lateness_.erase(it->first);
        it = ahead_.erase(it);
      }
    }
    for (auto & [id, child] : getChildren()) {
      const int target = targetAhead(id);
      const int ahead = ahead_.try_emplace(id, target).first->second;
      const bool steady = ahead == target && target > 0;
      if (steady && workers_) {
        auto fifo_ref = fifoRefFor(id, frames, play_position_ + ahead);
        auto & fifo = *fifo_ref;
        worker_owned_.insert(id);
        postToWorker(*child, id, frames, tracks, ops, fifo_ref);
        bool gap = false, faded_early = false;
        fifo.setLookahead(ahead - frames); // what the worker has delivered beyond this block, if it is on time
        heard.push_back(fifo.read(play_position_, frames, getChannelConfiguration(), &gap, &faded_early));
        // Data was due from `expected` on; a hole after that is a worker that was late.
        auto & late = lateness_[id];
        const bool due = play_position_ >= data_expected_from_[id];
        if (gap && due) {
          late_chunks_++;
          late.holes++;
        } else if (late.faded_last && !gap) {
          late_recovered_++;
          late.recovered++;
        }
        late.faded_last = faded_early && due;
        continue;
      }
      // The callback renders this track: once the worker has finished its jobs, which
      // it has by the time the FIFO's lead has played out. Until then nothing here
      // touches the track's state.
      if (worker_owned_.count(id)) {
        if (job_progress_[id]->finished()) {
          worker_owned_.erase(id);
        } else {
          auto & fifo = fifoFor(id, frames, play_position_ + ahead);
          fifo.setLookahead(0);
          // The render position stays where it is as the playhead moves on, but not
          // past the playhead: a worker that is still busy then makes this a late block.
          if (ahead - frames < frames) handover_late_++;
          ahead_[id] = std::max(ahead - frames, frames);
          heard.push_back(fifo.read(play_position_, frames, getChannelConfiguration()));
          continue;
        }
      }
      if (auto queue = control_queues_.find(id); queue != control_queues_.end()) drainControls(*queue->second, *child, pool);
      if (ahead == 0 && target == 0) {
        const auto began = std::chrono::steady_clock::now();
        heard.push_back(renderFed(*child, id, frames, *tracks));
        summaryFor(id).publish(child->summarize(id));
        realtime_block_ns_ += std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - began).count();
        realtime_in_block_++;
        continue;
      }
      // Rendered ahead of the playhead, here (no workers) or while moving
      // between the two: `total` frames from the render position, `frames`
      // being what the playhead moves on; the difference is the change in
      // how far ahead the track is.
      auto & fifo = fifoFor(id, frames, play_position_ + ahead);
      // Judged only while the track holds its lead; moving towards or away from the playhead it has none to judge.
      fifo.setLookahead(ahead == target ? std::max(0, ahead - frames) : 0);
      if (ahead == 0) {
        fifo.flush(play_position_); // leaving the playhead
        data_expected_from_[id] = play_position_;
      }
      const int step = std::clamp(target - ahead, -frames, frames);
      const int total = frames + step;
      const auto began = std::chrono::steady_clock::now();
      for (int done = 0; done < total;) {
        const int n = std::min(frames, total - done);
        fifo.push(play_position_ + ahead + done, renderFed(*child, id, n, *tracks), epoch_);
        done += n;
      }
      if (ahead == 0 || target == 0) { // moving to or from the playhead: the callback's own work
        realtime_block_ns_ += std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - began).count();
        realtime_in_block_++;
      }
      ahead_[id] = ahead + step;
      summaryFor(id).publish(child->summarize(id));
      heard.push_back(fifo.read(play_position_, frames, getChannelConfiguration()));
    }
    for (auto & left : playing_out_) heard.push_back(left.fifo->read(play_position_, frames, getChannelConfiguration()));
    playing_out_.erase(std::remove_if(playing_out_.begin(), playing_out_.end(), [&](auto & left) { return play_position_ + frames >= left.until; }), playing_out_.end());
    block_ops_.clear();
    block_op_seek_.clear();
    realtime_total_ns_ += realtime_block_ns_;
    realtime_max_ns_ = std::max(realtime_max_ns_, realtime_block_ns_);
    if (workers_ && lockstep_) workers_->waitIdle();
    play_position_ += frames;
    return sumChildren(heard, frames, getChannelConfiguration());
  }

  RenderContext render_context_;
  std::unordered_map<int, RenderContext> track_contexts_;
  std::unordered_map<int, int> context_owner_; // internal id of any track -> its top-level track's

  // Changes to the song-wide state (not queued entries): applied to the
  // reference context at once; with buffered tracks also kept, in order, for
  // the renderers' contexts, which apply them before taking the next block's
  // entries.
  // `f` outlives the call (a worker runs it later): capture by value.
  template <typename F>
  void globalOp(F f) {
    if (!buffered_) {
      forEachContext(f);
      return;
    }
    f(render_context_);
    block_ops_.push_back(std::move(f));
    block_op_seek_.push_back(seek_ops_);
  }
  std::vector<std::function<void(RenderContext &)>> block_ops_;
  std::vector<bool> block_op_seek_; // which of them a seek or a pattern break made (held a lead for the realtime track)
  uint64_t block_serial_ = 0;
  std::unordered_map<int, uint64_t> ops_block_;            // by track: the block whose ops its context has had
  std::unordered_map<int, std::shared_ptr<RenderContext>> render_contexts_; // the renderers' own, by top-level track
  bool tuning_sent_ = false;
  float sent_standard_pitch_ = 0;
  int sent_edo_steps_ = 0;
  just_intonation::ScaleCorrections sent_scale_corrections_;

  // The context a track is rendered with. Not the one the sequencer queues
  // into: this one is the renderer's, fed block by block with the ops and the
  // entries the sequencer made for it.
  RenderContext & feedRenderContext(int track_id) {
    auto it = render_contexts_.find(track_id);
    if (it == render_contexts_.end()) it = render_contexts_.emplace(track_id, std::make_shared<RenderContext>(render_context_.withoutQueued())).first;
    auto & context = *it->second;
    // A seek's changes wait for the lead on the track the callback renders at the playhead.
    const bool at_playhead = buffered_ && render_ahead_ > 0 && aheadOf(track_id) == 0;
    auto & delayed = delayed_ops_[track_id];
    // A track may be rendered in several chunks in a block (moving off the playhead): once each.
    const bool apply_now = ops_block_[track_id] != block_serial_;
    ops_block_[track_id] = block_serial_;
    // A worker's job that was dropped for want of room left its song-wide changes for the track's
    // next job; when the callback has become the track's renderer first, it brings them. They come
    // before anything the context holds that has not begun.
    if (auto carried = carried_ops_.find(track_id); carried != carried_ops_.end() && !carried->second.empty()) {
      auto kept = context.takeNotYetBegun();
      for (auto & op : carried->second) op(context);
      context.restoreNotYetBegun(std::move(kept));
      carried->second.clear();
    }
    for (size_t i = 0; apply_now && i < block_ops_.size(); i++) {
      if (at_playhead && block_op_seek_[i])
        delayed.emplace_back(play_position_ + render_ahead_, block_ops_[i]);
      else
        block_ops_[i](context);
    }
    // What the context holds that has not begun was queued after the delayed changes were made
    // (a lead after them, by the sequencer): set aside while they are applied, so a seek's or a
    // pattern break's noteTransportJump() drops what came before it and not the new position's
    // first slides, as a worker's context (which takes a chunk's entries after its ops) has it.
    const bool any_due = std::any_of(delayed.begin(), delayed.end(), [&](auto & op) { return !at_playhead || op.first <= play_position_; });
    if (any_due) {
      auto kept = context.takeNotYetBegun();
      for (auto op = delayed.begin(); op != delayed.end();) {
        if (!at_playhead || op->first <= play_position_) {
          op->second(context);
          op = delayed.erase(op);
        } else {
          ++op;
        }
      }
      context.restoreNotYetBegun(std::move(kept));
    }
    context.takeQueuedFrom(contextFor(track_id));
    return context;
  }

  template <typename F>
  void forEachContext(F && f) {
    f(render_context_);
    for (auto & [id, context] : track_contexts_) f(context);
  }
  // The context of the top-level track that `track_id` is, or sits under.
  RenderContext & contextFor(int track_id) {
    auto owner = context_owner_.find(track_id);
    int key = owner == context_owner_.end() ? track_id : owner->second;
    auto it = track_contexts_.find(key);
    if (it == track_contexts_.end()) {
      it = track_contexts_.emplace(key, buffered_ ? render_context_.withoutQueued() : render_context_).first;
      if (buffered_) it->second.setScheduleLead(render_ahead_ - aheadOf(key));
    }
    return it->second;
  }
  // With buffered tracks, every top-level track has both contexts before the
  // sequencer queues anything, so a song-wide change made while scheduling
  // reaches all of them, and a track added mid-song starts from the reference
  // state (a slide in flight included).
  void ensureContexts() {
    if (!buffered_) return;
    for (int id : top_level_ids_) {
      if (!track_contexts_.count(id)) {
        auto it = track_contexts_.emplace(id, render_context_.withoutQueued()).first;
        it->second.setScheduleLead(render_ahead_ - aheadOf(id));
      }
      if (!render_contexts_.count(id)) render_contexts_.emplace(id, std::make_shared<RenderContext>(render_context_));
    }
  }
  std::vector<int> top_level_ids_;

  // Whether `state` is still what `track` would be made into: the same tracks in the same nesting (their
  // order does not matter to what they sound like) and the same pool instruments.
  static bool matchesTrack(const TrackState & state, const Track & track) {
    if (track.getType() == TrackType::INSTRUMENT_CONTROL) {
      auto * instrument_state = dynamic_cast<const InstrumentTrackState *>(&state);
      if (!instrument_state || instrument_state->getInstrumentId() != static_cast<const InstrumentTrack &>(track).getInstrumentId()) return false;
    }
    if (state.getChildren().size() != track.getChildren().size()) return false;
    for (auto & child : track.getChildren()) {
      auto & states = state.getChildren();
      auto it = std::find_if(states.begin(), states.end(), [&](const auto & entry) { return entry.first == child->getInternalId(); });
      if (it == states.end() || !matchesTrack(*it->second, *child)) return false;
    }
    return true;
  }

  // The tracks were added, removed, wrapped, unwrapped or moved: makes the states of the top-level tracks this
  // touched anew, with the parts of the old ones that still have a place, so what is sounding goes on. A
  // track that is gone loses its state.
  void restructureTracks(const CompiledTracks & content, int frames) {
    auto & tracks = content.master->getChildren();
    std::vector<int> stale;
    for (auto & [id, state] : getChildren()) {
      auto it = std::find_if(tracks.begin(), tracks.end(), [wanted = id](const auto & track) { return track->getInternalId() == wanted; });
      if (it == tracks.end() || !matchesTrack(*state, **it)) stale.push_back(id);
    }
    if (stale.empty()) return;

    TrackGraft graft;
    // Late tracks are waited for together, whatever their number: the callback has one block for all of them.
    const auto block = std::chrono::microseconds(static_cast<int64_t>(1e6 * frames / std::max(1, getChannelConfiguration().getAudioOutSampleRate())));
    const auto wait_until = std::chrono::steady_clock::now() + std::min<std::chrono::microseconds>(block / 2, std::chrono::milliseconds(4));
    std::erase_if(stale, [&](int id) {
      if (workerIsDone(id, wait_until)) return false;
      // What it holds can't be used, and is given up.
      if (auto state = getChildByInternalId(id)) forgetScheduled(id, *state);
      retireTrackState(id);
      return true;
    });
    alignSources(stale, content, frames);

    struct Old {
      size_t place;
      Splice::Frame last;
      std::vector<int> ids; // of the tracks in it
      bool taken = false;   // its queues, FIFO and place in time went to a new top-level track
    };
    std::map<int, Old> olds;
    for (int id : stale) {
      auto & children = getChildren();
      auto it = std::find_if(children.begin(), children.end(), [id](const auto & entry) { return entry.first == id; });
      auto & old = olds[id];
      old.place = static_cast<size_t>(it - children.begin()) + olds.size() - 1;
      auto state = releaseChild(id);
      if (auto queue = control_queues_.find(id); queue != control_queues_.end()) drainControls(*queue->second, *state, *content.pool);
      old.last = state->splice().last();
      collectIds(id, *state, old.ids);
      graft.add(id, std::move(state));
    }

    struct New {
      size_t place;
      int id;
      std::unique_ptr<TrackState> state;
    };
    std::vector<New> made;
    for (auto & track : tracks) {
      const int id = track->getInternalId();
      if (std::any_of(getChildren().begin(), getChildren().end(), [id](const auto & entry) { return entry.first == id; })) continue;
      std::vector<int> ids;
      collectTrackIds(*track, ids);
      // The old top-level tracks whose parts this one has, the one that was this track first.
      std::vector<int> sources;
      for (auto & [old_id, old] : olds) {
        if (std::any_of(old.ids.begin(), old.ids.end(), [&](int part) { return graft.holds(part) && std::find(ids.begin(), ids.end(), part) != ids.end(); })) sources.push_back(old_id);
      }
      if (sources.empty()) continue; // a new track: made when the block looks it up
      std::stable_partition(sources.begin(), sources.end(), [id](int source) { return source == id; });
      auto state = graft.graft(id, track->createStateTree(getChannelConfiguration(), song_structure_));
      state->splice().joinTo(takeOver(sources, id, olds));
      made.push_back({olds[sources.front()].place, id, std::move(state)});
    }
    old_contexts_.clear();
    std::stable_sort(made.begin(), made.end(), [](const New & a, const New & b) { return a.place < b.place; });
    for (auto & entry : made) {
      auto & children = getChildren();
      children.emplace(children.begin() + static_cast<std::ptrdiff_t>(std::min(entry.place, children.size())), entry.id, std::move(entry.state));
    }
    for (auto & [id, state] : graft.takeLoose()) {
      forgetScheduled(id, *state);
      retire::later(std::move(state));
    }
    for (auto & state : graft.takeLeftOver()) retire::later(std::move(state));
    for (auto & [id, old] : olds) {
      if (!old.taken && !std::any_of(getChildren().begin(), getChildren().end(), [wanted = id](const auto & entry) { return entry.first == wanted; })) forgetTopLevel(id);
    }
  }

  // Whether the state of a top-level track may be taken from its worker. The jobs posted so far
  // have usually run by now; one that hasn't is waited for until `until`.
  bool workerIsDone(int top, std::chrono::steady_clock::time_point until) {
    auto it = job_progress_.find(top);
    if (it == job_progress_.end() || it->second->finished()) return true;
    while (!it->second->finished()) {
      if (std::chrono::steady_clock::now() >= until) return false;
      std::this_thread::sleep_for(std::chrono::microseconds(50));
    }
    return true;
  }

  // Tracks going into one top-level track have to be rendered as far as each other, since it has one render
  // position. One that is behind (the callback renders it at the playhead) is brought up to the furthest here:
  // its events are queued a lead ahead, and what this makes plays out of its FIFO.
  void alignSources(const std::vector<int> & stale, const CompiledTracks & content, int frames) {
    if (!buffered_ || render_ahead_ <= 0) return;
    for (auto & track : content.master->getChildren()) {
      std::vector<int> ids, sources;
      collectTrackIds(*track, ids);
      int furthest = 0;
      for (int id : stale) {
        std::vector<int> parts;
        collectIds(id, *getChildByInternalId(id), parts);
        if (std::none_of(parts.begin(), parts.end(), [&](int part) { return std::find(ids.begin(), ids.end(), part) != ids.end(); })) continue;
        sources.push_back(id);
        furthest = std::max(furthest, aheadOf(id));
      }
      for (int id : sources) catchUp(id, furthest, content, frames);
    }
  }
  void catchUp(int id, int target, const CompiledTracks & content, int frames) {
    int ahead = aheadOf(id);
    if (ahead >= target) return;
    auto & state = *getChildByInternalId(id);
    if (auto queue = control_queues_.find(id); queue != control_queues_.end()) drainControls(*queue->second, state, *content.pool);
    auto & fifo = fifoFor(id, frames, play_position_ + ahead);
    if (ahead == 0) {
      fifo.flush(play_position_);
      data_expected_from_[id] = play_position_;
    }
    while (ahead < target) {
      const int n = std::min(frames, target - ahead);
      fifo.push(play_position_ + ahead, renderFed(state, id, n, content), epoch_);
      ahead += n;
      ahead_[id] = ahead;
    }
  }

  static void collectIds(int id, const TrackState & state, std::vector<int> & ids) {
    ids.push_back(id);
    for (auto & [child_id, child] : state.getChildren()) collectIds(child_id, *child, ids);
  }
  static void collectTrackIds(const Track & track, std::vector<int> & ids) {
    ids.push_back(track.getInternalId());
    for (auto & child : track.getChildren()) collectTrackIds(*child, ids);
  }

  // The top-level track `to` goes on where the ones it was made from are: with the queued events
  // and what is rendered ahead of the first of them that no other has taken, and the events of the
  // rest, whose rendered sound plays out beside it. Returns the sample its sound goes on from.
  template <typename Olds>
  Splice::Frame takeOver(const std::vector<int> & sources, int to, Olds & olds) {
    Splice::Frame last;
    bool leads = false;
    for (int from : sources) {
      auto & old = olds[from];
      if (old.taken) { // split: the events of all its tracks are in its contexts, wherever they went
        if (!leads) copyContexts(old_contexts_[from], to);
        continue;
      }
      old.taken = true;
      old_contexts_[from] = contextsOf(from);
      if (!leads) {
        leads = true;
        last = old.last;
        moveTopLevel(from, to);
        continue;
      }
      copyContexts(old_contexts_[from], to);
      const bool ahead = buffered_ && aheadOf(from) > 0;
      if (auto fifo = fifos_.find(from); ahead && fifo != fifos_.end() && aheadOf(to) >= aheadOf(from)) {
        fifo->second->setLookahead(TrackFifo::kFadeFrames); // nothing follows: it fades out at its end
        playing_out_.push_back({fifo->second, play_position_ + aheadOf(from)});
      } else if (!ahead) {
        if (last.size() < old.last.size()) last.resize(old.last.size());
        for (size_t s = 0; s < old.last.size(); s++) last[s] += old.last[s];
      }
      forgetTopLevel(from);
    }
    return last;
  }

  struct Contexts {
    std::optional<RenderContext> queued, rendering;
  };
  Contexts contextsOf(int top) {
    Contexts contexts;
    if (auto it = track_contexts_.find(top); it != track_contexts_.end()) contexts.queued = it->second;
    if (auto it = render_contexts_.find(top); it != render_contexts_.end()) contexts.rendering = *it->second;
    return contexts;
  }
  void copyContexts(const Contexts & from, int to) {
    if (from.queued) {
      auto [it, fresh] = track_contexts_.try_emplace(to, *from.queued);
      if (!fresh) it->second.takeTrackEventsFrom(*from.queued);
    }
    if (from.rendering) {
      auto it = render_contexts_.find(to);
      if (it == render_contexts_.end())
        render_contexts_.emplace(to, std::make_shared<RenderContext>(*from.rendering));
      else
        it->second->takeTrackEventsFrom(*from.rendering);
    }
  }
  std::map<int, Contexts> old_contexts_; // while restructureTracks() runs

  template <typename Map>
  static void moveKey(Map & map, int from, int to) {
    auto node = map.extract(from);
    if (node.empty()) return;
    map.erase(to);
    node.key() = to;
    map.insert(std::move(node));
  }
  void moveTopLevel(int from, int to) {
    // What was called on the old states has been done, and the worker's jobs have run.
    control_queues_.erase(from);
    if (from == to) return;
    worker_owned_.erase(from);
    job_progress_.erase(from);
    moveKey(track_contexts_, from, to);
    moveKey(render_contexts_, from, to);
    moveKey(fifos_, from, to);
    moveKey(summaries_, from, to);
    moveKey(ahead_, from, to);
    moveKey(lateness_, from, to);
    moveKey(data_expected_from_, from, to);
    moveKey(carried_ops_, from, to);
    moveKey(delayed_ops_, from, to);
    moveKey(ops_block_, from, to);
    moveKey(realtime_entries_, from, to);
  }
  void forgetTopLevel(int top) {
    control_queues_.erase(top);
    worker_owned_.erase(top);
    job_progress_.erase(top);
    track_contexts_.erase(top);
    render_contexts_.erase(top);
    fifos_.erase(top);
    summaries_.erase(top);
    ahead_.erase(top);
    lateness_.erase(top);
    data_expected_from_.erase(top);
    carried_ops_.erase(top);
    delayed_ops_.erase(top);
    ops_block_.erase(top);
    if (auto it = realtime_entries_.find(top); it != realtime_entries_.end() && !it->second.wanted) realtime_entries_.erase(it);
  }
  // What was rendered ahead for a track that has gone into another, which renders it from there on.
  struct PlayingOut {
    std::shared_ptr<TrackFifo> fifo;
    int64_t until;
  };
  std::vector<PlayingOut> playing_out_;

  // A clip or bed that is playing starts again, where it has got to, in the state made next.
  void forgetScheduled(int track_id, const TrackState & state) {
    last_active_clip_index_by_track_.erase(track_id);
    last_background_by_track_.erase(track_id);
    last_notes_.erase(track_id);
    for (auto & [id, child] : state.getChildren()) forgetScheduled(id, *child);
  }

  void rebuildContextOwners(const PlaybackContent & content) {
    context_owner_.clear();
    top_level_ids_.clear();
    std::unordered_set<int> top_level;
    for (auto & track : content.tracks->master->getChildren()) {
      top_level.insert(track->getInternalId());
      top_level_ids_.push_back(track->getInternalId());
      mapContextOwner(*track, track->getInternalId());
    }
    for (auto it = track_contexts_.begin(); it != track_contexts_.end();) {
      if (top_level.count(it->first))
        ++it;
      else
        it = track_contexts_.erase(it);
    }
    for (auto it = render_contexts_.begin(); it != render_contexts_.end();) {
      if (top_level.count(it->first))
        ++it;
      else
        it = render_contexts_.erase(it);
    }
    resolveRealtimeTracks();
  }
  void mapContextOwner(const Track & track, int owner) {
    context_owner_[track.getInternalId()] = owner;
    for (auto & child : track.getChildren()) mapContextOwner(*child, owner);
  }
  SendBusProcessor send_bus_;
  RenderPhaseTimes * phase_times_ = nullptr;
  AudioBuffer aux_a_sum_, aux_b_sum_; // always mono, zeros unless *_used_
  bool aux_a_used_ = false, aux_b_used_ = false;
  AudioBuffer empty_aux_;
  SongStructure song_structure_;
  SendLevels master_sends_;
  float master_meter_value_ = -1.0f;
  mutable bool master_clipped_since_snapshot_ = false;
  mutable AudioFlags master_flags_since_snapshot_;

  static void scaleRegularChannels(AudioBuffer & buffer, float gain) {
    if (gain == 1.0f) return;
    auto frames = buffer.numberOfFrames();
    for (int c = 0; c < buffer.regularChannelCount(); c++) {
      auto data = buffer.getChannelData(c);
      for (int i = 0; i < frames; i++) data[i] *= gain;
    }
  }

  // The master's output on W: the dry mix plus, when there is one, the
  // send bus's returns - see getMasterMeterValue().
  // `with_bus`: add the bus returns, which `dry` doesn't hold yet.
  void measureMasterOutput(const AudioBuffer & dry, int frames, bool with_bus) {
    const float * w_dry = dry.getChannel(Channel::Main);
    const float * w_bus = with_bus && getChannelConfiguration().isAmbisonic() ? send_bus_.getBusAmbisonic().getChannelData(0) : nullptr;
    float sum_squares = 0.0f;
    bool clipping = false;
    for (int i = 0; i < frames; i++) {
      float v = (w_dry ? w_dry[i] : 0.0f) + (w_bus ? w_bus[i] : 0.0f);
      sum_squares += v * v;
      clipping = clipping || v < -1.0f || v > 1.0f;
    }
    master_meter_value_ = frames > 0 ? std::sqrt(sum_squares / static_cast<float>(frames)) : 0.0f;
    master_clipped_since_snapshot_ = master_clipped_since_snapshot_ || clipping;
  }

  // Live View's launched clips and stops, per track (see
  // queueLaunch()), and the clock they play on: rows played,
  // advancing with the transport but never jumping with it, so a seek or
  // a pattern break doesn't move a launched clip.
  struct PendingScene {
    bool active = false;
    int tempo = 0;
    TimeSignature signature;
    bool clear_running = false;
    bool immediate = false;
    int seq = 0;
    int scene = -1;
  };
  PendingScene pending_scene_;
  int scene_seq_ = 0;
  int scene_follow_seq_ = 0;
  // The launched scene that is playing and the live clock it started on;
  // its follow action is decided once it has played for its length.
  int current_scene_ = -1;
  int current_scene_start_ = 0;
  bool stop_after_scene_ = false;
  int scene_tempo_ = 0;
  // The arrangement's bars (the song's signature and its changes), rebuilt
  // when the song structure changes.
  ArrangementBars arrangement_bars_{TimeSignature{4, 4}, {}};
  RunningBars running_bars_;
  int synced_song_tempo_ = 0; // the song tempo last applied from the song itself

  void applyPendingScene(int frame) {
    if (pending_scene_.tempo > 0) applyTempo(pending_scene_.tempo, frame);
    scene_tempo_ = pending_scene_.tempo;
    if (pending_scene_.signature.isSet())
      running_bars_ = {pending_scene_.signature, absolute_pos_};
    else if (pending_scene_.clear_running)
      running_bars_ = {};
    scene_seq_ = std::max(scene_seq_, pending_scene_.seq);
    current_scene_ = pending_scene_.scene;
    current_scene_start_ = live_clock_;
    pending_scene_ = {};
  }

  // The rows the scene plays for: its longest clip.
  static int sceneLength(const PlaybackContent & content, int scene) {
    int length = 1;
    for (auto & [track_id, clips] : content.clips_by_track) {
      if (scene < static_cast<int>(clips.size()) && !clips[static_cast<size_t>(scene)].isEmpty()) length = std::max(length, clips[static_cast<size_t>(scene)].getLength());
    }
    return length;
  }

  static int usedSceneCount(const PlaybackContent & content) {
    int used = 0;
    for (auto & [track_id, clips] : content.clips_by_track) {
      for (int i = static_cast<int>(clips.size()); i > used; i--) {
        if (!clips[static_cast<size_t>(i - 1)].isEmpty()) {
          used = i;
          break;
        }
      }
    }
    return used;
  }

  // At the start of a row: a scene that has played for its length does what
  // its follow action says, on this very row.
  void followScene(const PlaybackContent & content, int frame) {
    if (current_scene_ < 0 || pending_scene_.active || live_clock_ - current_scene_start_ < sceneLength(content, current_scene_)) return;
    auto scene = current_scene_;
    current_scene_ = -1;
    auto action = scene < static_cast<int>(content.scenes.size()) ? content.scenes[static_cast<size_t>(scene)].follow_action : FollowAction::NONE;
    auto result = followaction::decide(action, scene, usedSceneCount(content));
    if (result.kind == followaction::FollowResult::STOP) {
      // Voices are released first (a held note would otherwise sound on
      // through the stopped transport), then the transport stops.
      for (auto & [track_id, live_track] : live_tracks_) {
        if (live_track.clip_index >= 0) releaseLiveTrack(track_id, frame);
      }
      silenceLiveTracks(live_tracks_);
      stop_after_scene_ = true;
    } else if (result.kind == followaction::FollowResult::LAUNCH) {
      launchSceneNow(content, result.scene, frame);
    }
  }

  // Launches `scene` on every track at once, with its tempo and signature,
  // as a scene launch does but on this row and not the next bar.
  void launchSceneNow(const PlaybackContent & content, int scene, int frame) {
    int tempo = 0;
    TimeSignature signature;
    if (scene < static_cast<int>(content.scenes.size())) {
      tempo = content.scenes[static_cast<size_t>(scene)].tempo;
      signature = content.scenes[static_cast<size_t>(scene)].time_signature;
    }
    if (tempo > 0) applyTempo(tempo, frame);
    scene_tempo_ = tempo;
    if (signature.isSet()) running_bars_ = {signature, absolute_pos_};
    scene_follow_seq_++;
    current_scene_ = scene;
    current_scene_start_ = live_clock_;
    for (auto track_id : content.playable_track_ids) {
      auto & clips = content.getClips(track_id);
      bool has_clip = scene < static_cast<int>(clips.size()) && !clips[static_cast<size_t>(scene)].isEmpty();
      // An empty slot without a stop button leaves the track alone.
      bool has_stop = scene >= static_cast<int>(clips.size()) || clips[static_cast<size_t>(scene)].hasStopButton();
      if (!has_clip && !has_stop) continue;
      auto & live_track = live_tracks_[track_id];
      releaseLiveTrack(track_id, frame);
      live_track.clip_index = has_clip ? scene : LiveTrackInfo::kSilent;
      live_track.launch_clock = live_clock_;
      live_track.queued = LiveTrackInfo::kNothingQueued;
    }
  }

  LiveTracks live_tracks_;
  // Whether queued changes apply on the row being played (the song's launch quantization).
  bool isLaunchRow() const { return barsAt(absolute_pos_).isLaunchRow(absolute_pos_, launch_quantization_); }
  int launch_quantization_ = 0;
  bool limiter_ = true;
  int live_clock_ = 0;
  int live_start_clock_ = 0;
  int live_seq_ = 0;

  // At the start of every row played: ends a launched one-shot that has
  // played through, and on the first row of a bar applies whatever is
  // queued.
  void advanceLiveTracks(const PlaybackContent & content, int frame) {
    // A launched scene's tempo and signature take effect on the bar (or
    // the first row played, from a stopped transport) the clips launch on.
    if (pending_scene_.active && (pending_scene_.immediate || isLaunchRow())) applyPendingScene(frame);
    followScene(content, frame);
    bool bar_start = isLaunchRow();
    for (auto it = live_tracks_.begin(); it != live_tracks_.end(); ) {
      auto track_id = it->first;
      auto & live_track = it->second;
      auto & clips = content.getClips(track_id);
      if (live_track.clip_index >= 0) {
	bool gone = live_track.clip_index >= static_cast<int>(clips.size());
	bool finished = false;
	if (!gone) {
	  auto & clip = clips[static_cast<size_t>(live_track.clip_index)];
	  finished = !clip.isLooping() && live_clock_ - live_track.launch_clock >= std::max(1, clip.getLength());
	}
	if (gone || finished) {
	  releaseLiveTrack(track_id, frame);
	  live_track.clip_index = LiveTrackInfo::kSilent;
	}
      }
      if (bar_start && live_track.queued != LiveTrackInfo::kNothingQueued) {
	auto target = live_track.queued;
	// An empty slot has nothing to launch.
	if (target >= 0 && (target >= static_cast<int>(clips.size()) || clips[static_cast<size_t>(target)].isEmpty())) target = LiveTrackInfo::kSilent;
	releaseLiveTrack(track_id, frame);
	live_track.clip_index = target;
	live_track.launch_clock = live_clock_;
	live_track.queued = LiveTrackInfo::kNothingQueued;
      }
      if (live_track.isIdle()) it = live_tracks_.erase(it);
      else ++it;
    }
  }

  // Whatever `track_id` was sounding gives way - a launch, stop or return
  // to the arrangement taking effect - through its natural release, and
  // the next row starts it afresh rather than as a continuation.
  void releaseLiveTrack(int track_id, int frame) {
    auto * track_state = getChildByInternalId(track_id);
    if (dynamic_cast<SampleTrackState *>(track_state)) {
      contextFor(track_id).addPendingSampleStop(track_id, frame, false);
      contextFor(track_id).addPendingSampleStop(track_id, frame, true);
    } else if (dynamic_cast<InstrumentTrackState *>(track_state)) {
      contextFor(track_id).addPendingStopAll(track_id, frame);
    }
    last_active_clip_index_by_track_.erase(track_id);
    last_background_by_track_.erase(track_id);
    last_notes_.erase(track_id);
  }

  int song_structure_version_ = -1; // never equals a real song.getMajorVersion() until initialize()/renderBlock() runs
  uint64_t structure_tracks_generation_ = 0; // the compiled tracks song_structure_ was built from
  // track_id -> the clip index (or Arrangement::kNoInstance/kStopInstance)
  // resolveInstanceAt() returned for that track the last time this row's
  // own scheduling ran - renderBlock()'s own note-scheduling loop compares
  // this against each row's freshly-resolved value to detect a real
  // clip's own termination and fire its natural release exactly once, not
  // every row while a stop instance stays in effect.
  std::unordered_map<int, int> last_active_clip_index_by_track_;
  // track_id -> the SampleContent* (or nullptr) Arrangement::
  // getSampleBackgroundContent() returned for that track the last time
  // this row's own scheduling ran - the background bed's own, entirely
  // separate transition-tracking counterpart to
  // last_active_clip_index_by_track_ above, compared by identity to
  // detect a replaced bed (or none at all) and retrigger/release
  // accordingly.
  std::unordered_map<int, uint64_t> last_background_by_track_;
  // The row scheduled last, to tell advancing one row from a jump.
  int last_scheduled_row_ = -2;
  // renderBlock()'s own resume/pause-release detection - the previous
  // call's isPlaying(), compared against the current one.
  bool was_playing_ = false;
  // Set the instant a resume is detected, cleared only once actually
  // consumed at a real scheduling point - persists across as many
  // renderBlock() calls as that takes (see its own set-site comment for
  // why a plain per-call local isn't enough).
  bool pending_resume_retrigger_ = false;

  // Last, so the workers stop before anything they use goes away.
  std::unique_ptr<RenderWorkers> workers_;
};
  
#endif
