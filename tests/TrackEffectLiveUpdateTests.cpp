#include "TestFramework.h"

#include "../src/ambisonic/ChannelConfiguration.h"
#include "../src/ambisonic/MixerFactory.h"
#include "../src/effects/EffectEdits.h"
#include "../src/effects/EffectRegistry.h"
#include "../src/instruments/Oscillator.h"
#include "../src/model/InstrumentTrack.h"
#include "../src/model/Song.h"
#include "../src/model/TrackNodes.h"
#include "../src/state/SongState.h"
#include "../src/util/Retire.h"

#include <atomic>
#include <format>
#include <iostream>
#include <chrono>
#include <cmath>
#include <functional>
#include <thread>

using namespace std;

namespace {

constexpr int kRate = 48000;
constexpr int kBlock = 128;

enum class Rendering { DIRECT,
                       BUFFERED,
                       WORKERS };
constexpr Rendering kAll[] = {Rendering::DIRECT, Rendering::BUFFERED, Rendering::WORKERS};

// A song of two tracks, each one low note that is held to the end, being played.
struct Held {
  Song song;
  int track = 0, other = 0;
  ChannelConfiguration config{kRate, 1};
  SongState state{config};
  unique_ptr<Mixer> mixer = createMixer(config, MixerType::AMBISONIC_STEREO);
  bool workers;

  explicit Held(Rendering rendering, bool both = false) : workers(rendering == Rendering::WORKERS) {
    song.addInstrument(make_unique<Oscillator>(WaveformType::SINE));
    auto arrangement = song.getArrangement();
    track = song.addTrack(make_unique<InstrumentTrack>(0)).getInternalId();
    other = song.addTrack(make_unique<InstrumentTrack>(0)).getInternalId();
    arrangement.setNote(0, track, 0, Note(160, 100));
    arrangement.setNote(both ? 0 : 200, other, 0, Note(167, 100));
    state.initialize(song);
    if (rendering != Rendering::DIRECT) {
      state.setBuffered(true);
      state.setRenderAhead(1024);
    }
    if (workers) {
      state.setRenderWorkers(2);
      state.setWorkersLockstep(true);
    }
    state.setIsPlaying(true);
  }
  ~Held() {
    state.quiesceWorkers();
    retire::drain();
  }
  vector<float> run(int blocks) {
    vector<float> out;
    for (int i = 0; i < blocks; i++) {
      state.renderBlock(kBlock, song, *mixer);
      auto data = mixer->encode();
      out.insert(out.end(), data.getChannelData(0), data.getChannelData(0) + kBlock);
    }
    return out;
  }
  // An effect as it is when it is added in the rack, with `values` changed.
  int wrap(const string & element, const EffectValues & changed = {}) {
    EffectValues values;
    for (auto & [name, effect] : effectedit::available(false))
      if (effect.element == element && values.empty()) values = effect.values;
    for (auto & [name, text] : changed) values[name] = text;
    auto place = effectedit::add(song, track, {element, move(values)});
    CHECK(place.track_id > 0);
    return place.track_id;
  }
};

float peak(const vector<float> & x, size_t from = 0) {
  float worst = 0.0f;
  for (size_t i = from; i < x.size(); i++) {
    CHECK(isfinite(x[i]));
    worst = max(worst, fabsf(x[i]));
  }
  return worst;
}

// The largest bend in a signal: a click is one far above that of the sound itself.
float roughness(const vector<float> & x) {
  float worst = 0.0f;
  for (size_t i = 2; i < x.size(); i++) worst = max(worst, fabsf(x[i] - 2.0f * x[i - 1] + x[i - 2]));
  return worst;
}

// The held note goes on through `change`, without a click, and without a gap in it.
void checkHeld(Held & held, const string & what, const function<void()> & change, float allowed = 3.0f) {
  held.run(150);
  const auto before = held.run(80);
  change();
  // From the sample before the change, so a step just at it counts.
  auto during = held.run(60);
  during.insert(during.begin(), before.end() - 2, before.end());
  held.run(100);
  const auto after = held.run(80);
  CHECK(peak(before) > 0.01f);
  CHECK(peak(after) > 0.05f * peak(before));
  const float level = max(peak(before), peak(after));
  // A step of a hundredth of the sound is heard as part of it.
  const float settled = max(roughness(before), roughness(after));
  if (roughness(during) >= allowed * settled + 0.01f * level) std::cerr << std::format("    {}: rough: {} over {}, peak {}\n", what, roughness(during), settled, peak(before));
  CHECK(roughness(during) < allowed * settled + 0.01f * level);
  // No stretch of silence longer than a wave of the note.
  size_t quiet = 0, longest = 0;
  for (float v : during) {
    quiet = fabsf(v) < 1e-4f ? quiet + 1 : 0;
    longest = max(longest, quiet);
  }
  CHECK(longest < 480);
}

} // namespace

