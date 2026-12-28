#include "TestFramework.h"

#include "../src/Controller.h"
#include "../src/model/Group.h"
#include "../src/playback/ChordPlayer.h"
#include "../src/model/Song.h"
#include "../src/model/Clip.h"
#include "../src/model/ArrangementOps.h"
#include "../src/model/InstrumentTrack.h"
#include "../src/model/LeafTrack.h"
#include "../src/instruments/Oscillator.h"
#include "../src/instruments/WaveformType.h"
#include "../src/ambisonic/ChannelConfiguration.h"
#include "../src/ambisonic/MixerFactory.h"
#include "../src/ambisonic/MixerType.h"
#include "../src/ambisonic/Mixer.h"
#include "../src/state/PlaybackInfo.h"
#include "../src/state/SongState.h"
#include "../src/state/LiveTrackInfo.h"
#include "../src/state/ActiveVoiceInfo.h"
#include "../src/playback/PlaybackControlEvent.h"
#include "../src/playback/ClipPlayer.h"

#include <algorithm>
#include <memory>
#include <unordered_map>
#include <vector>

namespace {

// A Controller with a stand-in for the audio thread: events the
// ClipPlayer queues reach a real SongState, which plays one row at a
// time and reports back through Controller::receivePlaybackSnapshot(), the
// way Player does. 4 rows per bar.
struct LiveFixture {
  ChannelConfiguration config{44100, 1};
  Controller controller{config};
  std::unique_ptr<Mixer> mixer;
  std::unique_ptr<SongState> state;

  LiveFixture() {
    controller.switchToBuffer(controller.freshBufferName());
    auto & song = controller.getSong();
    song.setTimeSignature(TimeSignature{1, 4});
    song.addInstrument(std::make_unique<Oscillator>(WaveformType::SINE));
    mixer = createMixer(config, MixerType::AMBISONIC_STEREO);
    state = std::make_unique<SongState>(config);
    state->initialize(song);
  }

  ClipPlayer & player() { return controller.getClipPlayer(); }
  Song & song() { return controller.getSong(); }

  // A track whose clips each play note base+10*clip+row on every row.
  int addTrack(int num_clips, int length = 4, int base = 60) {
    auto track_id = song().addTrack(std::make_unique<InstrumentTrack>(0)).getInternalId();
    for (int c = 0; c < num_clips; c++) {
      Clip clip(track_id);
      clip.setLength(length);
      for (int row = 0; row < length; row++) clip.getLeafPattern().setNote(row, 0, Note(base + c * 10 + row, 100, 0));
      song().addClip(std::move(clip));
    }
    return track_id;
  }

  void armForClipRecording(int track_id) {
    controller.setClipGridFocused(true);
    controller.setClipGridCursor(track_id, 0);
    controller.sendCommand("toggle-record-arm");
  }

  // What Player does with each queued event.
  void applyEvents() {
    auto & queue = controller.getPlaybackEventQueue();
    while (queue.hasEvents()) {
      auto event = queue.pop();
      auto control = dynamic_cast<PlaybackControlEvent *>(event.get());
      if (!control) continue;
      switch (control->getType()) {
      case PlaybackControlEvent::PLAY: state->setIsPlaying(true); break;
      case PlaybackControlEvent::STOP: state->setIsPlaying(false); break;
      case PlaybackControlEvent::QUEUE_LAUNCH: state->queueLaunch(control->getParameter1(), control->getParameter2(), control->getParameter3()); break;
      case PlaybackControlEvent::SILENCE_LIVE: state->silenceLive(control->getParameter1()); break;
      case PlaybackControlEvent::QUEUE_SCENE_CHANGE:
        state->queueSceneChange(control->getParameter1(), {control->getParameter2() / 100, control->getParameter2() % 100},
                                (control->getParameter3() & 1) != 0, (control->getParameter3() & 2) != 0, control->getParameter4());
        break;
      default: break;
      }
    }
  }

