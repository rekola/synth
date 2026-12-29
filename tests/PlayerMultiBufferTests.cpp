#include "TestFramework.h"
#include "Sf2Fixture.h"

#include "../src/model/Song.h"
#include "../src/model/InstrumentTrack.h"
#include "../src/model/SampleTrack.h"
#include "../src/state/SampleTrackState.h"
#include "../src/state/SongState.h"
#include "../src/state/TrackInfo.h"
#include "../src/instruments/Oscillator.h"
#include "../src/instruments/WaveformType.h"
#include "../src/instruments/GenericInstrument.h"
#include "../src/ambisonic/MixerFactory.h"
#include "../src/ambisonic/MixerType.h"
#include "../src/ambisonic/Mixer.h"
#include "../src/ambisonic/ChannelConfiguration.h"
#include "../src/audio/AudioBuffer.h"
#include "../src/Controller.h"
#include "../src/playback/Player.h"
#include "../src/playback/PlaybackControlEvent.h"

#include <algorithm>
#include <cmath>
#include <unordered_map>

using namespace std;

namespace {

// Same shape as PercussionTrackTests.cpp's own renderRowPeak() - "was
// anything audible" without needing bit-exact waveform comparison.
float peakOf(const AudioBuffer & master, const Mixer & mixer) {
  float peak = 0.0f;
  for (int c = 0; c < mixer.getOutChannels(); c++) {
    auto data = master.getChannelData(c);
    for (int i = 0; i < master.numberOfFrames(); i++) peak = std::max(peak, std::fabs(data[i]));
  }
  return peak;
}

} // namespace

// Player.cpp's PLAY handling demotes whatever was previously the playing
// buffer to isPlaying(false) rather than tearing its SongState down (see
// the per-buffer editing/playback-state plan's Part B) - this is the
// SongState-level guarantee that relies on: a demoted buffer's own
// already-triggered voices must keep sounding (SongState::renderBlock()'s
// isPlaying()-gated block only ever skips *scheduling new notes*, never
// rendering whatever's already active - see its own comment), and a
// shared Mixer must correctly accumulate two independent SongStates'
// output in the same block without one's own renderBlock() call wiping
// out the other's (the reset_mixer parameter).
TEST(demoted_songstate_keeps_ringing_a_held_voice_while_the_new_playing_state_advances) {
  Song song_a;
  song_a.addInstrument(make_unique<Oscillator>(WaveformType::SINE));
  auto & track_a = song_a.addTrack(make_unique<InstrumentTrack>(0));
  auto scene_a = song_a.getArrangement();
  scene_a.setNote(0, track_a.getInternalId(), 0, Note(60, 100)); // never followed by a note-off - held indefinitely

  Song song_b;
  song_b.addInstrument(make_unique<Oscillator>(WaveformType::SINE));
  auto & track_b = song_b.addTrack(make_unique<InstrumentTrack>(0));
  auto scene_b = song_b.getArrangement();
  scene_b.setNote(0, track_b.getInternalId(), 0, Note(67, 100));

  ChannelConfiguration config(44100, 1);
  auto mixer = createMixer(config, MixerType::AMBISONIC_STEREO);
  SongState state_a(config), state_b(config);
  state_a.initialize(song_a);
  state_b.initialize(song_b);

  int row_samples = config.getSampleInterval(song_a.getTempo());

  // Buffer A starts playing first, triggering its held note.
  state_a.setIsPlaying(true);
  mixer->reset();
  state_a.renderBlock(row_samples, song_a, *mixer, false);
  CHECK(state_a.getVoiceCount() > 0);

  // Buffer B now takes over the "playing" role - mirrors Player.cpp's PLAY
  // handling exactly: A is demoted (isPlaying(false)),
  // never torn down.
  state_a.setIsPlaying(false);
  state_b.setIsPlaying(true);

  auto absolute_before = state_a.getAbsolutePosition();

  // Both render into the *same* mixer this block, mirroring Player::play()'s
  // own multi-buffer render loop: one reset(), then every live SongState's
  // own renderBlock(..., false).
  mixer->reset();
  state_a.renderBlock(row_samples, song_a, *mixer, false);
  state_b.renderBlock(row_samples, song_b, *mixer, false);
  auto master = mixer->encode();

  // A's held note is still sounding - it never got a note-off, and
  // isPlaying(false) only stops *new* scheduling, not what's already
  // active - and its own position stayed frozen, since it's no longer the
  // playing buffer.
  CHECK(state_a.getVoiceCount() > 0);
  CHECK(state_a.getAbsolutePosition() == absolute_before);
  CHECK(!state_a.isPlaying());

  // B is now the one actually driving the transport, and its own note has
  // started sounding too.
  CHECK(state_b.isPlaying());
  CHECK(state_b.getVoiceCount() > 0);

  // The shared mixer's combined output carries real audio - proof the
  // reset_mixer=false accumulation captured both sources this block, not
  // just whichever was rendered last.
  CHECK(peakOf(master, *mixer) > 1e-4f);
}

// The bug Player.cpp's stateFor() eager tree-build guards against: a
// freshly-initialize()'d SongState has no child TrackStates yet - they're
// only created lazily, either by Track::getState() (what stateFor() now
// calls explicitly, for every track, right after initialize()) or
// incidentally by SongState::renderBlock()'s own per-track loop (which a
// brand-new per-buffer SongState hasn't had a chance to run even once by
// the moment its very first PLAY_NOTE event arrives). A plain
// state.getChildByInternalId() lookup - all
// Player::handlePlaybackControlEvent()'s PLAY_NOTE/STOP_NOTE/SET_TRACK_*/
// etc. handlers ever do - finds nothing until one of those two has run;
// without stateFor()'s explicit fix, a fresh buffer's very first note
// silently found no track to play at all.
TEST(fresh_songstate_has_no_track_state_until_getstate_or_a_render_builds_it) {
  Song song;
  song.addInstrument(make_unique<Oscillator>(WaveformType::SINE));
  auto & track = song.addTrack(make_unique<InstrumentTrack>(0));

  ChannelConfiguration config(44100, 1);
  SongState state(config);
  state.initialize(song);

  CHECK(state.getChildByInternalId(track.getInternalId()) == nullptr);
  track.getState(state, state.getSongStructure()); // the fix - Player::stateFor() calls this for every track eagerly
  CHECK(state.getChildByInternalId(track.getInternalId()) != nullptr);
}

