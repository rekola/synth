#include "TestFramework.h"

#include "../src/Controller.h"
#include "../src/instruments/Oscillator.h"
#include "../src/model/InstrumentTrack.h"
#include "../src/audio/NullAudio.h"
#include "../src/playback/PlaybackControlEvent.h"
#include "../src/playback/Player.h"
#include "../src/util/Notifier.h"
#include "../src/util/StderrLogger.h"
#include "../src/audio/AudioBuffer.h"

#include <atomic>
#include <chrono>
#include <thread>

using namespace std;
using namespace std::chrono;

TEST(notifier_stays_raised_until_cleared_and_wait_times_out_when_not) {
  Notifier n;
  CHECK(!n.wait(0));
  n.signal();
  CHECK(n.wait(0));
  CHECK(n.wait(0)); // level-triggered: waiting does not clear
  n.clear();
  CHECK(!n.wait(0));
}

TEST(notifier_wakes_a_waiter_on_another_thread) {
  Notifier n;
  atomic<bool> woke{ false };
  thread waiter([&] { woke = n.wait(5000); });
  this_thread::sleep_for(milliseconds(20));
  n.signal();
  waiter.join();
  CHECK(woke);
}

TEST(null_audio_wait_paces_blocks_by_the_clock_and_reports_wakeups) {
  NullAudio audio(48000, 2, 480); // 10 ms blocks
  Notifier wake;
  AudioBuffer block;
  StderrLogger logger;

  auto start = steady_clock::now();
  int blocks = 0;
  while (blocks < 5) {
    auto ready = audio.wait(wake, false, 1000);
    CHECK(!ready.woken);
    if (ready.playback) {
      audio.play(block, logger);
      blocks++;
    }
  }
  auto elapsed = duration_cast<milliseconds>(steady_clock::now() - start).count();
  CHECK(elapsed >= 35); // the first block is due at once, then 4 x 10 ms
  CHECK(elapsed < 1000);

  wake.signal();
  CHECK(audio.wait(wake, false, 1000).woken);
}

// The real Player loop over a device-less backend: it renders blocks until
// told to terminate, which is what lets it run on machines with no sound
// hardware.
TEST(player_loop_runs_over_null_audio_and_terminates_on_request) {
  ChannelConfiguration config(48000, 1);
  Controller controller(config);
  NullAudio audio(48000, 2, 480);

  Player player(controller.getChannelConfiguration(), &controller);
  thread audio_thread([&] { player.play(audio); });

  auto deadline = steady_clock::now() + seconds(10);
  while (audio.blocksPlayed() < 5 && steady_clock::now() < deadline) this_thread::sleep_for(milliseconds(5));
  CHECK(audio.blocksPlayed() >= 5);

  controller.getPlaybackEventQueue().push(make_unique<PlaybackControlEvent>(PlaybackControlEvent::TERMINATE));
  audio_thread.join();
}

