#include "TestFramework.h"

#include "../src/bus/SendBusProcessor.h"
#include "../src/bus/BusEffectRegistry.h"
#include "../src/bus/Haze.h"
#include "../src/bus/GranularCloud.h"
#include "../src/bus/MultiTapDelay.h"
#include "../src/ambisonic/ChannelConfiguration.h"
#include "../src/audio/AudioBuffer.h"
#include "../src/dsp/NoiseGenerator.h"
#include "../src/dsp/PinkNoiseFilter.h"

using namespace std;

namespace {

// Minimal test-only BusEffect exercising only the direct-channel path
// (BusEffect::encodeDirect()) - zero
// taps, so it would contribute nothing at all via the ordinary
// point-source tap loop, the thing this test needs to distinguish from.
class FakeDirectEffect : public BusEffect {
 public:
  explicit FakeDirectEffect(int sampleRate) : BusEffect(sampleRate) { }
  void process(const float *, int) override { }
  int getNumTaps() const override { return 0; }
  const float * getTap(int) const override { return nullptr; }
  SphericalPosition getTapDirection(int) const override { return SphericalPosition{}; }

  void encodeDirect(AudioBuffer & busAmbisonic, int frames) override {
    int n = busAmbisonic.regularChannelCount();
    for (int c = 0; c < n; c++) {
      auto dst = busAmbisonic.getChannelData(c);
      for (int i = 0; i < frames; i++) dst[i] += kMarker;
    }
  }

  static constexpr float kMarker = 0.25f;
};

AudioBuffer silentMono(int frames) {
  AudioBuffer d(1, frames);
  d.zero();
  return d;
}

}

TEST(send_bus_processor_calls_encode_direct_for_slot_a) {
  ChannelConfiguration config(44100, 1); // 4 channels
  SendBusProcessor bus(config);
  bus.setSlotEffect(SendBusProcessor::kSlotA, make_unique<FakeDirectEffect>(config.getAudioOutSampleRate()));

  int frames = 64;
  auto auxA = silentMono(frames);
  auto auxB = silentMono(frames);
  bus.process(auxA, auxB, frames);

  auto & out = bus.getBusAmbisonic();
  CHECK(out.numberOfChannels() == 4);
  for (int c = 0; c < 4; c++) {
    for (int i = 0; i < frames; i++) {
      CHECK_NEAR(out.getChannelData(c)[i], FakeDirectEffect::kMarker, 1e-6f);
    }
  }
}

TEST(send_bus_processor_calls_encode_direct_for_slot_b_too) {
  ChannelConfiguration config(44100, 1);
  SendBusProcessor bus(config);
  bus.setSlotEffect(SendBusProcessor::kSlotB, make_unique<FakeDirectEffect>(config.getAudioOutSampleRate()));

  int frames = 32;
  auto auxA = silentMono(frames);
  auto auxB = silentMono(frames);
  bus.process(auxA, auxB, frames);

  auto & out = bus.getBusAmbisonic();
  for (int i = 0; i < frames; i++) {
    CHECK_NEAR(out.getChannelData(0)[i], FakeDirectEffect::kMarker, 1e-6f);
  }
}

TEST(send_bus_processor_default_effects_have_no_direct_contribution) {
  // NullBusEffect/FDNReverb/MultiTapDelay never override encodeDirect() -
  // the default no-op must leave the accumulator exactly as the ordinary
  // tap loop left it (this is really a regression guard for the new hook
  // itself: adding it must not perturb every existing bus effect).
  ChannelConfiguration config(44100, 1);
  SendBusProcessor bus(config);
  // Compiled default: NullBusEffect in both slots via this class's own
  // constructor - nothing installed here at all.

  int frames = 16;
  auto auxA = silentMono(frames);
  auto auxB = silentMono(frames);
  bus.process(auxA, auxB, frames);

  auto & out = bus.getBusAmbisonic();
  for (int c = 0; c < 4; c++) {
    for (int i = 0; i < frames; i++) {
      CHECK_NEAR(out.getChannelData(c)[i], 0.0f, 1e-6f);
    }
  }
}

