#ifndef _PLAYBACKINFO_H_
#define _PLAYBACKINFO_H_

#include "TrackInfo.h"
#include "ActiveVoiceInfo.h"
#include "LiveTrackInfo.h"
#include "../model/BarGrid.h"

#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <utility>
#include <vector>
#include <unordered_map>

class PlaybackInfo {
 public:
  PlaybackInfo() { }

  void setIsPlaying(bool t) { is_playing_ = t; }
  void setOutSampleRate(int outSampleRate) { outSampleRate_ = outSampleRate; }
  void setSampleInterval(int sample_interval) { sample_interval_ = sample_interval; }
  void setSamplePos(int sample_pos) { sample_pos_ = sample_pos; }
  void setAbsolutePos(int absolute_pos) { absolute_pos_ = absolute_pos; }
  // See SongState::getPositionEditSeq()'s own comment - how many
  // position-editing control events (MOVE_POSITION/SET_POSITION) the audio
  // thread had actually drained by the time this snapshot was taken.
  void setPositionEditSeq(int seq) { position_edit_seq_ = seq; }
  void setVoiceCount(int voice_count) { voice_count_ = voice_count; }
  void setAllocatedVoiceCount(int allocated_voice_count) { allocated_voice_count_ = allocated_voice_count; }

  bool isPlaying() const { return is_playing_; }  
  int getAbsolutePosition() const { return absolute_pos_; }
  int getPositionEditSeq() const { return position_edit_seq_; }
  int getSamplePos() const { return sample_pos_; }
  int getSampleInterval() const { return sample_interval_; }
  // sample_interval_/outSampleRate_ are both 0 in a default-constructed
  // PlaybackInfo - Controller::playback_info starts out that way and only
  // gets overwritten once the Player thread's first PlaybackEvent reaches
  // the UI (see Controller::receivePlaybackSnapshot()), so a pad/key press that
  // lands before that first event (e.g. right at startup) can still reach
  // here with a zero divisor - guard both rather than dividing by it.
  // Zero while paused: the position inside a row is only meaningful while rows advance.
  int getCurrentDelay() const { return is_playing_ && sample_interval_ > 0 ? 256 * sample_pos_ / sample_interval_ : 0; }

  // How long a row lasts at the current tempo, in seconds (0 until known).
  double getRowSeconds() const {
    return sample_interval_ > 0 && outSampleRate_ > 0 ? static_cast<double>(sample_interval_) / outSampleRate_ : 0.0;
  }

  // The round-trip latency of live input - the playback queue plus the
  // capture queue, plus whatever monitored input is waiting - while
  // capture runs (recording, threshold-armed or monitoring), else -1.
  // Nominal means it couldn't be measured and is the configured buffering
  // instead.
  void setRoundTripLatency(int frames, bool nominal) { round_trip_latency_frames_ = frames; latency_is_nominal_ = nominal; }
  int getRoundTripLatencyFrames() const { return round_trip_latency_frames_; }
  bool isRoundTripLatencyNominal() const { return latency_is_nominal_; }
  // Rounded to milliseconds at the output rate, or -1 while there's none.
  int getRoundTripLatencyMs() const {
    if (round_trip_latency_frames_ < 0 || outSampleRate_ <= 0) return -1;
    return static_cast<int>((static_cast<long long>(round_trip_latency_frames_) * 1000 + outSampleRate_ / 2) / outSampleRate_);
  }

  // The song's pitch offset (YUxx/YDxx), in sixteenths of a step.
  void setGlobalPitchUnits(double units) { global_pitch_units_ = units; }
  double getGlobalPitchUnits() const { return global_pitch_units_; }

  int getVoiceCount() const { return voice_count_; }
  int getAllocatedVoiceCount() const { return allocated_voice_count_; }

  const TrackInfo & getTrackInfo(int track_id) const {
    auto it = effect_info_.find(track_id);
    return it != effect_info_.end() ? it->second : empty_effect_info_;
  }
  const std::unordered_map<int, TrackInfo> & trackInfos() const { return effect_info_; }
  void setTrackInfo(std::unordered_map<int, TrackInfo> info) { effect_info_ = std::move(info); }