  void sendSnapshot() {
    PlaybackInfo info;
    info.setIsPlaying(state->isPlaying());
    info.setSampleInterval(config.getSampleInterval(state->getTempo()));
    info.setTempo(state->getTempo());
    info.setSceneTempo(state->getSceneTempo());
    info.setRunningBars(state->getRunningBars());
    info.setSceneSeq(state->getSceneSeq());
    info.setSamplePos(state->getSamplePos());
    info.setAbsolutePos(state->getAbsolutePosition());
    info.setPositionEditSeq(state->getPositionEditSeq());
    info.setLiveTracks(state->getLiveTracks());
    info.setLiveClock(state->getLiveClock());
    info.setLiveStartClock(state->getLiveStartClock());
    info.setLiveSeq(state->getLiveSeq());
    controller.receivePlaybackSnapshot(controller.getCurrentSongName(), info);
  }

  // Plays `rows` rows, the UI catching up after each one.
  void playRows(int rows) {
    for (int i = 0; i < rows; i++) {
      applyEvents();
      state->renderBlock(config.getSampleInterval(state->getTempo()), song(), *mixer);
      sendSnapshot();
      player().tick();
    }
  }

  bool plays(int track_id, int value) const {
    std::unordered_map<int, std::vector<ActiveVoiceInfo> > voices;
    state->getAllActiveVoices(voices);
    auto it = voices.find(track_id);
    if (it == voices.end()) return false;
    return std::any_of(it->second.begin(), it->second.end(), [&](auto & voice) { return voice.note_value == value; });
  }
};

} // namespace

TEST(clip_player_launch_while_stopped_starts_the_transport_on_the_bar) {
  LiveFixture f;
  auto track = f.addTrack(1);

  f.player().triggerClip(track, 0);
  CHECK(f.controller.getPlaybackInfo().isPlaying());
  CHECK(f.player().clipHighlight(track, 0) == ClipHighlight::QUEUED); // predicted before the audio thread has it
  f.playRows(1); // row 0 is a bar start
  CHECK(f.player().isLaunched(track));
  CHECK(f.player().clipHighlight(track, 0) == ClipHighlight::PLAYING);
  CHECK(f.plays(track, 60));
}

TEST(clip_player_launch_waits_for_the_next_bar) {
  LiveFixture f;
  auto track = f.addTrack(1);
  f.controller.togglePlaying();
  f.playRows(1);

  f.player().triggerClip(track, 0);
  f.playRows(3); // rows 1-3
  CHECK(!f.player().isLaunched(track));
  CHECK(f.player().clipHighlight(track, 0) == ClipHighlight::QUEUED);
  f.playRows(1); // row 4, the bar
  CHECK(f.player().isLaunched(track));
  CHECK(f.plays(track, 60));
}

TEST(clip_player_prediction_survives_a_stale_snapshot) {
  LiveFixture f;
  auto track = f.addTrack(1);
  f.controller.togglePlaying();
  f.playRows(1);

  f.player().triggerClip(track, 0);
  f.sendSnapshot(); // taken before the audio thread saw the launch
  CHECK(f.player().clipHighlight(track, 0) == ClipHighlight::QUEUED);
  f.applyEvents();
  f.sendSnapshot();
  CHECK(f.player().clipHighlight(track, 0) == ClipHighlight::QUEUED);
}

TEST(clip_player_empty_slot_takes_the_track_over_until_it_returns) {
  LiveFixture f;
  auto track = f.addTrack(1);
  f.controller.togglePlaying();

  f.player().triggerClip(track, 5); // no clip there: a stop
  f.playRows(1);
  CHECK(f.player().isTakenOver(track));
  CHECK(!f.player().isLaunched(track));

  f.player().returnAllToArrangement();
  f.playRows(4); // the next bar
  CHECK(!f.player().isTakenOver(track));
}

TEST(clip_player_scene_launches_every_track_together) {
  LiveFixture f;
  auto first = f.addTrack(2);
  auto second = f.addTrack(2, 4, 80);
  f.controller.togglePlaying();
  f.playRows(1);

  f.player().launchScene(1, {first, second});
  f.playRows(4); // rows 1-4, the bar
  CHECK(f.plays(first, 70));
  CHECK(f.plays(second, 90));
}

