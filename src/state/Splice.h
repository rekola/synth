#ifndef _SPLICE_H_
#define _SPLICE_H_

#include "../audio/AudioBuffer.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

// Joins what a track's state renders to what the state it took over from
// rendered last, so a changed chain of effects makes no click: the step
// between the two is added to the new sound and dies away in a few
// milliseconds. Main channels first, then AuxA and AuxB.
class Splice {
 public:
  struct Slot {
    float value = 0.0f, slope = 0.0f; // the last sample and how far it was from the one before
    Slot & operator+=(const Slot & other) {
      value += other.value;
      slope += other.slope;
      return *this;
    }
  };
  using Frame = std::vector<Slot>;

  // Where the sound was going when it was last rendered (empty before the first block).
  const Frame & last() const { return last_; }
  // The next block goes on from `frame`; an empty one is silence.
  void joinTo(Frame frame) {
    from_ = std::move(frame);
    pending_ = true;
  }

  AudioBuffer apply(AudioBuffer data, int regular_channels, int sample_rate) {
    if (data.numberOfFrames() == 0) return data;
    const size_t slots = static_cast<size_t>(regular_channels) + 2;
    if (pending_) {
      pending_ = false;
      from_.resize(slots);
      step_.assign(slots, 0.0f);
      for (size_t s = 0; s < slots; s++) {
        auto channel = channelOf(data, s, regular_channels);
        // Any sample from where the sound was to where it was going is a smooth continuation.
        const float now = channel ? channel[0] : 0.0f, next = from_[s].value + from_[s].slope;
        step_[s] = std::clamp(now, std::min(from_[s].value, next), std::max(from_[s].value, next)) - now;
      }
      gain_ = 1.0f;
    }
    if (gain_ > 0.0f) data = addStep(std::move(data), regular_channels, sample_rate);
    last_.resize(slots);
    const int end = data.numberOfFrames() - 1;
    for (size_t s = 0; s < slots; s++) {
      auto channel = channelOf(data, s, regular_channels);
      const float value = channel ? channel[end] : 0.0f;
      last_[s] = {value, value - (end == 0 ? last_[s].value : channel ? channel[end - 1]
                                                                      : 0.0f)};
    }
    return data;
  }

 private:
  static constexpr float kDecaySeconds = 0.003f;
  static constexpr float kInaudible = 1e-5f;

  static float * channelOf(AudioBuffer & data, size_t slot, int regular_channels) {
    if (slot >= static_cast<size_t>(regular_channels)) return data.getChannel(slot == static_cast<size_t>(regular_channels) ? Channel::AuxA : Channel::AuxB);
    return static_cast<int>(slot) < data.regularChannelCount() ? data.getChannelData(static_cast<int>(slot)) : nullptr;
  }

  AudioBuffer addStep(AudioBuffer data, int regular_channels, int sample_rate) {
    const size_t aux = static_cast<size_t>(regular_channels);
    const bool main = std::any_of(step_.begin(), step_.begin() + regular_channels, [](float v) { return v != 0.0f; });
    const bool a = data.hasChannel(Channel::AuxA) || step_[aux] != 0.0f, b = data.hasChannel(Channel::AuxB) || step_[aux + 1] != 0.0f;
    if ((main && !data.hasChannel(Channel::Main)) || a != data.hasChannel(Channel::AuxA) || b != data.hasChannel(Channel::AuxB)) {
      AudioBuffer wider(main || data.hasChannel(Channel::Main) ? regular_channels : 0, a, b, data.numberOfFrames());
      wider.zero();
      wider.mixNamed(data);
      data = std::move(wider);
    }
    const float decay = std::exp(-1.0f / (kDecaySeconds * static_cast<float>(sample_rate)));
    float end = gain_;
    for (size_t s = 0; s < step_.size(); s++) {
      auto channel = channelOf(data, s, regular_channels);
      if (!channel || step_[s] == 0.0f) continue;
      float gain = gain_;
      for (int i = 0; i < data.numberOfFrames(); i++) {
        channel[i] += step_[s] * gain;
        gain *= decay;
      }
      end = gain;
    }
    gain_ = end < kInaudible || end == gain_ ? 0.0f : end;
    return data;
  }

  Frame last_, from_;
  std::vector<float> step_;
  float gain_ = 0.0f;
  bool pending_ = false;
};

#endif
