#include "TestFramework.h"

#include "Sf2Fixture.h"
#include "../src/audio/AudioBuffer.h"
#include "../src/playback/TrackFifo.h"
#include "../src/instruments/SoundFont.h"
#include "../src/ambisonic/ChannelConfiguration.h"
#include "../src/ambisonic/SphericalPosition.h"
#include "../src/model/SendLevels.h"
#include "../src/model/Song.h"
#include "../src/instruments/InstrumentProvider.h"
#include "../src/state/SongState.h"
#include "../src/ambisonic/MixerFactory.h"
#include "../src/ambisonic/MixerType.h"
#include "../src/ambisonic/Mixer.h"

#include <cmath>
#include <filesystem>

using namespace std;
using namespace sf2fixture;

#ifndef TESTS_FIXTURES_DIR
#define TESTS_FIXTURES_DIR "."
#endif
#ifndef TESTS_SCRATCH_DIR
#define TESTS_SCRATCH_DIR "."
#endif

namespace {

// A preset with one region per key range given, every region the same sample.
unique_ptr<SoundFont> fontWithRegions(const char * file, const vector<pair<int, int>> & ranges) {
  auto path = (filesystem::path(TESTS_SCRATCH_DIR) / file).string();
  PresetSpec preset{ "Ranged", 0, {}, {} };
  preset.region_count = static_cast<int>(ranges.size());
  for (auto & [lo, hi] : ranges) preset.region_gens.push_back({ GenSpec{ 43, packKeyRange(static_cast<uint8_t>(lo), static_cast<uint8_t>(hi)) } });
  writeMinimalSf2(path, { preset });
  return make_unique<SoundFont>(path);
}

AudioBuffer renderAtKey(const Instrument & instrument, int key) {
  auto voice = instrument.playNote(ChannelConfiguration(44100), SphericalPosition{}, SpatialMode::AUTO, Tuning::EDO12, 1.0f, 0.8f, key, SendLevels{}, NoteCoordinate{});
  return voice->render(4096);
}

float level(const AudioBuffer & buf) {
  if (!buf.hasChannel(Channel::Main)) return 0.0f;
  float total = 0.0f;
  for (int i = 0; i < buf.numberOfFrames(); i++) total += fabs(buf.getChannelData(0)[i]);
  return total;
}

} // namespace

TEST(flags_follow_the_samples_through_mixing_copying_and_moving) {
  AudioBuffer flagged(2, 16), plain(2, 16);
  flagged.zero();
  plain.zero();
  flagged.addFlags(AudioFlag::OutOfRange);
  CHECK(flagged.flags().has(AudioFlag::OutOfRange));
  CHECK(!plain.flags().any());

  AudioBuffer copy = flagged;
  CHECK(copy.flags().has(AudioFlag::OutOfRange));
  AudioBuffer moved = std::move(copy);
  CHECK(moved.flags().has(AudioFlag::OutOfRange));

  AudioBuffer a(2, 16);
  a.zero();
  a.mix(flagged);
  CHECK(a.flags().has(AudioFlag::OutOfRange));
  AudioBuffer b(2, 16);
  b.zero();
  b.mixNamed(flagged);
  CHECK(b.flags().has(AudioFlag::OutOfRange));
  AudioBuffer c(2, 16);
  c.zero();
  c.assignNamed(flagged, 0);
  CHECK(c.flags().has(AudioFlag::OutOfRange));

  // A buffer with no channels still says what it carried.
  AudioBuffer none(0, false, false, 16);
  none.addFlags(AudioFlag::OutOfRange);
  AudioBuffer sum(2, 16);
  sum.zero();
  sum.mixNamed(none);
  CHECK(sum.flags().has(AudioFlag::OutOfRange));

  // Mixing in an unflagged one never clears it; zeroing starts afresh.
  sum.mixNamed(plain);
  CHECK(sum.flags().has(AudioFlag::OutOfRange));
  sum.zero();
  CHECK(!sum.flags().any());
}

TEST(a_note_inside_a_region_carries_no_flag) {
  auto font = fontWithRegions("out_of_range_inside.sf2", { { 40, 60 } });
  auto instrument = font->createInstrument(0, "test.instrument");
  auto buf = renderAtKey(*instrument, 50);
  CHECK(level(buf) > 0.0f);
  CHECK(!buf.flags().any());
}