TEST(clip_player_scene_launch_sets_tempo_and_signature_on_the_bar_and_the_song_follows) {
  LiveFixture f;
  auto track = f.addTrack(2);
  f.song().setSceneFromText(1, "Waltz 3/4 150 BPM");
  auto before = f.song().getTempo();
  f.controller.togglePlaying();
  f.playRows(1);

  f.player().launchScene(1, {track});
  f.playRows(3); // rows 1-3, before the bar
  CHECK(f.state->getTempo() == before && f.song().getTempo() == before);
  CHECK(!f.song().getRunningBars().isActive());
  f.playRows(1); // row 4, the bar
  CHECK(f.state->getTempo() == 150 && f.state->getRunningBars().origin == 4);
  CHECK(f.song().getTempo() == 150); // the song follows the audio thread
  CHECK(f.song().getRunningBars().signature == (TimeSignature{3, 4}) && f.song().getRunningBars().origin == 4);
  CHECK(f.song().barRowsAt(10) == 12);
  CHECK(f.state->getLiveTracks().at(track).clip_index == 1); // launched on that same bar

  // The song's own tempo edit afterwards is not undone by an old snapshot.
  f.controller.setTempo(120);
  f.playRows(1);
  CHECK(f.song().getTempo() == 120 && f.state->getTempo() == 120);
}

TEST(clip_player_scene_launch_from_a_stopped_transport_applies_at_once) {
  LiveFixture f;
  auto track = f.addTrack(1);
  f.song().setSceneFromText(0, "5/4 133 BPM");
  f.player().launchScene(0, {track});
  f.playRows(1);
  CHECK(f.state->getTempo() == 133 && f.song().getTempo() == 133);
  CHECK(f.song().getRunningBars().signature == (TimeSignature{5, 4}));
  CHECK(f.plays(track, 60)); // the first row is a bar start of the new bars
}

TEST(clip_player_back_to_arrangement_hands_the_bars_back_to_the_song) {
  LiveFixture f;
  auto track = f.addTrack(1);
  f.song().setSceneFromText(0, "3/4");
  f.controller.togglePlaying();
  f.player().launchScene(0, {track});
  f.playRows(1);
  CHECK(f.song().getRunningBars().isActive());
  f.player().returnAllToArrangement();
  f.playRows(12); // to the next bar of the running signature
  CHECK(!f.song().getRunningBars().isActive());
}

// A launch never toggles: launching the clip that is playing restarts it on
// the next bar and never stops it.
TEST(clip_player_launching_the_playing_clip_again_restarts_it_on_the_bar) {
  LiveFixture f;
  auto track = f.addTrack(1, 12); // three bars long
  f.player().triggerClip(track, 0);
  f.playRows(7); // rows 0-6, the second bar under way
  CHECK(f.player().isLaunched(track));
  CHECK(f.player().playheads().at(track).row >= 4);

  f.player().triggerClip(track, 0);
  f.playRows(1); // row 7, still before the bar
  CHECK(f.player().isLaunched(track));
  CHECK(f.player().playheads().at(track).row >= 4);

  f.playRows(1); // row 8, the bar: the clip starts again
  CHECK(f.player().isLaunched(track));
  CHECK(f.player().clipHighlight(track, 0) == ClipHighlight::PLAYING);
  CHECK(f.player().playheads().at(track).row < 4);
  CHECK(f.plays(track, 60));
}

// The transport toggle only pauses: a launched clip stays launched,
// shown paused, and resumes on the row it paused at.
TEST(clip_player_pause_keeps_a_launched_clip_and_resumes_it_where_it_was) {
  LiveFixture f;
  auto track = f.addTrack(1);
  f.player().triggerClip(track, 0);
  f.playRows(3);
  CHECK(f.player().isLaunched(track));
  auto row = f.player().playheads().at(track).row;

  f.controller.togglePlaying();
  f.playRows(2);
  CHECK(f.player().isLaunched(track));
  CHECK(f.player().clipHighlight(track, 0) == ClipHighlight::PAUSED);

  f.controller.togglePlaying();
  f.playRows(1);
  CHECK(f.player().clipHighlight(track, 0) == ClipHighlight::PLAYING);
  CHECK(f.player().playheads().at(track).row == (row + 1) % 4);
}