// The Player with --render-threads: a song's tracks are rendered ahead on
// worker threads, the selected one in the callback; live notes, a change of the
// selected track and the shutdown all work over the real loop.
TEST(player_loop_with_render_threads_plays_live_notes_and_follows_the_selected_track) {
  ChannelConfiguration config(48000, 1);
  Controller controller(config);
  controller.setRenderBuffering({2, 960});
  controller.switchToBuffer(controller.freshBufferName());
  auto buffer = controller.getActiveBufferName();
  auto & song = controller.getSong();
  song.addInstrument(make_unique<Oscillator>(WaveformType::SINE));
  int first = song.addTrack(make_unique<InstrumentTrack>(0)).getInternalId();
  int second = song.addTrack(make_unique<InstrumentTrack>(0)).getInternalId();

  NullAudio audio(48000, 2, 480);
  Player player(controller.getChannelConfiguration(), &controller);
  thread audio_thread([&] { player.play(audio); });
  auto & queue = controller.getPlaybackEventQueue();
  queue.push(make_unique<PlaybackControlEvent>(PlaybackControlEvent::SET_LIVE_TRACK, buffer, first, 0));
  queue.push(make_unique<PlaybackControlEvent>(PlaybackControlEvent::PLAY_NOTE, buffer, first, 0, 60, 100));
  queue.push(make_unique<PlaybackControlEvent>(PlaybackControlEvent::PLAY_NOTE, buffer, second, 0, 64, 100));
  auto deadline = steady_clock::now() + seconds(10);
  while (audio.blocksPlayed() < 10 && steady_clock::now() < deadline) this_thread::sleep_for(milliseconds(5));
  queue.push(make_unique<PlaybackControlEvent>(PlaybackControlEvent::SET_LIVE_TRACK, buffer, second, 0));
  queue.push(make_unique<PlaybackControlEvent>(PlaybackControlEvent::PLAY_NOTE, buffer, first, 0, 67, 100));
  auto mark = audio.blocksPlayed();
  while (audio.blocksPlayed() < mark + 20 && steady_clock::now() < deadline) this_thread::sleep_for(milliseconds(5));
  CHECK(audio.blocksPlayed() >= mark + 20);

  queue.push(make_unique<PlaybackControlEvent>(PlaybackControlEvent::TERMINATE));
  audio_thread.join();
}

// Blocks between a live note being sent and the first one carrying it.
static int blocksToFirstSound(Controller & controller, NullAudio & audio, int track_id, bool through_chord_player) {
  auto deadline = steady_clock::now() + seconds(10);
  auto sounding = audio.soundBlocks();
  auto start = audio.blocksPlayed();
  if (through_chord_player) {
    controller.chordPlayer().press(1, track_id, 0, 60, std::nullopt, false, false);
  } else {
    controller.getPlaybackEventQueue().push(make_unique<PlaybackControlEvent>(PlaybackControlEvent::PLAY_NOTE, controller.getActiveBufferName(), track_id, 0, 60, 100));
  }
  while (audio.soundBlocks() == sounding && steady_clock::now() < deadline) this_thread::sleep_for(milliseconds(1));
  return static_cast<int>(audio.blocksPlayed() - start);
}

TEST(a_note_on_the_selected_track_is_heard_within_a_block_or_two_with_render_threads) {
  ChannelConfiguration config(48000, 1);
  Controller controller(config);
  controller.setRenderBuffering({2, 2048});
  controller.switchToBuffer(controller.freshBufferName());
  auto & song = controller.getSong();
  song.addInstrument(make_unique<Oscillator>(WaveformType::SINE));
  int first = song.addTrack(make_unique<InstrumentTrack>(0)).getInternalId();
  song.addTrack(make_unique<InstrumentTrack>(0));
  song.setCurrentTrackId(first);

  NullAudio audio(48000, 2, 256);
  Player player(controller.getChannelConfiguration(), &controller);
  thread audio_thread([&] { player.play(audio); });
  controller.syncMonitoring();
  auto deadline = steady_clock::now() + seconds(10);
  while (audio.blocksPlayed() < 40 && steady_clock::now() < deadline) this_thread::sleep_for(milliseconds(5));
  int direct = blocksToFirstSound(controller, audio, first, false);
  controller.getPlaybackEventQueue().push(make_unique<PlaybackControlEvent>(PlaybackControlEvent::STOP_ALL_NOTES, controller.getActiveBufferName(), 0, 0));
  this_thread::sleep_for(milliseconds(300));
  int chord = blocksToFirstSound(controller, audio, first, true);
  fprintf(stderr, "blocks to first sound: direct %d, chord player %d\n", direct, chord);
  controller.getPlaybackEventQueue().push(make_unique<PlaybackControlEvent>(PlaybackControlEvent::TERMINATE));
  audio_thread.join();
  CHECK(direct <= 3);
  CHECK(chord <= 3);
}
