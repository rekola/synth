#include "TestFramework.h"
#include "../src/playback/RenderWorkers.h"
#include "../src/playback/CallbackStats.h"

#include "../src/Controller.h"
#include "../src/ambisonic/ChannelConfiguration.h"
#include "../src/ambisonic/Mixer.h"
#include "../src/ambisonic/MixerFactory.h"
#include "../src/effects/EffectRegistry.h"
#include "../src/instruments/Oscillator.h"
#include "../src/instruments/WaveformType.h"
#include "../src/model/Clip.h"
#include "../src/model/SceneFollow.h"
#include "../src/model/InstrumentTrack.h"
#include "../src/dsp/MonoFifo.h"
#include "../src/model/SampleTrack.h"
#include "../src/model/Song.h"
#include "../src/state/SampleTrackState.h"
#include "../src/playback/Player.h"
#include "../src/playback/PlaybackControlEvent.h"
#include "../src/state/SongState.h"
#include "../src/util/RtHeap.h"
#include "../src/util/ThreadSupport.h"

#include <algorithm>
#include <cmath>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <future>
#include <mutex>
#include <thread>

using namespace std;

// A live note is applied by the first block rendered after its event is handled,
// and that block already carries sound.
TEST(a_live_note_sounds_in_the_first_block_after_it_arrives) {
  ChannelConfiguration config(48000, 1);
  Controller controller(config);
  controller.switchToBuffer(controller.freshBufferName());
  auto buffer_name = controller.getCurrentSongName();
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

// Live input monitoring: each block the captured input goes through the FIFO into the
// sample track, which plays it as a voice; none of that may reach malloc once warm.
TEST(monitoring_live_input_in_steady_state_never_falls_back_to_malloc) {
  rt_heap::initialize();
  ChannelConfiguration config(48000, 1);
  Song song;
  auto track_id = song.addTrack(make_unique<SampleTrack>()).getInternalId();
  auto mixer = createMixer(config, MixerType::AMBISONIC_STEREO);
  SongState state(config);
  state.initialize(song);
  state.setIsPlaying(true);
  state.renderBlock(128, song, *mixer); // builds the track states
  auto * sample_state = dynamic_cast<SampleTrackState *>(state.getChildByInternalId(track_id));
  CHECK(sample_state != nullptr);
  if (!sample_state) return;

  constexpr int kBlock = 128;
  vector<float> input(kBlock), block(kBlock);
  for (int i = 0; i < kBlock; i++) input[static_cast<size_t>(i)] = 0.2f * sinf(0.05f * static_cast<float>(i));
  dsp::MonoFifo fifo;
  fifo.setCapacity(8 * kBlock);

  uint64_t misses = 1, foreign = 1;
  float heard = 0;
  thread([&] {
    rt_heap::enter();
    auto run = [&](int blocks) {
      for (int b = 0; b < blocks; b++) {
        fifo.push(input.data(), input.size());
        fifo.trimTo(2 * kBlock);
        fifo.pull(block.data(), block.size());
        sample_state->setMonitorInput(block.data(), kBlock);
        state.renderBlock(kBlock, song, *mixer);
        auto out = mixer->encode();
        heard = max(heard, out.calculateMainRMS());
      }
    };
    run(600);
    rt_heap::resetStats();
    run(1500);
    auto stats = rt_heap::stats();
    misses = stats.misses;
    foreign = stats.foreign_frees;
    rt_heap::leave();
  }).join();
  CHECK(misses == 0);
  CHECK(foreign == 0);
  CHECK(heard > 0.0f); // the input really did sound
}

// Chunked rendering needs a track to render the same signal whatever block size it is cut
// into. It is not bit-exact (the float sums and per-block recurrences round differently), but
// the difference stays at rounding level, far below anything audible.
TEST(a_song_renders_the_same_signal_in_whatever_block_size) {
  ChannelConfiguration config(48000, 1);
  Song song;
  song.addInstrument(make_unique<Oscillator>(WaveformType::SAW));
  auto arrangement = song.getArrangement();
  for (int t = 0; t < 4; t++) {
    int id = song.addTrack(make_unique<InstrumentTrack>(0)).getInternalId();
    for (int row = 0; row < 64; row += 2) arrangement.setNote(row, id, 0, Note(48 + t * 3 + row % 5, 100));
  }

  auto render = [&](int block) {
    auto mixer = createMixer(config, MixerType::AMBISONIC_STEREO);
    SongState state(config);
    state.initialize(song);
    state.setIsPlaying(true);
    vector<float> left;
    for (int done = 0; done < 49152; done += block) {
      state.renderBlock(block, song, *mixer);
      auto out = mixer->encode();
      left.insert(left.end(), out.getChannelData(0), out.getChannelData(0) + block);
    }
    return left;
  };
  auto small = render(128);
  auto large = render(512);
  CHECK(small.size() == large.size());
  float worst = 0, loudest = 0;
  for (size_t i = 0; i < min(small.size(), large.size()); i++) {
    worst = max(worst, fabsf(small[i] - large[i]));
    loudest = max(loudest, fabsf(small[i]));
  }
  CHECK(loudest > 0.01f);
  CHECK(worst < 1e-6f); // under -120 dBFS
}

TEST(a_level_command_lands_on_its_own_frame_in_whatever_block_size) {
  ChannelConfiguration config(48000, 1);
  auto make = [&](bool with_command) {
    auto song = make_unique<Song>();
    song->addInstrument(make_unique<Oscillator>(WaveformType::SAW));
    auto arrangement = song->getArrangement();
    int id = song->addTrack(make_unique<InstrumentTrack>(0)).getInternalId();
    arrangement.setNote(0, id, 0, Note(48, 100));
    if (with_command) arrangement.setCommand(6, id, Command("0LA0"));
    return song;
  };
  auto render = [&](Song & song, int block) {
    auto mixer = createMixer(config, MixerType::AMBISONIC_STEREO);
    SongState state(config);
    state.initialize(song);
    state.setIsPlaying(true);
    vector<float> left;
    for (int done = 0; done < 49152; done += block) {
      state.renderBlock(block, song, *mixer);
      auto out = mixer->encode();
      left.insert(left.end(), out.getChannelData(0), out.getChannelData(0) + block);
    }
    return left;
  };
  // The first sample the command changes: the same whatever the block size, and not on a block edge.
  auto onset = [&](int block) {
    auto plain = make(false), set = make(true);
    auto a = render(*plain, block), b = render(*set, block);
    for (size_t i = 0; i < a.size(); i++)
      if (fabsf(a[i] - b[i]) > 1e-6f) return static_cast<int>(i);
    return -1;
  };
  int small = onset(128), large = onset(512);
  CHECK(small > 0);
  CHECK(small == large);
  CHECK(small % 128 != 0 && small % 512 != 0);
}

TEST(a_sequencer_one_lead_ahead_gives_the_output_shifted_by_the_lead) {
  ChannelConfiguration config(48000, 1);
  Song song;
  song.addInstrument(make_unique<Oscillator>(WaveformType::SAW));
  auto arrangement = song.getArrangement();
  for (int t = 0; t < 3; t++) {
    int id = song.addTrack(make_unique<InstrumentTrack>(0)).getInternalId();
    for (int row = 0; row < 24; row += 2) arrangement.setNote(row, id, 0, Note(48 + t * 3 + row % 5, 100));
    if (t == 0) arrangement.setCommand(6, id, Command("0LA0")); // a ramp that ends well inside a block
  }
  auto render = [&](int lead) {
    auto mixer = createMixer(config, MixerType::AMBISONIC_STEREO);
    SongState state(config);
    state.initialize(song);
    state.setScheduleLead(lead);
    state.setIsPlaying(true);
    vector<float> left;
    for (int done = 0; done < 49152; done += 128) {
      state.renderBlock(128, song, *mixer);
      auto out = mixer->encode();
      left.insert(left.end(), out.getChannelData(0), out.getChannelData(0) + 128);
    }
    return left;
  };
  const int lead = 4096 + 37;
  auto plain = render(0), ahead = render(lead);
  float worst = 0, loudest = 0, early = 0;
  for (int i = 0; i < lead; i++) early = max(early, fabsf(ahead[static_cast<size_t>(i)]));
  for (size_t i = 0; i + lead < plain.size(); i++) {
    worst = max(worst, fabsf(plain[i] - ahead[i + lead]));
    loudest = max(loudest, fabsf(plain[i]));
  }
  CHECK(loudest > 0.01f);
  CHECK(early == 0.0f);
  CHECK(worst < 1e-6f);
}

TEST(a_level_command_gives_the_same_signal_in_whatever_block_size) {
  ChannelConfiguration config(48000, 1);
  Song song;
  song.addInstrument(make_unique<Oscillator>(WaveformType::SAW));
  auto arrangement = song.getArrangement();
  int id = song.addTrack(make_unique<InstrumentTrack>(0)).getInternalId();
  arrangement.setNote(0, id, 0, Note(48, 100));
  arrangement.setCommand(6, id, Command("0LA0"));
  arrangement.setCommand(10, id, Command("0P40"));
  auto render = [&](int block) {
    auto mixer = createMixer(config, MixerType::AMBISONIC_STEREO);
    SongState state(config);
    state.initialize(song);
    state.setIsPlaying(true);
    vector<float> left;
    for (int done = 0; done < 98304; done += block) {
      state.renderBlock(block, song, *mixer);
      auto out = mixer->encode();
      left.insert(left.end(), out.getChannelData(0), out.getChannelData(0) + block);
    }
    return left;
  };
  auto small = render(128), large = render(512);
  float worst = 0;
  for (size_t i = 0; i < small.size(); i++) worst = max(worst, fabsf(small[i] - large[i]));
  CHECK(worst < 1e-6f);
}

TEST(buffered_tracks_driven_synchronously_equal_the_unbuffered_render) {
  ChannelConfiguration config(48000, 1);
  Song song;
  song.addInstrument(make_unique<Oscillator>(WaveformType::SAW));
  auto arrangement = song.getArrangement();
  for (int t = 0; t < 4; t++) {
    int id = song.addTrack(make_unique<InstrumentTrack>(0)).getInternalId();
    for (int row = 0; row < 24; row += 2) arrangement.setNote(row, id, 0, Note(48 + t * 3 + row % 5, 100));
    if (t == 1) arrangement.setCommand(6, id, Command("0LA0"));
  }
  auto render = [&](bool buffered) {
    auto mixer = createMixer(config, MixerType::AMBISONIC_STEREO);
    SongState state(config);
    state.initialize(song);
    state.setBuffered(buffered);
    state.setIsPlaying(true);
    vector<float> left;
    for (int done = 0; done < 49152; done += 128) {
      state.renderBlock(128, song, *mixer);
      auto out = mixer->encode();
      left.insert(left.end(), out.getChannelData(0), out.getChannelData(0) + 128);
    }
    return left;
  };
  auto plain = render(false), buffered = render(true);
  CHECK(plain.size() == buffered.size());
  float worst = 0, loudest = 0;
  for (size_t i = 0; i < plain.size(); i++) {
    worst = max(worst, fabsf(plain[i] - buffered[i]));
    loudest = max(loudest, fabsf(plain[i]));
  }
  CHECK(loudest > 0.01f);
  CHECK(worst == 0.0f);
}

TEST(buffered_tracks_rendered_a_lead_ahead_are_the_unbuffered_render_delayed) {
  ChannelConfiguration config(48000, 1);
  Song song;
  song.addInstrument(make_unique<Oscillator>(WaveformType::SAW));
  auto arrangement = song.getArrangement();
  for (int t = 0; t < 3; t++) {
    int id = song.addTrack(make_unique<InstrumentTrack>(0)).getInternalId();
    for (int row = 0; row < 24; row += 2) arrangement.setNote(row, id, 0, Note(48 + t * 3 + row % 5, 100));
  }
  const int lead = 4096;
  auto render = [&](bool ahead, int seek_block, int seek_row) {
    auto mixer = createMixer(config, MixerType::AMBISONIC_STEREO);
    SongState state(config);
    state.initialize(song);
    state.setBuffered(ahead);
    if (ahead) state.setRenderAhead(lead);
    state.setIsPlaying(true);
    vector<float> left;
    for (int block = 0; block < 384; block++) {
      if (block == seek_block) state.setPosition(seek_row);
      state.renderBlock(128, song, *mixer);
      auto out = mixer->encode();
      left.insert(left.end(), out.getChannelData(0), out.getChannelData(0) + 128);
    }
    return left;
  };
  // No seek: the same signal, lead frames later, silent before.
  auto plain = render(false, -1, 0), ahead = render(true, -1, 0);
  float worst = 0, early = 0;
  for (int i = 0; i < lead; i++) early = max(early, fabsf(ahead[static_cast<size_t>(i)]));
  for (size_t i = 0; i + lead < plain.size(); i++) worst = max(worst, fabsf(plain[i] - ahead[i + lead]));
  CHECK(early == 0.0f);
  CHECK(worst == 0.0f);

  // A seek: the old audio fades out, never a jump, and the new position is heard a lead later.
  auto cut_plain = render(false, 200, 3), cut = render(true, 200, 3);
  float jump = 0, own_jump = 0; // a saw wraps by itself, so compare with the unbuffered render's own steps
  for (size_t i = 1; i < cut.size(); i++) jump = max(jump, fabsf(cut[i] - cut[i - 1]));
  for (size_t i = 1; i < plain.size(); i++) own_jump = max(own_jump, fabsf(plain[i] - plain[i - 1]));
  CHECK(jump <= own_jump * 1.01f);
  // From long enough after the seek that the old audio has gone, the output is the unbuffered one, delayed.
  size_t from = 200 * 128 + static_cast<size_t>(lead) + 1024;
  float after = 0, loud = 0;
  for (size_t i = from; i + lead < cut_plain.size(); i++) {
    after = max(after, fabsf(cut_plain[i - lead] - cut[i]));
    loud = max(loud, fabsf(cut[i]));
  }
  CHECK(loud > 0.01f);
  CHECK(after < 1e-6f);
}

TEST(a_buffered_song_reports_the_same_snapshot_data_as_an_unbuffered_one) {
  ChannelConfiguration config(48000, 1);
  Song song;
  song.addInstrument(make_unique<Oscillator>(WaveformType::SAW));
  auto arrangement = song.getArrangement();
  for (int t = 0; t < 3; t++) {
    int id = song.addTrack(make_unique<InstrumentTrack>(0)).getInternalId();
    for (int row = 0; row < 24; row += 3) arrangement.setNote(row, id, 0, Note(48 + t * 3 + row % 5, 100));
  }
  auto run = [&](bool buffered) {
    auto mixer = createMixer(config, MixerType::AMBISONIC_STEREO);
    auto state = make_unique<SongState>(config);
    state->initialize(song);
    state->setBuffered(buffered);
    state->setIsPlaying(true);
    for (int block = 0; block < 300; block++) {
      state->renderBlock(128, song, *mixer);
      mixer->encode();
    }
    return state;
  };
  auto plain = run(false), buffered = run(true);
  CHECK(plain->getVoiceCount() > 0);
  CHECK(plain->getVoiceCount() == buffered->getVoiceCount());
  CHECK(plain->getAllocatedVoiceCount() == buffered->getAllocatedVoiceCount());
  std::unordered_map<int, std::vector<ActiveVoiceInfo> > a, b;
  plain->getAllActiveVoices(a);
  buffered->getAllActiveVoices(b);
  CHECK(!a.empty());
  CHECK(a.size() == b.size());
  for (auto & [id, voices] : a) {
    CHECK(b.count(id) == 1);
    if (b.count(id) == 1) CHECK(voices.size() == b[id].size());
  }
  std::unordered_map<int, TrackInfo> ia, ib;
  plain->readTrackInfo(ia);
  buffered->readTrackInfo(ib);
  CHECK(ia.size() == ib.size());
  for (auto & [id, info] : ia) {
    CHECK(ib.count(id) == 1);
    if (ib.count(id) == 1) CHECK(info.getMeterValue() == ib[id].getMeterValue() && info.isActive() == ib[id].isActive());
  }
  // Clipping is reported until read, once.
  TrackSummaryBoard board;
  TrackSummary loud;
  loud.infos[1] = TrackInfo(true, true, 1.0f);
  board.publish(loud);
  TrackSummary quiet;
  quiet.infos[1] = TrackInfo(true, false, 0.1f);
  board.publish(quiet);
  CHECK(board.take()->infos.at(1).isClipping());
  board.publish(quiet);
  CHECK(!board.take()->infos.at(1).isClipping());
}

namespace {
struct ThreeTrackSong {
  Song song;
  vector<int> ids;
  ThreeTrackSong() {
    song.addInstrument(make_unique<Oscillator>(WaveformType::SAW));
    auto arrangement = song.getArrangement();
    for (int t = 0; t < 3; t++) {
      int id = song.addTrack(make_unique<InstrumentTrack>(0)).getInternalId();
      ids.push_back(id);
      for (int row = 0; row < 24; row += 2) arrangement.setNote(row, id, 0, Note(48 + t * 3 + row % 5, 100));
    }
  }
};
} // namespace

TEST(a_call_on_a_buffered_track_is_heard_a_lead_later_and_the_realtime_track_stays_in_time) {
  ChannelConfiguration config(48000, 1);
  ThreeTrackSong fixture;
  const int lead = 4096, change_block = 100;
  // Unbuffered, the call is made directly at the block; buffered, at the same block,
  // it runs at the start of that track's next chunk and is heard a lead later.
  auto render = [&](bool buffered, optional<int> realtime) {
    auto mixer = createMixer(config, MixerType::AMBISONIC_STEREO);
    SongState state(config);
    state.initialize(fixture.song);
    state.setBuffered(buffered);
    if (buffered) state.setRenderAhead(lead);
    if (buffered) state.setRealtimeTrack(realtime);
    state.setIsPlaying(true);
    vector<float> left;
    for (int block = 0; block < 384; block++) {
      if (block == change_block) state.onTrack<LeafTrackState>(fixture.ids[1], [](LeafTrackState & t) { t.setSendMain(0.0f); });
      state.renderBlock(128, fixture.song, *mixer);
      auto out = mixer->encode();
      left.insert(left.end(), out.getChannelData(0), out.getChannelData(0) + 128);
    }
    return left;
  };
  auto plain = render(false, nullopt);
  for (auto realtime : {optional<int>(), optional<int>(fixture.ids[0])}) { // a call on the realtime track itself is applied at once, so it is not part of the shifted comparison
    auto buffered = render(true, realtime);
    float worst = 0, loud = 0, early = 0;
    for (int i = 0; i < lead; i++) early = max(early, fabsf(buffered[static_cast<size_t>(i)]));
    for (size_t i = 0; i + lead < plain.size(); i++) {
      worst = max(worst, fabsf(plain[i] - buffered[i + lead]));
      loud = max(loud, fabsf(plain[i]));
    }
    CHECK(loud > 0.01f);
    CHECK(early == 0.0f);
    CHECK(worst < 1e-6f);
  }
}

TEST(buffered_tracks_hear_tempo_pitch_and_seek_changes_as_unbuffered_ones_do) {
  ChannelConfiguration config(48000, 1);
  ThreeTrackSong fixture;
  auto arrangement = fixture.song.getArrangement();
  arrangement.setCommand(4, fixture.ids[0], Command("ZT60"));
  arrangement.setCommand(8, fixture.ids[1], Command("YU20"));
  arrangement.setCommand(14, fixture.ids[2], Command("ZT90"));
  auto render = [&](bool buffered) {
    auto mixer = createMixer(config, MixerType::AMBISONIC_STEREO);
    SongState state(config);
    state.initialize(fixture.song);
    state.setBuffered(buffered);
    state.setIsPlaying(true);
    vector<float> left;
    for (int block = 0; block < 600; block++) {
      if (block == 250) state.setPosition(5);
      state.renderBlock(128, fixture.song, *mixer);
      auto out = mixer->encode();
      left.insert(left.end(), out.getChannelData(0), out.getChannelData(0) + 128);
    }
    return left;
  };
  auto plain = render(false), buffered = render(true);
  float worst = 0, loud = 0;
  // A seek fades the new position in over a few frames; leave those out.
  for (size_t i = 0; i < plain.size(); i++) {
    loud = max(loud, fabsf(plain[i]));
    if (i >= 250 * 128 && i < 250 * 128 + 256) continue;
    worst = max(worst, fabsf(plain[i] - buffered[i]));
  }
  CHECK(loud > 0.01f);
  CHECK(worst == 0.0f);
}

TEST(tracks_rendered_by_worker_threads_give_the_synchronous_buffered_output) {
  ChannelConfiguration config(48000, 1);
  ThreeTrackSong fixture;
  auto arrangement = fixture.song.getArrangement();
  arrangement.setCommand(4, fixture.ids[0], Command("ZT60"));
  arrangement.setCommand(8, fixture.ids[1], Command("YU20"));
  arrangement.setCommand(6, fixture.ids[2], Command("0LA0"));
  auto render = [&](int workers, optional<int> realtime) {
    auto mixer = createMixer(config, MixerType::AMBISONIC_STEREO);
    SongState state(config);
    state.initialize(fixture.song);
    state.setBuffered(true);
    state.setRenderAhead(4096);
    state.setRealtimeTrack(realtime);
    state.setRenderWorkers(workers);
    state.setWorkersLockstep(true);
    state.setIsPlaying(true);
    vector<float> left;
    for (int block = 0; block < 500; block++) {
      if (block == 250) state.setPosition(5);
      if (block == 120) state.onTrack<LeafTrackState>(fixture.ids[1], [](LeafTrackState & t) { t.setSendMain(0.25f); });
      state.renderBlock(128, fixture.song, *mixer);
      auto out = mixer->encode();
      left.insert(left.end(), out.getChannelData(0), out.getChannelData(0) + 128);
    }
    return left;
  };
  for (auto realtime : {optional<int>(), optional<int>(fixture.ids[0])}) {
    auto sync = render(0, realtime), threaded = render(2, realtime);
    CHECK(sync.size() == threaded.size());
    float worst = 0, loud = 0;
    for (size_t i = 0; i < sync.size(); i++) {
      worst = max(worst, fabsf(sync[i] - threaded[i]));
      loud = max(loud, fabsf(sync[i]));
    }
    CHECK(loud > 0.01f);
    CHECK(worst == 0.0f);
  }
}

TEST(the_realtime_track_can_change_while_playing_without_a_gap_or_a_repeat) {
  ChannelConfiguration config(48000, 1);
  ThreeTrackSong fixture;
  const int lead = 2048, frames = 128;
  // Nobody makes a live call, so whichever track is realtime, the song heard is the same.
  auto render = [&](int workers, vector<pair<int, optional<int>>> switches) {
    auto mixer = createMixer(config, MixerType::AMBISONIC_STEREO);
    SongState state(config);
    state.initialize(fixture.song);
    state.setBuffered(true);
    state.setRenderAhead(lead);
    state.setRenderWorkers(workers);
    state.setWorkersLockstep(true);
    state.setIsPlaying(true);
    vector<float> left;
    for (int block = 0; block < 400; block++) {
      for (auto & [at, track] : switches)
        if (at == block) state.setRealtimeTrack(track);
      state.renderBlock(frames, fixture.song, *mixer);
      auto out = mixer->encode();
      left.insert(left.end(), out.getChannelData(0), out.getChannelData(0) + frames);
    }
    return left;
  };
  auto steady = render(0, {});
  for (int workers : {0, 2}) {
    // Becomes realtime, moves to another, and goes back to none.
    auto switched = render(workers, {{60, fixture.ids[0]}, {150, fixture.ids[1]}, {250, nullopt}, {300, fixture.ids[2]}});
    CHECK(switched.size() == steady.size());
    float worst = 0, loud = 0;
    for (size_t i = 0; i < steady.size(); i++) {
      worst = max(worst, fabsf(steady[i] - switched[i]));
      loud = max(loud, fabsf(steady[i]));
    }
    CHECK(loud > 0.01f);
    CHECK(worst < 1e-6f);
  }
}

// Fails the run, with a message, when the test does not finish in time: the waits it makes on the
// render workers (the tree change, quiesceWorkers()) take no timeout, so a stuck one would hang the suite.
class TestDeadline {
 public:
  TestDeadline(const char * what, std::chrono::seconds limit) : thread_([this, what, limit] {
    std::unique_lock<std::mutex> lock(mutex_);
    if (!done_cv_.wait_for(lock, limit, [this] { return done_; })) {
      std::fprintf(stderr, "[FAIL] %s: did not finish within %lld s (a render worker and the thread waiting for it are stuck)\n", what, static_cast<long long>(limit.count()));
      std::fflush(stderr);
      std::_Exit(1);
    }
  }) { }
  ~TestDeadline() {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      done_ = true;
    }
    done_cv_.notify_all();
    thread_.join();
  }

 private:
  std::mutex mutex_;
  std::condition_variable done_cv_;
  bool done_ = false;
  std::thread thread_;
};