TEST(send_bus_processor_haze_in_slot_b_reaches_every_ambisonic_channel) {
  // End-to-end: a real Haze instance (default "glue" preset - diffusion
  // 1.0), installed in slot B of a real SendBusProcessor at full 3rd
  // order, fed sustained pink noise - every one of the 16 regular
  // channels should carry real energy by the time the pre-delay has
  // filled and settled. The diffuse encoder's own math (decorrelation,
  // order weighting, taper) already has dedicated coverage in
  // AmbisonicDiffuseEncoderTests.cpp - this test only checks that
  // installing Haze in a slot actually wires it through the real
  // process()/encodeDirect() path, not a re-check of that math.
  ChannelConfiguration config(44100, 3); // 16 channels
  SendBusProcessor bus(config);
  bus.setSlotEffect(SendBusProcessor::kSlotB, make_unique<Haze>(config.getAudioOutSampleRate()));

  NoiseGenerator noise(0x1234);
  PinkNoiseFilter pink;
  int block = 64;
  // Comfortably past the longest possible pre-delay (40ms ~= 1764 samples
  // at 44.1kHz) plus filter/oversampler settle.
  int totalFrames = 8192;

  AudioBuffer lastOut;
  for (int offset = 0; offset < totalFrames; offset += block) {
    AudioBuffer auxA(1, block);
    auxA.zero();
    AudioBuffer auxB(1, block);
    auto auxBData = auxB.getChannelData(0);
    for (int i = 0; i < block; i++) auxBData[i] = 0.5f * pink.process(noise.next());

    bus.process(auxA, auxB, block);
    lastOut = bus.getBusAmbisonic();
  }

  CHECK(lastOut.numberOfChannels() == 16);
  for (int c = 0; c < 16; c++) {
    double energy = 0.0;
    auto data = lastOut.getChannelData(c);
    for (int i = 0; i < block; i++) energy += static_cast<double>(data[i]) * data[i];
    CHECK(energy > 0.0);
  }
}

// The master's Send A/B scale each slot's return on its own: slot A's
// output at half, slot B's untouched.
TEST(send_bus_processor_return_levels_scale_each_slot_separately) {
  ChannelConfiguration config(44100, 1);
  SendBusProcessor bus(config);
  bus.setSlotEffect(SendBusProcessor::kSlotA, make_unique<FakeDirectEffect>(config.getAudioOutSampleRate()));
  bus.setSlotEffect(SendBusProcessor::kSlotB, make_unique<FakeDirectEffect>(config.getAudioOutSampleRate()));

  int frames = 16;
  auto auxA = silentMono(frames);
  auto auxB = silentMono(frames);
  bus.process(auxA, auxB, frames, 0.5f, 1.0f);
  CHECK_NEAR(bus.getBusAmbisonic().getChannelData(0)[0], FakeDirectEffect::kMarker * 1.5f, 1e-6f);

  // The levels glide over the block to their new values.
  bus.process(auxA, auxB, frames, 1.0f, 0.0f);
  CHECK_NEAR(bus.getBusAmbisonic().getChannelData(0)[frames - 1], FakeDirectEffect::kMarker, 1e-6f);
}

TEST(send_bus_granular_directions_do_not_depend_on_block_size) {
  constexpr int rate = 48000, total = rate / 2;
  auto render = [&](int block) {
    SendBusProcessor bus(ChannelConfiguration(rate, 3));
    auto cloud = make_unique<GranularCloud>(rate);
    cloud->setParameters(25.0f, 100.0f, 0.05f, 0.05f, 40.0f, 160.0f, 0.0f, 0.0f, 0.0f);
    bus.setSlotEffect(SendBusProcessor::kSlotA, std::move(cloud));
    vector<vector<float>> result(16);
    NoiseGenerator rng(123u);
    for (int offset = 0; offset < total; offset += block) {
      int n = min(block, total - offset);
      auto a = silentMono(n), b = silentMono(n);
      for (int i = 0; i < n; ++i) a.getChannelData(0)[i] = rng.next() * 0.1f;
      bus.process(a, b, n);
      const auto & out = bus.getBusAmbisonic();
      for (int c = 0; c < 16; ++c)
        result[static_cast<size_t>(c)].insert(result[static_cast<size_t>(c)].end(), out.getChannelData(c), out.getChannelData(c) + n);
    }
    return result;
  };
  const auto small = render(64), large = render(4096);
  float maxDifference = 0.0f;
  for (size_t c = 0; c < small.size(); ++c)
    for (size_t i = 0; i < small[c].size(); ++i)
      maxDifference = max(maxDifference, fabsf(small[c][i] - large[c][i]));
  CHECK_NEAR(maxDifference, 0.0f, 1e-5f);
}

