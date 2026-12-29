#ifndef _PLAYBACKCONTROLEVENT_H_
#define _PLAYBACKCONTROLEVENT_H_

#include <optional>
#include <string>
#include <utility>

class PlaybackControlEvent {
 public:
  // SONG_CHANGED is gone - Player no longer keeps one global SongState
  // rebuilt from scratch on every buffer switch (that rebuild was also
  // what caused an XRUN on every switch - see Player.cpp's own history);
  // it now keeps one live SongState per buffer that's actually made sound
  // (see the per-buffer editing/playback-state plan's Part B), lazily
  // get-or-created directly off each event's own buffer_name, so no
  // separate "the active buffer changed" notification is needed at all.
  // BUFFER_KILLED/BUFFER_RENAMED replace the bookkeeping SONG_CHANGED used
  // to fold in for those two specific cases.
  // QUEUE_LAUNCH: Live View launch/stop/return-to-arrangement
  // for one track at the next bar (SongState::queueLaunch()) -
  // parameter1 = track_id, parameter2 = the target (a clip index or a
  // LiveTrackInfo constant), parameter3 = ClipPlayer's sequence
  // number. SILENCE_LIVE: stops every launched clip now
  // (SongState::silenceLive()) - parameter1 = the sequence number.
  //
  // QUEUE_SCENE_CHANGE: a launched scene's tempo and time signature
  // (SongState::queueSceneChange()) - parameter1 = tempo (0: none),
  // parameter2 = numerator * 100 + denominator (0: none), parameter3 =
  // flags (1: hand the bars back to the song's, 2: apply at the first row
  // played rather than on a bar), parameter4 = the sequence number,
  // parameter5 = the launched scene's index + 1 (0: not a scene launch), which
  // the scene's follow action counts from.
  //
  // BATCH_BEGIN/BATCH_END: Player holds every event between them and
  // handles them together once BATCH_END arrives, so one gesture that
  // sends several events (a scene launch) is never split across a bar.
  //
  // SHIFT_LIVE_POSITION: moves every launched clip's playhead by
  // parameter1 rows (SongState::shiftLive()) - parameter2 = the
  // sequence number.
  //
  // PREVIEW_NOTE/PREVIEW_POOL_NOTE/PREVIEW_RHYTHM/PREVIEW_STOP:
  // OutlineView's own instrument/rhythm audition path, before anything is
  // ever committed to a song (see Song::addInstrument()/OutlineView.cpp's
  // own Key::Enter handling for that separate, actually-persisted
  // action). Buffer-agnostic like TERMINATE/MIXER_CHANGED below (there is
  // no owning Track, let alone buffer - nothing being previewed is part
  // of any song yet, PREVIEW_POOL_NOTE included: it addresses a slot in
  // the current song's own instrument pool, not any track), so
  // buffer_name is repurposed: for PREVIEW_NOTE, a Library > Instruments
  // row's own literal/taxonomy name (whatever InstrumentProvider::
  // tryGetByLiteralName()/resolvePath() can resolve) with parameter1/
  // parameter2 the MIDI note value/velocity; for PREVIEW_POOL_NOTE,
  // buffer_name is unused and parameter1/parameter2/parameter3 carry the
  // Song > Instruments row's own pool index (InstrumentPool::getByIndex())/
  // MIDI note value/velocity instead - resolving the exact pool slot
  // rather than re-resolving a name means a slot's own generator
  // overrides or custom Oscillator parameters are heard exactly as
  // authored, not the provider's generic entry for that name; for
  // PREVIEW_RHYTHM, a RhythmPatternLibrary.h entry's own name
  // (findRhythmPattern()). PREVIEW_NOTE/PREVIEW_POOL_NOTE/PREVIEW_RHYTHM
  // each replace whatever that same kind of preview was already doing
  // outright (Player.h's own preview_note_voice_/preview_rhythm_pattern_ -
  // PREVIEW_NOTE and PREVIEW_POOL_NOTE share the one preview_note_voice_
  // slot, so starting either one retriggers the other); PREVIEW_STOP
  // releases all of them at once (a no-op for whichever weren't doing
  // anything).
  // GLIDE_TRACK_SEND_A/B/MAIN: the server-side-glide counterpart of
  // SET_TRACK_SEND_A/B/MAIN - a Launchpad fader press's own (target,
  // velocity-derived duration) triplet, not an instant value. parameter1 =
  // track_id, parameter2 = target in tenths of a dB (SET_TRACK_AZIMUTH's
  // own fixed-point convention, not SET_TRACK_SEND_A/B/MAIN's linear-gain
  // one - the engine's own ramp interpolates in dB, the same space the
  // Launchpad row layout this is driven from is itself linear in, so
  // that's what travels over the wire too, converted to linear gain only
  // once actually applied - see LeafTrackState.h's own comment on why),
  // parameter3 = duration in milliseconds. Handled by starting a
  // LeafTrackState::glideSendMain()/A()/B() ramp (Player.cpp) rather than
  // setting the value outright.
  // GLIDE_TRACK_AZIMUTH: Pan's own equivalent - parameter1 = track_id,
  // parameter2 = target degrees in tenths (SET_TRACK_AZIMUTH's own
  // fixed-point convention), parameter3 = duration in milliseconds.
  // Handled by starting a LeafTrackState::glideAzimuth() ramp, which picks
  // its own travel direction (see that method's own comment).
  // SET_TRACK_MONITORING: parameter1 = a SampleTrack's id, parameter2 = 1
  // while its live audio input should be heard (Controller::
  // isMonitoring()), 0 once it shouldn't.
  // SET_REALTIME_TRACK: parameter1 = a track, parameter2 = 1 to have it in the
  // realtime set, 0 to take it out. With buffered tracks the set's tracks are
  // rendered at the playhead, the others a lead ahead, and one taken out stays
  // a while (SongState::setRealtimeTracks()). Controller::syncMonitoring() sends
  // the changes of the set of tracks live input may reach.
  // SET_PERFORMANCE: a performance effect held on a track
  // (SongState::setPerformance()) - parameter1 = track_id, parameter2 = the
  // PerformanceEffect, parameter3 = pressure 0-127, or performance::kRelease.
  // GLIDE_NOTE: a held key hammered on (live): parameter1 = track_id, parameter2 = the note column, parameter3 = the note's
  // value, parameter4 = the glide command's code (sixteenths of a step a row, FF instant), parameter5 = velocity. The note
  // sounding in the column glides to the note and is not struck again; with nothing sounding it plays as usual.
  // SET_METRONOME: parameter1 = 1 to click on every beat while the
  // transport plays, 0 to stop. buffer_name is unused.
  // SET_CAPTURE_DEVICE/SET_PLAYBACK_DEVICE: switch the audio input/output
  // (AudioAPI::setCaptureDevice()/setPlaybackDevice()). buffer_name is
  // repurposed for the device name (a DeviceSettings audio name, "" for the
  // system default); there is no owning buffer.
  enum Type { PLAY = 1,
              STOP,
              TERMINATE,
              MOVE_POSITION,
              CLEAR_VOICES,
              PLAY_NOTE,
              STOP_NOTE,
              STOP_ALL_NOTES,
              NOTE_PRESSURE,
              MIXER_CHANGED,
              SET_TRACK_MUTED,
              SET_TRACK_SOLO,
              SET_TRACK_SEND_A,
              SET_TRACK_SEND_B,
              SET_TRACK_SEND_MAIN,
              SET_TRACK_AZIMUTH,
              SET_TRACK_ELEVATION, // tenths of a degree
              SET_TRACK_DISTANCE,  // millimeters
              CHANNEL_PRESSURE,
              SET_RECORDING_MUTE,
              SET_POSITION,
              BUFFER_KILLED,
              BUFFER_RENAMED,
              QUEUE_LAUNCH,
              SILENCE_LIVE,
              PREVIEW_NOTE,
              PREVIEW_POOL_NOTE,
              PREVIEW_RHYTHM,
              PREVIEW_STOP,
              GLIDE_TRACK_SEND_A,
              GLIDE_TRACK_SEND_B,
              GLIDE_TRACK_SEND_MAIN,
              GLIDE_TRACK_AZIMUTH,
              SET_TRACK_MONITORING,
              SET_REALTIME_TRACK,
              SHIFT_LIVE_POSITION,
              SET_METRONOME,
              QUEUE_SCENE_CHANGE,
              BATCH_BEGIN,
              BATCH_END,
              SET_CAPTURE_DEVICE,
              SET_PLAYBACK_DEVICE,
              SET_PERFORMANCE,
              GLIDE_NOTE,
              PREVIEW_COLUMN_NOTE,
              PREVIEW_COLUMN_STOP,
              PREVIEW_COLUMN_GLIDE };