TEST(worker_threads_running_free_survive_seeks_calls_and_tree_changes) {
  TestDeadline deadline("worker_threads_running_free_survive_seeks_calls_and_tree_changes", std::chrono::seconds(60));
  ChannelConfiguration config(48000, 1);
  ThreeTrackSong fixture;
  auto mixer = createMixer(config, MixerType::AMBISONIC_STEREO);
  SongState state(config);
  state.initialize(fixture.song);
  state.setBuffered(true);
  state.setRenderAhead(1024);
  state.setRenderWorkers(3);
  state.setIsPlaying(true);
  bool finite = true;
  float loudest = 0;
  for (int block = 0; block < 3000; block++) {
    if (block % 400 == 399) state.setPosition(block % 7);
    if (block % 97 == 0) state.onTrack<LeafTrackState>(fixture.ids[static_cast<size_t>(block % 3)], [](LeafTrackState & t) { t.setMuted(false); });
    if (block == 1500) {
      // A new track: the tree changes while workers run.
      fixture.song.addTrack(make_unique<InstrumentTrack>(0));
    }
    state.renderBlock(128, fixture.song, *mixer);
    auto out = mixer->encode();
    for (int i = 0; i < 128; i++) {
      finite = finite && std::isfinite(out.getChannelData(0)[i]);
      loudest = max(loudest, fabsf(out.getChannelData(0)[i]));
    }
  }
  state.quiesceWorkers();
  // The blocks above are rendered as fast as the thread can, so a starved worker may have delivered
  // nothing yet: keep playing at a pace the workers can follow until the song is heard.
  const auto give_up = chrono::steady_clock::now() + chrono::seconds(20);
  while (loudest == 0.0f && chrono::steady_clock::now() < give_up) {
    state.renderBlock(128, fixture.song, *mixer);
    auto out = mixer->encode();
    for (int i = 0; i < 128; i++) {
      finite = finite && std::isfinite(out.getChannelData(0)[i]);
      loudest = max(loudest, fabsf(out.getChannelData(0)[i]));
    }
    this_thread::sleep_for(chrono::milliseconds(1));
  }
  state.quiesceWorkers();
  CHECK(finite);
  CHECK(loudest > 0.0f);
}

TEST(the_suggested_worker_count_leaves_two_cores_free_and_stops_at_four) {
  CHECK(suggestedRenderWorkers(1) == 0);
  CHECK(suggestedRenderWorkers(2) == 1);
  CHECK(suggestedRenderWorkers(3) == 1);
  CHECK(suggestedRenderWorkers(4) == 2);
  CHECK(suggestedRenderWorkers(6) == 4);
  CHECK(suggestedRenderWorkers(64) == 4);
}

TEST(the_heard_view_of_a_buffered_song_is_the_sequencers_a_lead_ago) {
  ChannelConfiguration config(48000, 1);
  ThreeTrackSong fixture;
  const int lead = 1024, frames = 128, lag = lead / frames;
  auto mixer = createMixer(config, MixerType::AMBISONIC_STEREO);
  SongState plain(config), buffered(config);
  plain.initialize(fixture.song);
  buffered.initialize(fixture.song);
  buffered.setBuffered(true);
  buffered.setRenderAhead(lead);
  plain.setIsPlaying(true);
  buffered.setIsPlaying(true);
  vector<int> rows, sample_positions;
  bool moved = false;
  for (int block = 0; block < 600; block++) {
    plain.renderBlock(frames, fixture.song, *mixer);
    buffered.renderBlock(frames, fixture.song, *mixer);
    rows.push_back(plain.getAbsolutePosition());
    sample_positions.push_back(plain.getSamplePos());
    auto heard = buffered.heardView();
    CHECK(buffered.getAbsolutePosition() == plain.getAbsolutePosition()); // the sequencer itself is not delayed
    if (block >= lag) {
      CHECK(heard.absolute_pos == rows[static_cast<size_t>(block - lag)]);
      CHECK(heard.sample_pos == sample_positions[static_cast<size_t>(block - lag)]);
      moved = moved || heard.absolute_pos != buffered.getAbsolutePosition();
    }
  }
  CHECK(moved);
}

TEST(a_worker_that_is_late_is_counted_and_one_that_is_not_is_not) {
  ChannelConfiguration config(48000, 1);
  ThreeTrackSong fixture;
  const int lead = 1024, frames = 128;
  auto mixer = createMixer(config, MixerType::AMBISONIC_STEREO);
  SongState state(config);
  state.initialize(fixture.song);
  state.setBuffered(true);
  state.setRenderAhead(lead);
  state.setRenderWorkers(2);
  state.setIsPlaying(true);
  auto block = [&] {
    state.renderBlock(frames, fixture.song, *mixer);
    mixer->encode();
    this_thread::sleep_for(chrono::milliseconds(3)); // the workers are quicker than that
  };
  for (int i = 0; i < 40; i++) block();
  const auto before = state.lateChunks();
  CHECK(before == 0);
  promise<void> release;
  auto released = release.get_future().share();
  state.postToWorkerForTest(fixture.ids[0], [released] { released.wait(); });
  // The worker is held for more than the lead: the track's FIFO runs dry.
  for (int i = 0; i < 3 * lead / frames; i++) {
    state.renderBlock(frames, fixture.song, *mixer);
    mixer->encode();
  }
  CHECK(state.lateChunks() > 0);
  release.set_value();
  state.quiesceWorkers();
}

TEST(render_workers_say_how_they_are_scheduled) {
  RenderWorkers workers(2);
  std::promise<void> done;
  workers.post(0, [&] { done.set_value(); });
  done.get_future().wait();
  workers.waitIdle();
  auto description = workers.describe();
  CHECK(description.rfind("render worker: ", 0) == 0);
}

