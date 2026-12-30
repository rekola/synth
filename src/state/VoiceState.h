#ifndef _VOICESTATE_H_
#define _VOICESTATE_H_

#include "../model/ParameterDescriptor.h"
#include "../model/TreeNode.h"
#include "../audio/AudioBuffer.h"
#include "../ambisonic/ChannelConfiguration.h"

#include <algorithm>
#include <cmath>
#include <vector>
#include <memory>

// Root of the ephemeral, per-note voice chain (as opposed to TrackState,
// the persistent, per-block-rendered track tree). Built fresh
// by Track::playNote() for every note-on (Oscillator/Noise/
// SoundFontInstrument/GenericInstrument each construct
// their own leaf/group VoiceState directly; Group and the
// Effect family - the only Track subclasses genuinely usable both as a
// persistent track and inside an instrument definition - reach this via
// Track::createVoiceState()), owned by InstrumentTrackState::voices_, and
// discarded once the note finishes (InstrumentTrackState::
// clearFinishedVoices()). Every method below only ever matters for that
// one note's lifetime - nothing here is track-wide state (track_info_,
// mute/solo, ...; see TrackState for that).
class VoiceState : public TreeNode<VoiceState> {
 public:
  explicit VoiceState(const ChannelConfiguration & channel_config) : TreeNode(channel_config) { }

  virtual AudioBuffer render(int frames) {
    return renderChildren(frames, getChannelConfiguration());
  }

  // A voice a live note started (not a pattern's or a clip's): the realtime set holds a track
  // while one still sounds (SongState::setRealtimeTracks()).
  bool isLive() const { return live_; }
  void setLive(bool live) { live_ = live; }

  // Frames until the voice starts: it is not rendered before then, and one stopped meanwhile never sounds.
  int framesToStart() const { return frames_to_start_; }
  void setFramesToStart(int frames) { frames_to_start_ = std::max(0, frames); }
  bool isWaiting() const { return frames_to_start_ > 0; }

 protected:
  // Kills only the children, for a voice whose own killNote() has nothing
  // else of the base's to do.
  void killChildren() {
    for (auto & [id, child] : getChildren()) {
      child->killNote();
    }
  }

  // Gathers children into an accumulator of `accumulator_config`'s shape
  // rather than always this node's own getChannelConfiguration() - used
  // directly (not through the render() override above) by ChorusVoiceState/
  // DistortionVoiceState, which need to gather their children in a
  // narrower, guaranteed-real format (reduceForEffect) than their own true
  // (possibly ambisonic) format; every other node just gets this via the
  // public render() wrapper above, unchanged from today. Since
  // `accumulator_config` is never AMBISONIC for those two callers
  // (reduceForEffect's whole point), the mismatch-encode branch below
  // naturally never triggers for them either - their children are
  // constructed via getChildChannelConfiguration() with that exact same
  // reduced format (Effect.h/Chorus.h/Distortion.h), so channel counts
  // always match and every child is just plain-mixed, same as
  // pre-ambisonic code.
  AudioBuffer renderChildren(int frames, const ChannelConfiguration & accumulator_config) {
    // Render every active child first, then decide the accumulator's shape
    // from what actually came back (hasChannel(Main/AuxA/AuxB)) rather
    // than predicting it up front - simpler than a separate non-rendering
    // "would this produce a channel" query, since the real answer is
    // sitting right there in each child's own rendered output. Main is
    // derived the same way AuxA/AuxB already are: absent only if *no*
    // child has it (e.g. every child's Send Main level is 0 this block),
    // matching how a leaf voice itself decides whether to allocate Main
    // at all - see InstrumentVoice::encodePosition().
    std::vector<AudioBuffer> rendered;
    for (auto & [ id, child ] : getChildren()) {
      if (child->isActive()) {
	rendered.push_back(child->render(frames));
      }
    }

    bool has_main = false;
    AudioFlags metadata;
    for (auto & s : rendered) {
      has_main = has_main || s.hasChannel(Channel::Main);
      metadata |= s.metadata();
    }
    const int regular = has_main ? accumulator_config.numberOfChannels() : 0;
    size_t first = 0;
    AudioBuffer data;
    if (!rendered.empty() && rendered[0].hasShape(regular, metadata) && rendered[0].numberOfFrames() == frames) {
      data = std::move(rendered[0]);
      first = 1;
    } else {
      metadata.set(AudioFlag::Solo, false);
      data = AudioBuffer(regular, metadata, frames);
      data.zero();
    }

    // Every child now spatially encodes itself directly, using its own
    // position, to its own real (never reduced) ChannelConfiguration - see
    // InstrumentVoice::encodePosition() - so a child's rendered output
    // always already matches this accumulator's shape exactly; no
    // per-child dispatch is needed, just a plain mix.
    for (size_t i = first; i < rendered.size(); i++) data.mixNamed(rendered[i]);

    return data;
  }