// Row navigation while stopped (SET_POSITION/MOVE_POSITION) must not give
// a buffer its own permanent, forever-rendered live SongState just from
// being scrolled through - see Player.h's pending_positions_ comment.
TEST(set_position_on_a_never_sounded_buffer_creates_no_live_state) {
  ChannelConfiguration config(44100, 1);
  Controller controller(config);
  controller.switchToBuffer(controller.freshBufferName());
  auto buffer_name = controller.getCurrentSongName();

  Player player(config, &controller);
  PlaybackControlEvent set_pos(PlaybackControlEvent::SET_POSITION, buffer_name, 40, 0);
  player.handlePlaybackControlEvent(set_pos);

  CHECK(player.getLiveStatePosition(buffer_name) == -1);
}

// A row navigated to before the buffer had any live state must still be
// honored once something actually makes it sound, not silently dropped
// back to row 0.
TEST(a_pending_position_is_applied_once_the_buffer_actually_makes_sound) {
  ChannelConfiguration config(44100, 1);
  Controller controller(config);
  controller.switchToBuffer(controller.freshBufferName());
  auto buffer_name = controller.getCurrentSongName();

  auto & song = controller.getSong();
  song.addInstrument(make_unique<Oscillator>(WaveformType::SINE));
  auto & track = song.addTrack(make_unique<InstrumentTrack>(0));

  Player player(config, &controller);

  PlaybackControlEvent set_pos(PlaybackControlEvent::SET_POSITION, buffer_name, 40, 0);
  player.handlePlaybackControlEvent(set_pos);
  CHECK(player.getLiveStatePosition(buffer_name) == -1);

  PlaybackControlEvent play_note(PlaybackControlEvent::PLAY_NOTE, buffer_name, track.getInternalId(), 0, 60, 100);
  player.handlePlaybackControlEvent(play_note);

  CHECK(player.getLiveStatePosition(buffer_name) == 40);
}

// Reproduction for a reported regression: percussion note-off stopped
// working. Exercises the real live-input path (Player::handlePlaybackControlEvent()'s
// PLAY_NOTE/STOP_NOTE, through stateFor()'s own eager tree-build), not the
// pattern-driven scheduling loop a different, model-level test already
// covers - this is where a track-state-tree nesting bug would actually show.
TEST(live_note_off_reclaims_the_voice) {
  ChannelConfiguration config(44100, 1);
  Controller controller(config);
  controller.switchToBuffer(controller.freshBufferName());
  auto buffer_name = controller.getCurrentSongName();

  auto & song = controller.getSong();
  song.addInstrument(make_unique<Oscillator>(WaveformType::SINE));
  auto & track = song.addTrack(make_unique<InstrumentTrack>(0));

  Player player(config, &controller);

  PlaybackControlEvent play_note(PlaybackControlEvent::PLAY_NOTE, buffer_name, track.getInternalId(), 0, 60, 100);
  player.handlePlaybackControlEvent(play_note);

  auto * state = player.getLiveStateForTest(buffer_name);
  CHECK(state != nullptr);
  if (!state) return;
  CHECK(state->getVoiceCount() > 0);

  PlaybackControlEvent stop_note(PlaybackControlEvent::STOP_NOTE, buffer_name, track.getInternalId(), 0, 0, 0);
  player.handlePlaybackControlEvent(stop_note);

  // Voice release/reclaim needs real render blocks to progress past the
  // note-off, same as the model-level lifecycle tests elsewhere.
  auto mixer = createMixer(config, MixerType::AMBISONIC_STEREO);
  for (int block = 0; block < 200; block++) state->renderBlock(256, song, *mixer);

  CHECK(state->getVoiceCount() == 0);
}

// GLIDE_TRACK_SEND_A end to end through the real event path (the same one
// Controller::glideTrackSendA() pushes into, LaunchpadManager's own
// resolveSendFaderTarget()'s eventual caller) - parameter2/parameter3
// encoded exactly as Controller::glideTrackSendA() itself would now
// (target in tenths of a dB, not linear gain - PlaybackControlEvent.h's
// own comment on why; duration in milliseconds), proving Player.cpp's own
// ms-to-frames conversion (via this buffer's real sample rate) lands a
// glide that's genuinely still in flight partway through its own
// duration, not already settled, checked in dB (the ramp's own space, not
// linear gain - see LeafTrackState.h's own comment on why that
// distinction matters here).
TEST(glide_track_send_a_event_interpolates_over_its_own_duration) {
  ChannelConfiguration config(44100, 1);
  Controller controller(config);
  controller.switchToBuffer(controller.freshBufferName());
  auto buffer_name = controller.getCurrentSongName();

  auto & song = controller.getSong();
  song.addInstrument(make_unique<Oscillator>(WaveformType::SINE));
  auto & track = song.addTrack(make_unique<InstrumentTrack>(0));

  Player player(config, &controller);

  // A known, non-extreme starting point (-40dB) via the plain instant
  // setter - SET_TRACK_SEND_A's own linear-gain*1000 encoding, unrelated
  // to the glide event below.
  PlaybackControlEvent set_start(PlaybackControlEvent::SET_TRACK_SEND_A, buffer_name, track.getInternalId(),
    static_cast<int>(powf(10.0f, -40.0f * 0.05f) * 1000.0f + 0.5f));
  player.handlePlaybackControlEvent(set_start);

  int duration_ms = 100;
  PlaybackControlEvent glide(PlaybackControlEvent::GLIDE_TRACK_SEND_A, buffer_name, track.getInternalId(),
    0 /* target 0dB/unity, tenths */, duration_ms);
  player.handlePlaybackControlEvent(glide);

  auto * state = player.getLiveStateForTest(buffer_name);
  CHECK(state != nullptr);
  if (!state) return;

  auto mixer = createMixer(config, MixerType::AMBISONIC_STEREO);
  int total_frames = config.getAudioOutSampleRate() * duration_ms / 1000;

  std::unordered_map<int, TrackInfo> info;
  state->renderBlock(total_frames / 2, song, *mixer);
  state->getAllTrackInfo(info);
  // Halfway between -40dB and 0dB is -20dB - not roughly -40dB (as a
  // linear-space ramp would still show) or roughly 0dB (an instant jump).
  float halfway_db = 20.0f * log10f(info[track.getInternalId()].getLiveSendA());
  CHECK_NEAR(halfway_db, -20.0f, 1.0f);

  state->renderBlock(total_frames / 2, song, *mixer);
  state->getAllTrackInfo(info);
  CHECK_NEAR(info[track.getInternalId()].getLiveSendA(), 1.0f, 1e-3f); // 0dB = unity
}

