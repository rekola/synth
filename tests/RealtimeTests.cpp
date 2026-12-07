#include "TestFramework.h"

#include "../src/Controller.h"
#include "../src/ambisonic/ChannelConfiguration.h"
#include "../src/ambisonic/Mixer.h"
#include "../src/ambisonic/MixerFactory.h"
#include "../src/instruments/Oscillator.h"
#include "../src/instruments/WaveformType.h"
#include "../src/model/InstrumentTrack.h"
#include "../src/model/Song.h"
#include "../src/playback/Player.h"
#include "../src/playback/PlaybackControlEvent.h"
#include "../src/state/SongState.h"
#include "../src/util/RtHeap.h"

#include <algorithm>
#include <cmath>
#include <thread>

using namespace std;

// A live note is applied by the first block rendered after its event is handled,
// and that block already carries sound.
TEST(a_live_note_sounds_in_the_first_block_after_it_arrives) {
  ChannelConfiguration config(48000, 1);
  Controller controller(config);
  controller.switchToBuffer(controller.freshBufferName());
  auto buffer_name = controller.getActiveBufferName();
  auto & song = controller.getSong();
  song.addInstrument(make_unique<Oscillator>(WaveformType::SINE));
  auto & track = song.addTrack(make_unique<InstrumentTrack>(0));

  Player player(config, &controller);
  auto mixer = createMixer(config, MixerType::AMBISONIC_STEREO);

  PlaybackControlEvent play_note(PlaybackControlEvent::PLAY_NOTE, buffer_name, track.getInternalId(), 0, 60, 100);
  player.handlePlaybackControlEvent(play_note);
  auto * state = player.getLiveStateForTest(buffer_name);
  CHECK(state != nullptr);
  if (!state) return;

  state->renderBlock(128, song, *mixer);
  auto out = mixer->encode();
  float peak = 0.0f;
  for (int c = 0; c < mixer->getOutChannels(); c++)
    for (int i = 0; i < out.numberOfFrames(); i++) peak = max(peak, fabs(out.getChannelData(c)[i]));
  CHECK(peak > 0.0f);
}

// Once warmed up, rendering a busy song asks the real-time heap for nothing it cannot
// serve and frees nothing malloc made: the callback has no unbounded call in it.
TEST(rendering_a_busy_song_in_steady_state_never_falls_back_to_malloc) {
  rt_heap::initialize();
  ChannelConfiguration config(48000, 1);
  Song song;
  song.addInstrument(make_unique<Oscillator>(WaveformType::SAW));
  auto arrangement = song.getArrangement();
  for (int t = 0; t < 6; t++) {
    int id = song.addTrack(make_unique<InstrumentTrack>(0)).getInternalId();
    for (int row = 0; row < 64; row += 2) arrangement.setNote(row, id, 0, Note(48 + t * 3 + row % 5, 100));
  }
  auto mixer = createMixer(config, MixerType::AMBISONIC_STEREO);
  SongState state(config);
  state.initialize(song);
  state.setIsPlaying(true);

  uint64_t misses = 1, foreign = 1, pool_allocations = 0;
  thread([&] {
    rt_heap::enter();
    for (int block = 0; block < 600; block++) state.renderBlock(128, song, *mixer);
    rt_heap::resetStats();
    for (int block = 0; block < 1500; block++) {
      state.renderBlock(128, song, *mixer);
      mixer->encode();
    }
    auto stats = rt_heap::stats();
    misses = stats.misses;
    foreign = stats.foreign_frees;
    pool_allocations = stats.pool_allocations;
    rt_heap::leave();
  }).join();
#ifndef _WIN32
  CHECK(pool_allocations > 0);
#endif
  CHECK(misses == 0);
  CHECK(foreign == 0);
}