TEST(a_held_note_goes_on_when_an_effect_is_added_and_taken_away) {
  for (auto rendering : kAll) {
    for (auto element : {"amplifier", "equalizer", "compressor", "tapeDegradation", "biquadFilter"}) {
      Held held(rendering);
      int effect = 0;
      checkHeld(held, string("add ") + element, [&] { effect = held.wrap(element); });
      CHECK(held.state.getChildByInternalId(effect) != nullptr);
      checkHeld(held, string("remove ") + element, [&] { CHECK(effectedit::remove(held.song, EffectPlace::track(effect))); });
      CHECK(held.state.getChildByInternalId(effect) == nullptr);
      CHECK(held.state.getChildren().size() == 2);
    }
  }
}

TEST(a_held_note_goes_on_when_an_effect_is_switched_or_moved) {
  for (auto rendering : kAll) {
    Held held(rendering);
    int inner = held.wrap("equalizer"), outer = effectedit::add(held.song, inner, {"tremolo", {}}).track_id;
    CHECK(outer > 0);
    checkHeld(held, "move", [&] { CHECK(effectedit::move(held.song, EffectPlace::track(inner), true)); });
    checkHeld(held, "switch", [&] { outer = effectedit::replace(held.song, EffectPlace::track(outer), {"phaser", {}}).track_id; });
    checkHeld(held, "undo", [&] { CHECK(held.song.undo()); });
  }
}

TEST(a_held_note_goes_on_when_everything_is_put_in_one_effect_and_taken_out) {
  for (auto rendering : kAll) {
    Held held(rendering, true);
    int effect = 0;
    checkHeld(held, "wrap all", [&] { effect = effectedit::add(held.song, held.song.getMasterTrack().getInternalId(), {"amplifier", {}}).track_id; });
    CHECK(held.state.getChildren().size() == 1);
    checkHeld(held, "unwrap all", [&] { CHECK(effectedit::remove(held.song, EffectPlace::track(effect))); });
    CHECK(held.state.getChildren().size() == 2);
  }
}

// Every effect there is: added, turned off and on, and given other settings under a held note.
// The live track is rendered at the playhead and the other a lead ahead of it, on either side of it in the tree.
TEST(a_held_note_goes_on_when_a_live_track_and_another_are_put_in_one_effect) {
  for (auto rendering : {Rendering::BUFFERED, Rendering::WORKERS}) {
    for (bool first : {true, false}) {
      Held held(rendering, true);
      held.state.setRealtimeTrack(first ? held.track : held.other);
      int all = 0;
      checkHeld(held, "live, all in one", [&] { all = effectedit::add(held.song, held.song.getMasterTrack().getInternalId(), {"amplifier", {{"gain", "0"}}}).track_id; });
      checkHeld(held, "live, out of one", [&] { CHECK(effectedit::remove(held.song, EffectPlace::track(all))); });
    }
  }
}

// The callback has one block for all the tracks whose workers are late, not a part of one for each.
TEST(late_workers_are_waited_for_together) {
  constexpr int kTracks = 16, kFrames = 512;
  Held held(Rendering::WORKERS, true);
  held.state.setWorkersLockstep(false);
  vector<int> ids{held.track, held.other};
  while (ids.size() < kTracks) ids.push_back(held.song.addTrack(make_unique<InstrumentTrack>(0)).getInternalId());
  auto block = [&] { held.state.renderBlock(kFrames, held.song, *held.mixer); };
  for (int i = 0; i < 4; i++) {
    block();
    held.state.quiesceWorkers();
  }
  atomic<bool> go{false};
  for (int id : ids) held.state.postToWorkerForTest(id, [&go] { while (!go) this_thread::sleep_for(chrono::milliseconds(1)); });
  block();
  effectedit::add(held.song, held.song.getMasterTrack().getInternalId(), {"amplifier", {}});
  const auto began = chrono::steady_clock::now();
  block();
  const auto took = chrono::steady_clock::now() - began;
  go = true;
  held.state.quiesceWorkers();
  // One wait is 4 ms; one for each track would be 64.
  CHECK(took < chrono::milliseconds(40));
}

