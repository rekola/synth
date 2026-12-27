#include "MultiTapDelay.h"
#include "../state/ParameterSource.h"

#include <algorithm>
#include <cmath>
#include <utility>

using namespace std;

namespace {
// Keeps the feedback loop stable regardless of what a song file's
// delayFeedback value asks for - see setParameters().
constexpr float kMaxFeedbackGain = 0.95f;

// What is sent is taken for silence below this (-60 dB).
constexpr float kQuietInput = 0.001f;

// Defaults - shared by the constructor (so a standalone MultiTapDelay
// already sounds sensible before any loadParameters() call) and
// storeParameters()'s deviation-only comparison below, so the two can
// never drift apart into two different notions of "default".
constexpr float kDefaultBaseRows = 0.1875f; // 3/16
constexpr float kDefaultFeedback = 0.5f;
constexpr float kDefaultDamping = 0.3f;
constexpr DelayPattern kDefaultPattern = DelayPattern::Static;
constexpr float kDefaultPatternSpeed = 18.0f;
constexpr float kDefaultWet = 0.354f; // -9dB

// baseRows/feedback/damping/pattern/patternSpeed/wet for each named preset
// (see MultiTapDelayPreset in MultiTapDelay.h) - used both by
// loadParameters() (as the fallback default for any attribute not
// explicitly present) and storeParameters() (as the deviation-only
// comparison baseline), so a song that just writes `preset="dub"` with no
// further overrides round-trips as exactly that, nothing more. What each
// preset is going for is documented for the user in docs/bus_effects.md,
// not repeated here.
struct PresetValues {
  float baseRows, feedback, damping, patternSpeed, wet;
  DelayPattern pattern;
};

PresetValues presetValues(MultiTapDelayPreset preset) {
  switch (preset) {
  case MultiTapDelayPreset::DEFAULT:
    return { kDefaultBaseRows, kDefaultFeedback, kDefaultDamping, kDefaultPatternSpeed, kDefaultWet, kDefaultPattern };
  case MultiTapDelayPreset::SLAPBACK:
    return { 1.0f / 16.0f, 0.15f, 0.1f, 0.0f, 0.3f, DelayPattern::Static };
  case MultiTapDelayPreset::PINGPONG:
    return { 0.25f, 0.55f, 0.2f, 0.0f, 0.35f, DelayPattern::PingPong };
  case MultiTapDelayPreset::ORBIT:
    return { kDefaultBaseRows, 0.6f, 0.25f, 30.0f, 0.4f, DelayPattern::Orbit };
  case MultiTapDelayPreset::RECEDE:
    return { kDefaultBaseRows, 0.7f, 0.4f, 15.0f, 0.4f, DelayPattern::Recede };
  case MultiTapDelayPreset::DUB:
    return { 0.375f, 0.75f, 0.5f, 0.0f, 0.4f, DelayPattern::Static };
  }
  // Unreachable given the switch above is exhaustive over every defined
  // MultiTapDelayPreset value - see GranularCloud.cpp's presetValues() for
  // the same shape and reasoning.
  return { kDefaultBaseRows, kDefaultFeedback, kDefaultDamping, kDefaultPatternSpeed, kDefaultWet, kDefaultPattern };
}
} // namespace

// kDefaultWet is passed to BusEffect's constructor (not applied via a
// post-construction setWetLevel() call) so it also becomes the value
// BusEffect::storeParameters() compares against - see FDNReverb.cpp's
// identical reasoning. Chain-send level is left at BusEffect's own base
// default (kDefaultChainSendLevel) - delay feeding a bit of reverb by
// default is exactly the case that default exists for (BusEffect.h).
MultiTapDelay::MultiTapDelay(int sampleRate) : BusEffect(sampleRate, kDefaultWet) {
  directionChanges_.reserve(64);
  feedbackGainMul_.snapTo(1.0f);
  buffer_.assign(static_cast<size_t>(kMaxDelaySeconds * static_cast<float>(sampleRate)) + 1, 0.0f);

  // rowDurationSeconds_'s own member initializer assumes the Song's own
  // default tempo (90 bpm) - setRowDuration() overwrites it with the real
  // tempo-derived value as soon as a song loads.
  setParameters(kDefaultBaseRows, kDefaultFeedback, kDefaultDamping, kDefaultPattern, kDefaultPatternSpeed);
}