// GLIDE_TRACK_AZIMUTH's own equivalent of the Send A test above, through
// the same real event path (Controller::glideTrackAzimuth()'s eventual
// event, LaunchpadManager's own resolveAzimuthFaderTarget() the caller
// that fires it for a live Pan press) - parameter2/parameter3 encoded
// exactly as Controller::glideTrackAzimuth() itself would (target degrees
// in tenths, SET_TRACK_AZIMUTH's own fixed-point convention; duration in
// milliseconds), proving Player.cpp's own ms-to-frames conversion lands a
// glide that's genuinely still in flight partway through its own
// duration.
TEST(glide_track_azimuth_event_interpolates_over_its_own_duration) {
  ChannelConfiguration config(44100, 1);
  Controller controller(config);
  controller.switchToBuffer(controller.freshBufferName());
  auto buffer_name = controller.getCurrentSongName();

  auto & song = controller.getSong();
  song.addInstrument(make_unique<Oscillator>(WaveformType::SINE));
  auto & track = song.addTrack(make_unique<InstrumentTrack>(0));

  Player player(config, &controller);

  // A known, non-extreme starting point (-40 degrees) via the plain
  // instant setter - SET_TRACK_AZIMUTH's own tenths-of-a-degree encoding,
  // unrelated to the glide event below.
  PlaybackControlEvent set_start(PlaybackControlEvent::SET_TRACK_AZIMUTH, buffer_name, track.getInternalId(), -400);
  player.handlePlaybackControlEvent(set_start);

  int duration_ms = 100;
  PlaybackControlEvent glide(PlaybackControlEvent::GLIDE_TRACK_AZIMUTH, buffer_name, track.getInternalId(),
    0 /* target 0 degrees, tenths */, duration_ms);
  player.handlePlaybackControlEvent(glide);

  auto * state = player.getLiveStateForTest(buffer_name);
  CHECK(state != nullptr);
  if (!state) return;

  auto mixer = createMixer(config, MixerType::AMBISONIC_STEREO);
  int total_frames = config.getAudioOutSampleRate() * duration_ms / 1000;

  std::unordered_map<int, TrackInfo> info;
  state->renderBlock(total_frames / 2, song, *mixer);
  state->getAllTrackInfo(info);
  CHECK_NEAR(info[track.getInternalId()].getLiveAzimuth(), -20.0f, 1.0f); // halfway between -40 and 0

  state->renderBlock(total_frames / 2, song, *mixer);
  state->getAllTrackInfo(info);
  CHECK_NEAR(info[track.getInternalId()].getLiveAzimuth(), 0.0f, 1e-3f);
}

// OutlineView's own instrument-audition path (PlaybackControlEvent::
// PREVIEW_NOTE/PREVIEW_STOP) - a buffer-agnostic voice with no owning
// Track/live SongState at all, unlike PLAY_NOTE above. "pad.warm" is a
// built-in library path (InstrumentLibrary.cpp), so no song/track/pool
// entry is needed - PREVIEW_NOTE resolves straight off the provider (see PlaybackControlEvent.h's own
// doc comment on why buffer_name is repurposed to carry the name).
TEST(preview_note_sounds_the_named_instrument_and_stop_reclaims_it) {
  ChannelConfiguration config(44100, 1);
  Controller controller(config);
  controller.switchToBuffer(controller.freshBufferName()); // gives getCurrentSong() something to resolve tuning from

  Player player(config, &controller);

  // Nothing previewing yet - renderPreview() must still hand back a
  // correctly frame-sized, zero-channel buffer (Mixer::accumulate() needs
  // that shape every block, not just once something is sounding).
  auto before = player.renderPreview(256);
  CHECK(before.numberOfChannels() == 0);
  CHECK(before.numberOfFrames() == 256);

  PlaybackControlEvent preview_note(PlaybackControlEvent::PREVIEW_NOTE, "pad.warm", 60, 100);
  player.handlePlaybackControlEvent(preview_note);

  auto sounding = player.renderPreview(256);
  CHECK(sounding.numberOfChannels() > 0);
  float peak = 0.0f;
  for (int c = 0; c < sounding.numberOfChannels(); c++) {
    auto data = sounding.getChannelData(c);
    for (int i = 0; i < sounding.numberOfFrames(); i++) peak = std::max(peak, std::fabs(data[i]));
  }
  CHECK(peak > 0.0f);

  PlaybackControlEvent preview_stop(PlaybackControlEvent::PREVIEW_STOP);
  player.handlePlaybackControlEvent(preview_stop);

  // The stopped voice finishes its release tail, then is reclaimed by the
  // render that finds it inactive; after that renderPreview() has nothing
  // left to render at all.
  auto after_stop = player.renderPreview(256);
  for (int blocks = 0; after_stop.numberOfChannels() > 0 && blocks < 1000; blocks++) after_stop = player.renderPreview(256);
  CHECK(after_stop.numberOfChannels() == 0);
}

// PREVIEW_COLUMN_NOTE keeps a voice for each column, so a chord sounds at once and a column ends alone; PREVIEW_STOP ends all.
TEST(preview_column_notes_sound_together_and_end_by_column) {
  ChannelConfiguration config(44100, 1);
  Controller controller(config);
  controller.switchToBuffer(controller.freshBufferName());
  Player player(config, &controller);

  for (int column = 0; column < 3; column++) {
    PlaybackControlEvent note(PlaybackControlEvent::PREVIEW_COLUMN_NOTE, "pad.warm", 60 + column, 100, column);
    player.handlePlaybackControlEvent(note);
  }
  CHECK(player.getPreviewVoiceCountForTest() == 3);

  // A note in a column already sounding hands the old one off to finish its release.
  PlaybackControlEvent again(PlaybackControlEvent::PREVIEW_COLUMN_NOTE, "pad.warm", 70, 100, 1);
  player.handlePlaybackControlEvent(again);
  CHECK(player.getPreviewVoiceCountForTest() == 4);

  PlaybackControlEvent stop_column(PlaybackControlEvent::PREVIEW_COLUMN_STOP, "", 0);
  player.handlePlaybackControlEvent(stop_column);
  CHECK(player.getPreviewVoiceCountForTest() == 4); // moved to its release, not cut

  PlaybackControlEvent stop(PlaybackControlEvent::PREVIEW_STOP);
  player.handlePlaybackControlEvent(stop);
  auto after = player.renderPreview(256);
  for (int blocks = 0; after.numberOfChannels() > 0 && blocks < 1000; blocks++) after = player.renderPreview(256);
  CHECK(after.numberOfChannels() == 0);
  CHECK(player.getPreviewVoiceCountForTest() == 0);
}