  // PREVIEW_COLUMN_NOTE/PREVIEW_COLUMN_STOP: a preview voice kept by column, so
  // several sound at once (a chord) and each can end alone. PREVIEW_COLUMN_NOTE:
  // buffer_name the library instrument's name as for PREVIEW_NOTE, parameter1 the
  // note, parameter2 the velocity, parameter3 the column; a note already in that
  // column ends first. PREVIEW_COLUMN_STOP: parameter1 the column. PREVIEW_COLUMN_GLIDE:
  // the column's note glides to parameter2 at the rate code parameter3 (as GLIDE_NOTE), parameter1 the column.
  // buffer_name is the library instrument for a fallback strike when no held voice can bend. PREVIEW_STOP
  // ends them all.

  // buffer_name says which open buffer this event targets - required for
  // every type except the genuinely buffer-agnostic ones (TERMINATE,
  // MIXER_CHANGED: process-/device-wide, never song-specific; PREVIEW_NOTE/
  // PREVIEW_RHYTHM: repurpose the field for a name instead, see Type's own
  // comment; PREVIEW_POOL_NOTE: repurposes parameter1 for a pool index
  // instead, buffer_name left empty), which simply leave it at its
  // default empty string (PREVIEW_NOTE/PREVIEW_RHYTHM always set it, just
  // not to a real buffer name).
  PlaybackControlEvent(Type _type, std::string _buffer_name = "", int _parameter1 = 0, int _parameter2 = 0, int _parameter3 = 0, int _parameter4 = 0, int _parameter5 = 0)
      : type(_type), buffer_name(std::move(_buffer_name)), parameter1(_parameter1), parameter2(_parameter2), parameter3(_parameter3), parameter4(_parameter4), parameter5(_parameter5) {}