TEST(a_track_becoming_realtime_does_not_make_the_callback_wait_for_other_workers) {
  ChannelConfiguration config(48000, 1);
  ThreeTrackSong fixture;
  const int frames = 128;
  auto mixer = createMixer(config, MixerType::AMBISONIC_STEREO);
  SongState state(config);
  state.initialize(fixture.song);
  state.setBuffered(true);
  state.setRenderAhead(2048);
  state.setRenderWorkers(2);
  state.setIsPlaying(true);
  for (int block = 0; block < 50; block++) {
    state.renderBlock(frames, fixture.song, *mixer);
    mixer->encode();
  }
  // Wait for every job so far to be done, then make the other worker busy for a while.
  state.quiesceWorkers();
  // Workers are by id modulo their number: pick a track on the other worker than ids[0].
  int other = fixture.ids[0] % 2 == fixture.ids[1] % 2 ? fixture.ids[2] : fixture.ids[1];
  CHECK(other % 2 != fixture.ids[0] % 2);
  state.postToWorkerForTest(other, [] { std::this_thread::sleep_for(std::chrono::milliseconds(50)); });
  state.renderBlock(frames, fixture.song, *mixer); // that worker's next job queues behind it
  mixer->encode();
  state.setRealtimeTrack(fixture.ids[0]);
  auto start = std::chrono::steady_clock::now();
  state.renderBlock(frames, fixture.song, *mixer);
  mixer->encode();
  auto took = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
  CHECK(took < 20.0);
  // Let the target worker finish its queued render before advancing the
  // simulated playhead. Only the callback above is timed.
  auto rendered = std::make_shared<std::promise<void>>();
  auto ready = rendered->get_future();
  CHECK(state.postToWorkerForTest(fixture.ids[0], [rendered] { rendered->set_value(); }));
  CHECK(ready.wait_for(std::chrono::seconds(1)) == std::future_status::ready);
  // The handover completes later, without a late block: the track's own worker was not busy.
  for (int block = 0; block < 40; block++) {
    state.renderBlock(frames, fixture.song, *mixer);
    mixer->encode();
  }
  CHECK(state.lateHandovers() == 0);
}

