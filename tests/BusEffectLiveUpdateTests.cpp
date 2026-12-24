#include "TestFramework.h"

#include "../src/ambisonic/AmbisonicDecoders.h"
#include "../src/ambisonic/ChannelConfiguration.h"
#include "../src/bus/BusEffectRegistry.h"
#include "../src/bus/FDNReverb.h"
#include "../src/bus/GranularCloud.h"
#include "../src/bus/Haze.h"
#include "../src/bus/MultiTapDelay.h"
#include "../src/bus/SendBusProcessor.h"
#include "../src/model/Song.h"
#include "../src/state/SongState.h"
#include "../src/util/Retire.h"

#include <format>
#include <iostream>
#include <cmath>
#include <functional>

using namespace std;

namespace {

constexpr int kRate = 44100;
constexpr int kBlock = 256;

// A song and the state that plays it, stepped a block at a time.
struct Running {
  Song song;
  ChannelConfiguration config{kRate, 1};
  SongState state{config};
  AmbisonicStereoMixer mixer{4, kRate};
  Running() { state.initialize(song); }
  void block() { state.renderBlock(kBlock, song, mixer); }
  template <typename T>
  const T * effect(int slot) const { return dynamic_cast<const T *>(&state.getSlotEffectForTest(slot)); }
};

// The largest bend in a signal: a click is one far above that of the sound itself.
float roughness(const vector<float> & x, size_t from, size_t to) {
  float worst = 0.0f;
  for (size_t i = max<size_t>(from, 2); i < to; i++) worst = max(worst, fabs(x[i] - 2.0f * x[i - 1] + x[i - 2]));
  return worst;
}

// Slot A's effect given a low sine through the bus, `change` made half way; the W channel.
vector<float> throughBus(BusEffectKind kind, const function<void(SendBusProcessor &)> & change) {
  ChannelConfiguration config(kRate, 1);
  SendBusProcessor bus(config);
  auto effect = findBusEffectDescriptor(kind).factory(kRate);
  effect->prepare();
  bus.setSlotEffect(0, move(effect));
  AudioBuffer in(1, kBlock), none(1, kBlock);
  none.zero();
  vector<float> out;
  const int blocks = 400;
  for (int b = 0; b < blocks; b++) {
    if (b == blocks / 2) change(bus);
    for (int i = 0; i < kBlock; i++) in.getChannelData(0)[i] = 0.3f * sinf(2.0f * 3.14159265f * 110.0f * static_cast<float>(b * kBlock + i) / static_cast<float>(kRate));
    bus.process(in, none, kBlock);
    auto w = bus.getBusAmbisonic().getChannelData(0);
    out.insert(out.end(), w, w + kBlock);
  }
  return out;
}

// No click where the settings change: the sound is about as smooth there as it is before and after.
void checkSmooth(const vector<float> & x) {
  const size_t half = x.size() / 2;
  const float settled = max(roughness(x, half / 2, half), roughness(x, x.size() - half / 2, x.size()));
  const float changing = roughness(x, half, x.size() - half / 2);
  CHECK(settled > 0.0f);
  if (changing >= 3.0f * settled + 1e-4f) {
    size_t at = half;
    for (size_t k = half; k < x.size() - half / 2; k++)
      if (roughness(x, k, k + 1) > roughness(x, at, at + 1)) at = k;
    std::cerr << std::format("    rough: {} over {}, {} samples after the change\n", changing, settled, at - half);
  }
  CHECK(changing < 3.0f * settled + 1e-4f);
}

template <typename T>
void checkSmoothChange(BusEffectKind kind, const function<void(T &)> & edit) {
  checkSmooth(throughBus(kind, [&](SendBusProcessor & bus) {
    T wanted(kRate);
    edit(wanted);
    CHECK(!bus.getSlotEffect(0).needsNewInstance(wanted));
    bus.getSlotEffect(0).copyParameters(wanted);
  }));
}

} // namespace

TEST(song_state_initializes_default_bus_slots) {
  Running run; // the default bus: slot A = reverb, slot B = delay
  CHECK(run.effect<FDNReverb>(0));
  CHECK(run.effect<MultiTapDelay>(1));
}