// Regression: retriggering PREVIEW_NOTE while a preview note is already
// sounding used to just destroy the old VoiceState outright (a plain
// unique_ptr assignment) - a hard cut mid-waveform, an audible click,
// reported as happening when auditioning several instruments in quick
// succession. Fixed to release the old voice (its own natural
// stopNote(), not fastRelease()'s compressed one - see the next test
// below and Player.h's own preview_note_voice_ comment for why) and hand
// it off to preview_voices_ to finish its own tail instead - checked
// structurally here (both voices still count right after retriggering,
// before renderPreview() has even run once) rather than by trying to
// tell an audible click apart from a legitimately fast attack by ear.
TEST(preview_note_retrigger_releases_the_previous_voice_instead_of_cutting_it) {
  ChannelConfiguration config(44100, 1);
  Controller controller(config);
  controller.switchToBuffer(controller.freshBufferName());

  Player player(config, &controller);

  PlaybackControlEvent first(PlaybackControlEvent::PREVIEW_NOTE, "pad.warm", 60, 100);
  player.handlePlaybackControlEvent(first);
  CHECK(player.getPreviewVoiceCountForTest() == 1);

  PlaybackControlEvent second(PlaybackControlEvent::PREVIEW_NOTE, "pad.warm", 64, 100);
  player.handlePlaybackControlEvent(second);
  // The first voice must still be there - handed off, not destroyed.
  CHECK(player.getPreviewVoiceCountForTest() == 2);

  // Eventually reclaimed once its tail actually finishes (a plain leaf
  // voice like this one has no release tail of its own to wait out - see
  // the next test's own comment - so this happens on the very next
  // render, same as it always did).
  bool reclaimed = false;
  for (int i = 0; i < 200 && !reclaimed; i++) {
    player.renderPreview(256);
    if (player.getPreviewVoiceCountForTest() == 1) reclaimed = true;
  }
  CHECK(reclaimed);
}

// Regression: the fix above originally used fastRelease() (a compressed
// ~10ms release, borrowed from InstrumentTrackState::retriggerVoices()'s
// own same-identity reclaim, which exists to bound real polyphony under
// rapid retriggering in an actual performance - a concern this
// single-slot preview context doesn't share). Measured directly: for a
// slow-attack instrument (PadSynth's own choir/pad presets, ~0.4-0.5s
// attack), forcing the just-released voice's level to collapse in 10ms
// while the newly-retriggered voice's own attack was still barely
// audible left a real ~85% RMS dip for the first several milliseconds
// after every retrigger - not a genuine sample-level discontinuity, but
// a real, audible dropout easily mistaken for a click, and the actual
// cause behind reports of clicking while auditioning choir/pad presets
// (not, as first suspected, PadSynth's own wavetable build latency).
// Fixed by using the old voice's own natural stopNote() release instead
// (Player.h's own preview_note_voice_ comment) - for a long-release
// instrument like this one, that keeps it close to full level right
// through the new voice's attack ramp, closing the gap. Checked here by
// rendering a small block immediately after retriggering (well within
// the old fastRelease()'s ~10ms collapse window, so a regression back to
// it would fail this) and confirming the block's level hasn't dropped
// toward silence.
TEST(preview_note_retrigger_does_not_dip_a_slow_attack_instrument) {
  ChannelConfiguration config(44100, 1);
  Controller controller(config);
  controller.switchToBuffer(controller.freshBufferName());

  Player player(config, &controller);

  PlaybackControlEvent first(PlaybackControlEvent::PREVIEW_NOTE, "pad.choir", 60, 100);
  player.handlePlaybackControlEvent(first);

  // Well into the attack ramp but short of full sustain - the same
  // "mid-attack, moderate gain" scenario the dip was measured under.
  for (int i = 0; i < 40; i++) player.renderPreview(256);

  auto before_retrigger = player.renderPreview(64);
  float peak_before = 0.0f;
  for (int c = 0; c < before_retrigger.numberOfChannels(); c++) {
    auto data = before_retrigger.getChannelData(c);
    for (int i = 0; i < before_retrigger.numberOfFrames(); i++) peak_before = std::max(peak_before, std::fabs(data[i]));
  }
  CHECK(peak_before > 0.0f);

  PlaybackControlEvent second(PlaybackControlEvent::PREVIEW_NOTE, "pad.choir", 64, 100);
  player.handlePlaybackControlEvent(second);

  // Immediately after retrigger, the newly-retriggered voice's own
  // attack has barely begun, so almost all of this block's level still
  // comes from the just-released old voice.
  auto right_after = player.renderPreview(64);
  float peak_after = 0.0f;
  for (int c = 0; c < right_after.numberOfChannels(); c++) {
    auto data = right_after.getChannelData(c);
    for (int i = 0; i < right_after.numberOfFrames(); i++) peak_after = std::max(peak_after, std::fabs(data[i]));
  }
  // Not a tight bound (the two voices' own encoded channel layouts can
  // differ) - just confirms no collapse toward silence.
  CHECK(peak_after > peak_before * 0.3f);
}

// Gives the controller a generated kit, so that the rhythm previews sound on a machine with no SoundFont. A hit rings
// for about two rows at the default tempo: past its own row, and gone before the next hit of "Waltz" four rows later.
// `font` is the file to write, one per test: the shards of a run share the directory.
static void registerTestKit(Controller & controller, const char * font) {
  using namespace sf2fixture;
  const auto path = std::string(TESTS_SCRATCH_DIR) + "/" + font;
  // decayVolEnv (36) of 0.25 s down to sustainVolEnv (37) of -100 dB.
  writeMinimalSf2(path, {PresetSpec{"SynthTest Kit", 0, {GenSpec{36, -2400}, GenSpec{37, 1000}}, {}}});
  auto & provider = const_cast<InstrumentProvider &>(controller.getInstrumentProvider());
  provider.registerPath("kit", SoundFont(path).createInstrument(0));
}