TEST(a_track_whose_worker_is_busy_is_taken_over_late_and_counted_rather_than_waited_for) {
  ChannelConfiguration config(48000, 1);
  ThreeTrackSong fixture;
  const int frames = 128;
  auto mixer = createMixer(config, MixerType::AMBISONIC_STEREO);
  SongState state(config);
  state.initialize(fixture.song);
  state.setBuffered(true);
  state.setRenderAhead(2048);
  state.setRenderWorkers(2);
  state.setIsPlaying(true);
  for (int block = 0; block < 50; block++) {
    state.renderBlock(frames, fixture.song, *mixer);
    mixer->encode();
  }
  state.quiesceWorkers();
  // The worker of ids[0] is held up for far longer than the lead lasts.
  state.postToWorkerForTest(fixture.ids[0], [] { std::this_thread::sleep_for(std::chrono::milliseconds(400)); });
  state.renderBlock(frames, fixture.song, *mixer); // its next job queues behind the sleeper
  mixer->encode();
  state.setRealtimeTrack(fixture.ids[0]);
  double worst = 0;
  for (int block = 0; block < 30; block++) {
    auto start = std::chrono::steady_clock::now();
    state.renderBlock(frames, fixture.song, *mixer);
    mixer->encode();
    worst = std::max(worst, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
  }
  CHECK(worst < 20.0);
  CHECK(state.lateHandovers() > 0);
}

TEST(a_late_worker_that_lines_up_with_the_blocks_fades_instead_of_stepping) {
  ChannelConfiguration config(48000, 1);
  Song song;
  song.addInstrument(make_unique<Oscillator>(WaveformType::SINE));
  int id = song.addTrack(make_unique<InstrumentTrack>(0)).getInternalId();
  song.getArrangement().setNote(0, id, 0, Note(57, 100)); // one note, held
  const int frames = 128;
  auto render = [&](bool late) {
    auto mixer = createMixer(config, MixerType::AMBISONIC_STEREO);
    SongState state(config);
    state.initialize(song);
    state.setBuffered(true);
    state.setRenderAhead(1024);
    state.setRenderWorkers(1);
    state.setIsPlaying(true);
    vector<float> left;
    auto block = [&] {
      state.renderBlock(frames, song, *mixer);
      auto out = mixer->encode();
      left.insert(left.end(), out.getChannelData(0), out.getChannelData(0) + frames);
      this_thread::sleep_for(chrono::milliseconds(3)); // the worker is quicker than that
    };
    for (int i = 0; i < 40; i++) block();
    promise<void> release;
    auto released = release.get_future().share();
    if (late) state.postToWorkerForTest(id, [released] { released.wait(); });
    for (int i = 0; i < 60; i++) block(); // the worker is held past the lead
    release.set_value();
    for (int i = 0; i < 80; i++) block();
    return make_pair(left, state.lateChunks());
  };
  auto [steady, steady_late] = render(false);
  auto [late, late_chunks] = render(true);
  CHECK(steady_late == 0);
  CHECK(late_chunks > 0);
  auto biggest_step = [](const vector<float> & v) {
    float worst = 0, loud = 0;
    for (size_t i = 1; i < v.size(); i++) {
      worst = max(worst, fabsf(v[i] - v[i - 1]));
      loud = max(loud, fabsf(v[i]));
    }
    return make_pair(worst, loud);
  };
  auto [natural, loud] = biggest_step(steady);
  auto [worst, late_loud] = biggest_step(late);
  CHECK(loud > 0.01f);
  CHECK(late_loud > 0.01f);
  // A fade over 64 frames steps by about a 64th of the level; a cut steps by the level.
  CHECK(worst < natural + loud / 16.0f);
}

namespace {
// A live note on a track, the way Player handles PLAY_NOTE.
void liveNote(SongState & state, Song & song, int track_id, int column, int note) {
  auto content = song.readContent();
  auto track = content->tracks->master->getChildByInternalId(track_id);
  auto tuning = content->scalars.tuning;
  Note written(note, 100);
  NoteCoordinate coordinate(state.getSongStructure().getOrdinalFor(*track), 1000 + column, column);
  state.onTrack<InstrumentTrackState>(track_id, &*content->tracks->pool, [=](InstrumentTrackState & track_state, const InstrumentPool * pool) {
    auto instrument = track_state.getInstrumentSource(*pool);
    if (instrument) track_state.noteOn(column, *instrument, tuning, written.getVelocityAsFloat(), written.getValue(), coordinate, NoteOverride());
  });
}

float peakOf(const AudioBuffer & out) {
  float peak = 0;
  for (int i = 0; i < out.numberOfFrames(); i++) peak = max(peak, fabsf(out.getChannelData(0)[i]));
  return peak;
}

struct OneSineTrack {
  Song song;
  int id = 0;
  OneSineTrack() {
    song.addInstrument(make_unique<Oscillator>(WaveformType::SINE));
    id = song.addTrack(make_unique<InstrumentTrack>(0)).getInternalId();
  }
};
} // namespace

TEST(a_cursor_move_while_stopped_does_not_touch_what_the_selected_track_is_playing) {
  ChannelConfiguration config(48000, 1);
  OneSineTrack fixture;
  auto mixer = createMixer(config, MixerType::AMBISONIC_STEREO);
  SongState state(config);
  state.initialize(fixture.song);
  state.setBuffered(true);
  state.setRenderAhead(2048);
  state.setRenderWorkers(2);
  state.setRealtimeTrack(fixture.id);
  vector<float> peaks, steps;
  auto block = [&] {
    state.renderBlock(128, fixture.song, *mixer);
    auto out = mixer->encode();
    peaks.push_back(peakOf(out));
    for (int i = 1; i < out.numberOfFrames(); i++) steps.push_back(fabsf(out.getChannelData(0)[i] - out.getChannelData(0)[i - 1]));
  };
  for (int i = 0; i < 40; i++) block();
  liveNote(state, fixture.song, fixture.id, 0, 69);
  for (int i = 0; i < 26; i++) {
    if (i == 3) state.setPosition(1); // the cursor moves, the transport is stopped
    block();
  }
  float quietest = 1;
  for (size_t i = 44; i < peaks.size(); i++) quietest = min(quietest, peaks[i]);
  CHECK(quietest > 0.03f); // the held note never drops out (a block of a 440 Hz sine peaks at 0.04 at its quietest)
  float biggest_step = *max_element(steps.begin(), steps.end());
  CHECK(biggest_step < 0.1f); // and its level does not jump
}

TEST(a_live_note_struck_right_after_a_seek_while_playing_sounds_at_once) {
  ChannelConfiguration config(48000, 1);
  OneSineTrack fixture;
  auto mixer = createMixer(config, MixerType::AMBISONIC_STEREO);
  SongState state(config);
  state.initialize(fixture.song);
  state.setBuffered(true);
  state.setRenderAhead(2048);
  state.setRenderWorkers(2);
  state.setRealtimeTrack(fixture.id);
  state.setIsPlaying(true);
  for (int i = 0; i < 40; i++) {
    state.renderBlock(128, fixture.song, *mixer);
    mixer->encode();
  }
  state.setPosition(1);
  liveNote(state, fixture.song, fixture.id, 0, 69);
  state.renderBlock(128, fixture.song, *mixer);
  CHECK(peakOf(mixer->encode()) > 0.0f);
}

namespace {
// A sine track with a note at row 0 and, in the second column, one at `late_row`; `later` is a note on
// the new position, the row the seeks go to.
struct SeekSong {
  Song song;
  int id = 0;
  SeekSong(bool with_old_event, bool with_new_event) {
    song.addInstrument(make_unique<Oscillator>(WaveformType::SINE));
    id = song.addTrack(make_unique<InstrumentTrack>(0)).getInternalId();
    auto arrangement = song.getArrangement();
    arrangement.setNote(0, id, 0, Note(57, 100));
    if (with_old_event) arrangement.setNote(20, id, 1, Note(72, 100));
    if (with_new_event) arrangement.setNote(100, id, 1, Note(76, 100));
  }
};
} // namespace

TEST(after_a_seek_while_playing_the_realtime_track_plays_no_event_queued_for_the_old_position) {
  ChannelConfiguration config(48000, 1);
  const int lead = 2048, frames = 128;
  auto render = [&](SeekSong & fixture, int seek_block, int blocks) {
    auto mixer = createMixer(config, MixerType::AMBISONIC_STEREO);
    SongState state(config);
    state.initialize(fixture.song);
    state.setBuffered(true);
    state.setRenderAhead(lead);
    state.setRealtimeTrack(fixture.id);
    state.setRenderWorkers(2);
    state.setWorkersLockstep(true);
    state.setIsPlaying(true);
    vector<float> left;
    for (int block = 0; block < blocks; block++) {
      if (block == seek_block) state.setPosition(200);
      state.renderBlock(frames, fixture.song, *mixer);
      auto out = mixer->encode();
      left.insert(left.end(), out.getChannelData(0), out.getChannelData(0) + frames);
    }
    return left;
  };
  SeekSong with_event(true, false), without_event(false, false);
  // When the row-20 note is heard on its track: where the two songs first differ.
  auto a = render(with_event, -1, 1500), b = render(without_event, -1, 1500);
  size_t onset = 0;
  while (onset < a.size() && a[onset] == b[onset]) onset++;
  CHECK(onset < a.size());
  // It was queued a lead before: a seek in that window must leave it out.
  for (int offset : {1500, 1000, 500}) {
    const int seek_block = static_cast<int>((onset - static_cast<size_t>(offset)) / frames);
    auto x = render(with_event, seek_block, 1500), y = render(without_event, seek_block, 1500);
    float worst = 0;
    for (size_t i = static_cast<size_t>(seek_block + 2) * frames; i < x.size(); i++) worst = max(worst, fabsf(x[i] - y[i]));
    CHECK(worst < 1e-6f);
  }
}

TEST(after_a_seek_while_playing_the_new_position_comes_in_a_lead_later_on_the_realtime_track_too) {
  ChannelConfiguration config(48000, 1);
  const int lead = 2048, frames = 128, seek_block = 200;
  auto render = [&](SeekSong & fixture, optional<int> realtime) {
    auto mixer = createMixer(config, MixerType::AMBISONIC_STEREO);
    SongState state(config);
    state.initialize(fixture.song);
    state.setBuffered(true);
    state.setRenderAhead(lead);
    state.setRealtimeTrack(realtime);
    state.setIsPlaying(true);
    vector<float> left;
    for (int block = 0; block < 400; block++) {
      if (block == seek_block) state.setPosition(100);
      state.renderBlock(frames, fixture.song, *mixer);
      auto out = mixer->encode();
      left.insert(left.end(), out.getChannelData(0), out.getChannelData(0) + frames);
    }
    return left;
  };
  SeekSong with_new(false, true), without_new(false, false);
  auto onset = [&](optional<int> realtime) {
    auto a = render(with_new, realtime), b = render(without_new, realtime);
    size_t i = static_cast<size_t>(seek_block) * frames;
    while (i < a.size() && fabsf(a[i] - b[i]) < 1e-6f) i++;
    return i;
  };
  const auto buffered = onset(nullopt), live = onset(0);
  CHECK(buffered < 400u * frames);
  CHECK(buffered >= static_cast<size_t>(seek_block) * frames + lead);
  CHECK(live == buffered);
}

namespace {
// A monitoring sample track fed a ramp the way Player::feedMonitoredInput() feeds it, and what is heard.
struct MonitoredRamp {
  ChannelConfiguration config{48000, 1};
  Song song;
  int track_id = 0;
  int other_id = 0;
  static constexpr int kFrames = 128;
  MonitoredRamp() {
    song.addInstrument(make_unique<Oscillator>(WaveformType::SINE));
    track_id = song.addTrack(make_unique<SampleTrack>()).getInternalId();
    other_id = song.addTrack(make_unique<InstrumentTrack>(0)).getInternalId();
  }
  // Calls `before(block, state)` ahead of each block's input; returns the output of the first channel.
  template <typename F>
  vector<float> run(SongState & state, int blocks, F before, bool playing = true) {
    auto mixer = createMixer(config, MixerType::AMBISONIC_STEREO);
    state.initialize(song);
    state.setIsPlaying(playing);
    vector<float> heard;
    vector<float> input(kFrames);
    int next = 0;
    for (int block = 0; block < blocks; block++) {
      before(block, state);
      for (auto & v : input) v = 1e-5f * static_cast<float>(++next);
      if (state.runsInCallback(track_id)) {
        const bool live = state.isRealtimeTrackNow(track_id);
        state.onTrack<SampleTrackState>(track_id, [&, live](SampleTrackState & t) { t.setMonitorInput(input.data(), kFrames, live); });
      } else {
        state.onTrack<SampleTrackState>(track_id, [copy = input](SampleTrackState & t) { t.setMonitorInput(copy.data(), kFrames); });
      }
      state.renderBlock(kFrames, song, *mixer);
      auto out = mixer->encode();
      heard.insert(heard.end(), out.getChannelData(0), out.getChannelData(0) + kFrames);
    }
    return heard;
  }
  struct Reading {
    int repeats = 0, skips = 0, sounding = 0;
    int disturbances = 0; // runs of repeats or skips (a crossfade over a jump is one)
  };
  // Reads the heard samples back as ramp positions: the track's gain is the median step of the
  // output (the ramp steps by 1e-5), the position of a sample its value over that.
  static Reading read(const vector<float> & heard, size_t from) {
    vector<float> steps;
    for (size_t i = from + 1; i < heard.size(); i++)
      if (heard[i] > 0 && heard[i - 1] > 0) steps.push_back(heard[i] - heard[i - 1]);
    Reading r;
    if (steps.empty()) return r;
    nth_element(steps.begin(), steps.begin() + static_cast<long>(steps.size() / 2), steps.end());
    const float unit = steps[steps.size() / 2];
    float last = -1;
    int quiet_for = 1000;
    for (size_t i = from; i < heard.size(); i++) {
      if (heard[i] <= 0) continue;
      r.sounding++;
      quiet_for++;
      if (last > 0) {
        long advance = lround((heard[i] - last) / unit); // ramp positions moved on since the last sound
        if (advance <= 0) r.repeats++;
        if (advance > 1) r.skips++;
        if (advance != 1) {
          if (quiet_for > 128) r.disturbances++;
          quiet_for = 0;
        }
      }
      last = heard[i];
    }
    return r;
  }
};
} // namespace

TEST(monitored_input_on_a_buffered_track_that_is_not_selected_arrives_whole_and_in_order) {
  for (int workers : {0, 2}) {
    MonitoredRamp fixture;
    SongState state(fixture.config);
    state.initialize(fixture.song);
    state.setBuffered(true);
    state.setRenderAhead(1024);
    state.setRealtimeTrack(fixture.other_id);
    state.setRenderWorkers(workers);
    if (workers) state.setWorkersLockstep(true);
    auto heard = fixture.run(state, 200, [](int, SongState &) {});
    auto reading = MonitoredRamp::read(heard, 20 * 128);
    CHECK(reading.sounding > 100 * 128);
    CHECK(reading.repeats == 0);
    CHECK(reading.skips == 0);
  }
}

TEST(monitored_input_loses_nothing_when_a_worker_runs_behind) {
  MonitoredRamp fixture;
  SongState state(fixture.config);
  state.initialize(fixture.song);
  state.setBuffered(true);
  state.setRenderAhead(2048);
  state.setRealtimeTrack(fixture.other_id);
  state.setRenderWorkers(1);
  auto heard = fixture.run(state, 300, [&](int block, SongState & s) {
    // The worker is held for a few blocks now and then, without being late.
    if (block % 40 == 20) s.postToWorkerForTest(fixture.track_id, [] { std::this_thread::sleep_for(std::chrono::milliseconds(6)); });
    std::this_thread::sleep_for(std::chrono::milliseconds(2)); // about a block's time
  });
  auto reading = MonitoredRamp::read(heard, 30 * 128);
  CHECK(state.lateChunks() == 0);
  CHECK(reading.sounding > 50 * 128);
  CHECK(reading.repeats == 0);
  CHECK(reading.skips == 0);
}

TEST(monitored_input_follows_the_track_across_a_realtime_switch_both_ways) {
  for (int workers : {0, 2}) {
    MonitoredRamp fixture;
    SongState state(fixture.config);
    state.initialize(fixture.song);
    state.setBuffered(true);
    state.setRenderAhead(1024);
    state.setRealtimeTrack(fixture.other_id);
    state.setRenderWorkers(workers);
    if (workers) state.setWorkersLockstep(true);
    auto heard = fixture.run(state, 400, [&](int block, SongState & s) {
      if (block == 100) s.setRealtimeTrack(fixture.track_id);
      if (block == 250) s.setRealtimeTrack(fixture.other_id);
    });
    // Nothing is ever repeated. Only moving to the playhead skips input (the lead's worth, to be live
    // again, at one place); moving away leaves a silent gap, not a skip.
    auto reading = MonitoredRamp::read(heard, 20 * 128);
    CHECK(reading.sounding > 200 * 128);
    CHECK(reading.disturbances == 1); // the jump to the live edge
    // Live again, it is the newest block: the samples heard at the end are the last ones fed.
    // (Switching away at 250 delays them again by the lead, so look just before that.)
    float newest = 0;
    for (int i = 0; i < 128; i++) newest = max(newest, heard[static_cast<size_t>(249 * 128 + i)]);
    CHECK(newest > 1e-5f * static_cast<float>(248 * 128) * 0.01f); // sounding
  }
}

TEST(turning_the_render_workers_off_mid_song_keeps_the_song_playing) {
  ChannelConfiguration config(48000, 1);
  ThreeTrackSong fixture;
  auto mixer = createMixer(config, MixerType::AMBISONIC_STEREO);
  SongState state(config);
  state.initialize(fixture.song);
  state.setBuffered(true);
  state.setRenderAhead(1024);
  state.setRealtimeTrack(fixture.ids[1]);
  state.setRenderWorkers(2);
  state.setIsPlaying(true);
  auto block = [&] {
    state.renderBlock(128, fixture.song, *mixer);
    auto out = mixer->encode();
    return out.calculateMainRMS();
  };
  for (int i = 0; i < 60; i++) block();
  state.setRealtimeTrack(fixture.ids[0]); // a handover is under way when the workers go
  state.setRenderWorkers(0);
  float heard = 0;
  for (int i = 0; i < 200; i++) heard = max(heard, block());
  CHECK(heard > 0.001f);
}

TEST(the_fifos_follow_a_change_of_block_size) {
  ChannelConfiguration config(48000, 1);
  ThreeTrackSong fixture;
  auto mixer = createMixer(config, MixerType::AMBISONIC_STEREO);
  SongState state(config);
  state.initialize(fixture.song);
  state.setBuffered(true);
  state.setRenderAhead(2048);
  state.setRealtimeTrack(fixture.ids[0]);
  state.setRenderWorkers(2);
  state.setIsPlaying(true);
  auto block = [&](int frames) {
    state.renderBlock(frames, fixture.song, *mixer);
    mixer->encode();
    this_thread::sleep_for(chrono::microseconds(frames * 1000000 / 48000 / 2)); // faster than real time, slower than the workers
  };
  for (int i = 0; i < 60; i++) block(128);
  CHECK(state.fifoCapacityForTest(fixture.ids[1]) >= 2048 / 128);
  for (int i = 0; i < 60; i++) block(32);                        // a smaller period: four times the chunks in flight
  CHECK(state.fifoCapacityForTest(fixture.ids[1]) >= 2048 / 32); // the FIFOs hold the whole lead again
  const auto late_so_far = state.lateChunks();
  for (int i = 0; i < 400; i++) block(32);
  CHECK(state.lateChunks() == late_so_far); // settled again, no more late chunks
}

TEST(a_full_worker_queue_drops_the_job_instead_of_waiting) {
  RenderWorkers workers(1, 2);
  promise<void> release;
  auto released = release.get_future().share();
  CHECK(workers.post(0, [released] { released.wait(); }));
  this_thread::sleep_for(chrono::milliseconds(20)); // the worker has taken it
  CHECK(workers.post(0, [] {}));                    // the running job still holds its slot
  auto start = chrono::steady_clock::now();
  CHECK(!workers.post(0, [] {})); // full
  CHECK(chrono::steady_clock::now() - start < chrono::milliseconds(5));
  CHECK(workers.overflows() == 1);
  release.set_value();
  workers.waitIdle();
}

TEST(a_dropped_control_call_lets_go_of_the_tracks_voices) {
  ControlQueue queue(4);
  for (int i = 0; i < 4; i++) CHECK(queue.post([](TrackState &, const InstrumentPool *) {}));
  CHECK(!queue.takeOverflow());
  CHECK(!queue.post([](TrackState &, const InstrumentPool *) {}));
  CHECK(queue.dropped() == 1);
  CHECK(queue.takeOverflow()); // the renderer is told, once
  CHECK(!queue.takeOverflow());
}

TEST(a_context_gets_the_song_wide_changes_once_per_block_when_its_track_leaves_the_playhead) {
  ChannelConfiguration config(48000, 1);
  ThreeTrackSong fixture;
  auto mixer = createMixer(config, MixerType::AMBISONIC_STEREO);
  SongState state(config);
  state.initialize(fixture.song);
  state.setBuffered(true);
  state.setRenderAhead(1024);
  state.setRealtimeTrack(fixture.ids[0]);
  state.setIsPlaying(true);
  for (int i = 0; i < 20; i++) {
    state.renderBlock(128, fixture.song, *mixer);
    mixer->encode();
  }
  state.setRealtimeTrack(fixture.ids[1]); // ids[0] leaves the playhead: two chunks this block
  int calls = 0;
  state.globalOpForTest([&](RenderContext &) { calls++; });
  state.renderBlock(128, fixture.song, *mixer);
  mixer->encode();
  // The reference context, the leaving track's (rendered twice, given the change once) and the
  // third's; the track going to the playhead renders nothing this block.
  CHECK(calls == 3);
}

TEST(monitored_input_keeps_sounding_across_a_cursor_move_while_stopped) {
  MonitoredRamp fixture;
  SongState state(fixture.config);
  state.initialize(fixture.song);
  state.setBuffered(true);
  state.setRenderAhead(1024);
  state.setRealtimeTrack(fixture.track_id);
  state.setRenderWorkers(2);
  state.setWorkersLockstep(true);
  auto heard = fixture.run(state, 200, [](int block, SongState & s) {
    if (block == 100) s.setPosition(7); }, false);
  auto reading = MonitoredRamp::read(heard, 20 * 128);
  CHECK(reading.sounding > 150 * 128);
  CHECK(reading.disturbances == 0);
}

TEST(a_pattern_break_does_not_cut_what_was_rendered_ahead) {
  ChannelConfiguration config(48000, 1);
  const int lead = 2048, frames = 128, blocks = 300;
  for (int variant = 0; variant < 4; variant++) {
    const bool realtime = variant & 1, workers = variant & 2;
    ThreeTrackSong fixture;
    fixture.song.getArrangement().setCommand(6, fixture.ids[0], Command("ZB00"));
    auto render = [&](bool buffered) {
      auto mixer = createMixer(config, MixerType::AMBISONIC_STEREO);
      SongState state(config);
      state.initialize(fixture.song);
      state.setBuffered(buffered);
      if (buffered) {
        state.setRenderAhead(lead);
        state.setRealtimeTrack(realtime ? optional<int>(fixture.ids[0]) : nullopt);
        if (workers) {
          state.setRenderWorkers(2);
          state.setWorkersLockstep(true);
        }
      }
      state.setIsPlaying(true);
      vector<float> left;
      for (int block = 0; block < blocks; block++) {
        state.renderBlock(frames, fixture.song, *mixer);
        auto out = mixer->encode();
        left.insert(left.end(), out.getChannelData(0), out.getChannelData(0) + frames);
      }
      return left;
    };
    auto plain = render(false), buffered = render(true);
    float worst = 0, loud = 0;
    for (size_t i = 0; i + lead < plain.size(); i++) {
      worst = max(worst, fabsf(plain[i] - buffered[i + lead]));
      loud = max(loud, fabsf(plain[i]));
    }
    CHECK(loud > 0.01f);
    CHECK(worst < 1e-6f);
  }
}

// What a seek is to the FIFOs (an epoch bump and a cut) and what the song's own jumps are not.
TEST(a_pattern_break_cuts_nothing_and_a_seek_cuts) {
  ChannelConfiguration config(48000, 1);
  const int lead = 2048, frames = 128;
  ThreeTrackSong fixture;
  fixture.song.getArrangement().setCommand(6, fixture.ids[0], Command("ZB00"));
  fixture.song.getArrangement().setCommand(14, fixture.ids[1], Command("ZB00"));
  for (int workers : {0, 2}) {
    auto mixer = createMixer(config, MixerType::AMBISONIC_STEREO);
    SongState state(config);
    state.initialize(fixture.song);
    state.setBuffered(true);
    state.setRenderAhead(lead);
    if (workers) {
      state.setRenderWorkers(workers);
      state.setWorkersLockstep(true);
    }
    state.setIsPlaying(true);
    int jumps = 0, last_row = 0;
    for (int block = 0; block < 400; block++) {
      state.renderBlock(frames, fixture.song, *mixer);
      mixer->encode();
      if (state.getAbsolutePosition() > last_row + 1) jumps++; // a block is a fraction of a row
      last_row = state.getAbsolutePosition();
    }
    CHECK(jumps > 0);                          // the song's own jumps happened
    CHECK(state.transportEpochForTest() == 0); // and none was a seek
    CHECK(state.lateChunks() == 0);
    state.setPosition(3);
    CHECK(state.transportEpochForTest() == 1); // a user's seek is
  }
}

// A note held across a pattern break, and a break in the middle of a chord: nothing is lost
// against the unbuffered render, on the realtime track and on buffered ones.
TEST(a_note_held_across_a_pattern_break_is_heard_whole_buffered_or_not) {
  ChannelConfiguration config(48000, 1);
  const int lead = 2048, frames = 128, blocks = 400;
  for (int variant = 0; variant < 4; variant++) {
    const bool realtime = variant & 1, workers = variant & 2;
    Song song;
    song.addInstrument(make_unique<Oscillator>(WaveformType::SAW));
    auto arrangement = song.getArrangement();
    vector<int> ids;
    for (int t = 0; t < 3; t++) ids.push_back(song.addTrack(make_unique<InstrumentTrack>(0)).getInternalId());
    arrangement.setNote(0, ids[0], 0, Note(48, 100)); // sounds through every break
    for (int row = 2; row < 40; row += 4) arrangement.setNote(row, ids[1], 0, Note(55 + row % 7, 100));
    arrangement.setNote(1, ids[2], 0, Note(60, 100));
    arrangement.setCommand(7, ids[0], Command("ZB02"));
    arrangement.setCommand(23, ids[1], Command("ZB00"));
    arrangement.setCommand(31, ids[2], Command("ZB05"));
    auto render = [&](bool buffered) {
      auto mixer = createMixer(config, MixerType::AMBISONIC_STEREO);
      SongState state(config);
      state.initialize(song);
      state.setBuffered(buffered);
      if (buffered) {
        state.setRenderAhead(lead);
        state.setRealtimeTrack(realtime ? optional<int>(ids[0]) : nullopt);
        if (workers) {
          state.setRenderWorkers(2);
          state.setWorkersLockstep(true);
        }
      }
      state.setIsPlaying(true);
      vector<float> left;
      for (int block = 0; block < blocks; block++) {
        state.renderBlock(frames, song, *mixer);
        auto out = mixer->encode();
        left.insert(left.end(), out.getChannelData(0), out.getChannelData(0) + frames);
      }
      if (buffered) CHECK(state.lateChunks() == 0);
      return left;
    };
    auto plain = render(false), buffered = render(true);
    float worst = 0, loud = 0;
    for (size_t i = 0; i + lead < plain.size(); i++) {
      worst = max(worst, fabsf(plain[i] - buffered[i + lead]));
      loud = max(loud, fabsf(plain[i]));
    }
    CHECK(loud > 0.01f);
    CHECK(worst < 1e-6f);
  }
}

// A scene's follow action launches the next scene on a bar and moves no position: the same
// sound as unbuffered a lead later, and no cut.
TEST(a_scene_follow_action_is_not_a_seek) {
  ChannelConfiguration config(48000, 1);
  const int lead = 2048, frames = 128, blocks = 500;
  for (int variant = 0; variant < 4; variant++) {
    const bool realtime = variant & 1, workers = variant & 2;
    Song song;
    song.addInstrument(make_unique<Oscillator>(WaveformType::SAW));
    vector<int> tracks;
    for (int t = 0; t < 2; t++) tracks.push_back(song.addTrack(make_unique<InstrumentTrack>(0)).getInternalId());
    for (int track : tracks) {
      for (int scene = 0; scene < 2; scene++) {
        Clip clip(track);
        clip.setLength(16);
        for (int k = 0; k < 16; k += 2) clip.getLeafPattern().setNote(k, 0, Note(40 + 12 * scene + k + track % 3, 100));
        song.addClip(std::move(clip));
      }
    }
    song.setSceneFollowAction(0, FollowAction::NEXT);
    song.setSceneFollowAction(1, FollowAction::AGAIN);
    uint32_t epoch = 0;
    auto render = [&](bool buffered) {
      auto mixer = createMixer(config, MixerType::AMBISONIC_STEREO);
      SongState state(config);
      state.initialize(song);
      state.setBuffered(buffered);
      if (buffered) {
        state.setRenderAhead(lead);
        state.setRealtimeTrack(realtime ? optional<int>(tracks[0]) : nullopt);
        if (workers) {
          state.setRenderWorkers(2);
          state.setWorkersLockstep(true);
        }
      }
      state.setIsPlaying(true);
      state.queueSceneChange(song.getSceneTempo(0), song.getSceneTimeSignature(0), false, true, 1, 0);
      for (int track : tracks) state.queueLaunch(track, 0, 2);
      vector<float> left;
      for (int block = 0; block < blocks; block++) {
        state.renderBlock(frames, song, *mixer);
        auto out = mixer->encode();
        left.insert(left.end(), out.getChannelData(0), out.getChannelData(0) + frames);
      }
      if (buffered) {
        CHECK(state.lateChunks() == 0);
        epoch = state.transportEpochForTest();
      }
      return left;
    };
    auto plain = render(false), buffered = render(true);
    CHECK(epoch == 0);
    float worst = 0, loud = 0;
    for (size_t i = 0; i + lead < plain.size(); i++) {
      worst = max(worst, fabsf(plain[i] - buffered[i + lead]));
      loud = max(loud, fabsf(plain[i]));
    }
    CHECK(loud > 0.01f);
    CHECK(worst < 1e-6f);
  }
}

// Late chunks, by track and by kind: a worker held for most of the lead makes a block's tail
// fade though its chunk comes in time (recovered); held for longer, the sound has a hole.
TEST(late_chunks_are_counted_by_track_and_a_chunk_in_time_after_a_fade_is_not_a_hole) {
  ChannelConfiguration config(48000, 1);
  ThreeTrackSong fixture;
  const int lead = 1024, frames = 128;
  auto mixer = createMixer(config, MixerType::AMBISONIC_STEREO);
  SongState state(config);
  state.initialize(fixture.song);
  state.setBuffered(true);
  state.setRenderAhead(lead);
  state.setRenderWorkers(2);
  state.setIsPlaying(true);
  // The other worker is never to be late here, however loaded the machine is: after each block
  // wait until it has run everything posted to it, rather than count on its pace.
  auto settle_other = [&] {
    auto done = make_shared<promise<void>>();
    auto finished = done->get_future();
    state.postToWorkerForTest(fixture.ids[1], [done] { done->set_value(); });
    finished.wait();
  };
  auto block = [&](bool wait) {
    state.renderBlock(frames, fixture.song, *mixer);
    mixer->encode();
    if (wait) this_thread::sleep_for(chrono::milliseconds(3));
    settle_other();
  };
  for (int i = 0; i < 40; i++) block(true);
  CHECK(state.lateChunks() == 0 && state.lateRecovered() == 0);

  // Held for seven blocks (the FIFO then holds nothing past the block being read), and let go
  // before the eighth is read.
  promise<void> release;
  auto released = release.get_future().share();
  state.postToWorkerForTest(fixture.ids[0], [released] { released.wait(); });
  for (int i = 0; i < 8; i++) block(false);
  release.set_value();
  state.quiesceWorkers();
  block(false);
  auto & late = state.latenessByTrack();
  CHECK(state.lateChunks() == 0);
  CHECK(late.at(fixture.ids[0]).recovered == 1);
  CHECK(late.at(fixture.ids[0]).holes == 0);
  CHECK(late.at(fixture.ids[1]).recovered == 0 && late.at(fixture.ids[1]).holes == 0); // another worker's track
  CHECK(state.lateRecovered() >= 1);

  // Held for several leads: holes, on that track and the one that shares its worker, not the other.
  const auto recovered = state.lateRecovered();
  promise<void> release_again;
  auto released_again = release_again.get_future().share();
  state.postToWorkerForTest(fixture.ids[0], [released_again] { released_again.wait(); });
  for (int i = 0; i < 3 * lead / frames; i++) block(false);
  CHECK(late.at(fixture.ids[0]).holes > 0);
  CHECK(late.at(fixture.ids[1]).holes == 0);
  CHECK(state.lateChunks() == late.at(fixture.ids[0]).holes + late.at(fixture.ids[2]).holes);
  release_again.set_value();
  state.quiesceWorkers();
  CHECK(state.lateRecovered() >= recovered);
}

TEST(a_worker_that_sleeps_is_woken_and_one_that_runs_is_not_signalled_but_still_runs_every_job) {
  RenderWorkers workers(2);
  std::atomic<int> done{0};
  auto wait_for = [&](int count) {
    auto deadline = chrono::steady_clock::now() + chrono::seconds(5);
    while (done.load() < count && chrono::steady_clock::now() < deadline) this_thread::yield();
    return done.load() >= count;
  };
  int posted = 0;
  // One at a time, so the worker parks between jobs: every post must wake it.
  for (int i = 0; i < 3000; i++) {
    CHECK(workers.post(i % 2, [&] { done++; }));
    posted++;
    if (!wait_for(posted)) break;
  }
  CHECK(done.load() == posted);
  // Bursts, with the worker running behind the producer inside each burst: none is lost. A burst is
  // far below the queue's size and is waited for before the next, so a slow worker (a busy machine, a
  // yield that costs a system call) cannot make post() refuse a job.
  for (int burst = 0; burst < 300; burst++) {
    for (int i = 0; i < 40; i++) {
      CHECK(workers.post(i % 2, [&] {
        done++;
        std::this_thread::yield();
      }));
      posted++;
    }
    CHECK(wait_for(posted));
  }
  workers.waitIdle();
  CHECK(done.load() == posted);
  CHECK(workers.overflows() == 0);
}

// ---- The realtime set ----

namespace {
void send(Player & player, PlaybackControlEvent event) { player.handlePlaybackControlEvent(event); }
// Plays ThreeTrackSong buffered with `change(block, state)` run ahead of each block, and unbuffered, and
// says how far the buffered output (a lead late) is from the unbuffered one.
struct SetComparison {
  float worst = 1, loud = 0;
  uint64_t late = 0;
};
template <typename F>
SetComparison compareWithUnbuffered(int workers, F change, int blocks = 500, int lead = 2048) {
  ChannelConfiguration config(48000, 1);
  const int frames = 128;
  ThreeTrackSong fixture;
  auto render = [&](bool buffered, uint64_t * late) {
    auto mixer = createMixer(config, MixerType::AMBISONIC_STEREO);
    SongState state(config);
    state.initialize(fixture.song);
    state.setBuffered(buffered);
    if (buffered) {
      state.setRenderAhead(lead);
      state.setRealtimeHoldFrames(0);
      if (workers) {
        state.setRenderWorkers(workers);
        state.setWorkersLockstep(true);
      }
    }
    state.setIsPlaying(true);
    vector<float> left;
    for (int block = 0; block < blocks; block++) {
      if (buffered) change(block, state, fixture.ids);
      state.renderBlock(frames, fixture.song, *mixer);
      auto out = mixer->encode();
      left.insert(left.end(), out.getChannelData(0), out.getChannelData(0) + frames);
    }
    if (late) *late = state.lateChunks();
    return left;
  };
  SetComparison result;
  auto plain = render(false, nullptr), buffered = render(true, &result.late);
  result.worst = 0;
  const size_t shift = static_cast<size_t>(lead);
  for (size_t i = 0; i + shift < plain.size(); i++) {
    result.worst = max(result.worst, fabsf(plain[i] - buffered[i + shift]));
    result.loud = max(result.loud, fabsf(plain[i]));
  }
  return result;
}
} // namespace

TEST(two_tracks_at_the_playhead_at_once_sound_as_unbuffered_with_and_without_workers) {
  for (int workers : {0, 2}) {
    auto r = compareWithUnbuffered(workers, [](int block, SongState & state, const vector<int> & ids) {
      if (block == 0) state.setRealtimeTracks({ids[0], ids[2]});
    });
    CHECK(r.loud > 0.01f);
    CHECK(r.worst < 1e-6f);
    CHECK(r.late == 0);
  }
}

TEST(a_track_joining_while_another_leaves_sounds_as_unbuffered_in_both_directions) {
  for (int workers : {0, 2}) {
    auto r = compareWithUnbuffered(workers, [](int block, SongState & state, const vector<int> & ids) {
      if (block == 0) state.setRealtimeTracks({ids[0], ids[1]});
      if (block == 100) state.setRealtimeTracks({ids[1], ids[2]});         // ids[0] leaves as ids[2] joins
      if (block == 103) state.setRealtimeTracks({ids[0], ids[2]});         // ids[1] leaves and ids[0] comes back, mid-move
      if (block == 200) state.setRealtimeTracks({});                       // all leave at once
      if (block == 260) state.setRealtimeTracks({ids[0], ids[1], ids[2]}); // all join at once
      if (block == 330) state.setRealtimeTracks({ids[2]});
    });
    CHECK(r.loud > 0.01f);
    CHECK(r.worst < 1e-6f);
    CHECK(r.late == 0);
  }
}

TEST(a_track_no_longer_wanted_stays_for_the_hold_and_while_a_live_voice_sounds) {
  ChannelConfiguration config(48000, 1);
  ThreeTrackSong fixture;
  auto mixer = createMixer(config, MixerType::AMBISONIC_STEREO);
  SongState state(config);
  state.initialize(fixture.song);
  state.setBuffered(true);
  state.setRenderAhead(1024);
  state.setRenderWorkers(2);
  state.setWorkersLockstep(true);
  state.setRealtimeHoldFrames(40 * 128);
  state.setIsPlaying(true);
  auto block = [&](int n = 1) {
    for (int i = 0; i < n; i++) {
      state.renderBlock(128, fixture.song, *mixer);
      mixer->encode();
    }
  };
  const int a = fixture.ids[0], b = fixture.ids[1];
  state.setRealtimeTracks({a, b});
  block(30);
  CHECK(state.runsInCallback(a) && state.runsInCallback(b));

  // `a` is no longer wanted: it stays for the hold, `b` is untouched.
  state.setRealtimeTracks({b});
  block(35);
  CHECK(state.getRealtimeTracks() == vector<int>({a, b}));
  CHECK(state.runsInCallback(a));
  block(10);
  CHECK(state.getRealtimeTracks() == vector<int>({b}));
  CHECK(!state.runsInCallback(a));
  block(20); // and has moved back to its worker
  CHECK(!state.runsInCallback(a));

  // Wanted again inside the hold: it never left.
  state.setRealtimeTracks({a, b});
  block(30);
  state.setRealtimeTracks({b});
  block(20);
  state.setRealtimeTracks({a, b});
  block(60);
  CHECK(state.getRealtimeTracks() == vector<int>({a, b}));

  // A voice a live note started keeps it past the hold, until it has ended.
  auto content = fixture.song.readContent();
  state.onTrack<InstrumentTrackState>(a, &*content->tracks->pool, [&](InstrumentTrackState & track_state, const InstrumentPool * pool) {
    NoteOverride live;
    live.live = true;
    track_state.noteOn(5, *track_state.getInstrumentSource(*pool), content->scalars.tuning, 0.8f, 69, NoteCoordinate(0, 99, 5), live);
  });
  state.setRealtimeTracks({b});
  block(200);
  CHECK(state.getRealtimeTracks() == vector<int>({a, b})); // held by the sounding note
  state.onTrack<InstrumentTrackState>(a, [](InstrumentTrackState & track_state) { track_state.noteOff(5); });
  block(400);
  CHECK(state.getRealtimeTracks() == vector<int>({b}));
  CHECK(state.lateChunks() == 0);
}

// A live note for a track that is not in the set: the note itself is heard a lead late, as any
// buffered track's is, and the track joins, so the next one is not.
TEST(a_live_note_for_a_buffered_track_joins_it_to_the_set_and_the_next_is_not_late) {
  ChannelConfiguration config(48000, 1);
  Controller controller(config);
  controller.setRenderBuffering({2, 1024, 0});
  controller.switchToBuffer(controller.freshBufferName());
  auto buffer_name = controller.getCurrentSongName();
  auto & song = controller.getSong();
  song.addInstrument(make_unique<Oscillator>(WaveformType::SINE));
  int idle = song.addTrack(make_unique<InstrumentTrack>(0)).getInternalId();
  int target = song.addTrack(make_unique<InstrumentTrack>(0)).getInternalId();
  Player player(config, &controller);
  auto mixer = createMixer(config, MixerType::AMBISONIC_STEREO);
  send(player, PlaybackControlEvent(PlaybackControlEvent::SET_REALTIME_TRACK, buffer_name, idle, 1));
  auto * state = player.getLiveStateForTest(buffer_name);
  CHECK(state != nullptr);
  if (!state) return;
  // Player sets buffering up once its loop knows the block size; here it is done by hand.
  state->setBuffered(true);
  state->setRenderAhead(1024);
  state->setRenderWorkers(2);
  state->setWorkersLockstep(true);
  state->setRealtimeTracks({idle});
  auto block = [&] {
    state->renderBlock(128, song, *mixer);
    return peakOf(mixer->encode());
  };
  for (int i = 0; i < 20; i++) block();
  CHECK(state->getRealtimeTracks() == vector<int>({idle}));
  CHECK(!state->runsInCallback(target));

  send(player, PlaybackControlEvent(PlaybackControlEvent::PLAY_NOTE, buffer_name, target, 0, 60, 100));
  CHECK(state->getRealtimeTracks() == vector<int>({idle, target})); // wanted by nobody, held as the fallback
  int first_sound = -1;
  for (int i = 0; i < 24 && first_sound < 0; i++)
    if (block() > 0) first_sound = i;
  CHECK(first_sound >= 1024 / 128 - 1); // a lead late
  CHECK(first_sound <= 1024 / 128 + 1);
  CHECK(state->runsInCallback(target));
  send(player, PlaybackControlEvent(PlaybackControlEvent::STOP_NOTE, buffer_name, target, 0));
  for (int i = 0; i < 400; i++) block();

  // Now at the playhead: the next note sounds in the first block after it arrives.
  send(player, PlaybackControlEvent(PlaybackControlEvent::PLAY_NOTE, buffer_name, target, 0, 64, 100));
  CHECK(block() > 0);
}

// Two live sources playing the one track (two controllers an octave apart, the keyboard and a pad):
// every note sounds in the callback it arrives in, none cuts another.
TEST(notes_from_two_live_sources_on_the_realtime_track_both_sound_in_the_callback_they_arrive_in) {
  ChannelConfiguration config(48000, 1);
  Controller controller(config);
  controller.setRenderBuffering({2, 1024, 0});
  controller.switchToBuffer(controller.freshBufferName());
  auto buffer_name = controller.getCurrentSongName();
  auto & song = controller.getSong();
  song.addInstrument(make_unique<Oscillator>(WaveformType::SINE));
  int selected = song.addTrack(make_unique<InstrumentTrack>(0)).getInternalId();
  song.addTrack(make_unique<InstrumentTrack>(0));
  Player player(config, &controller);
  auto mixer = createMixer(config, MixerType::AMBISONIC_STEREO);
  send(player, PlaybackControlEvent(PlaybackControlEvent::SET_REALTIME_TRACK, buffer_name, selected, 1));
  auto * state = player.getLiveStateForTest(buffer_name);
  CHECK(state != nullptr);
  if (!state) return;
  // Player sets buffering up once its loop knows the block size; here it is done by hand.
  state->setBuffered(true);
  state->setRenderAhead(1024);
  state->setRenderWorkers(2);
  state->setWorkersLockstep(true);
  state->setRealtimeTracks({selected});
  for (int i = 0; i < 20; i++) {
    state->renderBlock(128, song, *mixer);
    mixer->encode();
  }
  CHECK(state->runsInCallback(selected));
  // One source's note, then in the next callback a second source's, an octave up, on its own column.
  send(player, PlaybackControlEvent(PlaybackControlEvent::PLAY_NOTE, buffer_name, selected, 0, 60, 100));
  state->renderBlock(128, song, *mixer);
  CHECK(peakOf(mixer->encode()) > 0);
  send(player, PlaybackControlEvent(PlaybackControlEvent::PLAY_NOTE, buffer_name, selected, 7, 72, 100));
  state->renderBlock(128, song, *mixer);
  mixer->encode();
  unordered_map<int, vector<ActiveVoiceInfo>> voices;
  state->getAllActiveVoices(voices);
  CHECK(voices[selected].size() == 2); // both sounding, the second in the block it arrived in
  // And two notes arriving in the same callback.
  send(player, PlaybackControlEvent(PlaybackControlEvent::PLAY_NOTE, buffer_name, selected, 1, 64, 100));
  send(player, PlaybackControlEvent(PlaybackControlEvent::PLAY_NOTE, buffer_name, selected, 8, 76, 100));
  state->renderBlock(128, song, *mixer);
  mixer->encode();
  voices.clear();
  state->getAllActiveVoices(voices);
  CHECK(voices[selected].size() == 4);
}

// A sample track that monitors the input but is not the selection is in the set, and its input is
// heard in the callback it is read in, not a lead later.
TEST(monitored_input_on_a_track_in_the_set_arrives_in_the_same_callback) {
  for (bool in_set : {false, true}) {
    MonitoredRamp fixture;
    SongState state(fixture.config);
    state.initialize(fixture.song);
    state.setBuffered(true);
    state.setRenderAhead(1024);
    state.setRenderWorkers(2);
    state.setWorkersLockstep(true);
    if (in_set)
      state.setRealtimeTracks({fixture.other_id, fixture.track_id}); // the selection and the monitored track
    else
      state.setRealtimeTracks({fixture.other_id});
    auto heard = fixture.run(state, 200, [](int, SongState &) {});
    // The ramp steps by 1e-5 a sample, scaled by the track's gain: a sample's position in the
    // ramp is its value over the median step. In the set, the block's own input is what sounds.
    vector<float> steps;
    for (size_t i = 100 * 128 + 1; i < heard.size(); i++)
      if (heard[i] > 0 && heard[i - 1] > 0) steps.push_back(heard[i] - heard[i - 1]);
    CHECK(!steps.empty());
    if (steps.empty()) continue;
    nth_element(steps.begin(), steps.begin() + static_cast<long>(steps.size() / 2), steps.end());
    const float unit = steps[steps.size() / 2];
    const size_t at = 150 * 128 + 64;
    const double position = heard[at] / unit; // which input sample is heard here
    const double now = static_cast<double>(at + 1);
    if (in_set)
      CHECK(fabs(position - now) < 3);
    else
      CHECK(now - position > 800); // a lead (1024 frames) behind
  }
}

// What Controller::syncMonitoring() asks the audio thread to render at the playhead.
TEST(the_controller_wants_the_selection_the_armed_track_and_monitored_sample_tracks_at_the_playhead) {
  ChannelConfiguration config(48000, 1);
  Controller controller(config);
  controller.setRenderBuffering({2, 1024, 0});
  controller.switchToBuffer(controller.freshBufferName());
  auto & song = controller.getSong();
  song.addInstrument(make_unique<Oscillator>(WaveformType::SINE));
  int a = song.addTrack(make_unique<InstrumentTrack>(0)).getInternalId();
  int b = song.addTrack(make_unique<InstrumentTrack>(0)).getInternalId();
  int sample = song.addTrack(make_unique<SampleTrack>()).getInternalId();
  int other = song.addTrack(make_unique<InstrumentTrack>(0)).getInternalId();
  auto sorted = [](vector<int> v) {
    sort(v.begin(), v.end());
    return v;
  };

  song.setCurrentTrackId(a);
  CHECK(controller.getRealtimeTrackIds() == vector<int>({a}));
  controller.armTrack(b); // arming selects it; the cursor may then leave
  song.setCurrentTrackId(other);
  CHECK(controller.getRealtimeTrackIds() == sorted({b, other}));
  controller.disarmTrack(b);
  CHECK(controller.getRealtimeTrackIds() == vector<int>({other}));
  // Monitor In on a sample track that is not selected.
  controller.cycleTrackMonitor(sample); // Auto -> In
  CHECK(controller.getRealtimeTrackIds() == sorted({sample, other}));
  controller.cycleTrackMonitor(sample); // In -> Off
  CHECK(controller.getRealtimeTrackIds() == vector<int>({other}));

  // syncMonitoring() sends only what changed.
  auto & queue = controller.getPlaybackEventQueue();
  auto drain = [&] {
    vector<pair<int, int>> sent;
    while (auto event = queue.tryPop())
      if (event->getType() == PlaybackControlEvent::SET_REALTIME_TRACK) sent.push_back({event->getParameter1(), event->getParameter2()});
    return sent;
  };
  drain();
  controller.syncMonitoring();
  CHECK((drain() == vector<pair<int, int>>{{other, 1}}));
  controller.syncMonitoring();
  CHECK(drain().empty());
  song.setCurrentTrackId(a);
  controller.syncMonitoring();
  auto sent = drain();
  sort(sent.begin(), sent.end());
  CHECK((sent == vector<pair<int, int>>{{other, 0}, {a, 1}} || sent == vector<pair<int, int>>{{a, 1}, {other, 0}}));
}

TEST(a_pattern_break_with_a_pitch_slide_running_across_it_carries_the_pitch_through) {
  ChannelConfiguration config(48000, 1);
  const int lead = 2048, frames = 128, blocks = 300;
  ThreeTrackSong fixture;
  auto arrangement = fixture.song.getArrangement();
  arrangement.setCommand(2, fixture.ids[1], Command("YU20"));
  arrangement.setCommand(6, fixture.ids[0], Command("ZB00"));
  auto render = [&](bool buffered, optional<int> realtime) {
    auto mixer = createMixer(config, MixerType::AMBISONIC_STEREO);
    SongState state(config);
    state.initialize(fixture.song);
    state.setBuffered(buffered);
    if (buffered) {
      state.setRenderAhead(lead);
      state.setRealtimeTrack(realtime);
      state.setRenderWorkers(2);
      state.setWorkersLockstep(true);
    }
    state.setIsPlaying(true);
    vector<float> left;
    for (int block = 0; block < blocks; block++) {
      state.renderBlock(frames, fixture.song, *mixer);
      auto out = mixer->encode();
      left.insert(left.end(), out.getChannelData(0), out.getChannelData(0) + frames);
    }
    return left;
  };
  auto plain = render(false, nullopt);
  for (auto realtime : {optional<int>(), optional<int>(fixture.ids[0])}) {
    auto buffered = render(true, realtime);
    float worst = 0;
    for (size_t i = 0; i + lead < plain.size(); i++) worst = max(worst, fabsf(plain[i] - buffered[i + lead]));
    CHECK(worst < 1e-6f);
  }
}

// A track's own pitch slide (0Uxx) running into a pattern break, and one just after it, on the
// track the callback renders at the playhead: the break reaches that track when it is heard, so a
// slide queued for the lead before it is not dropped, nor one the new bar queues.
TEST(a_track_slide_into_and_out_of_a_pattern_break_is_heard_whole_on_the_realtime_track) {
  ChannelConfiguration config(48000, 1);
  const int frames = 128, blocks = 400;
  ThreeTrackSong fixture;
  auto arrangement = fixture.song.getArrangement();
  arrangement.setCommand(6, fixture.ids[0], Command("0UFF"));
  arrangement.setCommand(6, fixture.ids[1], Command("ZB00"));
  arrangement.setCommand(16, fixture.ids[0], Command("0DFF"));
  for (int lead : {2048, 8192}) {
    auto render = [&](bool buffered, optional<int> realtime, bool workers) {
      auto mixer = createMixer(config, MixerType::AMBISONIC_STEREO);
      SongState state(config);
      state.initialize(fixture.song);
      state.setBuffered(buffered);
      if (buffered) {
        state.setRenderAhead(lead);
        state.setRealtimeTrack(realtime);
        if (workers) {
          state.setRenderWorkers(2);
          state.setWorkersLockstep(true);
        }
      }
      state.setIsPlaying(true);
      vector<float> left;
      for (int block = 0; block < blocks; block++) {
        state.renderBlock(frames, fixture.song, *mixer);
        auto out = mixer->encode();
        left.insert(left.end(), out.getChannelData(0), out.getChannelData(0) + frames);
      }
      return left;
    };
    auto plain = render(false, nullopt, false);
    for (auto realtime : {optional<int>(), optional<int>(fixture.ids[0])}) {
      for (bool workers : {false, true}) {
        auto buffered = render(true, realtime, workers);
        float worst = 0, loud = 0;
        for (size_t i = 0; i + static_cast<size_t>(lead) < plain.size(); i++) {
          worst = max(worst, fabsf(plain[i] - buffered[i + static_cast<size_t>(lead)]));
          loud = max(loud, fabsf(plain[i]));
        }
        CHECK(loud > 0.01f);
        CHECK(worst < 1e-6f);
      }
    }
  }
}

// After a seek while playing, the new position's first row is heard on the realtime track as it
// is written: the seek's own changes reach that track a lead later, and must not drop what the
// sequencer queued for the new position in that lead (its pitch slide here).
TEST(a_slide_on_the_first_row_after_a_seek_is_heard_on_the_realtime_track) {
  ChannelConfiguration config(48000, 1);
  const int lead = 2048, frames = 128, seek_block = 100, blocks = 300;
  auto render = [&](bool with_slide) {
    ThreeTrackSong fixture;
    if (with_slide) fixture.song.getArrangement().setCommand(20, fixture.ids[0], Command("0UFF"));
    auto mixer = createMixer(config, MixerType::AMBISONIC_STEREO);
    SongState state(config);
    state.initialize(fixture.song);
    state.setBuffered(true);
    state.setRenderAhead(lead);
    state.setRealtimeTrack(fixture.ids[0]);
    state.setIsPlaying(true);
    vector<float> left;
    for (int block = 0; block < blocks; block++) {
      if (block == seek_block) state.setPosition(20); // a row not played before the seek
      state.renderBlock(frames, fixture.song, *mixer);
      auto out = mixer->encode();
      left.insert(left.end(), out.getChannelData(0), out.getChannelData(0) + frames);
    }
    return left;
  };
  auto plain = render(false), slid = render(true);
  // Nothing differs before the new position is heard; within its first row the slide shows.
  const size_t heard = static_cast<size_t>(seek_block * frames + lead);
  float before = 0;
  for (size_t i = 0; i < heard; i++) before = max(before, fabsf(plain[i] - slid[i]));
  CHECK(before == 0.0f);
  const size_t from = heard, to = from + 4096;
  float effect = 0;
  for (size_t i = from; i < to; i++) effect = max(effect, fabsf(plain[i] - slid[i]));
  CHECK(effect > 0.01f);
}

TEST(a_threshold_armed_tracks_monitored_input_is_live_when_it_is_the_selection) {
  ChannelConfiguration config(48000, 1);
  Controller controller(config);
  controller.setRenderBuffering({2, 2048});
  controller.switchToBuffer(controller.freshBufferName());
  auto & song = controller.getSong();
  song.addInstrument(make_unique<Oscillator>(WaveformType::SINE));
  auto note_id = song.addTrack(make_unique<InstrumentTrack>(0)).getInternalId();
  auto sample_id = song.addTrack(make_unique<SampleTrack>()).getInternalId();
  song.setCurrentTrackId(note_id);
  controller.armThresholdRecording(sample_id);
  song.setCurrentTrackId(note_id); // refused: pinned
  CHECK(controller.isMonitoring(sample_id));
  CHECK(controller.getLiveTrackId() == sample_id);

  ChannelConfiguration state_config(48000, 1);
  SongState state(state_config);
  state.initialize(song);
  state.setBuffered(true);
  state.setRenderAhead(2048);
  state.setRenderWorkers(2);
  state.setRealtimeTrack(controller.getLiveTrackId());
  CHECK(state.runsInCallback(sample_id));
  CHECK(!state.runsInCallback(note_id));
  controller.disarmThresholdRecording();
}

TEST(a_job_dropped_for_want_of_room_does_not_lose_its_song_wide_changes) {
  ChannelConfiguration config(48000, 1);
  ThreeTrackSong fixture;
  auto mixer = createMixer(config, MixerType::AMBISONIC_STEREO);
  SongState state(config);
  state.initialize(fixture.song);
  state.setBuffered(true);
  state.setRenderAhead(1024);
  state.setRealtimeTrack(fixture.ids[1]);
  state.setRenderWorkers(2);
  state.setIsPlaying(true);
  auto block = [&] {
    state.renderBlock(128, fixture.song, *mixer);
    mixer->encode();
  };
  for (int i = 0; i < 30; i++) block();
  // The worker that renders ids[0] (and ids[2]) is held and its queue filled.
  promise<void> release;
  auto released = release.get_future().share();
  CHECK(state.postToWorkerForTest(fixture.ids[0], [released] { released.wait(); }));
  int filled = 0;
  while (state.postToWorkerForTest(fixture.ids[0], [] {})) filled++;
  CHECK(filled > 100);
  mutex lock;
  set<const RenderContext *> reached;
  state.globalOpForTest([&](RenderContext & context) {
    lock_guard<mutex> guard(lock);
    reached.insert(&context);
  });
  block(); // the jobs of ids[0] and ids[2] find no room
  CHECK(state.workerOverflows() > 0);
  release.set_value();
  state.quiesceWorkers();
  for (int i = 0; i < 4; i++) block(); // the next jobs bring what was dropped
  state.quiesceWorkers();
  // The reference context and the renderer's own for each of the two tracks the workers render (the
  // third is rendered by the callback, which has the change at once as well).
  CHECK(reached.size() == 4);
}

// The same, but the track whose job was dropped becomes the realtime one before a worker renders
// it again: the callback, now its renderer, applies what the dropped job carried.
TEST(a_dropped_jobs_song_wide_changes_reach_a_track_that_becomes_realtime_before_its_next_job) {
  ChannelConfiguration config(48000, 1);
  ThreeTrackSong fixture;
  auto mixer = createMixer(config, MixerType::AMBISONIC_STEREO);
  SongState state(config);
  state.initialize(fixture.song);
  state.setBuffered(true);
  state.setRenderAhead(1024);
  state.setRealtimeTrack(fixture.ids[1]);
  state.setRenderWorkers(2);
  state.setIsPlaying(true);
  auto block = [&] {
    state.renderBlock(128, fixture.song, *mixer);
    mixer->encode();
  };
  for (int i = 0; i < 30; i++) block();
  promise<void> release;
  auto released = release.get_future().share();
  CHECK(state.postToWorkerForTest(fixture.ids[0], [released] { released.wait(); }));
  while (state.postToWorkerForTest(fixture.ids[0], [] {})) {
  }
  mutex lock;
  set<const RenderContext *> reached;
  state.globalOpForTest([&](RenderContext & context) {
    lock_guard<mutex> guard(lock);
    reached.insert(&context);
  });
  block(); // the jobs of ids[0] and ids[2] find no room
  CHECK(state.workerOverflows() > 0);
  state.setRealtimeTrack(fixture.ids[0]); // before any job of ids[0] runs again
  release.set_value();
  state.quiesceWorkers(); // the queue is empty again, so the next jobs are not dropped on a slow machine
  for (int i = 0; i < 40; i++) block(); // a lead and more: ids[0] is rendered by the callback
  state.quiesceWorkers();
  // The reference context and the renderers' own of all three tracks.
  CHECK(reached.size() == 4);
}

TEST(a_track_made_realtime_while_its_worker_is_held_past_the_lead_loses_and_repeats_no_event) {
  ChannelConfiguration config(48000, 1);
  Song song;
  song.addInstrument(make_unique<Oscillator>(WaveformType::SINE));
  const int id = song.addTrack(make_unique<InstrumentTrack>(0)).getInternalId();
  auto arrangement = song.getArrangement();
  for (int row = 2; row < 40; row += 2) arrangement.setNote(row, id, 0, Note(48 + row % 12, 100));
  const int frames = 128;
  auto render = [&](bool held) {
    auto mixer = createMixer(config, MixerType::AMBISONIC_STEREO);
    SongState state(config);
    state.initialize(song);
    state.setBuffered(true);
    state.setRenderAhead(1024);
    state.setRenderWorkers(1);
    state.setIsPlaying(true);
    vector<float> left;
    auto block = [&] {
      state.renderBlock(frames, song, *mixer);
      auto out = mixer->encode();
      left.insert(left.end(), out.getChannelData(0), out.getChannelData(0) + frames);
      this_thread::sleep_for(chrono::milliseconds(2));
    };
    for (int i = 0; i < 20; i++) block();
    promise<void> release;
    auto released = release.get_future().share();
    if (held) state.postToWorkerForTest(id, [released] { released.wait(); });
    block(); // the next job queues behind the held one
    state.setRealtimeTrack(id);
    for (int i = 0; i < 300; i++) block();
    release.set_value();
    for (int i = 0; i < 600; i++) block();
    return make_pair(left, state.lateHandovers());
  };
  auto [steady, steady_late] = render(false);
  auto [late, late_count] = render(true);
  CHECK(steady_late == 0);
  CHECK(late_count > 0);
  // The track is silent while its worker holds it up, is never louder than in time (an event played twice
  // would stack on itself) and is back in time with the song once the backlog has played out.
  float loudest = 0, loudest_late = 0;
  for (size_t i = 0; i < steady.size(); i++) {
    loudest = max(loudest, fabsf(steady[i]));
    loudest_late = max(loudest_late, fabsf(late[i]));
  }
  CHECK(loudest > 0.1f);
  CHECK(loudest_late <= loudest * 1.01f);
  const size_t settled = static_cast<size_t>(frames) * 520;
  float worst = 0;
  for (size_t i = settled; i < steady.size(); i++) worst = max(worst, fabsf(steady[i] - late[i]));
  CHECK(worst < 1e-6f);
}

// A block that xruns while a callback is slow says so; input overruns alone say nothing.
TEST(callback_stats_describes_a_playback_xrun) {
  CallbackStats stats;
  stats.setPeriod(0.005);
  stats.setRingTime(0.010);
  auto block = [&](uint64_t xruns, uint64_t capture_overruns) {
    stats.begin();
    std::this_thread::sleep_for(std::chrono::milliseconds(20)); // wall time with no CPU use
    stats.writeBegin();
    stats.writeEnd();
    stats.end(xruns, capture_overruns);
  };
  block(0, 0);
  CHECK(!stats.playbackXrunThisBlock());
  block(1, 1); // the device counted an input overrun only
  CHECK(!stats.playbackXrunThisBlock());
  block(2, 1);
  CHECK(stats.playbackXrunThisBlock());
  auto text = stats.describeXrun();
  CHECK(text.find("Cause:") != std::string::npos);
  CHECK(stats.describeXrun().empty()); // a burst is one report
}

// ---- Scheduling ----

TEST(a_worker_is_scheduled_below_what_the_audio_thread_actually_holds) {
  using Kind = SchedulingGrant::Kind;
  const SchedulingGrant none;
  CHECK(workerGrantBelow(none) == none); // a refused callback leaves the workers ordinary
  CHECK((workerGrantBelow({Kind::FIFO, 70}) == SchedulingGrant{Kind::FIFO, 60}));
  CHECK((workerGrantBelow({Kind::FIFO, 50}) == SchedulingGrant{Kind::FIFO, 49})); // not 60, which would outrank it
  CHECK((workerGrantBelow({Kind::FIFO, 2}) == SchedulingGrant{Kind::FIFO, 1}));
  CHECK((workerGrantBelow({Kind::FIFO, 1}) == SchedulingGrant{Kind::NICE, RenderWorkerPriority::kWorkerNice}));
  CHECK((workerGrantBelow({Kind::NICE, -10}) == SchedulingGrant{Kind::NICE, -5}));
  CHECK((workerGrantBelow({Kind::NICE, -3}) == none));
  // Never level with or above the audio thread, whatever it holds.
  for (int p = 1; p <= 99; p++) {
    auto w = workerGrantBelow({Kind::FIFO, p});
    CHECK(w.kind != Kind::FIFO || w.value < p);
  }
}

// The real thing, on whatever the machine grants: the worker's grant is derived from the audio thread's own.
TEST(a_worker_started_after_the_audio_thread_reports_a_grant_below_it) {
  SchedulingGrant audio_held, worker_held;
  std::string worker_text;
  std::thread audio([&] {
    AudioThreadPriority priority;
    audio_held = priority.grant();
    CHECK(audioThreadGrant() == audio_held);
    std::thread worker([&] {
      RenderWorkerPriority worker_priority;
      worker_held = worker_priority.grant();
      worker_text = worker_priority.describe();
    });
    worker.join();
  });
  audio.join();
  using Kind = SchedulingGrant::Kind;
  CHECK(audioThreadGrant().kind == Kind::ORDINARY); // dropped with the thread's priority object
  if (audio_held.kind == Kind::ORDINARY) CHECK(worker_held.kind == Kind::ORDINARY);
  if (audio_held.kind == Kind::FIFO) CHECK(worker_held.kind != Kind::FIFO || worker_held.value < audio_held.value);
  if (audio_held.kind == Kind::NICE) CHECK(worker_held.kind != Kind::FIFO && (worker_held.kind == Kind::ORDINARY || worker_held.value > audio_held.value));
#ifndef _WIN32 // Windows has no worker class, so its worker text names no audio grant
  CHECK(worker_text.find("audio thread: " + describeGrant(audio_held)) != std::string::npos);
#endif
}

// ---- ALSA playback writing: partial writes, no room, underruns and suspends, against a fake PCM ----

#include "../src/audio/PlaybackWriter.h"

namespace {
// Takes at most `room` frames per call, then answers `then`; records everything it took.
struct FakePcm : PcmSink {
  std::vector<float> taken;
  std::vector<long> script; // answers to the next writes: >=0 caps the frames taken, <0 is an error
  int recoveries = 0;
  int recover_answer = 0;
  size_t channels = 2;
  long write(const float * data, size_t frames) override {
    long a = static_cast<long>(frames);
    if (!script.empty()) {
      long s = script.front();
      script.erase(script.begin());
      if (s < 0) return s;
      a = std::min(a, s);
    }
    taken.insert(taken.end(), data, data + static_cast<size_t>(a) * channels);
    return a;
  }
  int recover(int) override {
    recoveries++;
    return recover_answer;
  }
};

AudioBuffer ramp(int frames) {
  AudioBuffer b(static_cast<short>(2), frames);
  for (int i = 0; i < frames; i++) {
    b.getChannelData(0)[i] = static_cast<float>(i);
    b.getChannelData(1)[i] = static_cast<float>(-i);
  }
  return b;
}
} // namespace

TEST(a_partial_playback_write_keeps_the_rest_and_loses_no_frame) {
  FakePcm pcm;
  pcm.script = {40, 0, 30};
  PlaybackWriter w;
  auto r = w.submit(ramp(128), pcm);
  CHECK(r.stalled);
  CHECK(w.pending());
  CHECK(w.pendingFrames() == 88);
  r = w.flush(pcm); // 30, then the rest
  CHECK(!w.pending());
  CHECK(pcm.taken.size() == 256);
  for (size_t i = 0; i < 128; i++) {
    CHECK(pcm.taken[i * 2] == static_cast<float>(i));
    CHECK(pcm.taken[i * 2 + 1] == -static_cast<float>(i));
  }
}

TEST(playback_eagain_stalls_without_recovering_or_dropping) {
  FakePcm pcm;
  pcm.script = {-EAGAIN};
  PlaybackWriter w;
  auto r = w.submit(ramp(64), pcm);
  CHECK(r.stalled && r.error == 0 && r.underruns == 0);
  CHECK(pcm.recoveries == 0);
  CHECK(w.pendingFrames() == 64);
}

TEST(a_playback_underrun_is_counted_once_and_the_same_block_goes_on) {
  FakePcm pcm;
  pcm.script = {-EPIPE};
  PlaybackWriter w;
  auto r = w.submit(ramp(64), pcm);
  CHECK(r.underruns == 1 && pcm.recoveries == 1 && !r.stalled);
  CHECK(!w.pending() && pcm.taken.size() == 128);
}

TEST(a_suspended_playback_device_never_blocks_the_writer) {
  FakePcm pcm;
  pcm.script = {-kDeviceSuspended};
  pcm.recover_answer = -EAGAIN;
  PlaybackWriter w;
  auto r = w.submit(ramp(64), pcm);
  CHECK(r.stalled && r.suspends == 1 && r.error == 0);
  CHECK(w.pendingFrames() == 64);
  pcm.recover_answer = 0;
  pcm.script = {-kDeviceSuspended};
  r = w.flush(pcm);
  CHECK(!w.pending());
}

TEST(a_playback_error_drops_the_block_and_reports_it) {
  FakePcm pcm;
  pcm.script = {-ENODEV};
  PlaybackWriter w;
  auto r = w.submit(ramp(64), pcm);
  CHECK(r.error == -ENODEV && !w.pending());
  FakePcm bad;
  bad.script = {-EPIPE};
  bad.recover_answer = -EIO;
  r = w.submit(ramp(64), bad);
  CHECK(r.error == -EIO && !w.pending());
}

TEST(a_repeating_underrun_gives_the_block_back_after_a_bounded_number_of_recoveries) {
  FakePcm pcm;
  pcm.script = {-EPIPE, -EPIPE, -EPIPE, -EPIPE, -EPIPE};
  PlaybackWriter w;
  auto r = w.submit(ramp(64), pcm);
  CHECK(r.stalled);
  CHECK(pcm.recoveries <= PlaybackWriter::kMaxRecoveries);
}

TEST(playback_poll_events_are_classified) {
  CHECK(classifyPlaybackRevents(0) == PcmReadiness::NOT_READY);
  CHECK(classifyPlaybackRevents(0x004) == PcmReadiness::WRITABLE);
  CHECK(classifyPlaybackRevents(0x004 | 0x008) == PcmReadiness::BROKEN);
  CHECK(classifyPlaybackRevents(0x010) == PcmReadiness::BROKEN);
  CHECK(classifyPlaybackRevents(0x020) == PcmReadiness::BROKEN);
}

// ---- Worker waits never reach the audio thread ----

#include "../src/util/Retire.h"

namespace {
double msSince(std::chrono::steady_clock::time_point t) {
  return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count();
}

struct HeldWorker {
  std::promise<void> release;
  std::shared_future<void> released = release.get_future().share();
  void hold(SongState & state, int track) {
    state.postToWorkerForTest(track, [r = released] { r.wait(); });
    // Jobs behind the held one, as the next blocks' would be.
    for (int i = 0; i < 3; i++) state.postToWorkerForTest(track, [] {});
  }
};
} // namespace

TEST(a_track_added_while_a_worker_is_held_does_not_make_the_audio_thread_wait) {
  ChannelConfiguration config(48000, 1);
  ThreeTrackSong fixture;
  const int frames = 128;
  auto mixer = createMixer(config, MixerType::AMBISONIC_STEREO);
  SongState state(config);
  state.initialize(fixture.song);
  state.setBuffered(true);
  state.setRenderAhead(1024);
  state.setRenderWorkers(1);
  state.setIsPlaying(true);
  auto block = [&] {
    auto began = std::chrono::steady_clock::now();
    state.renderBlock(frames, fixture.song, *mixer);
    mixer->encode();
    return msSince(began);
  };
  for (int i = 0; i < 40; i++) {
    block();
    this_thread::sleep_for(chrono::milliseconds(3));
  }
  HeldWorker held;
  held.hold(state, fixture.ids[0]);
  fixture.song.addTrack(make_unique<InstrumentTrack>(0)); // a structure change while the worker is held
  double worst = 0;
  for (int i = 0; i < 6; i++) worst = std::max(worst, block());
  CHECK(worst < 15.0); // the held job lasts until released below
  held.release.set_value();
  state.quiesceWorkers();
}

TEST(clearing_a_track_retires_its_state_until_the_worker_has_finished_with_it) {
  ChannelConfiguration config(48000, 1);
  ThreeTrackSong fixture;
  const int frames = 128;
  auto mixer = createMixer(config, MixerType::AMBISONIC_STEREO);
  SongState state(config);
  state.initialize(fixture.song);
  state.setBuffered(true);
  state.setRenderAhead(1024);
  state.setRenderWorkers(1);
  state.setIsPlaying(true);
  for (int i = 0; i < 40; i++) {
    state.renderBlock(frames, fixture.song, *mixer);
    mixer->encode();
    this_thread::sleep_for(chrono::milliseconds(3));
  }
  retire::drain();
  HeldWorker held;
  held.hold(state, fixture.ids[0]);
  for (int i = 0; i < 2; i++) { // the track's own jobs now queue behind the held one
    state.renderBlock(frames, fixture.song, *mixer);
    mixer->encode();
  }
  auto began = std::chrono::steady_clock::now();
  state.retireTrackState(fixture.ids[0]);
  for (int i = 0; i < 4; i++) {
    state.renderBlock(frames, fixture.song, *mixer);
    mixer->encode();
  }
  CHECK(msSince(began) < 15.0);
  CHECK(retire::pending() == 1); // still being rendered: not destroyed
  held.release.set_value();
  retire::drain();
  CHECK(retire::pending() == 0);
  // The track has a fresh state and sounds again.
  for (int i = 0; i < 60; i++) {
    state.renderBlock(frames, fixture.song, *mixer);
    mixer->encode();
    this_thread::sleep_for(chrono::milliseconds(3));
  }
  CHECK(state.getChildByInternalId(fixture.ids[0]) != nullptr);
  state.quiesceWorkers();
}

TEST(a_retired_track_fifo_does_not_block_jobs_behind_its_backlog) {
  ChannelConfiguration config(48000, 1);
  Song song;
  auto id = song.addTrack(make_unique<InstrumentTrack>(0)).getInternalId();
  auto mixer = createMixer(config, MixerType::AMBISONIC_STEREO);
  SongState state(config);
  state.initialize(song);
  state.setBuffered(true);
  state.setRenderAhead(1024);
  state.setRenderWorkers(1);
  state.setIsPlaying(true);

  HeldWorker held;
  held.hold(state, id);
  state.renderBlock(128, song, *mixer);
  const auto capacity = state.fifoCapacityForTest(id);
  CHECK(capacity > 0);
  for (size_t i = 0; i <= capacity; ++i) state.renderBlock(128, song, *mixer);
  state.retireTrackState(id);

  std::promise<void> marker;
  auto reached = marker.get_future();
  CHECK(state.postToWorkerForTest(id, [&] { marker.set_value(); }));
  held.release.set_value();
  CHECK(reached.wait_for(std::chrono::seconds(2)) == std::future_status::ready);
  state.quiesceWorkers();
  retire::drain();
}

TEST(a_state_handed_to_retire_is_destroyed_elsewhere_even_with_a_held_worker) {
  ChannelConfiguration config(48000, 1);
  ThreeTrackSong fixture;
  auto state = make_unique<SongState>(config);
  state->initialize(fixture.song);
  state->setBuffered(true);
  state->setRenderAhead(1024);
  state->setRenderWorkers(2);
  HeldWorker held;
  held.hold(*state, fixture.ids[0]);
  auto began = std::chrono::steady_clock::now();
  retire::later(std::move(state));
  CHECK(msSince(began) < 5.0); // destroying it here would join the held worker
  CHECK(retire::pending() >= 1);
  held.release.set_value();
  retire::drain();
  CHECK(retire::pending() == 0);
}

// ---- Bounded control work before a block ----

#include "../src/audio/NullAudio.h"

TEST(an_event_for_a_buffer_still_being_built_waits_with_those_behind_it_and_then_runs_in_order) {
  ChannelConfiguration config(48000, 1);
  Controller controller(config);
  controller.switchToBuffer(controller.freshBufferName());
  auto buffer = controller.getCurrentSongName();
  auto & song = controller.getSong();
  song.addInstrument(make_unique<Oscillator>(WaveformType::SINE));
  int id = song.addTrack(make_unique<InstrumentTrack>(0)).getInternalId();
  Notifier wake;
  Player player(config, &controller);
  player.prepareStatesOffThreadForTest(wake, 60);
  auto began = std::chrono::steady_clock::now();
  player.queueEventForTest(make_unique<PlaybackControlEvent>(PlaybackControlEvent::PLAY_NOTE, buffer, id, 0, 60, 100));
  player.queueEventForTest(make_unique<PlaybackControlEvent>(PlaybackControlEvent::SET_POSITION, buffer, 24));
  player.queueEventForTest(make_unique<PlaybackControlEvent>(PlaybackControlEvent::STOP_NOTE, buffer, id, 0));
  CHECK(msSince(began) < 30.0); // the caller did not build the state
  CHECK(player.deferredEventsForTest() == 3);
  CHECK(player.getLiveStateForTest(buffer) == nullptr);
  // Events that come while it waits go behind them.
  player.queueEventForTest(make_unique<PlaybackControlEvent>(PlaybackControlEvent::SET_POSITION, buffer, 40));
  CHECK(player.deferredEventsForTest() == 4);
  CHECK(wake.wait(2000)); // raised by the thread that built it
  int events_left = 2;
  player.processDeferredForTest([&] { return events_left-- <= 0; });
  CHECK(player.deferredEventsForTest() == 2);
  player.processDeferredForTest();
  CHECK(player.deferredEventsForTest() == 0);
  auto * state = player.getLiveStateForTest(buffer);
  CHECK(state != nullptr);
  if (state) CHECK(state->getAbsolutePosition() == 40); // the last one won
}

TEST(scene_launches_are_invisible_until_the_whole_batch_is_ready) {
  ChannelConfiguration config(48000, 1);
  Controller controller(config);
  controller.switchToBuffer(controller.freshBufferName());
  const auto buffer = controller.getCurrentSongName();
  auto & song = controller.getSong();
  const int left = song.addTrack(make_unique<InstrumentTrack>(0)).getInternalId();
  const int right = song.addTrack(make_unique<InstrumentTrack>(0)).getInternalId();
  Player player(config, &controller);
  auto send = [&](PlaybackControlEvent::Type type, int track = 0, int target = 0, int seq = 0) {
    player.queueEventForTest(make_unique<PlaybackControlEvent>(type, buffer, track, target, seq));
  };
  send(PlaybackControlEvent::QUEUE_LAUNCH, left, 1, 1);
  send(PlaybackControlEvent::BATCH_BEGIN);
  send(PlaybackControlEvent::QUEUE_LAUNCH, left, 2, 2);
  const auto * state = player.getLiveStateForTest(buffer);
  CHECK(state != nullptr);
  if (!state) return;
  CHECK(state->getLiveTracks().at(left).queued == 1);
  send(PlaybackControlEvent::QUEUE_LAUNCH, right, 2, 3);
  CHECK(!state->getLiveTracks().count(right));
  send(PlaybackControlEvent::BATCH_END);
  CHECK(state->getLiveTracks().at(left).queued == 2);
  CHECK(state->getLiveTracks().at(right).queued == 2);
}

TEST(blocks_keep_flowing_while_a_buffers_state_is_built_for_its_first_note) {
  ChannelConfiguration config(48000, 1);
  Controller controller(config);
  controller.switchToBuffer(controller.freshBufferName());
  auto buffer = controller.getCurrentSongName();
  auto & song = controller.getSong();
  song.addInstrument(make_unique<Oscillator>(WaveformType::SINE));
  int id = song.addTrack(make_unique<InstrumentTrack>(0)).getInternalId();
  NullAudio audio(48000, 2, 128);
  Player player(controller.getChannelConfiguration(), &controller);
  player.setPrepareDelayForTest(150);
  std::thread audio_thread([&] { player.play(audio); });
  auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
  while (audio.blocksPlayed() < 20 && std::chrono::steady_clock::now() < deadline) std::this_thread::sleep_for(std::chrono::milliseconds(2));
  controller.getPlaybackEventQueue().push(make_unique<PlaybackControlEvent>(PlaybackControlEvent::PLAY_NOTE, buffer, id, 0, 60, 100));
  // Building in the loop would stop the blocks for the whole 150 ms delay; a
  // loaded machine only delays them, so look at the longest gap, not a count.
  using Clock = std::chrono::steady_clock;
  auto last_block = audio.blocksPlayed();
  auto last_progress = Clock::now();
  auto longest_gap = Clock::duration::zero();
  for (auto end = last_progress + std::chrono::milliseconds(150); Clock::now() < end;) {
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
    auto now = Clock::now();
    if (audio.blocksPlayed() != last_block) {
      last_block = audio.blocksPlayed();
      longest_gap = std::max(longest_gap, now - last_progress);
      last_progress = now;
    }
  }
  longest_gap = std::max(longest_gap, Clock::now() - last_progress);
  CHECK(longest_gap < std::chrono::milliseconds(100));
  controller.getPlaybackEventQueue().push(make_unique<PlaybackControlEvent>(PlaybackControlEvent::TERMINATE));
  audio_thread.join();
}

TEST(an_xrun_report_tells_control_work_and_the_device_from_a_late_wakeup) {
  CallbackStats stats;
  stats.setPeriod(0.005);
  stats.setRingTime(0.010);
  auto block = [&](uint64_t xruns, int64_t control_ns, int write_ms) {
    stats.noteControl(control_ns);
    stats.begin();
    stats.writeBegin();
    std::this_thread::sleep_for(std::chrono::milliseconds(write_ms));
    stats.writeEnd();
    stats.end(xruns, 0);
  };
  block(0, 0, 0);
  std::this_thread::sleep_for(std::chrono::milliseconds(30)); // the loop was away from its callback
  block(1, 28000000, 0);
  CHECK(stats.playbackXrunThisBlock());
  CHECK(stats.describeXrun().find("control work") != std::string::npos);
  auto summary = stats.summary();
  CHECK(summary.control_max_ms > 20.0);
  CHECK(CallbackStats::format(summary).find("control_max_ms=") != std::string::npos);
  stats.setPeriod(0.005);
  std::this_thread::sleep_for(std::chrono::milliseconds(2100)); // past the report's quiet time
  block(1, 0, 25);
  block(2, 0, 25);
  CHECK(stats.describeXrun().find("the device took long") != std::string::npos);
  CHECK(stats.summary().write_max_ms > 20.0);
}

TEST(blocks_keep_flowing_while_the_mixer_is_replaced) {
  ChannelConfiguration config(48000, 1);
  Controller controller(config);
  NullAudio audio(48000, 2, 128);
  Player player(controller.getChannelConfiguration(), &controller);
  std::thread audio_thread([&] { player.play(audio); });
  auto & queue = controller.getPlaybackEventQueue();
  auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
  while (audio.blocksPlayed() < 20 && std::chrono::steady_clock::now() < deadline) std::this_thread::sleep_for(std::chrono::milliseconds(2));
  const auto before = audio.blocksPlayed();
  for (int i = 0; i < 10; i++) {
    queue.push(make_unique<PlaybackControlEvent>(PlaybackControlEvent::MIXER_CHANGED));
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  CHECK(audio.blocksPlayed() >= before + 20);
  queue.push(make_unique<PlaybackControlEvent>(PlaybackControlEvent::TERMINATE));
  audio_thread.join();
}

// --- Restructuring the track tree while it plays ---

namespace {
struct PlayingSong {
  ChannelConfiguration config{48000, 1};
  ThreeTrackSong fixture;
  std::unique_ptr<Mixer> mixer = createMixer(config, MixerType::AMBISONIC_STEREO);
  SongState state{config};
  explicit PlayingSong(bool buffered) {
    // Only the first track is heard.
    for (int i = 1; i < 3; i++) fixture.song.editTrack(fixture.ids[static_cast<size_t>(i)], [](Track & track) { static_cast<LeafTrack &>(track).setMuted(true); });
    state.initialize(fixture.song);
    state.setBuffered(buffered);
    if (buffered) state.setRenderAhead(1024);
    state.setIsPlaying(true);
  }
  // The loudest sample of the last three quarters of `blocks`.
  float run(int blocks) {
    float peak = 0;
    for (int i = 0; i < blocks; i++) {
      state.renderBlock(128, fixture.song, *mixer);
      auto out = mixer->encode();
      for (int j = 0; j < 128; j++) {
        CHECK(!std::isnan(out.getChannelData(0)[j]));
        if (i >= blocks / 4) peak = max(peak, fabsf(out.getChannelData(0)[j]));
      }
    }
    return peak;
  }
};
} // namespace

TEST(a_track_wrapped_moved_and_unwrapped_while_playing_keeps_sounding) {
  for (bool buffered : {false, true}) {
    PlayingSong playing(buffered);
    auto & song = playing.fixture.song;
    auto id = playing.fixture.ids[0];
    CHECK(playing.run(150) > 0.001f);
    auto effect = song.wrapTrack(id, makeEffect(effectRegistry()[0]));
    CHECK(playing.run(150) > 0.001f);
    // One state for the track, inside the effect's: a stale one would sound beside it.
    CHECK(playing.state.getChildren().size() == 3);
    CHECK(playing.state.getChildByInternalId(effect)->getChildByInternalId(id) != nullptr);
    CHECK(song.reparentTrack(playing.fixture.ids[1], effect, 0));
    CHECK(playing.run(150) > 0.001f);
    CHECK(playing.state.getChildren().size() == 2);
    CHECK(song.unwrapTrack(effect));
    CHECK(playing.run(150) > 0.001f);
    CHECK(playing.state.getChildren().size() == 3);
    CHECK(playing.state.getChildByInternalId(effect) == nullptr);
    CHECK(song.undo());
    CHECK(playing.run(150) > 0.001f);
    CHECK(playing.state.getChildByInternalId(effect) != nullptr);
  }
}

TEST(every_effect_offered_for_a_track_lets_it_be_heard) {
  for (auto & descriptor : effectRegistry()) {
    PlayingSong playing(false);
    auto dry = playing.run(150);
    playing.fixture.song.wrapTrack(playing.fixture.ids[0], makeEffect(descriptor));
    auto wet = playing.run(150);
    CHECK(wet > dry * 0.05f);
    CHECK(wet < dry * 8.0f);
  }
}

TEST(a_playing_track_follows_its_instrument_when_the_pool_is_reordered) {
  PlayingSong playing(false);
  auto & song = playing.fixture.song;
  song.addInstrument(make_unique<Oscillator>(WaveformType::SINE));
  playing.run(50);
  auto instrument_id = [&] { return dynamic_cast<InstrumentTrackState &>(*playing.state.getChildByInternalId(playing.fixture.ids[0])).getInstrumentId(); };
  CHECK(instrument_id() == 0);
  CHECK(song.moveInstrument(0, 1));
  playing.run(10);
  CHECK(instrument_id() == 1);
}

TEST(the_track_tree_is_restructured_while_workers_render_it) {
  ChannelConfiguration config(48000, 1);
  ThreeTrackSong fixture;
  auto & song = fixture.song;
  auto mixer = createMixer(config, MixerType::AMBISONIC_STEREO);
  SongState state(config);
  state.initialize(song);
  state.setBuffered(true);
  state.setRenderAhead(1024);
  state.setRenderWorkers(2);
  state.setIsPlaying(true);
  auto run = [&](int blocks) {
    float peak = 0;
    for (int i = 0; i < blocks; i++) {
      state.renderBlock(128, song, *mixer);
      auto out = mixer->encode();
      for (int j = 0; j < 128; j++) peak = max(peak, fabsf(out.getChannelData(0)[j]));
      this_thread::sleep_for(chrono::milliseconds(1));
    }
    return peak;
  };
  run(40);
  for (int round = 0; round < 8; round++) {
    auto effect = song.wrapTrack(fixture.ids[0], makeEffect(effectRegistry()[static_cast<size_t>(round) % effectRegistry().size()]));
    run(3); // while the workers are busy with what is given up
    song.reparentTrack(fixture.ids[1], effect, 0);
    run(3);
    song.unwrapTrack(effect);
    run(3);
  }
  CHECK(run(150) > 0.001f);
  CHECK(state.getChildren().size() == 3);
  state.quiesceWorkers();
  retire::drain();
  CHECK(retire::pending() == 0);
}