TEST(a_note_outside_every_region_plays_and_is_flagged) {
  auto font = fontWithRegions("out_of_range_outside.sf2", { { 40, 60 } });
  auto instrument = font->createInstrument(0, "test.instrument");
  for (int key : { 20, 80 }) {
    auto buf = renderAtKey(*instrument, key);
    CHECK(level(buf) > 0.0f);
    CHECK(buf.flags().has(AudioFlag::OutOfRange));
  }
}

TEST(a_note_between_regions_plays_the_nearer_one_only) {
  // Regions at 40-50 and 60-70: key 52 is 2 from the first and 8 from the second.
  auto both = fontWithRegions("out_of_range_gap_both.sf2", { { 40, 50 }, { 60, 70 } });
  auto lower = fontWithRegions("out_of_range_gap_lower.sf2", { { 40, 50 } });
  auto both_instrument = both->createInstrument(0, "test.instrument");
  auto lower_instrument = lower->createInstrument(0, "test.instrument");
  auto buf = renderAtKey(*both_instrument, 52);
  CHECK(buf.flags().has(AudioFlag::OutOfRange));
  // One region sounding, not two: the same level as the font that has only the nearer one.
  CHECK_NEAR(level(buf), level(renderAtKey(*lower_instrument, 52)), 1e-3f);
}

TEST(regions_that_tie_for_nearest_all_play) {
  // A stereo pair or layers cover the same keys: a note outside them sounds all of them.
  auto pair = fontWithRegions("out_of_range_pair.sf2", { { 40, 60 }, { 40, 60 } });
  auto single = fontWithRegions("out_of_range_single.sf2", { { 40, 60 } });
  auto pair_instrument = pair->createInstrument(0, "test.instrument");
  auto single_instrument = single->createInstrument(0, "test.instrument");
  CHECK(level(renderAtKey(*pair_instrument, 80)) > 1.5f * level(renderAtKey(*single_instrument, 80)));
}

TEST(a_fifo_read_carries_the_flags_of_the_chunks_it_takes) {
  TrackFifo fifo(8);
  fifo.flush(0);
  ChannelConfiguration config(44100);
  AudioBuffer first(1, 64), second(1, 64);
  first.zero();
  second.zero();
  second.addFlags(AudioFlag::OutOfRange);
  fifo.push(0, std::move(first));
  fifo.push(64, std::move(second));
  CHECK(!fifo.read(0, 64, config).flags().any());
  CHECK(fifo.read(64, 64, config).flags().has(AudioFlag::OutOfRange));
}

namespace {

// Plays the percussion fixture song (its hits are on GM drum keys 36 and up) with a
// kit whose one region covers `range`, and returns the master's flags afterwards.
AudioFlags masterFlagsPlayingKit(const char * file, pair<int, int> range) {
  auto path = (filesystem::path(TESTS_SCRATCH_DIR) / file).string();
  PresetSpec preset{ "Kit", 0, {} };
  preset.region_count = 1;
  preset.region_gens.push_back({ GenSpec{ 43, packKeyRange(static_cast<uint8_t>(range.first), static_cast<uint8_t>(range.second)) } });
  writeMinimalSf2(path, { preset });
  SoundFont font(path);

  InstrumentProvider provider;
  provider.registerPath("kit", font.createInstrument(0));
  Song song;
  CHECK(song.open(string(TESTS_FIXTURES_DIR) + "/percussion_track_20rows.xml", provider));

  ChannelConfiguration config(44100, 1);
  int row_samples = config.getSampleInterval(song.getTempo());
  auto mixer = createMixer(config, MixerType::AMBISONIC_STEREO);
  SongState state(config);
  state.initialize(song);
  state.setIsPlaying(true);
  for (int row = 0; row < 20; row++) state.renderBlock(row_samples, song, *mixer);
  return state.takeMasterFlags();
}

} // namespace

TEST(the_master_collects_the_flag_of_a_note_outside_its_instrument_range) {
  CHECK(masterFlagsPlayingKit("out_of_range_master_far.sf2", { 120, 127 }).has(AudioFlag::OutOfRange));
}

TEST(the_master_has_no_flag_when_every_note_is_inside_its_instrument_range) {
  CHECK(!masterFlagsPlayingKit("out_of_range_master_full.sf2", { 0, 127 }).any());
}