// Same fix, the rhythm-preview side: retriggering PREVIEW_RHYTHM used to
// clear() preview_voices_ outright, destroying every currently-sounding
// hit mid-waveform. Fixed to fastRelease() them in place instead (Player.h's
// own preview_rhythm_pattern_ comment) - the count right after retriggering
// proves nothing was dropped, only released.
TEST(preview_rhythm_retrigger_releases_still_sounding_hits_instead_of_cutting_them) {
  ChannelConfiguration config(44100, 1);
  Controller controller(config);
  controller.switchToBuffer(controller.freshBufferName());
  registerTestKit(controller, "synth_test_retrigger_kit.sf2");

  Player player(config, &controller);

  PlaybackControlEvent first(PlaybackControlEvent::PREVIEW_RHYTHM, "Waltz");
  player.handlePlaybackControlEvent(first);
  auto interval = config.getSampleInterval(controller.getSong().getTempo());
  player.renderPreview(interval); // row 0's kick fires and is now sounding
  CHECK(player.getPreviewVoiceCountForTest() > 0);
  auto sounding_before_retrigger = player.getPreviewVoiceCountForTest();

  PlaybackControlEvent second(PlaybackControlEvent::PREVIEW_RHYTHM, "Waltz");
  player.handlePlaybackControlEvent(second);
  // Still there, fastRelease()'d in place - retriggering never drops
  // preview_voices_' own existing entries.
  CHECK(player.getPreviewVoiceCountForTest() == sounding_before_retrigger);
}

// A name that resolves to nothing (InstrumentProvider::
// tryGetByLiteralName()/resolvePath() both miss) previews silence rather
// than substituting the provider's own default instrument - see
// PlaybackControlEvent.h's own doc comment on why PREVIEW_NOTE
// deliberately has no such fallback.
TEST(preview_note_with_an_unresolvable_name_previews_silence) {
  ChannelConfiguration config(44100, 1);
  Controller controller(config);
  controller.switchToBuffer(controller.freshBufferName());

  Player player(config, &controller);

  PlaybackControlEvent preview_note(PlaybackControlEvent::PREVIEW_NOTE, "nothing registered under this string", 60, 100);
  player.handlePlaybackControlEvent(preview_note);

  auto data = player.renderPreview(256);
  CHECK(data.numberOfChannels() == 0);
}

// OutlineView's own Song > Instruments (pool) audition path
// (PlaybackControlEvent::PREVIEW_POOL_NOTE/PREVIEW_STOP) - unlike
// PREVIEW_NOTE above, addresses an exact InstrumentPool slot by index
// rather than re-resolving a name, so it needs a real pool entry (added
// and prepare()'d the same way Song::open() prepares every pool entry it
// parses) to preview at all.
TEST(preview_pool_note_sounds_the_indexed_pool_instrument_and_stop_reclaims_it) {
  ChannelConfiguration config(44100, 1);
  Controller controller(config);
  controller.switchToBuffer(controller.freshBufferName());

  auto instrument = make_unique<GenericInstrument>();
  instrument->setFrom("pad.warm");
  instrument->prepare(controller.getInstrumentProvider());
  controller.getSong().addInstrument(move(instrument));

  Player player(config, &controller);

  PlaybackControlEvent preview_note(PlaybackControlEvent::PREVIEW_POOL_NOTE, "", 1, 60, 100); // slot 0 is the starter piano
  player.handlePlaybackControlEvent(preview_note);

  auto sounding = player.renderPreview(256);
  CHECK(sounding.numberOfChannels() > 0);
  float peak = 0.0f;
  for (int c = 0; c < sounding.numberOfChannels(); c++) {
    auto data = sounding.getChannelData(c);
    for (int i = 0; i < sounding.numberOfFrames(); i++) peak = std::max(peak, std::fabs(data[i]));
  }
  CHECK(peak > 0.0f);

  PlaybackControlEvent preview_stop(PlaybackControlEvent::PREVIEW_STOP);
  player.handlePlaybackControlEvent(preview_stop);
  auto after_stop = player.renderPreview(256);
  for (int blocks = 0; after_stop.numberOfChannels() > 0 && blocks < 1000; blocks++) after_stop = player.renderPreview(256); // release tail
  CHECK(after_stop.numberOfChannels() == 0);
}

// An out-of-range pool index (InstrumentPool::getByIndex() misses) previews
// silence rather than crashing or falling back to some other slot.
TEST(preview_pool_note_with_an_out_of_range_index_previews_silence) {
  ChannelConfiguration config(44100, 1);
  Controller controller(config);
  controller.switchToBuffer(controller.freshBufferName());

  Player player(config, &controller);

  PlaybackControlEvent preview_note(PlaybackControlEvent::PREVIEW_POOL_NOTE, "", 99, 60, 100);
  player.handlePlaybackControlEvent(preview_note);

  auto data = player.renderPreview(256);
  CHECK(data.numberOfChannels() == 0);
}