  // BUFFER_RENAMED only: buffer_name carries the *old* name (whatever
  // Player's own live_states_/playing_buffer_name_ still call it),
  // new_buffer_name the name it's being renamed to - Player rekeys
  // (rather than drops and re-creates) so a still-live SongState's voices/
  // release tail survive the rename, same as any other buffer switch.
  PlaybackControlEvent(Type _type, std::string _old_buffer_name, std::string _new_buffer_name)
    : type(_type), buffer_name(std::move(_old_buffer_name)), new_buffer_name(std::move(_new_buffer_name)) { }

  Type getType() const { return type; }
  const std::string & getBufferName() const { return buffer_name; }
  const std::string & getNewBufferName() const { return new_buffer_name; }
  int getParameter1() const { return parameter1; }
  int getParameter2() const { return parameter2; }
  int getParameter3() const { return parameter3; }
  int getParameter4() const { return parameter4; }
  int getParameter5() const { return parameter5; }

  // Authored/selected pitch correction for a note or glide target. Absent:
  // use the song's fixed scale correction. Zero explicitly means no correction.
  void setTuningCorrection(double cents) { tuning_correction_ = cents; }
  std::optional<double> getTuningCorrection() const { return tuning_correction_; }

  // PLAY_NOTE and PREVIEW_COLUMN_NOTE: how long after the event is taken the note starts. A stop of its column
  // before then forgets it.
  void setStartDelay(double seconds) { start_delay_ = seconds; }
  double getStartDelay() const { return start_delay_; }
  // The next event belongs with this one (the notes of a chord): both are taken before the same block.
  void setMoreFollows(bool more) { more_follows_ = more; }
  bool moreFollows() const { return more_follows_; }

 private:
  Type type;
  std::string buffer_name, new_buffer_name;
  int parameter1 = 0, parameter2 = 0, parameter3 = 0, parameter4 = 0, parameter5 = 0;
  std::optional<double> tuning_correction_;
  double start_delay_ = 0.0;
  bool more_follows_ = false;
};

#endif