TEST(send_bus_delay_pattern_does_not_depend_on_block_size) {
  constexpr int rate = 48000, total = rate / 2;
  auto render = [&](int block) {
    SendBusProcessor bus(ChannelConfiguration(rate, 1));
    auto delay = make_unique<MultiTapDelay>(rate);
    delay->setParameters(1.0f, 0.5f, 0.1f, DelayPattern::PingPong, 0.0f);
    delay->setRowDuration(0.005f);
    bus.setSlotEffect(SendBusProcessor::kSlotA, std::move(delay));
    vector<float> result;
    NoiseGenerator rng(123u);
    for (int offset = 0; offset < total; offset += block) {
      int n = min(block, total - offset);
      auto a = silentMono(n), b = silentMono(n);
      for (int i = 0; i < n; ++i) a.getChannelData(0)[i] = rng.next() * 0.1f;
      bus.process(a, b, n);
      const auto & out = bus.getBusAmbisonic();
      result.insert(result.end(), out.getChannelData(1), out.getChannelData(1) + n);
    }
    return result;
  };
  const auto small = render(64), large = render(4096);
  float maxDifference = 0.0f;
  for (size_t i = 0; i < small.size(); ++i)
    maxDifference = max(maxDifference, fabsf(small[i] - large[i]));
  CHECK_NEAR(maxDifference, 0.0f, 1e-5f);
}

TEST(send_bus_swap_finishes_at_requested_sample_not_end_of_block) {
  constexpr int rate = 48000;
  SendBusProcessor bus(ChannelConfiguration(rate, 1));
  bus.setSlotEffect(SendBusProcessor::kSlotA, make_unique<FakeDirectEffect>(rate));
  auto a = silentMono(2048), b = silentMono(2048);
  bus.process(a, b, 2048);
  bus.replaceSlotEffect(SendBusProcessor::kSlotA, make_unique<NullBusEffect>(rate));
  bus.process(a, b, 2048);
  const auto * out = bus.getBusAmbisonic().getChannelData(0);
  const int fadeFrames = static_cast<int>(kBusSwapSeconds * rate) + 1;
  CHECK_NEAR(out[0], FakeDirectEffect::kMarker, 1e-6f);
  CHECK_NEAR(out[fadeFrames / 2], FakeDirectEffect::kMarker * 0.5f, 0.001f);
  CHECK_NEAR(out[fadeFrames], 0.0f, 1e-6f);
  CHECK_NEAR(out[2047], 0.0f, 1e-6f);
}

namespace {
class OpposedTapEffect : public BusEffect {
 public:
  explicit OpposedTapEffect(int rate) : BusEffect(rate) {}
  void process(const float *, int frames) override {
    positive_.assign(static_cast<size_t>(frames), 1.0f);
    negative_.assign(static_cast<size_t>(frames), -1.0f);
  }
  int getNumTaps() const override { return 2; }
  const float * getTap(int i) const override { return i == 0 ? positive_.data() : negative_.data(); }
  SphericalPosition getTapDirection(int i) const override { return {i == 0 ? 90.0f : -90.0f, 0.0f, 1.0f}; }
  float idleAfterSeconds() const override { return 0.01f; }
 private:
  vector<float> positive_, negative_;
};
}

TEST(send_bus_muted_return_with_opposed_taps_does_not_idle) {
  constexpr int rate = 48000, frames = 1024;
  SendBusProcessor bus(ChannelConfiguration(rate, 1));
  bus.setSlotEffect(SendBusProcessor::kSlotA, make_unique<OpposedTapEffect>(rate));
  auto a = silentMono(frames), b = silentMono(frames);
  // Both the chain sum and the muted bus output are exactly zero, but
  // the spatial taps must keep running so unmuting restores their sound.
  bus.process(a, b, frames, 0.0f, 1.0f);
  bus.process(a, b, frames, 0.0f, 1.0f);
  bus.process(a, b, frames, 1.0f, 1.0f);
  CHECK(fabsf(bus.getBusAmbisonic().getChannelData(1)[frames - 1]) > 0.1f);
}
