#include "TestFramework.h"

#include "../src/Controller.h"
#include "../src/launchpad/LaunchpadManager.h"
#include "../src/launchpad/LaunchpadPadEvent.h"

#include <algorithm>
#include <chrono>
#include <thread>
#include <vector>

namespace {

struct Call {
  int note;
  int velocity;
  bool press;
  int pad_id;
};

LaunchpadPadEvent pad(LaunchpadPadEvent::Kind kind, int x = 4, int y = 0) {
  return LaunchpadPadEvent(0, x, y, kind, 100, LaunchpadProtocol::Model::MINI_MK3);
}

} // namespace

// A Note-mode pad that records nothing is offered to the pattern editor; its release follows the press.
TEST(launchpad_pad_is_offered_to_the_editor_and_its_release_follows) {
  ChannelConfiguration config{44100, 1};
  Controller controller(config);
  controller.switchToBuffer(controller.freshBufferName());
  LaunchpadManager manager;
  std::vector<Call> calls;
  bool take = true;
  manager.setEditorNoteInput([&](int note, int velocity, bool press, int pad_id, std::optional<std::size_t>) {
    calls.push_back({note, velocity, press, pad_id});
    return take && press;
  });
  manager.handleRawButton(96, 0, controller); // Note mode: a device is in it by pressing its button
  CHECK(manager.gridMode(0) == LaunchpadManager::GridMode::NOTES);
  manager.handlePadEvent(pad(LaunchpadPadEvent::PRESS), controller, 0, 1);
  CHECK(calls.size() == 1 && calls[0].press && calls[0].velocity == 100 && calls[0].note >= 0);
  manager.handlePadEvent(pad(LaunchpadPadEvent::AFTERTOUCH), controller, 0, 1);
  CHECK(calls.size() == 1); // pressure of a taken pad goes nowhere else
  manager.handlePadEvent(pad(LaunchpadPadEvent::RELEASE), controller, 0, 1);
  CHECK(calls.size() == 2 && !calls[1].press && calls[1].pad_id == calls[0].pad_id);
  manager.handlePadEvent(pad(LaunchpadPadEvent::RELEASE), controller, 0, 1);
  CHECK(calls.size() == 2); // once

  // A press the editor leaves is the manager's own, and its release is not the editor's.
  take = false;
  manager.handlePadEvent(pad(LaunchpadPadEvent::PRESS), controller, 0, 1);
  manager.handlePadEvent(pad(LaunchpadPadEvent::RELEASE), controller, 0, 1);
  CHECK(calls.size() == 3 && calls[2].press);
}

// A pad nothing takes (no editor to give it, or it is disarmed) still completes a chord at a wide chord width.
TEST(an_untaken_pad_plays_a_chord_at_a_wide_chord_width) {
  ChannelConfiguration config{44100, 1};
  Controller controller(config);
  controller.switchToBuffer(controller.freshBufferName());
  controller.getSong().setScale(Scale::OTONAL);
  controller.getSong().setBorrowedChords(false);
  controller.chordPlayer().setWidth(3);
  // The pad plays the first track, which is the selected (live) one.
  controller.getSong().setCurrentTrackId(controller.getSong().getPlayableTrackIds()[0]);
  LaunchpadManager manager;
  manager.handleRawButton(96, 0, controller);
  auto count_starts = [&] {
    int starts = 0;
    auto & queue = controller.getPlaybackEventQueue();
    while (queue.hasEvents()) {
      auto event = queue.pop();
      if (event && event->getType() == PlaybackControlEvent::PLAY_NOTE) starts++;
    }
    return starts;
  };
  manager.handlePadEvent(pad(LaunchpadPadEvent::PRESS), controller, 0, 1);
  CHECK(count_starts() == 1);
  std::this_thread::sleep_for(std::chrono::milliseconds(60));
  controller.chordPlayer().tick();
  int later = count_starts();
  std::this_thread::sleep_for(std::chrono::milliseconds(40));
  controller.chordPlayer().tick();
  later += count_starts();
  CHECK(later == 2); // the rest of the chord follows the pad's own note
  manager.handlePadEvent(pad(LaunchpadPadEvent::RELEASE), controller, 0, 1);
  CHECK(!controller.chordPlayer().holds(4)); // the pad is let go
}

// A held key's chord keeps every voice: each added note has a column of its own and nothing is stopped.
TEST(a_held_key_chord_sounds_every_note_on_a_column_of_its_own) {
  ChannelConfiguration config{44100, 1};
  Controller controller(config);
  controller.switchToBuffer(controller.freshBufferName());
  controller.getSong().setScale(Scale::OTONAL);
  controller.getSong().setBorrowedChords(false);
  controller.chordPlayer().setWidth(3);
  const int track = controller.getSong().getPlayableTrackIds()[0];
  controller.getSong().setCurrentTrackId(track);
  std::vector<int> started;
  int stopped = 0;
  auto drain = [&] {
    auto & queue = controller.getPlaybackEventQueue();
    while (queue.hasEvents()) {
      auto event = queue.pop();
      if (!event) continue;
      if (event->getType() == PlaybackControlEvent::PLAY_NOTE) started.push_back(event->getParameter2());
      if (event->getType() == PlaybackControlEvent::STOP_NOTE) stopped++;
    }
  };
  controller.chordPlayer().press(4, track, 0, 5 * 53, std::nullopt, true);
  for (int i = 0; i < 4; i++) {
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    controller.chordPlayer().tick();
  }
  drain();
  CHECK(started.size() >= 2);
  const auto sounding = started.size();
  std::sort(started.begin(), started.end());
  CHECK(std::adjacent_find(started.begin(), started.end()) == started.end()); // no column shared
  CHECK(stopped == 0);
  std::this_thread::sleep_for(std::chrono::milliseconds(700)); // longer than the audition time
  controller.chordPlayer().tick();
  drain();
  CHECK(stopped == 0); // still held
  controller.chordPlayer().release(4);
  drain();
  CHECK(stopped == static_cast<int>(sounding));
}
