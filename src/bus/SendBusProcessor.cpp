#include "SendBusProcessor.h"
#include "BusEffectRegistry.h"
#include "../util/Retire.h"

#include <algorithm>

using namespace std;

SendBusProcessor::SendBusProcessor(const ChannelConfiguration & config)
    : ambisonic_channels_(config.numberOfChannels()),
      hold_frames_(static_cast<int>(kBusAudibleHoldSeconds * static_cast<float>(config.getAudioOutSampleRate()))),
      sample_rate_(config.getAudioOutSampleRate()),
      swap_frames_(static_cast<int>(kBusSwapSeconds * static_cast<float>(config.getAudioOutSampleRate())) + 1) {
  // Safe, silent defaults until SongState::initialize() installs the
  // song's real slot configuration - see slots_'s own doc comment.
  slots_[kSlotA] = make_unique<NullBusEffect>(config.getAudioOutSampleRate());
  slots_[kSlotB] = make_unique<NullBusEffect>(config.getAudioOutSampleRate());
}

void
SendBusProcessor::setSlotEffect(int slot, std::unique_ptr<BusEffect> effect) {
  const auto i = static_cast<size_t>(slot);
  slots_[i] = std::move(effect);
  leaving_[i] = {};
  entering_[i] = 0;
  if (slot == kSlotB) chain_level_ = -1.0f;
  quiet_frames_ = 0;
}

void SendBusProcessor::replaceSlotEffect(int slot, std::unique_ptr<BusEffect> effect) {
  const auto i = static_cast<size_t>(slot);
  if (leaving_[i].effect) retire::later(std::move(leaving_[i].effect));
  leaving_[i].effect = std::move(slots_[i]);
  leaving_[i].left = swap_frames_;
  slots_[i] = std::move(effect);
  entering_[i] = swap_frames_;
  if (slot == kSlotB) chain_level_ = -1.0f;
  quiet_frames_ = 0;
}

const float *
SendBusProcessor::fadedInput(int slot, const float * input, int frames) {
  int & left = entering_[static_cast<size_t>(slot)];
  if (left == 0) return input;
  if (static_cast<int>(faded_input_.size()) < frames) faded_input_.resize(static_cast<size_t>(frames));
  for (int i = 0; i < frames; i++) {
    faded_input_[static_cast<size_t>(i)] = input[i] * (1.0f - fadeAt(left));
    if (left > 0) left--;
  }
  return faded_input_.data();
}

// The effect's taps at its wet level; the encoders ramp to a new gain by themselves.
void SendBusProcessor::encodeTaps(BusEffect & effect, int frames, float gain) {
  const int n = effect.getNumTaps();
  const float wet = effect.getPlayingWetLevel() * gain;
  for (int t = 0; t < n; t++) {
    auto gains = computeAmbisonicGains(effect.getTapDirection(t));
    for (auto & g : gains) g *= wet;
    effect.getTapEncoder(t).encodeBlock(bus_ambisonic_, effect.getTap(t), frames, gains);
  }
}

void SendBusProcessor::encodeDirect(BusEffect & effect, int frames, float from, float to) {
  if (from == 1.0f && to == 1.0f) {
    effect.encodeDirect(bus_ambisonic_, frames);
    return;
  }
  if (direct_scratch_.numberOfFrames() != frames || direct_scratch_.numberOfChannels() != ambisonic_channels_) {
    direct_scratch_ = AudioBuffer(static_cast<short>(ambisonic_channels_), frames);
  }
  direct_scratch_.zero();
  effect.encodeDirect(direct_scratch_, frames);
  const float step = (to - from) / static_cast<float>(frames);
  for (int c = 0; c < ambisonic_channels_; c++) {
    auto src = direct_scratch_.getChannelData(c);
    auto dst = bus_ambisonic_.getChannelData(c);
    if (from == to)
      for (int i = 0; i < frames; i++) dst[i] += src[i] * to;
    else
      for (int i = 0; i < frames; i++) dst[i] += src[i] * (from + step * static_cast<float>(i + 1));
  }
}

