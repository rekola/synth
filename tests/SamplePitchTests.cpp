#include "TestFramework.h"

#include "../src/audio/AudioBuffer.h"
#include "../src/model/Clip.h"
#include "../src/model/SampleContent.h"
#include "../src/model/SampleTrack.h"
#include "../src/state/MemoryParameterSource.h"
#include "../src/state/SampleTrackState.h"
#include "../src/ambisonic/ChannelConfiguration.h"

#include <cmath>
#include <memory>
#include <vector>

using namespace std;

namespace {

constexpr int kRate = 48000;
constexpr int kFrames = kRate / 2; // half a second

shared_ptr<AudioBuffer> sine(double hz) {
  auto buffer = make_shared<AudioBuffer>(1, kFrames);
  auto data = buffer->getChannelData(0);
  for (int i = 0; i < kFrames; i++) data[i] = 0.5f * static_cast<float>(sin(2.0 * M_PI * hz * i / kRate));
  return buffer;
}

struct Played {
  double hz = 0.0; // over the middle of the clip
  int length = 0;  // frames until it falls silent
};

// A 440 Hz sine recorded at `recorded_hz`, triggered at `pitch_cents` from 440.
Played play(float recorded_hz, double pitch_cents) {
  ChannelConfiguration config(kRate);
  SampleTrackState state(config, false, false, 0, SphericalPosition{}, SendLevels{});
  Clip clip(0);
  auto & content = clip.getSampleContent();
  content.setBuffer(sine(440.0));
  content.setNativeSampleRate(kRate);
  content.setOriginalStandardPitch(recorded_hz);
  clip.setLooping(false);
  state.triggerClip(clip, 120, 0, pitch_cents);
  auto out = state.renderVoices(kFrames * 2);
  // The left channel of the decoded voice: a W-channel look is enough here.
  const float * d = out.getChannelData(0);
  Played p;
  for (int i = 0; i < out.numberOfFrames(); i++)
    if (fabsf(d[i]) > 1e-4f) p.length = i + 1;
  vector<double> crossings;
  for (int i = kFrames / 4; i < kFrames * 3 / 4; i++)
    if (d[i - 1] < 0 && d[i] >= 0) crossings.push_back(i - 1 + static_cast<double>(-d[i - 1]) / static_cast<double>(d[i] - d[i - 1]));
  if (crossings.size() > 2) p.hz = kRate * static_cast<double>(crossings.size() - 1) / (crossings.back() - crossings.front());
  return p;
}

} // namespace

TEST(sample_shift_is_the_difference_to_the_recorded_standard_pitch) {
  SampleContent content;
  CHECK(content.getOriginalStandardPitch() == 440.0f);
  CHECK(sampleShiftCents(content, 0.0) == 0.0);
  CHECK_NEAR(sampleShiftCents(content, 1200.0), 1200.0, 1e-9);
  content.setOriginalStandardPitch(415.0f);
  CHECK_NEAR(sampleShiftCents(content, 0.0), round(1200.0 * log2(440.0 / 415.0) * 10.0) / 10.0, 1e-9);
  content.setOriginalStandardPitch(0.0f); // ignored
  CHECK(content.getOriginalStandardPitch() == 415.0f);
  CHECK(sampleShiftCents(content, 1e9) == 7200.0); // only the shift is held
  CHECK(sampleShiftCents(content, NAN) == 0.0);
}

TEST(sample_recorded_at_the_songs_pitch_plays_unchanged) {
  auto p = play(440.0f, 0.0);
  CHECK_NEAR(p.hz, 440.0, 0.5);
  CHECK(abs(p.length - kFrames) < 10);
}

// The song an octave up (standard pitch 880, or a YU offset of one): the
// sample follows it, at the same length.
TEST(sample_is_pitch_shifted_to_the_songs_pitch_and_keeps_its_length) {
  auto p = play(440.0f, 1200.0);
  CHECK_NEAR(p.hz, 880.0, 3.0);
  CHECK(abs(p.length - kFrames) < kFrames / 20);
}

// Recorded at A4 = 880, played in a 440 song: an octave down.
TEST(sample_recorded_at_another_standard_pitch_is_brought_to_the_songs) {
  auto p = play(880.0f, 0.0);
  CHECK_NEAR(p.hz, 220.0, 1.5);
  CHECK(abs(p.length - kFrames) < kFrames / 20);
}

TEST(sample_standard_pitch_round_trips_and_defaults_to_440) {
  SampleContent content;
  content.setOriginalStandardPitch(432.5f);
  MemoryParameterSource params;
  content.storeParameters(params);
  SampleContent loaded;
  loaded.loadParameters(params);
  CHECK_NEAR(loaded.getOriginalStandardPitch(), 432.5f, 1e-4f);

  MemoryParameterSource old_params; // a layer saved before the attribute existed
  SampleContent old;
  old.loadParameters(old_params);
  CHECK(old.getOriginalStandardPitch() == 440.0f);
}