// OutlineView's own Library > Clips rhythm-preview path (PlaybackControlEvent::
// PREVIEW_RHYTHM/PREVIEW_STOP) - unlike PREVIEW_NOTE above, this is a real
// scheduler advancing block by block, spawning a fresh voice for every hit
// as it comes due, looping - not a single ad hoc note. "Waltz" (kick on
// row 0, rim on rows 4 and 8, 12-row/3-4 loop - see RhythmPatternLibrary.cpp)
// is used here as a known, fixed reference pattern.
TEST(preview_rhythm_schedules_its_hits_and_stop_silences_it) {
  ChannelConfiguration config(44100, 1);
  Controller controller(config);
  controller.switchToBuffer(controller.freshBufferName());
  registerTestKit(controller, "synth_test_schedule_kit.sf2");

  Player player(config, &controller);
  auto interval = config.getSampleInterval(controller.getSong().getTempo());

  PlaybackControlEvent preview_rhythm(PlaybackControlEvent::PREVIEW_RHYTHM, "Waltz");
  player.handlePlaybackControlEvent(preview_rhythm);

  // Row 0's kick is scheduled at frame 0 - the very first block already
  // carries real, audible output.
  auto first_row = player.renderPreview(interval);
  CHECK(first_row.numberOfChannels() > 0);
  float peak = 0.0f;
  for (int c = 0; c < first_row.numberOfChannels(); c++) {
    auto data = first_row.getChannelData(c);
    for (int i = 0; i < first_row.numberOfFrames(); i++) peak = std::max(peak, std::fabs(data[i]));
  }
  CHECK(peak > 0.0f);

  // Rows 1-3 let the kick ring out; what sounds from row 4 on is the rim hits at rows 4 and 8, so the scheduler is
  // still firing block after block.
  auto renderRowPeak = [&] {
    float row_peak = 0.0f;
    auto block = player.renderPreview(interval);
    for (int c = 0; c < block.numberOfChannels(); c++) {
      auto data = block.getChannelData(c);
      for (int i = 0; i < block.numberOfFrames(); i++) row_peak = std::max(row_peak, std::fabs(data[i]));
    }
    return row_peak;
  };
  float row_peaks[12] = {};
  for (int row = 1; row < 12; row++) row_peaks[row] = renderRowPeak();
  CHECK(row_peaks[3] < peak * 0.01f);
  CHECK(row_peaks[4] > peak * 0.1f);
  CHECK(row_peaks[7] < peak * 0.01f);
  CHECK(row_peaks[8] > peak * 0.1f);

  PlaybackControlEvent preview_stop(PlaybackControlEvent::PREVIEW_STOP);
  player.handlePlaybackControlEvent(preview_stop);

  // Whatever was still ringing at the moment of PREVIEW_STOP finishes its
  // own release tail within a handful of blocks - once nothing is left to
  // render, renderPreview() reports a zero-channel buffer (its own
  // "nothing previewing" shape - see its own comment). Checking for that
  // exact shape, rather than a decaying envelope's own asymptotic-to-
  // (never quite exactly)-zero amplitude, is what actually distinguishes
  // "fully reclaimed" from "very quiet" here. A whole loop's worth per
  // lap, across several laps: if the scheduler had somehow kept running
  // instead of genuinely stopping, a later lap would flip back to
  // non-zero once row 0's kick came due again - it never does.
  bool ever_reported_silent = false;
  for (int lap = 0; lap < 8; lap++) {
    auto block = player.renderPreview(interval * 12);
    if (block.numberOfChannels() == 0) ever_reported_silent = true;
    else CHECK(!ever_reported_silent); // once silent, must never sound again
  }
  CHECK(ever_reported_silent);
}

// A name that resolves to nothing (findRhythmPattern() misses) previews
// silence rather than crashing or substituting some other pattern.
TEST(preview_rhythm_with_an_unresolvable_name_previews_silence) {
  ChannelConfiguration config(44100, 1);
  Controller controller(config);
  controller.switchToBuffer(controller.freshBufferName());

  Player player(config, &controller);

  PlaybackControlEvent preview_rhythm(PlaybackControlEvent::PREVIEW_RHYTHM, "nothing registered under this name");
  player.handlePlaybackControlEvent(preview_rhythm);

  auto data = player.renderPreview(256);
  CHECK(data.numberOfChannels() == 0);
}

// Regression: Controller's own per-buffer local_position_edit_seq_ counts
// every moveEditPosition()/setEditPosition() call, one per
// MOVE_POSITION/SET_POSITION event pushed - however many of those land
// while the buffer is still stateless (ordinary cursor navigation before
// ever pressing Play) must be reflected in the freshly-built SongState's
// own getPositionEditSeq() too, or Controller::receivePlaybackSnapshot()
// treats every real snapshot as stale relative to its own already-higher
// counter and the displayed playhead/info line simply stops updating
// once playback starts (confirmed - this used to always stamp exactly 1
// regardless of how many navigation events actually preceded it).
TEST(pending_position_edit_seq_reflects_every_navigation_event_before_first_sound) {
  ChannelConfiguration config(44100, 1);
  Controller controller(config);
  controller.switchToBuffer(controller.freshBufferName());
  auto buffer_name = controller.getCurrentSongName();

  auto & song = controller.getSong();
  song.addInstrument(make_unique<Oscillator>(WaveformType::SINE));
  auto & track = song.addTrack(make_unique<InstrumentTrack>(0));

  Player player(config, &controller);

  // Three navigation events before the buffer has ever made a sound -
  // mirrors three moveEditPosition()/setEditPosition() calls, each
  // bumping Controller's own local_position_edit_seq_ by one.
  PlaybackControlEvent set_pos_1(PlaybackControlEvent::SET_POSITION, buffer_name, 10, 0);
  PlaybackControlEvent set_pos_2(PlaybackControlEvent::SET_POSITION, buffer_name, 20, 0);
  PlaybackControlEvent set_pos_3(PlaybackControlEvent::SET_POSITION, buffer_name, 40, 0);
  player.handlePlaybackControlEvent(set_pos_1);
  player.handlePlaybackControlEvent(set_pos_2);
  player.handlePlaybackControlEvent(set_pos_3);
  CHECK(player.getLiveStatePosition(buffer_name) == -1);

  PlaybackControlEvent play_note(PlaybackControlEvent::PLAY_NOTE, buffer_name, track.getInternalId(), 0, 60, 100);
  player.handlePlaybackControlEvent(play_note);

  CHECK(player.getLiveStatePosition(buffer_name) == 40);
  CHECK(player.getLiveStatePositionEditSeq(buffer_name) == 3);
}