void
MultiTapDelay::setParameters(float baseRows, float feedbackGain, float damping, DelayPattern pattern, float patternSpeed) {
  if (baseRows < 0.0f) baseRows = 0.0f;
  if (feedbackGain < 0.0f) feedbackGain = 0.0f;
  if (feedbackGain > kMaxFeedbackGain) feedbackGain = kMaxFeedbackGain;
  if (damping < 0.0f) damping = 0.0f;
  if (damping > 1.0f) damping = 1.0f;

  baseRows_ = baseRows;
  feedbackGain_ = feedbackGain;
  rawDamping_ = damping;
  // Same "never let the one-pole coefficient reach exactly 0" reasoning as
  // FDNReverb::setParameters() - a literal 0 coefficient would freeze the
  // damping filter's state forever, crushing the whole tap, not just the
  // highs.
  const int glide = running_ ? glideFrames() : 0;
  dampingCoef_.glideTo(max(1.0f - damping, 0.01f), glide);
  feedback_.glideTo(feedbackGain, glide);
  if (pattern != pattern_) {
    // The new pattern starts from where the last tap stands by itself.
    azimuth_[kFeedbackTap] = kFeedbackAzimuth;
    elevation_[kFeedbackTap] = 0.0f;
    feedbackGainMul_.glideTo(1.0f, glide);
    restart_ = false;
  }
  pattern_ = pattern;
  patternSpeed_ = patternSpeed;

  recomputeTapLengths();
}

void
MultiTapDelay::setRowDuration(float rowDurationSeconds) {
  rowDurationSeconds_ = rowDurationSeconds;
  recomputeTapLengths();
}

void
MultiTapDelay::recomputeTapLengths() {
  int cap = static_cast<int>(buffer_.size());
  const int oldLength = length_[kFeedbackTap].length();
  for (int i = 0; i < kNumTaps; i++) {
    float ratio = static_cast<float>(1 << i); // 1x/2x/4x/8x
    float seconds = baseRows_ * ratio * rowDurationSeconds_;
    if (seconds > kMaxDelaySeconds) seconds = kMaxDelaySeconds;
    int len = static_cast<int>(seconds * static_cast<float>(getSampleRate()) + 0.5f);
    if (len < 1) len = 1;
    if (len >= cap) len = cap - 1;
    if (running_)
      length_[i].glideTo(len, glideFrames());
    else
      length_[i].snapTo(len);
  }
  // A tempo/length change preserves the fraction of a lap elapsed instead
  // of generating a potentially huge backlog of instantaneous passes.
  const int newLength = length_[kFeedbackTap].length();
  if (newLength != oldLength)
    passCounter_ = static_cast<int>(static_cast<int64_t>(passCounter_) * newLength / oldLength);
}

void
MultiTapDelay::advancePass() {
  switch (pattern_) {
  case DelayPattern::Static:
    break;
  case DelayPattern::PingPong:
    azimuth_[kFeedbackTap] = -azimuth_[kFeedbackTap];
    break;
  case DelayPattern::Orbit: {
    float az = fmodf(azimuth_[kFeedbackTap] + patternSpeed_, 360.0f);
    if (az > 180.0f) az -= 360.0f;
    else if (az < -180.0f) az += 360.0f;
    azimuth_[kFeedbackTap] = az;
    break;
  }
  case DelayPattern::Recede: {
    if (exchange(restart_, false)) {
      // The reset glide was completed just before the new echo arrives.
      feedbackGainMul_.snapTo(1.0f);
      elevation_[kFeedbackTap] = 0.0f;
      break;
    }
    float gainMul = 1.0f - patternSpeed_ / 100.0f;
    if (gainMul < 0.0f) gainMul = 0.0f;
    if (gainMul > 1.0f) gainMul = 1.0f;
    feedbackGainMul_.glideTo(max(feedbackGainMul_.getTargetValue() * gainMul, kRecedeFloor),
                            min(max(1, getSampleRate() / 500), length_[kFeedbackTap].length()));

    float elev = elevation_[kFeedbackTap] - patternSpeed_ / 4.0f;
    if (elev < -90.0f) elev = -90.0f;
    if (elev > 90.0f) elev = 90.0f;
    elevation_[kFeedbackTap] = elev;
    break;
  }
  }
}