 public:
  virtual void playNote(float frequency, float velocity, int note_value) {
    for (auto & [ id, child ] : getChildren()) {
      child->playNote(frequency, velocity, note_value);
    }
  }

  virtual void stopNote() {
    for (auto & [ id, child ] : getChildren()) {
      child->stopNote();
    }
  }

  virtual void killNote() { killChildren(); }

  // The note ended, for envelopes that shape something other than whether it sounds.
  // An amplitude envelope keeps stopNote() from its children, so they play through
  // its release; this it passes on.
  virtual void releaseModulationEnvelopes() {
    for (auto & [id, child] : getChildren()) child->releaseModulationEnvelopes();
  }

  // The release velocity ("lift") of the OFF about to stop this voice,
  // fixed when the OFF arrives: it scales the release time of every envelope
  // the voice has (velocity::releaseTimeFactor()). Set before stopNote(); a
  // voice that never gets one releases as lift 64, unscaled. Default passes it
  // on to the children.
  virtual void setReleaseVelocity(int lift) {
    for (auto & [id, child] : getChildren()) {
      child->setReleaseVelocity(lift);
    }
  }

  // Reclaim a voice quickly without a hard cut - used by
  // InstrumentTrackState::retriggerVoices()/chokeExclusiveClasses() (see
  // their own comments) when a prior voice is either masked by a new
  // attack (same note identity) or must yield to SF2 exclusive-class
  // choking, neither of which should be audible as anything other than
  // the voice simply not being there any more. Default recurses into
  // children exactly like stopNote()/killNote() above, so a multi-region
  // SF2 group correctly cascades a fast release into every region child.
  // InstrumentVoice overrides this with a plain stopNote() (already
  // effectively instant for every non-SF2 leaf type - see its own
  // override of stopNote()); SoundFontVoice overrides it again with a
  // real short (~10ms) release through the existing envelope machinery,
  // reusing the same mechanism a normal release already uses, just
  // compressed - never an abrupt amplitude jump.
  virtual void fastRelease() {
    for (auto & [ id, child ] : getChildren()) {
      child->fastRelease();
    }
  }

  virtual bool isActive() const {
    for (auto & [ id, child ] : getChildren()) {
      if (child->isActive()) return true;
    }
    return false;
  }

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

  void applyAftertouch(float aftertouch) {
    aftertouch_ = aftertouch;

    for (auto & [ id, child ] : getChildren()) {
      child->applyAftertouch(aftertouch);
    }
  }

  float getAftertouch() const { return aftertouch_; }

  // The pressure as a routing's source, apart from the value above, which rests
  // at 1. Set on a track's own voices, not passed to their children. Frozen when
  // the note is let go, so that a later note's pressure leaves it alone.
  double getAgeFrames() const { return age_frames_; }
  double getAgeRows() const { return age_rows_; }
  void advanceAge(int frames, int row_samples) {
    age_frames_ += frames;
    age_rows_ += static_cast<double>(frames) / row_samples;
  }

  void setSourcePressure(float pressure) {
    if (!pressure_frozen_) pressure_target_ = pressure;
  }
  void freezeSourcePressure() { pressure_frozen_ = true; }
  float getSourcePressure() const { return pressure_; }
  float getSourcePressureTarget() const { return pressure_target_; }
  // `left`: the share of the way to the target still to go after these frames.
  void advanceSourcePressure(float left) { pressure_ = pressure_target_ + (pressure_ - pressure_target_) * left; }