// Live input monitoring's routing: once a SampleTrack monitors, captured
// input reaches it through the next block; once it stops, its monitor
// voice fades out.
TEST(monitored_input_reaches_a_monitoring_sample_track_until_it_stops) {
  ChannelConfiguration config(8000, 1);
  Controller controller(config);
  controller.switchToBuffer(controller.freshBufferName());
  auto buffer_name = controller.getCurrentSongName();
  auto & track = controller.getSong().addTrack(make_unique<SampleTrack>());

  Player player(config, &controller);
  PlaybackControlEvent on(PlaybackControlEvent::SET_TRACK_MONITORING, buffer_name, track.getInternalId(), 1);
  player.handlePlaybackControlEvent(on);
  auto * state = player.getLiveStateForTest(buffer_name);
  CHECK(state != nullptr);
  auto * track_state = dynamic_cast<SampleTrackState *>(state->getChildByInternalId(track.getInternalId()));
  CHECK(track_state != nullptr);

  AudioBuffer input(1, 400);
  auto data = input.getChannelData(0);
  for (int i = 0; i < 400; i++) data[i] = 0.5f;
  player.pushMonitoredInput(input, 400);
  player.feedMonitoredInput(state, buffer_name, 400);
  auto rendered = track_state->renderVoices(400);
  CHECK(rendered.getChannelData(0)[399] != 0.0f);

  PlaybackControlEvent off(PlaybackControlEvent::SET_TRACK_MONITORING, buffer_name, track.getInternalId(), 0);
  player.handlePlaybackControlEvent(off);
  track_state->renderVoices(400);
  CHECK(!track_state->isActive());
}

// A swung rhythm previews with its own swing: "Swing"'s ride "and of 2" on
// row 6 is the only hit between rows 6 and 7, and it starts in the first
// quarter of row 6 straight but, at the rhythm's 67%, two thirds of a row in.
TEST(preview_rhythm_applies_the_rhythms_own_swing) {
  ChannelConfiguration config(44100, 1);
  Controller controller(config);
  controller.switchToBuffer(controller.freshBufferName());

  Player player(config, &controller);
  auto interval = config.getSampleInterval(controller.getSong().getTempo());
  CHECK(controller.getSong().getSwing() == 50); // the song's own swing plays no part

  PlaybackControlEvent preview_rhythm(PlaybackControlEvent::PREVIEW_RHYTHM, "Swing");
  player.handlePlaybackControlEvent(preview_rhythm);

  for (int row = 0; row < 6; row++) player.renderPreview(interval);
  auto before = player.getStartedNoteCountForTest();
  int first_quarter_with_a_hit = -1;
  for (int quarter = 0; quarter < 4; quarter++) {
    auto count = player.getStartedNoteCountForTest();
    player.renderPreview(interval / 4);
    if (first_quarter_with_a_hit < 0 && player.getStartedNoteCountForTest() > count) first_quarter_with_a_hit = quarter;
  }
  CHECK(player.getStartedNoteCountForTest() == before + 1); // only the ride
  CHECK(first_quarter_with_a_hit == 2); // 0.67 of a row falls in the third quarter
}

TEST(preview_rhythm_without_swing_hits_on_the_row) {
  ChannelConfiguration config(44100, 1);
  Controller controller(config);
  controller.switchToBuffer(controller.freshBufferName());

  Player player(config, &controller);
  auto interval = config.getSampleInterval(controller.getSong().getTempo());

  PlaybackControlEvent preview_rhythm(PlaybackControlEvent::PREVIEW_RHYTHM, "Foxtrot"); // straight: hi-hat on row 8
  player.handlePlaybackControlEvent(preview_rhythm);
  for (int row = 0; row < 8; row++) player.renderPreview(interval);
  auto count = player.getStartedNoteCountForTest();
  player.renderPreview(interval / 4);
  CHECK(player.getStartedNoteCountForTest() > count); // on the row itself, in its first quarter
}

namespace {

// The frequency of a live note played through Player, from the upward zero
// crossings of the omni channel over a second of audio.
double liveNoteFrequency(Scale scale) {
  ChannelConfiguration config(44100, 1);
  Controller controller(config);
  controller.switchToBuffer(controller.freshBufferName());
  auto buffer_name = controller.getCurrentSongName();
  auto & song = controller.getSong();
  song.setTuning(Tuning::EDO12);
  song.setKey(60);
  song.setScale(scale);
  song.addInstrument(make_unique<Oscillator>(WaveformType::SINE));
  auto & track = song.addTrack(make_unique<InstrumentTrack>(1)); // slot 0 is the starter piano

  Player player(config, &controller);
  PlaybackControlEvent play_note(PlaybackControlEvent::PLAY_NOTE, buffer_name, track.getInternalId(), 0, 63, 100); // D-sharp
  player.handlePlaybackControlEvent(play_note);
  auto * state = player.getLiveStateForTest(buffer_name);
  if (!state) return 0.0;

  auto mixer = createMixer(config, MixerType::AMBISONIC_STEREO);
  vector<float> samples;
  for (int block = 0; block < 44100 / 256; block++) {
    mixer->reset();
    state->renderBlock(256, song, *mixer);
    auto & bus = mixer->getRawBus();
    if (!bus.hasChannel(Channel::Main)) return 0.0;
    auto data = bus.getChannelData(0);
    samples.insert(samples.end(), data, data + bus.numberOfFrames());
  }
  // Interpolated crossings, skipping the attack.
  double first = -1, last = -1;
  int crossings = 0;
  for (size_t i = 4410; i + 1 < samples.size(); i++) {
    if (samples[i] < 0.0f && samples[i + 1] >= 0.0f) {
      double t = static_cast<double>(i) + samples[i] / (samples[i] - samples[i + 1]);
      if (first < 0)
        first = t;
      else
        crossings++;
      last = t;
    }
  }
  return crossings > 0 ? crossings * 44100.0 / (last - first) : 0.0;
}

} // namespace

TEST(a_live_note_of_a_just_scale_sounds_at_its_exact_ratio) {
  auto equal = liveNoteFrequency(Scale::NONE);
  auto just = liveNoteFrequency(Scale::OTONAL);
  CHECK(equal > 0.0 && just > 0.0);
  // 12-EDO D-sharp in an otonal song is 7/6, 33 cents below the equal-tempered step.
  CHECK_NEAR(1200.0 * std::log2(just / equal), -33.0, 1.0);
}

// A fresh buffer plays drums with no `from` authored anywhere: the starter
// percussion track must find the pool's default kit.
TEST(a_fresh_buffer_has_a_resolved_drum_kit) {
  ChannelConfiguration config(44100, 1);
  Controller controller(config);
  controller.switchToBuffer(controller.freshBufferName());
  CHECK(controller.getSong().getInstrumentPool().getDefaultKitInstrument() != nullptr);
}