TEST(bus_effect_edit_reaches_the_running_effect) {
  Running run;
  run.block();
  auto * reverb = run.effect<FDNReverb>(0);
  run.song.editBusEffect(0, [](BusEffect & effect) {
    static_cast<FDNReverb &>(effect).setParameters(2.0f, 5.0f, 0.4f, 0.05f);
    effect.setWetLevel(0.7f);
  });
  run.block();
  CHECK(run.effect<FDNReverb>(0) == reverb); // the same one, with its tail
  CHECK_NEAR(reverb->getSize(), 2.0f, 1e-4f);
  CHECK_NEAR(reverb->getDecay(), 5.0f, 1e-4f);
  CHECK_NEAR(reverb->getWetLevel(), 0.7f, 1e-4f);
}

TEST(undo_of_a_bus_edit_reaches_the_running_effect) {
  Running run;
  auto before = run.effect<FDNReverb>(0)->getDecay();
  run.song.editBusEffect(0, [](BusEffect & effect) { static_cast<FDNReverb &>(effect).setParameters(1.0f, 9.0f, 0.1f, 0.02f); });
  run.block();
  CHECK_NEAR(run.effect<FDNReverb>(0)->getDecay(), 9.0f, 1e-4f);
  CHECK(run.song.undo());
  run.block();
  CHECK_NEAR(run.effect<FDNReverb>(0)->getDecay(), before, 1e-4f);
  CHECK(run.song.redo());
  run.block();
  CHECK_NEAR(run.effect<FDNReverb>(0)->getDecay(), 9.0f, 1e-4f);
}

TEST(another_bus_effect_takes_the_slot_while_playing) {
  Running run;
  run.block();
  run.song.setBusSlotKind(0, BusEffectKind::Granular);
  run.song.setBusSlotKind(1, BusEffectKind::Haze);
  run.block();
  CHECK(run.effect<GranularCloud>(0));
  CHECK(run.effect<Haze>(1));
  run.song.setBusSlotKind(0, BusEffectKind::None);
  run.block();
  CHECK(run.effect<NullBusEffect>(0));
  CHECK(run.song.undo());
  run.block();
  CHECK(run.effect<GranularCloud>(0));
}

TEST(a_bus_effect_made_in_the_background_has_the_latest_settings) {
  Running run;
  run.state.setBackgroundBusEffects(true);
  run.block();
  run.song.setBusSlotKind(0, BusEffectKind::Delay);
  run.block();
  CHECK(run.effect<FDNReverb>(0)); // still the old one: the new one is being made
  run.song.editBusEffect(0, [](BusEffect & effect) { effect.setWetLevel(0.9f); });
  retire::drain();
  run.block();
  CHECK(run.effect<MultiTapDelay>(0));
  CHECK_NEAR(run.state.getSlotEffectForTest(0).getWetLevel(), 0.9f, 1e-4f);

  // One that is no longer wanted when it is ready is not used.
  run.song.setBusSlotKind(0, BusEffectKind::Haze);
  run.block();
  run.song.setBusSlotKind(0, BusEffectKind::Reverb);
  retire::drain();
  run.block();
  CHECK(!run.effect<Haze>(0));
  retire::drain();
  run.block();
  CHECK(run.effect<FDNReverb>(0));
}

TEST(a_bus_effect_that_is_off_does_not_run) {
  Running run;
  auto off = [](BusEffect & effect) { effect.setEnabled(false); };
  run.song.editBusEffect(0, off);
  run.block();
  CHECK(run.effect<NullBusEffect>(0));
  CHECK(run.song.getBusSlotKind(0) == BusEffectKind::Reverb); // the song keeps it
  run.song.editBusEffect(0, [](BusEffect & effect) { effect.setEnabled(true); });
  run.block();
  CHECK(run.effect<FDNReverb>(0));

  Running loaded;
  loaded.song.editBusEffect(1, off);
  SongState state(loaded.config);
  state.initialize(loaded.song);
  CHECK(dynamic_cast<const NullBusEffect *>(&state.getSlotEffectForTest(1)) != nullptr);
}