TEST(clip_player_queued_launch_survives_a_pause) {
  LiveFixture f;
  auto track = f.addTrack(2);
  f.player().triggerClip(track, 0);
  f.playRows(2); // rows 0-1
  f.player().triggerClip(track, 1);

  f.controller.togglePlaying();
  f.playRows(2);
  CHECK(f.player().clipHighlight(track, 1) == ClipHighlight::QUEUED);

  f.controller.togglePlaying();
  f.playRows(2); // rows 2-3: still waiting for the bar
  CHECK(f.player().clipHighlight(track, 1) == ClipHighlight::QUEUED);
  f.playRows(1); // row 4, the next bar
  CHECK(f.player().clipHighlight(track, 1) == ClipHighlight::PLAYING);
}

TEST(clip_player_take_survives_a_pause) {
  LiveFixture f;
  auto track = f.addTrack(0);
  f.armForClipRecording(track);
  f.player().triggerClip(track, 0); // a fresh take, starting the transport
  f.playRows(1);
  CHECK(f.controller.isClipRecording(track));

  f.controller.togglePlaying();
  f.playRows(2);
  CHECK(f.controller.isClipRecording(track));
  f.controller.togglePlaying();
  f.playRows(1);
  CHECK(f.controller.isClipRecording(track));
}

TEST(clip_player_take_starts_at_the_bar_and_loops_back_on_the_bar_it_stops) {
  LiveFixture f;
  auto track = f.addTrack(0);
  f.armForClipRecording(track);
  CHECK(f.controller.isTrackArmed(track));

  f.player().triggerClip(track, 0); // an empty slot: a fresh take, starting the transport
  CHECK(f.player().clipHighlight(track, 0) == ClipHighlight::RECORD_QUEUED);
  f.playRows(1); // row 0, the bar
  CHECK(f.controller.isClipRecording(track));

  auto step = f.player().quantizedStep();
  auto row = f.controller.ensureClipRecordingClip(track, step.step, step.bar_start);
  CHECK(row == 1); // the take began on the bar at live clock 0
  f.song().getClips(track)[0].getLeafPattern().setNote(1, 0, Note(64, 100, 0));
  f.player().triggerClip(track, 0); // the slot being recorded: stop the take
  CHECK(f.player().clipHighlight(track, 0) == ClipHighlight::RECORD_STOPPING);

  f.playRows(2); // rows 1-2
  CHECK(f.controller.isClipRecording(track));
  f.playRows(1); // row 3, and the UI sees the bar at row 4 begin: the take ends
  CHECK(!f.controller.isClipRecording(track));
  f.playRows(1); // row 4: the take's clip launches on that same bar
  CHECK(f.player().isLaunched(track));
  f.playRows(1);
  CHECK(f.plays(track, 64));
}

// Arming a track must not turn a launch into a recording: a populated slot
// only launches.
TEST(clip_player_pad_press_on_an_armed_track_never_overdubs) {
  LiveFixture f;
  auto track = f.addTrack(1);
  f.armForClipRecording(track);

  f.player().triggerClip(track, 0);
  f.playRows(1);
  CHECK(f.player().isLaunched(track));
  CHECK(!f.controller.isClipRecording(track));
}

TEST(clip_player_session_record_overdubs_the_playing_clip_without_restarting_it) {
  LiveFixture f;
  auto track = f.addTrack(1);
  f.player().triggerClip(track, 0);
  f.playRows(3);
  CHECK(f.player().isLaunched(track));

  CHECK(f.player().toggleOverdub(track));
  CHECK(f.player().clipHighlight(track, 0) == ClipHighlight::RECORD_QUEUED);
  for (int i = 0; i < 8 && !f.controller.isClipRecording(track); i++) f.playRows(1); // until the next bar
  CHECK(f.controller.isClipRecording(track));
  CHECK(f.controller.getClipRecordingClipIndex(track) == 0);
  CHECK(f.player().isLaunched(track));
  CHECK(f.player().playheads().at(track).row == 0); // not restarted mid-loop: this is its own bar boundary

  // A second press stops the take at the next bar; the clip keeps playing.
  CHECK(f.player().toggleOverdub(track));
  for (int i = 0; i < 8 && f.controller.isClipRecording(track); i++) f.playRows(1);
  CHECK(!f.controller.isClipRecording(track));
  CHECK(f.player().isLaunched(track));
}

TEST(clip_player_session_record_with_nothing_playing_does_nothing) {
  LiveFixture f;
  auto track = f.addTrack(1);
  CHECK(!f.player().toggleOverdub(track));
  CHECK(!f.controller.isClipRecording(track));
}