// The starter tracks sit apart from each other rather than both at the origin.
TEST(a_fresh_buffer_places_its_starter_tracks_apart) {
  ChannelConfiguration config(44100, 1);
  Controller controller(config);
  controller.switchToBuffer(controller.freshBufferName());
  auto & tracks = controller.getSong().getMasterTrack().getChildren();
  CHECK(tracks.size() == 2);
  auto & first = static_cast<const LeafTrack &>(*tracks[0]);
  auto & second = static_cast<const LeafTrack &>(*tracks[1]);
  CHECK(first.getAzimuth() != second.getAzimuth());
  CHECK(first.getDistance() > 0.0f && second.getDistance() > 0.0f);
}

// A fixed key can have two selected ratio identities. Audition must use the
// same fine correction as the authored note, not silently choose the scale's
// default (or play equal temperament as the old preview did).
TEST(preview_pool_plays_the_selected_comma_variant_at_its_frequency) {
  ChannelConfiguration config(44100, 0);
  Controller controller(config);
  controller.switchToBuffer(controller.freshBufferName());
  auto & song = controller.getSong();
  song.setTuning(Tuning::EDO53);
  song.setScale(Scale::OTONAL);
  song.setKey(0);
  const int pool = static_cast<int>(song.getInstrumentPool().getInstruments().size());
  song.addInstrument(make_unique<Oscillator>(WaveformType::SINE));
  const int tonic = 5 * 53;
  const Ratio otonal{15, 8}, utonal{28, 15};
  CHECK(otonal.steps(53) == utonal.steps(53));
  auto measure = [&](int value, std::optional<double> correction = std::nullopt) {
    Player player(config, &controller);
    PlaybackControlEvent note(PlaybackControlEvent::PREVIEW_POOL_NOTE, "", pool, value, 100);
    if (correction) note.setTuningCorrection(*correction);
    player.handlePlaybackControlEvent(note);
    const auto block = player.renderPreview(4096);
    CHECK(block.numberOfChannels() > 0);
    if (block.numberOfChannels() == 0) return 0.0;
    const auto * samples = block.getChannelData(0);
    std::vector<double> crossings;
    for (int i = 1; i < block.numberOfFrames(); ++i) {
      if (samples[i - 1] < 0 && samples[i] >= 0)
        crossings.push_back(i - 1 + static_cast<double>(-samples[i - 1]) / (samples[i] - samples[i - 1]));
    }
    CHECK(crossings.size() >= 3);
    return crossings.size() >= 3 ? 44100.0 * static_cast<double>(crossings.size() - 1) / (crossings.back() - crossings.front()) : 0.0;
  };
  const double c = measure(tonic);
  const auto value = tonic + otonal.steps(53);
  const double b1 = measure(value);
  const double b2 = measure(value, utonal.correctionCents(53));
  CHECK(c > 0.0 && b1 > 0.0 && b2 > 0.0);
  if (c > 0.0 && b1 > 0.0 && b2 > 0.0) {
    CHECK_NEAR(1200.0 * std::log2(b1 / c), otonal.cents(), 0.05);
    CHECK_NEAR(1200.0 * std::log2(b2 / c), utonal.cents(), 0.05);
    CHECK_NEAR(1200.0 * std::log2(b1 / b2), (Ratio{225, 224}).cents(), 0.07);
  }
}

// A chord's later notes carry their delay to the audio thread, which starts them on the frame, within a block or blocks later.
TEST(a_delayed_live_note_starts_on_its_frame_and_a_stop_before_it_forgets_it) {
  ChannelConfiguration config(44100, 1);
  for (int delay : {100, 256, 600}) {
    for (bool stopped : {false, true}) {
      Controller controller(config);
      controller.switchToBuffer(controller.freshBufferName());
      const auto buffer = controller.getCurrentSongName();
      auto & song = controller.getSong();
      song.addInstrument(make_unique<Oscillator>(WaveformType::SINE));
      const int track = song.addTrack(make_unique<InstrumentTrack>(0)).getInternalId();
      Player player(config, &controller);
      PlaybackControlEvent note(PlaybackControlEvent::PLAY_NOTE, buffer, track, 0, 60, 100);
      note.setStartDelay(delay / 44100.0);
      player.handlePlaybackControlEvent(note);
      auto * state = player.getLiveStateForTest(buffer);
      CHECK(state && state->getVoiceCount() > 0);
      if (!state) return;
      PlaybackControlEvent stop(PlaybackControlEvent::STOP_NOTE, buffer, track, 0);
      if (stopped) player.handlePlaybackControlEvent(stop);
      auto mixer = createMixer(config, MixerType::AMBISONIC_STEREO, true);
      int first = -1;
      for (int block = 0; block < 6; block++) {
        state->renderBlock(256, song, *mixer);
        const auto out = mixer->encode();
        for (int i = 0; i < out.numberOfFrames() && first < 0; i++) {
          if (std::fabs(out.getChannelData(0)[i]) > 1e-7f) first = block * 256 + i;
        }
      }
      if (stopped) {
        CHECK(first < 0 && state->getVoiceCount() == 0);
      } else {
        CHECK(first >= delay && first < delay + 64);
      }
    }
  }
}

TEST(a_delayed_preview_note_starts_on_its_frame_and_a_stop_before_it_forgets_it) {
  ChannelConfiguration config(44100, 1);
  for (bool stopped : {false, true}) {
    Controller controller(config);
    controller.switchToBuffer(controller.freshBufferName());
    Player player(config, &controller);
    PlaybackControlEvent note(PlaybackControlEvent::PREVIEW_COLUMN_NOTE, "pad.warm", 60, 100, 0);
    note.setStartDelay(300 / 44100.0);
    player.handlePlaybackControlEvent(note);
    CHECK(player.renderPreview(256).numberOfChannels() == 0);
    if (stopped) {
      PlaybackControlEvent stop(PlaybackControlEvent::PREVIEW_COLUMN_STOP, "", 0);
      player.handlePlaybackControlEvent(stop);
      CHECK(player.getPreviewVoiceCountForTest() == 0);
      continue;
    }
    const auto out = player.renderPreview(256);
    CHECK(out.numberOfChannels() > 0 && out.numberOfFrames() == 256);
    if (out.numberOfChannels() == 0) continue;
    float before = 0.0f, after = 0.0f;
    for (int i = 0; i < 256; i++) (i < 44 ? before : after) += std::fabs(out.getChannelData(0)[i]);
    CHECK(before == 0.0f && after > 0.0f);
  }
}