TEST(bus_effects_trade_slots) {
  Running run;
  run.song.editBusEffect(0, [](BusEffect & effect) { effect.setWetLevel(0.11f); });
  run.song.swapBusEffects();
  run.block();
  CHECK(run.effect<MultiTapDelay>(0));
  CHECK(run.effect<FDNReverb>(1));
  CHECK_NEAR(run.state.getSlotEffectForTest(1).getWetLevel(), 0.11f, 1e-4f);
  CHECK(run.song.undo());
  CHECK(run.song.getBusSlotKind(0) == BusEffectKind::Reverb);
}

TEST(reverb_settings_change_without_a_click) {
  checkSmoothChange<FDNReverb>(BusEffectKind::Reverb, [](FDNReverb & r) { r.setParameters(2.5f, 1.8f, 0.1f, 0.02f); });
  checkSmoothChange<FDNReverb>(BusEffectKind::Reverb, [](FDNReverb & r) { r.setParameters(1.0f, 0.2f, 0.1f, 0.02f); });
  checkSmoothChange<FDNReverb>(BusEffectKind::Reverb, [](FDNReverb & r) { r.setParameters(1.0f, 1.8f, 0.9f, 0.02f); });
  checkSmoothChange<FDNReverb>(BusEffectKind::Reverb, [](FDNReverb & r) { r.setParameters(1.0f, 1.8f, 0.1f, 0.15f); });
  checkSmoothChange<FDNReverb>(BusEffectKind::Reverb, [](FDNReverb & r) { r.setWetLevel(0.8f); });
}

TEST(delay_settings_change_without_a_click) {
  checkSmoothChange<MultiTapDelay>(BusEffectKind::Delay, [](MultiTapDelay & d) { d.setParameters(0.1f, 0.5f, 0.3f, DelayPattern::Static, 18.0f); });
  checkSmoothChange<MultiTapDelay>(BusEffectKind::Delay, [](MultiTapDelay & d) { d.setParameters(0.1875f, 0.0f, 0.3f, DelayPattern::Static, 18.0f); });
  checkSmoothChange<MultiTapDelay>(BusEffectKind::Delay, [](MultiTapDelay & d) { d.setParameters(0.1875f, 0.5f, 1.0f, DelayPattern::Static, 18.0f); });
}

TEST(haze_settings_change_without_a_click) {
  auto shape = SaturatorShape::Tanh;
  auto pre = HazePreDelayDivision::OneOver128;
  checkSmoothChange<Haze>(BusEffectKind::Haze, [&](Haze & h) { h.setParameters(25.0f, shape, 0.3f, 200.0f, 5000.0f, 0.0f, 0.0f, pre, 1.0f); });
  checkSmoothChange<Haze>(BusEffectKind::Haze, [&](Haze & h) { h.setParameters(9.0f, shape, 1.0f, 200.0f, 5000.0f, 0.0f, 0.0f, pre, 1.0f); });
  checkSmoothChange<Haze>(BusEffectKind::Haze, [&](Haze & h) { h.setParameters(9.0f, shape, 0.3f, 40.0f, 1500.0f, 0.0f, 0.0f, pre, 1.0f); });
  checkSmoothChange<Haze>(BusEffectKind::Haze, [&](Haze & h) { h.setParameters(9.0f, shape, 0.3f, 200.0f, 5000.0f, 9.0f, -9.0f, pre, 1.0f); });
  checkSmoothChange<Haze>(BusEffectKind::Haze, [&](Haze & h) { h.setParameters(9.0f, shape, 0.3f, 200.0f, 5000.0f, 0.0f, 0.0f, HazePreDelayDivision::OneOver64, 0.0f); });
}

TEST(bus_effect_swaps_without_a_click) {
  for (auto kind : {BusEffectKind::Reverb, BusEffectKind::Delay, BusEffectKind::Haze}) {
    checkSmooth(throughBus(kind, [&](SendBusProcessor & bus) {
      auto effect = findBusEffectDescriptor(kind).factory(kRate);
      effect->prepare();
      bus.replaceSlotEffect(0, move(effect));
    }));
  }
}