// A track the arrangement plays shows the placed clip's playhead too, at
// the row the placement has reached - while the transport runs, and paused
// once anything has played (a song that never played has none).
TEST(clip_player_playheads_follow_clips_the_arrangement_plays) {
  LiveFixture f;
  auto track = f.addTrack(2);
  placeClipInstance(f.song(), track, 0, 0); // loops until the next event
  placeClipInstance(f.song(), track, 8, 1);
  CHECK(f.player().playheads().count(track) == 0);

  f.controller.togglePlaying();
  f.playRows(2);
  CHECK(f.player().playheads().at(track).clip_index == 0);
  CHECK(f.player().playheads().at(track).row == 2);
  f.playRows(4); // row 6: the loop's second pass
  CHECK(f.player().playheads().at(track).row == 2);
  f.playRows(3); // row 9
  CHECK(f.player().playheads().at(track).clip_index == 1);
  CHECK(f.player().playheads().at(track).row == 1);

  f.controller.togglePlaying();
  f.playRows(1);
  CHECK(f.player().playheads().at(track).clip_index == 1); // paused: still there
  CHECK(f.player().playheads().at(track).row == 1);
}

// An empty slot without a stop button leaves its track alone - pressed
// on its own or launched with its scene.
TEST(clip_player_empty_slot_without_a_stop_button_leaves_the_track_alone) {
  LiveFixture f;
  auto playing = f.addTrack(2);
  auto other = f.addTrack(2);
  f.player().triggerClip(playing, 0);
  f.player().triggerClip(other, 0);
  f.playRows(1);
  CHECK(f.player().isLaunched(playing) && f.player().isLaunched(other));

  f.song().ensureClipAt(playing, 3).setStopButton(false);
  f.player().triggerClip(playing, 3);
  f.player().launchScene(3, { playing, other }); // `other`'s slot 3 has its stop button
  f.playRows(4); // to the next bar
  CHECK(f.player().isLaunched(playing));
  CHECK(!f.player().isLaunched(other));
}

TEST(clip_player_armed_track_slot_without_a_stop_button_records_nothing) {
  LiveFixture f;
  auto track = f.addTrack(0);
  f.armForClipRecording(track);
  f.song().ensureClipAt(track, 0).setStopButton(false);
  CHECK(f.player().clipHighlight(track, 0) == ClipHighlight::NONE);
  f.player().triggerClip(track, 0);
  CHECK(!f.controller.getPlaybackInfo().isPlaying());
  f.playRows(4);
  CHECK(!f.controller.isClipRecording(track));
}

// Deleting a slot is instant with the transport stopped.
TEST(clip_player_delete_is_instant_while_the_transport_is_stopped) {
  LiveFixture f;
  auto track = f.addTrack(2);
  CHECK(!f.controller.getPlaybackInfo().isPlaying());

  f.player().deleteClip(track, 0);
  CHECK(f.song().getClips(track)[0].isEmpty());
  CHECK(!f.song().getClips(track)[1].isEmpty());

  // An already-empty slot loses its stop button next, still at once.
  CHECK(f.song().getClips(track)[0].hasStopButton());
  f.player().deleteClip(track, 0);
  CHECK(!f.song().getClips(track)[0].hasStopButton());
}

// A clip sounding on a running transport isn't pulled out from under the
// playhead: its track stops at the next bar and the clip goes with it.
TEST(clip_player_delete_of_a_playing_clip_waits_for_the_bar) {
  LiveFixture f;
  auto track = f.addTrack(2);
  f.player().triggerClip(track, 0);
  f.playRows(1); // row 0, a bar start: clip 0 is playing
  CHECK(f.plays(track, 60));

  f.player().deleteClip(track, 0);
  CHECK(!f.song().getClips(track)[0].isEmpty()); // still there, and still playing
  f.playRows(2);
  CHECK(!f.song().getClips(track)[0].isEmpty());
  CHECK(f.plays(track, 62));

  f.playRows(2); // across the bar: the stop takes effect
  CHECK(f.song().getClips(track)[0].isEmpty());
  CHECK(!f.player().isLaunched(track));
  CHECK(!f.song().getClips(track)[1].isEmpty()); // only the one clip
}