void
MultiTapDelay::process(const float * input, int frames) {
  for (auto & tap : taps_) {
    if (static_cast<int>(tap.size()) != frames) tap.resize(static_cast<size_t>(frames));
  }

  const bool started = running_;
  running_ = true;
  directionChanges_.clear();
  directionChanges_.push_back({0, getTapDirection(kFeedbackTap)});
  int bufLen = static_cast<int>(buffer_.size());

  if (!started) quiet_frames_ = length_[kFeedbackTap].length();

  for (int i = 0; i < frames; i++) {
    if (fabsf(input[i]) < kQuietInput) {
      quiet_frames_ = min(quiet_frames_ + 1, bufLen);
    } else {
      if (pattern_ == DelayPattern::Recede && quiet_frames_ >= length_[kFeedbackTap].length()) {
        // The pass ends as this sound comes out of the last tap.
        restart_ = true;
        passCounter_ = 0;
      }
      quiet_frames_ = 0;
    }

    // Restore the return level *by* the arrival of the new echo. A fade
    // starting at the echo's onset cuts the attack of a short transient.
    if (restart_) {
      const int remaining = length_[kFeedbackTap].length() - passCounter_;
      if (remaining <= max(1, getSampleRate() / 500) && feedbackGainMul_.getTargetValue() != 1.0f)
        feedbackGainMul_.glideTo(1.0f, remaining);
    }

    // Read every tap *before* this sample's write, so they reflect this
    // block's genuine buffer state, not next sample's - same ordering
    // FDNReverb's lines use.
    float tapRaw[kNumTaps];
    for (int t = 0; t < kNumTaps; t++) tapRaw[t] = length_[t].read(buffer_.data(), bufLen, writePos_);

    dampingState_ += dampingCoef_.advance(1) * (tapRaw[kFeedbackTap] - dampingState_);
    float dampedFeedback = dampingState_ * feedback_.advance(1);
    const float gainMul = feedbackGainMul_.advance(1);

    for (int t = 0; t < kNumTaps; t++) {
      const float gain = kTapGain[t] * (t == kFeedbackTap ? gainMul : 1.0f);
      taps_[static_cast<size_t>(t)][static_cast<size_t>(i)] = tapRaw[t] * gain;
    }

    float guard = (i % 2 == 0) ? kDenormalGuard : -kDenormalGuard;
    buffer_[static_cast<size_t>(writePos_)] = input[i] + dampedFeedback + guard;
    writePos_++;
    if (writePos_ >= bufLen) writePos_ = 0;

    // One pass equals one lap of the feedback tap. Store the new direction
    // for the next sample, not the samples already processed in this block.
    if (++passCounter_ >= length_[kFeedbackTap].length()) {
      passCounter_ = 0;
      advancePass();
      if (pattern_ != DelayPattern::Static && i + 1 < frames)
        directionChanges_.push_back({i + 1, getTapDirection(kFeedbackTap)});
    }
  }
}