// In an instrument an effect that is off sounds as if it were not there.
TEST(an_effect_in_an_instrument_that_is_off_leaves_the_note_alone) {
  auto render = [](const string & element) {
    Song song;
    unique_ptr<Track> instrument = make_unique<Oscillator>(WaveformType::SINE);
    if (!element.empty()) {
      auto effect = tracknodes::makeTrack(element);
      setEffectValue(*effect, "enabled", "false");
      if (element == "amplifier") setEffectValue(*effect, "gain", "-60");
      effect->addChild(move(instrument));
      instrument = move(effect);
    }
    song.addInstrument(move(instrument));
    auto place = make_unique<InstrumentTrack>(0);
    place->setAzimuth(60.0f);
    const int track = song.addTrack(move(place)).getInternalId();
    song.getArrangement().setNote(0, track, 0, Note(160, 100));
    ChannelConfiguration config{kRate, 1};
    SongState state{config};
    auto mixer = createMixer(config, MixerType::AMBISONIC_STEREO);
    state.initialize(song);
    state.setIsPlaying(true);
    vector<float> out;
    for (int i = 0; i < 60; i++) {
      state.renderBlock(kBlock, song, *mixer);
      auto data = mixer->encode();
      for (int c = 0; c < 2; c++) out.insert(out.end(), data.getChannelData(c), data.getChannelData(c) + kBlock);
    }
    return out;
  };
  const auto bare = render("");
  CHECK(peak(bare) > 0.01f);
  for (auto & entry : effectRegistry()) {
    const auto off = render(entry.element);
    float worst = 0.0f;
    for (size_t i = 0; i < bare.size(); i++) worst = max(worst, fabsf(bare[i] - off[i]));
    if (worst >= 1e-5f) std::cerr << std::format("    {}: {}\n", entry.element, worst);
    CHECK(worst < 1e-5f);
  }
}

TEST(every_track_effect_changes_under_a_held_note) {
  for (auto & [name, effect] : effectedit::available(false)) {
    Held held(Rendering::DIRECT);
    const int id = effectedit::add(held.song, held.track, effect).track_id;
    const auto place = EffectPlace::track(id);
    held.run(150);
    if (peak(held.run(80)) < 0.01f) {
      fprintf(stderr, "    %s leaves nothing of the note\n", name.c_str());
      continue;
    }
    checkHeld(held, name + " off", [&] { effectedit::setEnabled(held.song, place, false); }, 4.0f);
    checkHeld(held, name + " on", [&] { effectedit::setEnabled(held.song, place, true); }, 4.0f);
    const auto before = effectedit::values(held.song, place);
    for (auto & parameter : effectParameters(effect.element)) {
      if (parameter.kind == ParameterDescriptor::Kind::CHOICE) continue;
      const string setting = parameter.name;
      const string text = parameter.kind == ParameterDescriptor::Kind::SWITCH ? "true" : effectNumberText((effectNumber(before, setting.c_str()) + parameter.max) / 2.0f);
      effectedit::setValues(held.song, place, {{setting, text}});
      const auto changed = held.run(40);
      peak(changed); // finite
      effectedit::setValues(held.song, place, {{setting, before.count(setting) ? before.at(setting) : ""}});
      held.run(20);
    }
  }
}

// An effect turned off is the track as it is without it.
TEST(a_track_effect_that_is_off_leaves_the_sound_alone) {
  Held plain(Rendering::DIRECT), wrapped(Rendering::DIRECT);
  effectedit::setEnabled(wrapped.song, EffectPlace::track(wrapped.wrap("amplifier", {{"gain", "0.1"}})), false);
  const auto dry = plain.run(100), off = wrapped.run(100);
  float worst = 0.0f;
  for (size_t i = 0; i < dry.size(); i++) worst = max(worst, fabsf(dry[i] - off[i]));
  CHECK(peak(dry) > 0.01f);
  CHECK(worst < 1e-5f);
}

// While workers are busy the old tree is waited for only a little, and nothing breaks.
TEST(effects_come_and_go_while_workers_render) {
  Held held(Rendering::WORKERS, true);
  held.state.setWorkersLockstep(false);
  auto run = [&](int blocks) {
    float loudest = 0.0f;
    for (int i = 0; i < blocks; i++) {
      loudest = max(loudest, peak(held.run(1)));
      this_thread::sleep_for(chrono::microseconds(500));
    }
    return loudest;
  };
  run(40);
  for (int round = 0; round < 12; round++) {
    int effect = held.wrap(round % 2 ? "tremolo" : "chorus");
    run(3);
    int all = effectedit::add(held.song, held.song.getMasterTrack().getInternalId(), {"amplifier", {}}).track_id;
    run(3);
    CHECK(effectedit::remove(held.song, EffectPlace::track(effect)));
    run(2);
    CHECK(effectedit::remove(held.song, EffectPlace::track(all)));
    run(3);
  }
  run(40);
  CHECK(held.state.getChildren().size() == 2);
}