// A clip that isn't sounding goes at once even while the transport runs.
TEST(clip_player_delete_of_a_silent_clip_is_instant_while_playing) {
  LiveFixture f;
  auto track = f.addTrack(2);
  f.player().triggerClip(track, 0);
  f.playRows(1);
  CHECK(f.controller.getPlaybackInfo().isPlaying());

  f.player().deleteClip(track, 1);
  CHECK(f.song().getClips(track)[1].isEmpty());
  CHECK(f.plays(track, 60) || f.player().isLaunched(track)); // clip 0 untouched
  CHECK(!f.song().getClips(track)[0].isEmpty());
}

// Pausing the transport while a delete waits for its bar makes it instant:
// nothing is sounding any more.
TEST(clip_player_delete_waiting_for_a_bar_completes_when_the_transport_stops) {
  LiveFixture f;
  auto track = f.addTrack(1);
  f.player().triggerClip(track, 0);
  f.playRows(1);
  f.player().deleteClip(track, 0);
  CHECK(!f.song().getClips(track)[0].isEmpty());

  f.controller.togglePlaying();
  f.applyEvents();
  f.sendSnapshot();
  f.player().tick();
  CHECK(f.song().getClips(track)[0].isEmpty());
}

TEST(arrangement_tempo_and_signature_changes_play_at_their_rows) {
  LiveFixture f;
  f.addTrack(1);
  f.song().setTempo(120);
  f.song().setTempoChange(3, 150);
  f.song().setSignatureChange(8, TimeSignature{3, 4});
  f.controller.togglePlaying();
  f.playRows(3);
  CHECK(f.state->getTempo() == 120);
  f.playRows(1); // row 3 plays at the new tempo
  CHECK(f.state->getTempo() == 150);
  CHECK(f.state->barsAt(7).barRows() == 4 && f.state->barsAt(9).barRows() == 12 && f.state->barsAt(9).origin == 8);
  CHECK(f.song().getBarsAt(9).barRows() == 12);
}

TEST(a_scene_launched_while_recording_writes_tempo_and_signature_changes_to_the_arrangement) {
  LiveFixture f;
  auto track = f.addTrack(2);
  f.song().setSceneFromText(1, "Waltz 3/4 150 BPM");
  auto start_tempo = f.song().getTempo();
  f.controller.armArrangementRecord();
  f.controller.togglePlaying();
  f.playRows(1);
  f.player().launchScene(1, {track});
  f.playRows(5);
  CHECK(f.song().getTempoChanges().size() == 1 && f.song().getTempoChanges().at(4) == 150);
  CHECK(f.song().getSignatureChanges().size() == 1 && f.song().getSignatureChanges().at(4) == (TimeSignature{3, 4}));
  // The song's own tempo stays the starting one while recording.
  CHECK(f.song().getTempo() == start_tempo);
  CHECK(f.song().getArrangementBars().barRows(6) == 12);
}

TEST(a_scene_launched_without_recording_writes_nothing_to_the_arrangement) {
  LiveFixture f;
  auto track = f.addTrack(2);
  f.song().setSceneFromText(1, "3/4 150 BPM");
  f.controller.togglePlaying();
  f.playRows(1);
  f.player().launchScene(1, {track});
  f.playRows(5);
  CHECK(f.song().getTempoChanges().empty() && f.song().getSignatureChanges().empty());
}

TEST(a_scene_that_matches_the_arrangement_writes_no_change_while_recording) {
  LiveFixture f;
  auto track = f.addTrack(2);
  f.song().setSceneFromText(1, "1/4");
  f.controller.armArrangementRecord();
  f.controller.togglePlaying();
  f.playRows(1);
  f.player().launchScene(1, {track});
  f.playRows(5);
  CHECK(f.song().getSignatureChanges().empty());
}