void MultiTapDelay::encodeTaps(AudioBuffer & out, int frames, float wet) {
  for (int t = 0; t < kFeedbackTap; ++t) {
    auto gains = computeAmbisonicGains(getTapDirection(t));
    for (auto & g : gains) g *= wet;
    getTapEncoder(t).encodeBlock(out, getTap(t), frames, gains);
  }
  const float from = previousWet_ < 0.0f || frames == 1 ? wet : previousWet_;
  const float step = frames > 1 ? (wet - from) / static_cast<float>(frames - 1) : 0.0f;
  const float * tap = getTap(kFeedbackTap);
  for (size_t s = 0; s < directionChanges_.size(); ++s) {
    const auto & change = directionChanges_[s];
    const auto target = computeAmbisonicGains(change.direction);
    int end = s + 1 < directionChanges_.size() ? directionChanges_[s + 1].frame : frames;
    for (size_t c = 0; c < directionGains_.size(); ++c) {
      auto & ramp = directionGains_[c];
      if (!directionSeeded_) ramp.snapTo(target[c]);
      else if (target[c] != ramp.getTargetValue()) ramp.glideTo(target[c], glideFrames());
      if (static_cast<int>(c) >= out.regularChannelCount()) {
        ramp.advance(end - change.frame);
        continue;
      }
      auto * dst = out.getChannelData(static_cast<int>(c));
      if (!ramp.isActive()) {
        const float g = ramp.getCurrentValue();
        dsp::rampMix(dst + change.frame, tap + change.frame,
                     g * (from + step * static_cast<float>(change.frame)), g * step, end - change.frame);
      } else {
        for (int i = change.frame; i < end; ++i)
          dst[i] += tap[i] * ramp.advance(1) * (from + step * static_cast<float>(i));
      }
    }
    directionSeeded_ = true;
  }
  previousWet_ = wet;
}

void MultiTapDelay::copyParameters(const BusEffect & from) {
  BusEffect::copyParameters(from);
  auto & other = static_cast<const MultiTapDelay &>(from);
  preset_ = other.preset_;
  setParameters(other.getBaseRows(), other.getFeedbackGain(), other.getDamping(), other.getPattern(), other.getPatternSpeed());
}

void
MultiTapDelay::loadParameters(const ParameterSource & input) {
  auto preset_text = input.get<std::string>("preset");
  if (preset_text == "slapback") preset_ = MultiTapDelayPreset::SLAPBACK;
  else if (preset_text == "pingpong") preset_ = MultiTapDelayPreset::PINGPONG;
  else if (preset_text == "orbit") preset_ = MultiTapDelayPreset::ORBIT;
  else if (preset_text == "recede") preset_ = MultiTapDelayPreset::RECEDE;
  else if (preset_text == "dub") preset_ = MultiTapDelayPreset::DUB;
  // Absent (a bare <delay/>) and the explicit synonym "default" both
  // resolve here - see MultiTapDelayPreset::DEFAULT's own doc comment in
  // MultiTapDelay.h for why writing it back out is still silent either way.
  else preset_ = MultiTapDelayPreset::DEFAULT;

  BusEffect::loadParameters(input);
  PresetValues d = presetValues(preset_);

  setParameters(
    parseFraction(input.get<std::string>("baseRows"), d.baseRows),
    input.get<float>("feedback", d.feedback),
    input.get<float>("damping", d.damping),
    parseDelayPattern(input.has("pattern") ? input.get<std::string>("pattern") : to_string(d.pattern)),
    input.get<float>("patternSpeed", d.patternSpeed));
}

void
MultiTapDelay::storeParameters(ParameterSource & output) const {
  BusEffect::storeParameters(output); // wet/chainSend, generically

  // Deviation-only - MultiTapDelayPreset::DEFAULT's to_string() is ""
  // specifically so this stays quiet for it, matching every other
  // implicit-default attribute this class writes below.
  output.set("preset", to_string(preset_), std::string());

  PresetValues d = presetValues(preset_);
  output.set("baseRows", getBaseRows(), d.baseRows);
  output.set("feedback", getFeedbackGain(), d.feedback);
  output.set("damping", getDamping(), d.damping);
  output.set("pattern", to_string(getPattern()), to_string(d.pattern));
  output.set("patternSpeed", getPatternSpeed(), d.patternSpeed);
}

float MultiTapDelay::defaultWetLevel() const {
  return presetValues(preset_).wet;
}
