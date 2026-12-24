#ifndef _TRACKSTATE_H_
#define _TRACKSTATE_H_

#include "../model/TreeNode.h"
#include "Splice.h"
#include "TrackInfo.h"
#include "ActiveVoiceInfo.h"
#include "TrackSummary.h"
#include "../audio/AudioBuffer.h"
#include "../ambisonic/ChannelConfiguration.h"
#include "../ambisonic/SphericalPosition.h"
#include "../ambisonic/AmbisonicEncoding.h"

#include <algorithm>
#include <vector>
#include <memory>
#include <unordered_map>

class Track;
class InstrumentPool;
class RenderContext;

// Root of the persistent, per-block-rendered track tree - one TrackState
// per Track in song.getMasterTrack().getChildren(), built once by Track::createStateTree()
// and walked every audio block by SongState::renderBlock(). See VoiceState.h
// (the ephemeral, per-note voice-chain counterpart) -
// every method here only ever matters for a persistent track-tree node
// (mute/solo, track_id/instrument_id, TrackInfo for the UI, ...); note
// on/off, aftertouch, per-voice send/azimuth pushes, and everything else
// scoped to a single note's lifetime lives on VoiceState instead.
class TrackState : public TreeNode<TrackState> {
 public:
  explicit TrackState(const ChannelConfiguration & channel_config) : TreeNode(channel_config) { }

  virtual AudioBuffer render(int frames, const InstrumentPool & instruments, RenderContext & context) {
    return renderChildren(frames, instruments, context, getChannelConfiguration());
  }

  // render(), joined without a click to the state this one took over from.
  AudioBuffer renderJoined(int frames, const InstrumentPool & instruments, RenderContext & context) {
    return splice_.apply(render(frames, instruments, context), getChannelConfiguration().numberOfChannels(), getChannelConfiguration().getAudioOutSampleRate());
  }
  Splice & splice() { return splice_; }
  // It was put around tracks that are sounding: what it does to them is to come in without a click.
  virtual void enterPlaying() {}

 protected:
  AudioBuffer renderChildren(int frames, const InstrumentPool & instruments, RenderContext & context, const ChannelConfiguration & accumulator_config) {
    return renderChildren(frames, instruments, [&](int) -> RenderContext & { return context; }, accumulator_config);
  }

  // Each child renders against the context `context_of(child id)` gives it.
  template <typename ContextOf>
  AudioBuffer renderChildren(int frames, const InstrumentPool & instruments, ContextOf && context_of, const ChannelConfiguration & accumulator_config) {
    std::vector<AudioBuffer> rendered;
    for (auto & [ id, child ] : getChildren()) {
      rendered.push_back(child->renderJoined(frames, instruments, context_of(id)));
    }

    return sumChildren(rendered, frames, accumulator_config);
  }

  // The solo-aware sum of children's rendered buffers.
  static AudioBuffer sumChildren(std::vector<AudioBuffer> & rendered, int frames, const ChannelConfiguration & accumulator_config) {
    bool has_main = false;
    AudioFlags metadata;
    for (const auto & s : rendered) {
      // The first solo child replaces the shape of the non-solo mix; even
      // a silent solo child excludes its siblings.
      if (s.isSolo() && !metadata.has(AudioFlag::Solo)) {
        metadata = {};
        has_main = false;
      }
      if (metadata.has(AudioFlag::Solo) && !s.isSolo()) continue;
      has_main = has_main || s.hasChannel(Channel::Main);
      metadata |= s.metadata();
    }
    AudioBuffer sd(has_main ? accumulator_config.numberOfChannels() : 0, metadata, frames);
    sd.zero();
    for (const auto & s : rendered) {
      if (!sd.isSolo() || s.isSolo()) sd.mixNamed(s);
    }

    return sd;
  }

public:

  virtual void clear() { getChildren().clear(); }

  virtual bool isActive() const {
    for (auto & [ id, child ] : getChildren()) {
      if (child->isActive()) return true;
    }
    return false;
  }

  // Sums this track subtree's own voices (via InstrumentTrackState's
  // override, which additionally walks its voices_) with every descendant
  // track's own count - the SongState root's own call (Player.cpp) is
  // what PlaybackInfo::getVoiceCount() ultimately reports to the UI.
  virtual int getVoiceCount() const {
    int n = 0;
    if (isActive()) n++;
    for (auto & [ id, child ] : getChildren()) {
      n += child->getVoiceCount();
    }
    return n;
  }

  virtual int getAllocatedVoiceCount() const {
    int n = 1;
    for (auto & [ id, child ] : getChildren()) {
      n += child->getAllocatedVoiceCount();
    }
    return n;
  }

  void getAllTrackInfo(std::unordered_map<int, TrackInfo> & info) const {
    for (auto & [ id, child ] : getChildren()) {
      info[id] = child->snapshotTrackInfo();
      child->getAllTrackInfo(info);
    }
  }

  // Per-track lists of currently-sounding (note_value, loudness) pairs, for
  // LED/UI feedback (e.g. LaunchpadManager). Default recurses into children;
  // InstrumentTrackState overrides to report its own voices_.
  virtual void getAllActiveVoices(std::unordered_map<int, std::vector<ActiveVoiceInfo> > & voices) const {
    for (auto & [ id, child ] : getChildren()) {
      child->getAllActiveVoices(voices);
    }
  }

  // A copy of this subtree's snapshot data, for whoever takes snapshots on
  // another thread. Reading the clipping flags clears them, as a snapshot does.
  TrackSummary summarize(int own_id) const {
    TrackSummary summary;
    summary.infos[own_id] = snapshotTrackInfo();
    summary.active = isActive();
    summary.voices = getVoiceCount();
    summary.allocated_voices = getAllocatedVoiceCount();
    getAllTrackInfo(summary.infos);
    getAllActiveVoices(summary.active_voices);
    return summary;
  }

protected:
  const TrackInfo & getTrackInfo() const { return track_info_; }
  // Set with every block. A clip is a block's, which the next one's reading replaces, and a snapshot is taken
  // every several blocks, so it would see few of them: a clip is remembered until a snapshot has reported it.
  void setTrackInfo(TrackInfo track_info) {
    clipped_since_snapshot_ = clipped_since_snapshot_ || track_info.isClipping();
    flags_since_snapshot_ |= track_info.getFlags();
    track_info_ = std::move(track_info);
  }

  // What a snapshot reports: the latest reading, clipping if any block clipped since the last snapshot.
  TrackInfo snapshotTrackInfo() const {
    TrackInfo info = track_info_.withClipping(clipped_since_snapshot_).withFlags(flags_since_snapshot_);
    clipped_since_snapshot_ = false;
    flags_since_snapshot_ = {};
    return info;
  }

private:
 Splice splice_;
 TrackInfo track_info_;
 mutable bool clipped_since_snapshot_ = false;
 mutable AudioFlags flags_since_snapshot_;
};

#endif