// An armed group records as one: each track of its chord stack takes what it sounds, and they loop at one length.
TEST(clip_player_take_on_an_armed_group_records_into_its_tracks) {
  LiveFixture f;
  auto group = std::make_unique<Group>();
  const int low = group->addChild(std::make_unique<InstrumentTrack>(0)).getInternalId();
  const int high = group->addChild(std::make_unique<InstrumentTrack>(0)).getInternalId();
  const int group_id = f.song().addTrack(std::move(group)).getInternalId();
  f.song().setCurrentTrackId(group_id);
  f.song().setScale(Scale::OTONAL);
  f.controller.armTrack(group_id);
  CHECK(f.controller.isTrackArmed(low));
  CHECK(f.controller.isTrackArmed(high));

  f.player().launchSlot(group_id, 0); // an empty slot: a take on both
  CHECK(f.player().clipHighlight(low, 0) == ClipHighlight::RECORD_QUEUED);
  CHECK(f.player().clipHighlight(high, 0) == ClipHighlight::RECORD_QUEUED);
  f.playRows(1);
  CHECK(f.controller.getTakeGroup() == group_id);

  // A note on the first column of the stack is the lower track's.
  f.controller.chordPlayer().press(1, group_id, 0, 64, std::nullopt, true, true); // a bass key: the lowest column
  CHECK(f.song().getClips(low)[0].getLeafPattern().getNote(1, 0).getValue() == 64);

  f.player().launchSlot(group_id, 0); // the slot being recorded: stop the take
  f.playRows(4);
  CHECK(!f.controller.getTakeGroup());

  CHECK(f.song().getClips(low)[0].getLength() == f.song().getClips(high)[0].getLength());
}

namespace {
struct ArmedStack {
  int low, high, group;
};

// A group of two instruments, selected, in a scale with chords.
ArmedStack addStack(LiveFixture & f) {
  auto group = std::make_unique<Group>();
  ArmedStack stack{};
  stack.low = group->addChild(std::make_unique<InstrumentTrack>(0)).getInternalId();
  stack.high = group->addChild(std::make_unique<InstrumentTrack>(0)).getInternalId();
  stack.group = f.song().addTrack(std::move(group)).getInternalId();
  f.song().setCurrentTrackId(stack.group);
  f.song().setScale(Scale::OTONAL);
  return stack;
}
} // namespace

TEST(clip_player_a_scene_takes_an_armed_group_as_one) {
  LiveFixture f;
  auto stack = addStack(f);
  f.controller.armTrack(stack.group);
  f.player().launchScene(0, f.song().getPlayableTrackIds());
  f.playRows(1);
  CHECK(f.controller.getTakeGroup() == stack.group);

  // Notes for the lower track alone, two bars apart from each other: both tracks get a clip, as long as the notes need.
  auto & player = f.controller.chordPlayer();
  for (int key : {1, 2}) {
    player.press(key, stack.group, 0, 64, std::nullopt, true, true);
    f.playRows(1);
    player.release(key);
    f.playRows(8);
  }
  f.player().launchScene(0, f.song().getPlayableTrackIds()); // the slot being recorded: stop the take
  f.playRows(5);
  CHECK(!f.controller.getTakeGroup());
  auto low = f.song().getClips(stack.low), high = f.song().getClips(stack.high);
  CHECK(low.size() == 1 && high.size() == 1);
  if (low.size() != 1 || high.size() != 1) return;
  CHECK(low[0].getLength() > 4);
  CHECK(low[0].getLength() == high[0].getLength());
}

TEST(clip_player_a_scene_with_a_clip_in_an_armed_group_records_nothing) {
  LiveFixture f;
  auto stack = addStack(f);
  Clip clip(stack.low);
  clip.setLength(4);
  clip.getLeafPattern().setNote(0, 0, Note(60, 100, 0));
  f.song().addClip(std::move(clip));
  f.controller.armTrack(stack.group);
  f.player().launchScene(0, f.song().getPlayableTrackIds());
  f.playRows(1);
  CHECK(!f.controller.getTakeGroup());
  CHECK(f.player().clipHighlight(stack.low, 0) == ClipHighlight::PLAYING);
}

TEST(controller_toggling_a_track_armed_with_its_group_disarms_the_group) {
  LiveFixture f;
  auto stack = addStack(f);
  f.controller.armTrack(stack.group);
  f.player().launchSlot(stack.group, 0);
  f.playRows(1);
  CHECK(f.controller.isClipRecording(stack.high));
  f.controller.toggleTrackArmed(stack.low);
  CHECK(!f.controller.hasAnyTrackArmed());
  CHECK(!f.controller.isAnyClipRecording());
  f.controller.toggleTrackArmed(stack.low); // then it can be armed itself
  CHECK(f.controller.getArmedTrack() == stack.low);
  CHECK(!f.controller.isTrackArmed(stack.high));
}