// ---- Adjusted audio built off the audio thread ----

#include "../src/instruments/Oscillator.h"
#include "../src/model/InstrumentPool.h"
#include "../src/model/SampleVariants.h"
#include "../src/state/RenderContext.h"

#include <chrono>

namespace {

double msSince(std::chrono::steady_clock::time_point t) {
  return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count();
}

// A sample recorded at 90 BPM, launched in a 120 BPM song: it has to be stretched.
struct StretchLaunch {
  static ChannelConfiguration configFor(bool async) {
    ChannelConfiguration c(kRate);
    c.setAsyncSampleVariants(async);
    return c;
  }
  ChannelConfiguration config;
  SampleContent content;
  InstrumentPool pool;
  RenderContext context;
  std::unique_ptr<SampleTrackState> state;

  explicit StretchLaunch(bool async) : config(configFor(async)), context(config) {
    context.setBpm(120.0f);
    auto buffer = make_shared<AudioBuffer>(1, kRate * 4);
    auto data = buffer->getChannelData(0);
    for (int i = 0; i < kRate * 4; i++) data[i] = 0.5f * static_cast<float>(sin(2.0 * M_PI * 440.0 * i / kRate));
    content.setBuffer(buffer);
    content.setNativeSampleRate(kRate);
    content.setOriginalTempo(90);
    state = std::make_unique<SampleTrackState>(config, false, false, 0, SphericalPosition{}, SendLevels{});
  }
  float loudest(int frames) {
    auto out = state->render(frames, pool, context);
    float peak = 0;
    if (out.numberOfChannels() > 0)
      for (int i = 0; i < out.numberOfFrames(); i++) peak = max(peak, fabsf(out.getChannelData(0)[i]));
    return peak;
  }
};

} // namespace

TEST(a_cold_stretch_launch_on_a_live_state_is_built_elsewhere_and_the_clip_comes_in_late_on_the_grid) {
  StretchLaunch launch(true);
  launch.context.addPendingSampleStart(0, 0, launch.content);
  auto began = std::chrono::steady_clock::now();
  const float first = launch.loudest(128); // the block that holds the launch
  CHECK(msSince(began) < 20.0);            // a 4 s SoundTouch pass takes far longer
  CHECK(first == 0.0f);                    // nothing sounds until the audio is built
  sample_variants::drain();
  // The clip has been waiting: it starts as far in as the blocks that passed.
  float peak = 0;
  for (int i = 0; i < 4; i++) peak = max(peak, launch.loudest(128));
  CHECK(peak > 0.05f);
}

TEST(a_stop_replaces_a_stretch_that_is_still_being_built) {
  StretchLaunch launch(true);
  launch.context.addPendingSampleStart(0, 0, launch.content);
  launch.loudest(128);
  launch.context.addPendingSampleStop(0, 0);
  launch.loudest(128);
  sample_variants::drain();
  float peak = 0;
  for (int i = 0; i < 4; i++) peak = max(peak, launch.loudest(128));
  CHECK(peak == 0.0f); // the stop won: the late arrival does not start
}

TEST(an_offline_stretch_launch_is_built_in_line_and_starts_at_once) {
  StretchLaunch launch(false);
  launch.context.addPendingSampleStart(0, 0, launch.content);
  CHECK(launch.loudest(128) > 0.05f);
}

TEST(a_variant_built_for_audio_that_has_since_changed_is_not_found_by_the_new_audio) {
  StretchLaunch launch(true);
  auto old_cache = launch.content.stretchCache();
  SampleContent edited = launch.content;
  auto buffer = make_shared<AudioBuffer>(1, kRate);
  buffer->zero();
  edited.setBuffer(buffer); // an edit: a cache of its own
  CHECK(edited.stretchCache() != old_cache);
  sample_variants::request(launch.content, kRate, 120, 0.0);
  sample_variants::drain();
  CHECK(launch.content.getStretchedBuffer(120, 0.0) != nullptr);
  CHECK(edited.getStretchedBuffer(120, 0.0) == nullptr);
}

TEST(a_newer_launch_replaces_a_stretch_that_is_still_being_built) {
  StretchLaunch launch(true);
  SampleContent quiet = launch.content;
  auto silent = make_shared<AudioBuffer>(1, kRate * 4);
  silent->zero();
  quiet.setBuffer(silent); // its own audio and cache
  launch.context.addPendingSampleStart(0, 0, launch.content);
  launch.loudest(128);
  launch.context.addPendingSampleStart(0, 0, quiet); // the newer launch, before the first is built
  launch.loudest(128);
  sample_variants::drain();
  float peak = 0;
  for (int i = 0; i < 4; i++) peak = max(peak, launch.loudest(128));
  CHECK(peak == 0.0f); // only the newer one starts
}
