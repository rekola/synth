#include "TestFramework.h"

#include "../src/Controller.h"
#include "../src/launchpad/LaunchpadManager.h"
#include "../src/launchpad/LaunchpadPadEvent.h"
#include "../src/model/Group.h"
#include "../src/model/InstrumentTrack.h"
#include "../src/model/PercussionTrack.h"
#include "../src/ui/UI.h"

#include <algorithm>
#include <chrono>
#include <map>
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
  manager.setEditorNoteInput([&](int note, int velocity, bool press, int pad_id, std::optional<std::size_t>, bool) {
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
  controller.chordPlayer().setWidth(8);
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
  CHECK(later == 4); // the rest of the chord (the Alto and the closing note) follows the pad's own note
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
  controller.chordPlayer().setWidth(8);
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

// A library instrument is auditioned through the chord player on no track, whatever the cursor's width: a held chord key
// sounds its Tenor, with Shift its Alto, each note in a column of its own, and the release ends exactly those.
TEST(a_library_preview_chord_key_sounds_the_tenor_or_with_shift_the_alto_whatever_the_cursor) {
  ChannelConfiguration config{44100, 1};
  Controller controller(config);
  controller.switchToBuffer(controller.freshBufferName());
  controller.getSong().setScale(Scale::OTONAL);
  controller.getSong().setBorrowedChords(false);
  auto & player = controller.chordPlayer();
  player.setPreviewInstrument("pad.warm");
  std::vector<int> columns;
  int stopped = 0;
  auto drain = [&] {
    auto & queue = controller.getPlaybackEventQueue();
    while (queue.hasEvents()) {
      auto event = queue.pop();
      if (!event) continue;
      if (event->getType() == PlaybackControlEvent::PREVIEW_COLUMN_NOTE) {
        CHECK(event->getBufferName() == "pad.warm");
        columns.push_back(event->getParameter3());
      }
      if (event->getType() == PlaybackControlEvent::PREVIEW_COLUMN_STOP) stopped++;
    }
  };
  // Holds a chord key, checks what sounds, releases it and checks that exactly those end; returns how many sounded.
  auto hold = [&](bool shifted) {
    columns.clear();
    stopped = 0;
    player.press(4, ChordPlayer::kPreviewTrack, 0, 5 * 53, std::nullopt, true, false, -1, shifted);
    for (int i = 0; i < 4; i++) {
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
      player.tick();
    }
    drain();
    const auto sounding = columns.size();
    std::sort(columns.begin(), columns.end());
    CHECK(std::adjacent_find(columns.begin(), columns.end()) == columns.end()); // no column shared
    CHECK(stopped == 0);
    player.release(4);
    drain();
    CHECK(stopped == static_cast<int>(sounding));
    return sounding;
  };

  player.setWidth(1);
  CHECK(player.completes(ChordPlayer::kPreviewTrack)); // no cursor to wait for
  const auto tenor = hold(false);
  const auto alto = hold(true);
  CHECK(tenor >= 2);
  CHECK(alto > tenor);
  for (int width : {chords::kTenorWidth, chords::kMaxCursorWidth}) {
    player.setWidth(width);
    CHECK(hold(false) == tenor);
    CHECK(hold(true) == alto);
  }
}

// Two grouped devices play the two selected tracks: the root device the lower one, alone and in the root octave.
TEST(grouped_launchpads_play_roots_and_chords_on_the_two_selected_tracks) {
  ChannelConfiguration config{44100, 1};
  Controller controller(config);
  controller.switchToBuffer(controller.freshBufferName());
  controller.getSong().setScale(Scale::OTONAL);
  controller.getSong().setBorrowedChords(false);
  controller.chordPlayer().setWidth(8);
  controller.getSong().addTrack(std::make_unique<InstrumentTrack>(0));
  auto ids = controller.getSong().getPlayableTrackIds();
  const int bass = ids[0], chords = ids.back();
  controller.getSong().setCurrentTrackId(bass);
  controller.toggleSplitTrack(chords);
  LaunchpadManager manager;
  manager.handleRawButton(96, 0, controller);
  manager.handleRawButton(96, 1, controller);
  CHECK(manager.role(0) == LaunchpadManager::Role::NONE);
  CHECK(manager.octave(0) == controller.getGlobalOctave());
  manager.groupDevices(0, 1);
  CHECK(manager.role(0) == LaunchpadManager::Role::ROOT && manager.role(1) == LaunchpadManager::Role::CHORD);
  // The root device sounds in the bass octave (two below the keyboard's).
  manager.cacheOctaves(controller);
  CHECK(manager.octave(0) == controller.getGlobalOctave() + kBassOctaveOffset);
  CHECK(manager.octave(1) == controller.getGlobalOctave());
  CHECK(manager.swapRoles());
  CHECK(manager.role(1) == LaunchpadManager::Role::ROOT);
  manager.ungroupDevices();
  CHECK(manager.role(1) == LaunchpadManager::Role::NONE);

  // A root pad plays the bass track alone, a chord pad the chord track, whole.
  manager.groupDevices(0, 1);
  auto tracks_started = [&] {
    std::map<int, int> by_track;
    auto & queue = controller.getPlaybackEventQueue();
    while (queue.hasEvents()) {
      auto event = queue.pop();
      if (event && event->getType() == PlaybackControlEvent::PLAY_NOTE) by_track[event->getParameter1()]++;
    }
    return by_track;
  };
  tracks_started();
  manager.handlePadEvent(LaunchpadPadEvent(0, 4, 0, LaunchpadPadEvent::PRESS, 100, LaunchpadProtocol::Model::MINI_MK3), controller, 0, 1);
  auto root_only = tracks_started();
  CHECK(root_only.size() == 1 && root_only.count(bass) == 1 && root_only[bass] == 1);
  manager.handlePadEvent(LaunchpadPadEvent(1, 4, 0, LaunchpadPadEvent::PRESS, 100, LaunchpadProtocol::Model::MINI_MK3), controller, 0, 1);
  std::this_thread::sleep_for(std::chrono::milliseconds(80));
  controller.chordPlayer().tick();
  auto chord = tracks_started();
  CHECK(chord.size() == 1 && chord.count(chords) == 1 && chord[chords] >= 4);
}

// With a group track selected, a grouped pair plays its chord stack: the root device the Bass, the chord device the Alto.
TEST(grouped_launchpads_play_the_stack_of_the_selected_group_track) {
  ChannelConfiguration config{44100, 1};
  Controller controller(config);
  controller.switchToBuffer(controller.freshBufferName());
  controller.getSong().setScale(Scale::OTONAL);
  controller.getSong().setBorrowedChords(false);
  auto group = std::make_unique<Group>();
  const int bass = group->addChild(std::make_unique<InstrumentTrack>(0)).getInternalId();
  const int upper = group->addChild(std::make_unique<InstrumentTrack>(0)).getInternalId();
  const int stack = controller.getSong().addTrack(std::move(group)).getInternalId();
  controller.getSong().setCurrentTrackId(stack);
  LaunchpadManager manager;
  manager.handleRawButton(96, 0, controller);
  manager.handleRawButton(96, 1, controller);
  manager.groupDevices(0, 1);
  auto tracks_started = [&] {
    std::map<int, int> by_track;
    auto & queue = controller.getPlaybackEventQueue();
    while (queue.hasEvents()) {
      auto event = queue.pop();
      if (event && event->getType() == PlaybackControlEvent::PLAY_NOTE) by_track[event->getParameter1()]++;
    }
    return by_track;
  };
  tracks_started();
  manager.handlePadEvent(LaunchpadPadEvent(0, 4, 0, LaunchpadPadEvent::PRESS, 100, LaunchpadProtocol::Model::MINI_MK3), controller, 0, 1);
  auto root = tracks_started();
  CHECK(root.size() == 1 && root[bass] == 1);
  manager.handlePadEvent(LaunchpadPadEvent(1, 4, 0, LaunchpadPadEvent::PRESS, 100, LaunchpadProtocol::Model::MINI_MK3), controller, 0, 1);
  std::this_thread::sleep_for(std::chrono::milliseconds(80));
  controller.chordPlayer().tick();
  auto chord = tracks_started();
  CHECK(chord.size() == 1 && chord[upper] >= 4);
}

// A selected group does not stop the pads from editing a clip opened on them.
TEST(launchpad_pads_enter_steps_in_an_open_clip_while_a_group_is_selected) {
  ChannelConfiguration config{44100, 1};
  Controller controller(config);
  controller.switchToBuffer(controller.freshBufferName());
  controller.getSong().setScale(Scale::OTONAL);
  auto group = std::make_unique<Group>();
  group->addChild(std::make_unique<InstrumentTrack>(0));
  const int stack = controller.getSong().addTrack(std::move(group)).getInternalId();
  const int solo = controller.getSong().getPlayableTrackIds()[0];
  controller.getSong().setCurrentTrackId(stack);
  CHECK(controller.toggleDrumClipFocus(solo, 0));
  LaunchpadManager manager;
  manager.handleRawButton(96, 0, controller);
  controller.armArrangementRecord();
  manager.handlePadEvent(pad(LaunchpadPadEvent::PRESS), controller, 0, 1);
  auto clips = controller.getSong().getClips(solo);
  CHECK(clips.size() == 1);
  CHECK(!clips[0].getLeafPattern().getNotes(0).empty());
}

// Lights and track buttons take a selected group as its stack, not as the song's first track.
TEST(launchpad_track_index_of_a_selected_group_is_its_stack) {
  ChannelConfiguration config{44100, 1};
  Controller controller(config);
  controller.switchToBuffer(controller.freshBufferName());
  auto & song = controller.getSong();
  const auto before = song.getPlayableTrackIds().size();
  auto group = std::make_unique<Group>();
  group->addChild(std::make_unique<PercussionTrack>());
  const int bass = group->addChild(std::make_unique<InstrumentTrack>(0)).getInternalId();
  group->addChild(std::make_unique<InstrumentTrack>(0));
  song.setCurrentTrackId(song.addTrack(std::move(group)).getInternalId());
  song.addTrack(std::make_unique<InstrumentTrack>(0));
  const auto ids = song.getPlayableTrackIds();
  const int index = UI::currentTrackIndex(song, ids);
  CHECK(ids[static_cast<std::size_t>(index)] == bass);
  // The track buttons step over the whole group.
  LaunchpadManager manager;
  int moved_to = -1;
  manager.setTrackMoveCallback([&](int to) { moved_to = to; });
  manager.handleRawButton(96, 0, controller);
  CHECK(manager.handleCommand("pad-next-track", 0, index, static_cast<int>(ids.size()), controller));
  CHECK(moved_to == static_cast<int>(before) + 3);
  CHECK(manager.handleCommand("pad-prev-track", 0, index, static_cast<int>(ids.size()), controller));
  CHECK(moved_to == static_cast<int>(before) - 1);
}