  // Per-track-derived channel pressure (see InstrumentTrackState::
  // broadcastChannelPressure()) - separate from applyAftertouch/
  // getAftertouch above (which default to 1.0f and are read as a gain
  // multiplier by Tremolo/BiquadFilter/ResonantFilter). Recurses into
  // children exactly like applyAftertouch above does - required here
  // because a single played note is not always one leaf voice:
  // SoundFontInstrument::playNote() returns a plain (non-overriding)
  // VoiceState group wrapping several SoundFontVoice children whenever
  // more than one region matches (stereo L/R sample pairs, velocity
  // layers - the common case for real GM patches), and
  // InstrumentTrackState only ever calls this on the top-level voice
  // stored in voices_, never reaching into a group's children itself.
  // Without this recursion the call silently no-ops on the group and
  // every SoundFontVoice inside it never learns of the pressure change.
  // Only SoundFontVoice overrides this (to drive SF2 channel-pressure
  // modulators) - every other leaf voice type simply inherits this
  // default and ignores channel pressure, the same "opt-in, no effect on
  // types that don't care" shape aftertouch's own 3 opt-in consumers
  // already have.
  virtual void applyChannelPressure(float pressure) {
    for (auto & [ id, child ] : getChildren()) {
      child->applyChannelPressure(pressure);
    }
  }
  virtual float getChannelPressure() const { return 0.0f; }

  // YLxx/YRxx azimuth slide (Command::isAzimuthSlide(), consumed by
  // InstrumentTrackState::render()'s chunked loop) - nudges this voice
  // chain's own spatial position live, mid-note. Default recurses into
  // children for the same reason applyChannelPressure() above does: a
  // multi-region SoundFontInstrument group is a plain, non-overriding
  // VoiceState wrapping several real leaf voices (see that method's own
  // comment), so the recursion is what actually reaches them. Only
  // InstrumentVoice overrides this (every leaf voice type derives from
  // it - see InstrumentVoice.h).
  virtual void adjustAzimuth(float delta) {
    for (auto & [ id, child ] : getChildren()) {
      child->adjustAzimuth(delta);
    }
  }

  // The track's routings over the coming chunk: what they add to `target` at
  // each frame, in octaves, or null for nothing. A voice that has the
  // parameter keeps the pointer for that chunk's render(); every other voice
  // ignores it.
  virtual void setModulation(ModulationTarget target, const float * offsets) {
    for (auto & [id, child] : getChildren()) {
      child->setModulation(target, offsets);
    }
  }

  // What routings add to the pitch, in cents, at the first and the last sample
  // of the coming chunk (InstrumentVoice overrides; groups recurse).
  virtual void setPitchOffset(double start_cents, double end_cents) {
    for (auto & [id, child] : getChildren()) {
      child->setPitchOffset(start_cents, end_cents);
    }
  }

  // 0Uxx/0Dxx pitch slide: the track's absolute slide position in cents at
  // the first and the last sample of the coming chunk. The voice's own
  // offset is relative to the position it was started at (InstrumentVoice
  // overrides; groups recurse to their leaves).
  virtual void setPitchRamp(double start_cents, double end_cents) {
    for (auto & [id, child] : getChildren()) {
      child->setPitchRamp(start_cents, end_cents);
    }
  }

  // What a pitch glide does to the voice. A layer with no pitch has no say in what the others do.
  enum class PitchBend { UNPITCHED,
                         FIXED,
                         BENDS };
  // Of a group: it bends if a layer does and no pitched layer would stay behind.
  virtual PitchBend pitchBend() const {
    auto bend = PitchBend::UNPITCHED;
    for (const auto & [id, child] : getChildren()) {
      const auto own = child->pitchBend();
      if (own == PitchBend::FIXED) return own;
      if (own == PitchBend::BENDS) bend = own;
    }
    return bend;
  }
  bool supportsPitchGlide() const { return pitchBend() == PitchBend::BENDS; }

  // The actual voice owns its original pitch, the current target identity and
  // rate. A column can also contain old release tails, which must never inherit
  // the newest voice's pitch anchor or continuation commands.
  void setPitchGlideBase(double hz, double correction) {
    glide_base_hz_ = hz;
    glide_base_correction_ = correction;
  }
  int getSoundingNoteValue() const { return glide_note_ >= 0 ? glide_note_ : getNoteValue(); }
  bool isReleased() const { return released_; }
  void markReleased() {
    released_ = true;
    stopPitchGlide();
  }