  const std::vector<ActiveVoiceInfo> & getActiveVoices(int track_id) const {
    auto it = active_voices_.find(track_id);
    return it != active_voices_.end() ? it->second : empty_active_voices_;
  }
  void setActiveVoices(std::unordered_map<int, std::vector<ActiveVoiceInfo> > voices) { active_voices_ = std::move(voices); }

  // Live View's launched clips (SongState::getLiveTracks()) - the
  // tracks taken over from the arrangement and what's queued for them.
  const LiveTracks & getLiveTracks() const { return live_tracks_; }
  void setLiveTracks(LiveTracks tracks) { live_tracks_ = std::move(tracks); }
  // Hashes of what a snapshot shows, by part: two snapshots with the same
  // ones would draw the same, so the second need not be sent or redrawn.
  // Levels are taken at the resolution a display can show, so a reading
  // wandering in the far decimals (a faint tail) does not count as a change.
  // Calls part(name, hash) for each part; allocates nothing (the audio
  // thread hashes every snapshot).
  template <class Part>
  void forEachSignaturePart(Part part) const {
    auto mix = [](uint64_t h, uint64_t v) { return (h ^ v) * 1099511628211ULL; };
    auto level = [](float f) { return static_cast<uint64_t>(static_cast<int64_t>(std::lround(f * 4096.0f))); };
    constexpr uint64_t kSeed = 14695981039346656037ULL;
    auto scalars = [&](const char * name, std::initializer_list<uint64_t> values) {
      uint64_t h = kSeed;
      for (auto v : values) h = mix(h, v);
      part(name, h);
    };
    scalars("transport", { static_cast<uint64_t>(is_playing_), static_cast<uint64_t>(absolute_pos_), static_cast<uint64_t>(sample_pos_), static_cast<uint64_t>(position_edit_seq_) });
    scalars("pitch", {static_cast<uint64_t>(std::llround(global_pitch_units_ * 16.0))});
    scalars("voices", { static_cast<uint64_t>(voice_count_), static_cast<uint64_t>(allocated_voice_count_) });
    scalars("live", {static_cast<uint64_t>(live_clock_), static_cast<uint64_t>(live_start_clock_), static_cast<uint64_t>(live_seq_), static_cast<uint64_t>(scene_seq_), static_cast<uint64_t>(scene_follow_seq_), static_cast<uint64_t>(tempo_)});
    scalars("latency", { static_cast<uint64_t>(getRoundTripLatencyMs()), static_cast<uint64_t>(latency_is_nominal_) }); // as the info line shows it
    // Maps are summed entry by entry, so their iteration order does not matter.
    uint64_t tracks = 0;
    for (auto & [ id, t ] : effect_info_) {
      tracks += mix(mix(mix(mix(mix(static_cast<uint64_t>(id), level(t.getMeterValue())), static_cast<uint64_t>(t.isActive())), static_cast<uint64_t>(t.isClipping())),
                        static_cast<uint64_t>(t.isRecording()) ^ (static_cast<uint64_t>(t.getFlags().bits()) << 1)),
                    level(t.getLiveSendMain()) ^ (level(t.getLiveSendA()) << 1) ^ (level(t.getLiveSendB()) << 2) ^ (level(t.getLiveAzimuth() / 360.0f) << 3));
    }
    part("tracks", tracks);
    uint64_t voices = 0;
    for (auto & [ id, list ] : active_voices_) {
      uint64_t v = static_cast<uint64_t>(id);
      for (auto & voice : list) v = mix(mix(v, static_cast<uint64_t>(voice.note_value)), level(voice.loudness));
      voices += v;
    }
    part("active-voices", voices);
    uint64_t live = 0;
    for (auto & [ id, t ] : live_tracks_) live += mix(mix(mix(static_cast<uint64_t>(id), static_cast<uint64_t>(t.clip_index)), static_cast<uint64_t>(t.launch_clock)), static_cast<uint64_t>(t.queued));
    part("launched-clips", live);
  }