void
SendBusProcessor::process(const AudioBuffer & aux_a_mono, const AudioBuffer & aux_b_mono, int frames, float return_a, float return_b) {
  auto & slot_a = *slots_[kSlotA];
  auto & slot_b = *slots_[kSlotB];

  // Idle: nothing has come in or out for longer than either effect keeps a
  // sample, so what is left inside is below the floor too.
  float input_peak = std::max(dsp::maxAbs(aux_a_mono.getChannelData(0), frames), dsp::maxAbs(aux_b_mono.getChannelData(0), frames));
  double idle_after = std::max(slot_a.idleAfterSeconds(), slot_b.idleAfterSeconds());
  if (input_peak < kBusAudibleFloor && static_cast<double>(quiet_frames_) >= idle_after * sample_rate_) {
    hold_remaining_ = 0;
    bool sized = bus_ambisonic_.numberOfFrames() == frames && bus_ambisonic_.numberOfChannels() == ambisonic_channels_;
    if (!sized) bus_ambisonic_ = AudioBuffer(static_cast<short>(ambisonic_channels_), frames);
    if (!idle_ || !sized) bus_ambisonic_.zero();
    idle_ = true;
    for (auto & leaving : leaving_)
      if (leaving.effect) retire::later(std::move(leaving.effect));
    return;
  }
  idle_ = false;

  // Slot B runs first so its chain send can reach slot A within the same
  // block (a deliberate zero-added-latency choice, not the alternative of
  // chaining the previous block's tail forward - see the plan this
  // implements).
  const float * b_in = aux_b_mono.getChannelData(0);
  slot_b.process(fadedInput(kSlotB, b_in, frames), frames);

  if (static_cast<int>(chain_scratch_.size()) != frames) chain_scratch_.resize(static_cast<size_t>(frames));
  if (static_cast<int>(combined_a_input_.size()) != frames) combined_a_input_.resize(static_cast<size_t>(frames));

  auto addToA = [&](float from, float to) {
    if (from == to) {
      for (int i = 0; i < frames; i++) combined_a_input_[static_cast<size_t>(i)] += chain_scratch_[static_cast<size_t>(i)] * to;
    } else {
      const float step = (to - from) / static_cast<float>(frames);
      for (int i = 0; i < frames; i++) combined_a_input_[static_cast<size_t>(i)] += chain_scratch_[static_cast<size_t>(i)] * (from + step * static_cast<float>(i + 1));
    }
  };
  // How loud an effect that is on its way out is at the start and end of this block.
  auto leavingGains = [&](const Leaving & leaving) { return std::pair(fadeAt(leaving.left), fadeAt(std::max(0, leaving.left - frames))); };

  slot_b.getChainSendSum(chain_scratch_.data(), frames);
  float slot_b_output_peak = dsp::maxAbs(chain_scratch_.data(), frames);
  auto a_in = aux_a_mono.getChannelData(0);
  std::copy(a_in, a_in + frames, combined_a_input_.begin());
  const float chain_level = slot_b.getChainSendLevel();
  addToA(chain_level_ < 0.0f ? chain_level : chain_level_, chain_level);
  chain_level_ = chain_level;
  if (auto & leaving = leaving_[kSlotB]; leaving.effect) {
    leaving.effect->process(b_in, frames);
    leaving.effect->getChainSendSum(chain_scratch_.data(), frames);
    auto [from, to] = leavingGains(leaving);
    addToA(from * leaving.effect->getChainSendLevel(), to * leaving.effect->getChainSendLevel());
  }

  if (auto & leaving = leaving_[kSlotA]; leaving.effect) leaving.effect->process(combined_a_input_.data(), frames);
  slot_a.process(fadedInput(kSlotA, combined_a_input_.data(), frames), frames);

  if (bus_ambisonic_.numberOfFrames() != frames || bus_ambisonic_.numberOfChannels() != ambisonic_channels_) {
    bus_ambisonic_ = AudioBuffer(static_cast<short>(ambisonic_channels_), frames);
  }
  bus_ambisonic_.zero();

  const std::array<float, 2> levels{return_a, return_b};
  if (returns_[0] < 0.0f) returns_ = levels;
  for (auto & slot : slots_) slot->advanceWetLevel(frames);
  for (size_t i = 0; i < slots_.size(); i++) encodeTaps(*slots_[i], frames, levels[i]);
  // The direct-channel path (BusEffect.h), for effects whose output is not
  // mono signals panned to directions; nothing for the others.
  for (size_t i = 0; i < slots_.size(); i++) encodeDirect(*slots_[i], frames, returns_[i], levels[i]);
  for (size_t i = 0; i < slots_.size(); i++) {
    auto & leaving = leaving_[i];
    if (!leaving.effect) continue;
    auto [from, to] = leavingGains(leaving);
    encodeTaps(*leaving.effect, frames, levels[i] * to);
    encodeDirect(*leaving.effect, frames, returns_[i] * from, levels[i] * to);
    leaving.left -= frames;
    if (leaving.left <= 0) retire::later(std::move(leaving.effect));
  }
  returns_ = levels;

  float peak = 0.0f;
  for (int c = 0; c < ambisonic_channels_; c++) {
    peak = std::max(peak, dsp::maxAbs(bus_ambisonic_.getChannelData(c), frames));
  }
  hold_remaining_ = peak >= kBusAudibleFloor ? hold_frames_ : std::max(0, hold_remaining_ - frames);

  // What the bus put out, and what the effects put out before their
  // returns scale it: a muted return hides a tail, it does not end it.
  slot_a.getChainSendSum(chain_scratch_.data(), frames);
  float output_peak = std::max({peak, dsp::maxAbs(chain_scratch_.data(), frames), slot_b_output_peak});
  quiet_frames_ = input_peak < kBusAudibleFloor && output_peak < kBusAudibleFloor ? quiet_frames_ + frames : 0;
}