  bool retargetPitchGlide(double hz, double correction, int note_value, double rate, int frames, bool instant) {
    if (!aimPitchGlide(hz, correction, note_value)) return false;
    duration_glide_ = false;
    setPitchGlideRate(rate, frames, instant || isWaiting());
    return true;
  }
  // A duration is independent of distance and of EDO. The leaves start at
  // their true current offset, including an interrupted earlier glide.
  bool retargetPitchGlideDuration(double hz, double correction, int note_value, int frames) {
    if (!aimPitchGlide(hz, correction, note_value)) return false;
    duration_glide_ = true;
    glide_rate_ = 0.0;
    glide_frames_left_ = isWaiting() ? 0 : std::max(0, frames);
    if (glide_frames_left_ == 0) landPitchGlide();
    return true;
  }
  bool hasDurationPitchGlide() const { return duration_glide_; }
  void setPitchGlideRate(double rate, int frames, bool instant) {
    // A row's legacy G00 cannot cut short an autonomous live/duration glide.
    if (!glide_engaged_ || released_ || duration_glide_) return;
    glide_rate_ = instant ? 0.0 : rate;
    glide_frames_left_ = instant ? 0 : std::max(0, frames);
    if (instant) landPitchGlide();
  }
  void stopPitchGlide() {
    glide_frames_left_ = 0;
    if (glide_engaged_) advancePitchGlide(0.0, 0);
  }
  // Split a render chunk at either the row/command boundary or the exact
  // sample where the voice lands, not at the end of the audio callback.
  int pitchGlideChunkSize(int limit) const {
    if (!glide_engaged_ || isWaiting() || glide_frames_left_ <= 0) return limit;
    if (duration_glide_) return pitchGlideDurationChunkSize(glide_frames_left_, std::min(limit, glide_frames_left_));
    if (glide_rate_ <= 0.0) return limit;
    return pitchGlideLandingFrames(glide_rate_, std::min(limit, glide_frames_left_));
  }
  void advanceOwnedPitchGlide(int frames) {
    if (!glide_engaged_ || isWaiting()) return;
    if (duration_glide_ && glide_frames_left_ > 0) advancePitchGlideDuration(frames, glide_frames_left_);
    else advancePitchGlide(glide_frames_left_ > 0 ? glide_rate_ : 0.0, frames);
    glide_frames_left_ = std::max(0, glide_frames_left_ - frames);
  }
  virtual int pitchGlideDurationChunkSize(int remaining, int limit) const {
    for (const auto & [id, child] : getChildren())
      limit = child->pitchGlideDurationChunkSize(remaining, limit);
    return limit;
  }
  virtual int pitchGlideLandingFrames(double rate, int limit) const {
    for (const auto & [id, child] : getChildren())
      limit = child->pitchGlideLandingFrames(rate, limit);
    return limit;
  }

  // 0Gxx glide (InstrumentVoice overrides; groups recurse to their leaves).
  // The target is in cents from the pitch the voice started at; each chunk
  // the voice moves toward it by `cents_per_frame` (0 holds), and a jump
  // lands on it at once.
  virtual void setPitchGlideTarget(double cents) {
    for (auto & [id, child] : getChildren()) {
      child->setPitchGlideTarget(cents);
    }
  }
  virtual void advancePitchGlide(double cents_per_frame, int frames) {
    for (auto & [id, child] : getChildren()) {
      child->advancePitchGlide(cents_per_frame, frames);
    }
  }
  virtual void advancePitchGlideDuration(int frames, int remaining) {
    for (auto & [id, child] : getChildren()) child->advancePitchGlideDuration(frames, remaining);
  }
  virtual void jumpPitchGlide() {
    for (auto & [id, child] : getChildren()) {
      child->jumpPitchGlide();
    }
  }

  // 0Hxx overtone glide, shaped like the pitch glide above: the target is
  // every `step`-th overtone (under 2: the plain profile); each chunk the
  // profile moves toward it by `per_frame` of the whole change a frame (0
  // holds), and a jump lands on it (InstrumentVoice overrides).
  virtual void setOvertoneTarget(int step) {
    for (auto & [id, child] : getChildren()) {
      child->setOvertoneTarget(step);
    }
  }
  virtual void advanceOvertoneGlide(double per_frame, int frames) {
    for (auto & [id, child] : getChildren()) {
      child->advanceOvertoneGlide(per_frame, frames);
    }
  }
  virtual void jumpOvertoneGlide() {
    for (auto & [id, child] : getChildren()) {
      child->jumpOvertoneGlide();
    }
  }