TEST(effect_edits_copy_and_replace_keep_what_can_be_kept) {
  Song song;
  song.addInstrument(make_unique<Oscillator>(WaveformType::SINE));
  const int track = song.addTrack(make_unique<InstrumentTrack>(0)).getInternalId();
  auto place = effectedit::add(song, track, {"amplifier", {{"gain", "0.25"}}});
  CHECK(effectedit::element(song, place) == "amplifier");
  effectedit::setEnabled(song, place, false);
  const auto taken = effectedit::copy(song, place);
  CHECK(taken.values.count("id") == 0);
  auto other = effectedit::replace(song, place, {"equalizer", {}});
  CHECK(effectedit::element(song, other) == "equalizer");
  CHECK(!effectedit::isEnabled(song, other)); // still off
  auto again = effectedit::add(song, track, taken);
  CHECK_NEAR(effectNumber(effectedit::values(song, again), "gain"), 0.25f, 1e-6f);
  CHECK(effectedit::chainOf(song, track).size() == 2);
  CHECK(effectedit::canMove(song, again, true));
  CHECK(!effectedit::canMove(song, other, true));
  auto chain = effectedit::chainOf(song, track);
  CHECK(effectedit::move(song, again, true));
  auto moved = effectedit::chainOf(song, track);
  CHECK(moved.size() == 2 && moved[0] == chain[1] && moved[1] == chain[0]);
  CHECK(song.undo());
  CHECK(effectedit::chainOf(song, track) == chain);
  // The bus slots trade places in one step.
  effectedit::replace(song, EffectPlace::bus(0), {"haze", {{"drive", "12"}}});
  effectedit::replace(song, EffectPlace::bus(1), {"delay", {}});
  CHECK(effectedit::move(song, EffectPlace::bus(0), true));
  CHECK(effectedit::element(song, EffectPlace::bus(0)) == "delay");
  CHECK(effectedit::element(song, EffectPlace::bus(1)) == "haze");
  CHECK_NEAR(effectNumber(effectedit::values(song, EffectPlace::bus(1)), "drive"), 12.0f, 1e-4f);
  CHECK(song.undo());
  CHECK(effectedit::element(song, EffectPlace::bus(0)) == "haze");
}

// Every setting an editor shows is one the effect stores, and reads back as it was written.
TEST(effect_parameters_go_round_through_every_effect) {
  for (bool bus : {true, false}) {
    for (auto & [name, effect] : effectedit::available(bus)) {
      Song song;
      song.addInstrument(make_unique<Oscillator>(WaveformType::SINE));
      const int track = song.addTrack(make_unique<InstrumentTrack>(0)).getInternalId();
      auto place = bus ? effectedit::replace(song, EffectPlace::bus(0), effect) : effectedit::add(song, track, effect);
      CHECK(effectedit::element(song, place) == effect.element);
      CHECK(!effectParameters(effect.element).empty());
      for (auto & parameter : effectParameters(effect.element)) {
        if (string(parameter.name) == "preset") continue;
        if (effect.element == "biquadFilter") effectedit::setValues(song, place, {{"type", "peak"}}); // the one type with every setting
        const bool number = parameter.kind != ParameterDescriptor::Kind::CHOICE && parameter.kind != ParameterDescriptor::Kind::SWITCH;
        const float wanted = parameter.kind == ParameterDescriptor::Kind::WHOLE ? parameter.max : parameter.min + (string(parameter.name).ends_with('Q') ? 0.1f : 0.5f) * (parameter.max - parameter.min);
        const string text = number ? effectNumberText(wanted) : parameter.kind == ParameterDescriptor::Kind::SWITCH ? "true"
                                                                                                                    : parameter.choices.back().first;
        effectedit::setValues(song, place, {{parameter.name, text}});
        const auto values = effectedit::values(song, place);
        const bool kept = values.count(parameter.name) && (number ? fabsf(effectNumber(values, parameter.name) - wanted) < 1e-3f * max(1.0f, fabsf(wanted)) : values.at(parameter.name) == text || (text == "true" && values.at(parameter.name) == "1"));
        if (!kept) fprintf(stderr, "    %s: %s set to %s\n", name.c_str(), parameter.name, text.c_str());
        CHECK(kept);
        place = effectedit::replace(song, place, effect); // each on its own: one setting can limit another
      }
      CHECK(effectedit::isEnabled(song, place));
      effectedit::setEnabled(song, place, false);
      CHECK(!effectedit::isEnabled(song, place));
    }
  }
}