  std::vector<std::pair<const char *, uint64_t>> signatureParts() const {
    std::vector<std::pair<const char *, uint64_t>> parts;
    forEachSignaturePart([&](const char * name, uint64_t h) { parts.emplace_back(name, h); });
    return parts;
  }

  uint64_t signature() const {
    uint64_t h = 14695981039346656037ULL;
    forEachSignaturePart([&](const char *, uint64_t part) { h = (h ^ part) * 1099511628211ULL; });
    return h;
  }

  const LiveTrackInfo * getLiveTrack(int track_id) const {
    auto it = live_tracks_.find(track_id);
    return it != live_tracks_.end() ? &it->second : nullptr;
  }
  // The live clock at the current row - rows played, unaffected by
  // seeks and pattern breaks - that launched clips advance on.
  int getLiveClock() const { return live_clock_; }
  void setLiveClock(int clock) { live_clock_ = clock; }
  // The live clock when the transport last started - where a UI that
  // first sees the transport playing a few rows in picks up from.
  int getLiveStartClock() const { return live_start_clock_; }
  void setLiveStartClock(int clock) { live_start_clock_ = clock; }
  // The tempo and the running time signature the audio thread is playing
  // with (SongState::queueSceneChange() sets them), and how many scene
  // changes it had applied when this snapshot was taken - what the UI
  // mirrors into the song.
  int getTempo() const { return tempo_; }
  void setTempo(int tempo) { tempo_ = tempo; }
  // The tempo the last scene change set (0: none); unlike getTempo(), never
  // one a ZTxx set.
  int getSceneTempo() const { return scene_tempo_; }
  void setSceneTempo(int tempo) { scene_tempo_ = tempo; }
  const RunningBars & getRunningBars() const { return running_bars_; }
  void setRunningBars(RunningBars running) { running_bars_ = running; }
  int getSceneSeq() const { return scene_seq_; }
  void setSceneSeq(int seq) { scene_seq_ = seq; }
  // How many scenes the audio thread has launched on its own, by a follow
  // action; they carry no sequence number of the UI's.
  int getSceneFollowSeq() const { return scene_follow_seq_; }
  void setSceneFollowSeq(int seq) { scene_follow_seq_ = seq; }
  // The last Live View change the audio thread had applied when this
  // snapshot was taken - see ClipPlayer's own prediction of it.
  int getLiveSeq() const { return live_seq_; }
  void setLiveSeq(int seq) { live_seq_ = seq; }

private:
  // SongState::is_playing_ (the real, audio-thread-owned state this
  // mirrors) starts false - playback is stopped at launch. Before the
  // Player thread's first PlaybackEvent reaches the UI and calls
  // setIsPlaying() (see Controller::receivePlaybackSnapshot()), this default is
  // what every isPlaying() check in the UI thread sees - defaulting to
  // true made the very first keypress after startup (before that first
  // sync) see the transport as already playing: a first note entry's own
  // "if (!info.isPlaying())" cursor-advance push got silently skipped,
  // and Controller::togglePlaying()'s own synchronous flip-and-push would
  // have sent STOP instead of PLAY on the very first Space press.
  bool is_playing_ = false;
  int outSampleRate_ = 0;
  int sample_interval_ = 0;
  double global_pitch_units_ = 0.0;
  int sample_pos_ = 0, absolute_pos_ = 0;
  int position_edit_seq_ = 0;
  int voice_count_ = 0, allocated_voice_count_ = 0;
  int round_trip_latency_frames_ = -1;
  bool latency_is_nominal_ = false;
  LiveTracks live_tracks_;
  int live_clock_ = 0;
  int live_start_clock_ = 0;
  int live_seq_ = 0;
  int tempo_ = 0;
  int scene_tempo_ = 0;
  RunningBars running_bars_;
  int scene_seq_ = 0;
  int scene_follow_seq_ = 0;

  std::unordered_map<int, TrackInfo> effect_info_;
  std::unordered_map<int, std::vector<ActiveVoiceInfo> > active_voices_;

  static inline TrackInfo empty_effect_info_;
  static inline std::vector<ActiveVoiceInfo> empty_active_voices_;
};

#endif