  // Send Main/A/B (InstrumentTrackState::setSendMain()/setSendA()/
  // setSendB(), the Launchpad/UI Send knobs) pushed to every already-
  // sounding voice, not just future notes - unlike adjustAzimuth() above,
  // these carry an absolute value rather than a delta (there's no
  // tick-scheduled slide command for sends). Default recursion and the
  // "only InstrumentVoice overrides this" shape are otherwise identical to
  // adjustAzimuth() above, for the same reason.
  virtual void adjustSendMain(float s) {
    for (auto & [ id, child ] : getChildren()) {
      child->adjustSendMain(s);
    }
  }
  virtual void adjustSendA(float s) {
    for (auto & [ id, child ] : getChildren()) {
      child->adjustSendA(s);
    }
  }
  virtual void adjustSendB(float s) {
    for (auto & [ id, child ] : getChildren()) {
      child->adjustSendB(s);
    }
  }

  // Per-note-chain gain, composed down whatever wrapper chain a given
  // instrument happens to build - see getOwnLoudnessFactor(). Own factor
  // multiplies the loudest child, not the product of every child: for a
  // linear wrapper chain (e.g. EnvelopeFilterVoiceState wrapping one
  // OscillatorVoice) that's identical to a straight product, but
  // SoundFontInstrument groups multiple simultaneously-triggered sample
  // regions (velocity layers, stereo splits, ...) as siblings under a
  // plain VoiceState - multiplying those together would compound each
  // region's own decay into an implausibly small number instead of
  // reflecting the note as a whole.
  float getLoudness() const {
    float max_child = 0.0f;
    bool has_children = false;
    for (auto & [ id, child ] : getChildren()) {
      has_children = true;
      max_child = std::max(max_child, child->getLoudness());
    }
    float own = getOwnLoudnessFactor();
    return has_children ? own * max_child : own;
  }

  // This node's own contribution to getLoudness() (1.0 = no opinion/pass
  // through). Overridden by InstrumentVoice (velocity-derived gain),
  // EnvelopeFilterVoiceState (envelope level), SoundFontVoice (velocity
  // gain * amp envelope level).
  virtual float getOwnLoudnessFactor() const { return 1.0f; }

  // The pattern note value (see Note::getValue()) this voice chain is
  // currently playing, or -1 if none is known. Searches children so a
  // wrapper node (e.g. an effect) transparently reports whatever its
  // instrument-voice descendant received via playNote().
  virtual int getNoteValue() const {
    for (auto & [ id, child ] : getChildren()) {
      int v = child->getNoteValue();
      if (v >= 0) return v;
    }
    return -1;
  }

  // Every distinct non-zero SF2 exclusive class (region.group, gen 57)
  // this voice chain's regions belong to - used by InstrumentTrackState::
  // chokeExclusiveClasses() to decide whether a new voice must choke an
  // existing one, regardless of note identity/pitch (two hi-hat regions
  // choke each other despite being different MIDI keys). Default unions
  // every child's own set, empty if none - correctly empty for every
  // non-SF2 instrument (nothing to override there) and correctly
  // aggregates across a multi-region SF2 group's children, which could in
  // principle carry different class values per region even though real
  // GM patches always give every region of one drum sound the same class.
  // Only SoundFontVoice overrides this (with its own single region's
  // class, if non-zero - 0 is the SF2 spec's "no class" sentinel).
  virtual std::vector<int> getExclusiveClasses() const {
    std::vector<int> classes;
    for (auto & [ id, child ] : getChildren()) {
      for (auto c : child->getExclusiveClasses()) classes.push_back(c);
    }
    return classes;
  }

 private:
  // How long this note has sounded, in frames and in rows.
  double age_frames_ = 0.0, age_rows_ = 0.0;
  float pressure_ = 0.0f, pressure_target_ = 0.0f;
  bool pressure_frozen_ = false;
  float aftertouch_ = 1.0f;
  bool live_ = false;
  int frames_to_start_ = 0;
  // State on the owned note chain, distinct from each leaf's pitch offsets.
  double glide_base_hz_ = 0.0, glide_base_correction_ = 0.0, glide_rate_ = 0.0;
  int glide_note_ = -1, glide_frames_left_ = 0;
  bool glide_engaged_ = false, released_ = false, duration_glide_ = false;

  bool aimPitchGlide(double hz, double correction, int note_value) {
    if (released_ || !isActive() || glide_base_hz_ <= 0.0 || hz <= 0.0 || !supportsPitchGlide()) return false;
    setPitchGlideTarget(1200.0 * std::log2(hz / glide_base_hz_) + correction - glide_base_correction_);
    glide_note_ = note_value;
    glide_engaged_ = true;
    return true;
  }
  void landPitchGlide() {
    jumpPitchGlide();
    advancePitchGlide(0.0, 0); // refresh render endpoints before the next sample
  }
};

#endif