TEST(clip_player_with_record_arm_on_an_armed_groups_slot_goes_into_the_arrangement) {
  LiveFixture f;
  auto stack = addStack(f);
  for (int id : {stack.low, stack.high}) {
    Clip clip(id);
    clip.setLength(4);
    clip.getLeafPattern().setNote(0, 0, Note(60, 100, 0));
    f.song().addClip(std::move(clip));
  }
  f.controller.armArrangementRecord();
  CHECK(f.controller.getArmedTrack() == stack.group);
  f.controller.togglePlaying();
  f.playRows(1);
  f.player().launchSlot(stack.group, 0);
  f.playRows(5);
  for (int id : {stack.low, stack.high}) {
    CHECK(resolveInstanceAt(f.song(), id, 5).clip_index == 0);
    CHECK(!f.player().isTakenOver(id));
  }
}

TEST(clip_player_group_take_keeps_a_second_voice_within_the_note_columns) {
  LiveFixture f;
  auto stack = addStack(f);
  auto now = std::chrono::steady_clock::now();
  f.controller.setClock([&now]() { return now; });
  f.controller.armTrack(stack.group);
  f.player().launchSlot(stack.group, 0);
  f.playRows(1);
  auto & player = f.controller.chordPlayer();
  auto settle = [&]() {
    now += std::chrono::milliseconds(100);
    player.tick();
  };
  // The Tenor of a bass key with Shift, then an Alto whose anchor goes where its closing note sounds.
  player.press(1, stack.group, 0, 94, std::nullopt, true, true, true);
  settle();
  player.press(2, stack.group, 0, 200, std::nullopt, true, false, true);
  settle();
  player.release(2);
  player.release(1);

  auto clips = f.song().getClips(stack.high);
  CHECK(clips.size() == 1);
  if (clips.size() != 1) return;
  auto pattern = clips[0].getLeafPattern();
  int first = 0, second = 0;
  for (const auto & [row, notes] : pattern.getNotesByRow()) {
    CHECK(notes.size() <= static_cast<size_t>(LeafTrack::kMaxNoteColumns));
    for (size_t c = 0; c < notes.size(); c++) {
      if (notes[c].isDefined()) (c < 8 ? first : second)++;
    }
  }
  CHECK(first > 0);
  CHECK(second > 0);
}

// A take keeps the selection on its track while the transport plays. Paused, it leaves it free, and has it back when it plays on.
TEST(clip_player_a_paused_take_lets_the_selection_go_until_it_plays_on) {
  for (bool queued : {false, true}) {
    LiveFixture f;
    const int taking = f.addTrack(0), other = f.addTrack(0);
    if (queued) {
      f.controller.togglePlaying();
      f.playRows(2);
    }
    f.controller.armTrack(taking);
    f.player().launchSlot(taking, 0);
    f.playRows(1);
    CHECK(f.controller.isClipRecording(taking) == !queued && f.player().hasQueuedTake() == queued);
    f.song().setCurrentTrackId(other);
    CHECK(f.song().getCurrentTrackId() == taking);

    f.controller.togglePlaying();
    f.applyEvents();
    f.sendSnapshot();
    f.player().tick();
    f.song().setCurrentTrackId(other);
    CHECK(f.song().getCurrentTrackId() == other);

    f.controller.togglePlaying();
    f.playRows(4);
    CHECK(f.controller.isClipRecording(taking));
    CHECK(f.song().getCurrentTrackId() == taking && f.song().isTrackPinned());
  }
}

// Disarmed before its bar, a take never starts.
TEST(clip_player_disarming_forgets_a_take_waiting_for_its_bar) {
  LiveFixture f;
  const int taking = f.addTrack(0), other = f.addTrack(0);
  f.controller.togglePlaying();
  f.playRows(2);
  f.controller.armTrack(taking);
  f.player().launchSlot(taking, 0);
  f.controller.disarmTrack(taking);
  CHECK(!f.player().hasQueuedTake());
  f.song().setCurrentTrackId(other);
  CHECK(f.song().getCurrentTrackId() == other);
  f.playRows(6);
  CHECK(!f.controller.isAnyClipRecording());
}
