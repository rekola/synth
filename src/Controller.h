
#ifndef _CONTROLLER_H_
#define _CONTROLLER_H_

#include "playback/NoteOwner.h"
#include "playback/NoteRoute.h"
#include "audio/AudioBuffer.h"
#include "audio/DeviceSettings.h"
#include "model/Version.h"
#include "instruments/InstrumentProvider.h"
#include "model/DefaultSong.h"
#include "playback/AudioBlockEvent.h"
#include "playback/LiveNotes.h"
#include "playback/MessageQueue.h"
#include "playback/PlaybackControlEvent.h"
#include "playback/ClipPlayer.h"
#include "playback/ChordPlayer.h"
#include "playback/PerformanceEffect.h"
#include "state/PlaybackInfo.h"
#include "ambisonic/ChannelConfiguration.h"
#include "ambisonic/MixerType.h"
#include "ambisonic/SofaHrtf.h"
#include "bus/BusEffectRegistry.h"
#include "effects/Equalizer.h"
#include <cellui/CommandRegistry.h>
#include "util/constants.h"
#include "Buffer.h"

#include <cellui/Signal.h>
#include <cellui/ThreadPosts.h>

#include <algorithm>
#include <functional>
#include <deque>
#include "playback/BufferDirectory.h"
#include "playback/UIForwarder.h"
#include <atomic>
#include <chrono>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

class Song;

class Controller {
 public:
  Controller(ChannelConfiguration _channel_config);

  // Player::play() (the audio thread) needs this: openSong()/saveSongAs()/
  // switchToBuffer()/killActiveBuffer() all reassign current_song_name_
  // (and buffers_ itself) on the UI thread, and a plain `Song &` from
  // *before* such a reassignment is a dangling reference the instant the
  // old Song's refcount (an entry in buffers_ was
  // its only owner) drops to 0, which a UI-thread reassignment can do
  // synchronously, regardless of when the audio thread later notices it.
  // Returning an actual shared_ptr copy - under the same mutex every one of
  // those methods takes, see song_mutex_'s own comment - keeps the *old*
  // Song object alive for as long as the audio thread's own copy of the
  // pointer is still in use, however long after the UI thread has moved on
  // to a new one.
  std::shared_ptr<Song> getCurrentSong() const {
    std::lock_guard<std::mutex> guard(song_mutex_);
    return songAt(current_song_name_);
  }

  // getCurrentSong()'s own parameterized sibling - Player now keeps a live
  // SongState per buffer that's actually made sound (see the per-buffer
  // editing/playback-state plan's Part B), not just for whichever buffer
  // is active, so it needs to resolve an arbitrary buffer's own Song by
  // name (from PlaybackControlEvent::getBufferName()), not only "the
  // current" one. nullptr if `name` isn't (or is no longer) open - a
  // buffer can be killed on the UI thread between this event being pushed
  // and the audio thread actually processing it.
  std::shared_ptr<Song> getSongByName(const std::string & name) const {
    std::lock_guard<std::mutex> guard(song_mutex_);
    return songAt(name);
  }

  // UI-thread convenience wrappers around getCurrentSong() - see that
  // method's own comment for why the audio thread must go through the
  // locked shared_ptr instead. Never concurrent with a reassignment
  // (also always on the UI thread), so no dangling-reference risk here.
  Song & getSong() { return *getCurrentSong(); }
  const Song & getSong() const { return *getCurrentSong(); }

  // The active buffer's name: its song's id (a file path, or a
  // freshBufferName() for a never-yet-saved one). UI-thread-only, like
  // song_mutex_'s other UI-thread-only reads, so no lock needed here (see
  // song_mutex_'s own comment).
  std::string getCurrentSongName() const { return current_song_name_; }

  // Thread-safe counterpart to getCurrentSongName() above - Player.cpp's audio thread needs to know
  // which buffer is active too now (to decide which live buffer's own
  // AuxA/AuxB send-bus meters to report for the volume meter - see
  // AudioBlockEvent.h), and a bare read of current_song_name_ there
  // would race a UI-thread switchToBuffer()/killActiveBuffer()/
  // renameActiveBuffer() reassignment the same way getCurrentSong() would
  // without going through song_mutex_.
  // The audio thread's way in to the open buffers, in place of the locked
  // lookups above: the table as of now, valid until the next call from the
  // same thread (the caller's hazard marker keeps it alive; the UI thread
  // frees a superseded one only when it is not marked). Never blocks.
  const BufferDirectory * acquireBufferDirectory() {
    const BufferDirectory * d;
    do {
      d = directory_.load(std::memory_order_acquire);
      directory_hazard_.store(d, std::memory_order_seq_cst);
    } while (d != directory_.load(std::memory_order_seq_cst));
    return d;
  }

  std::string getCurrentSongNameThreadSafe() const {
    std::lock_guard<std::mutex> guard(song_mutex_);
    return current_song_name_;
  }

  // Every open buffer's name, in name-sorted order, of every kind. The Buffers
  // menu (TerminalMenu::refreshBuffers()), select-named-buffer's own
  // completion, and any future buffer-listing command read this rather than
  // buffers_ directly.
  std::vector<std::string> getBufferNames() const {
    std::vector<std::string> names;
    for (auto & [name, buffer] : buffers_) names.push_back(name);
    return names;
  }
  // The open songs only, in name-sorted order.
  std::vector<std::string> getSongNames() const {
    std::vector<std::string> names;
    for (auto & [name, buffer] : buffers_) {
      if (buffer->kind() == Buffer::Kind::SONG) names.push_back(name);
    }
    return names;
  }

  // The buffer in front, of whatever kind (UI thread only). The current song
  // (getCurrentSongName()) is the last song that was in front: it is the one
  // the transport, the Launchpad and the audio thread follow, so it keeps
  // playing while another kind of buffer is in front.
  const std::string & getActiveBufferName() const { return active_buffer_name_; }
  Buffer::Kind getActiveBufferKind() const {
    auto it = buffers_.find(active_buffer_name_);
    return it == buffers_.end() ? Buffer::Kind::SONG : it->second->kind();
  }
  bool isSongBufferActive() const { return getActiveBufferKind() == Buffer::Kind::SONG; }
  // The history of the status line's messages, whether or not its buffer is in front.
  MessageLog & messageLog() { return messages_buffer_->log(); }
  const MessageLog & messageLog() const { return messages_buffer_->log(); }

  // Emacs-style uniquify: `name`'s own basename, unless another open
  // buffer shares it, in which case just enough of the parent directory
  // is appended (in "<dir>" / "<dir2/dir1>" ... form, growing until
  // unique) to tell them apart - the display text both the Buffers menu
  // (TerminalMenu::rebuild()) and the status bar (InfoLine) show, so a
  // buffer never looks identical to some other open one in either place.
  // A pure function of the current buffers_ key set, not anything about
  // `name`'s own Song content - see the free uniqueDisplayName() helper
  // on Controller.cpp for the actual algorithm.
  std::string getBufferDisplayName(const std::string & name) const;

  // Song::getVersion() (bumped only by a closing Song::Edit scope:
  // structural changes count in the major number, note/command content
  // edits in the minor one) against a baseline snapshotted
  // whenever the *active* buffer was last freshly created, opened, saved,
  // or switched to. Not a precise "dirty" bit (a mutation path that
  // forgets to call either would go unnoticed), but reuses an existing,
  // already-pervasive mechanism rather than adding a parallel one - good
  // enough to gate kill-buffer's "discard unsaved changes?"
  // prompt (UI.cpp). See hasAnyUnsavedChanges() below for the all-buffers
  // counterpart save-buffers-kill-terminal needs instead.
  bool hasUnsavedChanges() const;
  // Whether the active buffer's file exists and cannot be written (an unsaved
  // buffer, or a file not there yet, is not read-only). Asks the file system.
  bool isActiveBufferFileReadOnly() const;
  // Every open buffer checked the same way hasUnsavedChanges() checks just
  // the active one - save-buffers-kill-terminal's own "N modified buffers -
  // quit anyway?" gate, so quitting can never silently drop a buffer the
  // user never even switched to (and so never saw hasUnsavedChanges()
  // warn about).
  bool hasAnyUnsavedChanges() const;

  // Opens `filename` as a new buffer, or - if it's already open - just
  // switches to that existing buffer instead of re-reading it from disk
  // (which would silently discard any in-memory edits the open copy has
  // that the file itself doesn't).
  // False when the file cannot be read as a song; `error` (if given) gets why, which otherwise goes to stderr.
  bool openSong(const std::string & filename, std::string * error = nullptr);
  // What a person means by find-file, after Emacs's: a file that is already open is switched to, one that exists is
  // opened (FAILED, with `error`, if it is not a song), and a name with no file starts a new, blank buffer by that
  // name, which a later save writes. openSong() does not do the last: a missing file is an error for the command line.
  enum class FindFileResult { OPENED, CREATED, FAILED };
  FindFileResult findFile(const std::string & filename, std::string * error = nullptr);
  // "Save As": like sendCommand("save-buffer") (saves the current song, and
  // resets hasUnsavedChanges()'s baseline the same way), but to `filename`
  // rather than whatever filename the song was opened/created with - and,
  // standard Save As semantics, subsequent plain saves target `filename`
  // too from now on (current_song_name_/buffers_'s key are both renamed,
  // matching what it already means for openSong()).
  bool saveSongAs(const std::string & filename);

  // Makes buffer `name` active - creating it fresh (an empty song, same
  // starter content the old createNewSong() used to set up) first if it
  // isn't already open, exactly like Emacs's own switch-to-buffer does
  // for an unrecognized name. There's no separate "New" command any more
  // (Emacs doesn't have one either) - main.cpp's own no-file-given
  // startup path is just switchToBuffer(freshBufferName()) below, and
  // select-named-buffer (UI.cpp) covers it interactively: typing a name
  // nothing has open yet creates it. The shared tail of cycleBuffer()
  // below too.
  void switchToBuffer(const std::string & name);
  // Switches to the buffer immediately after (forward) or before
  // (!forward) the active one in buffers_'s own (name-sorted, i.e. map
  // iteration) order, wrapping around at either end - next-buffer/
  // previous-buffer's shared logic. A no-op with only one buffer open.
  void cycleBuffer(bool forward);
  // The buffer name cycleBuffer(true) would switch to from here, without
  // actually switching - select-named-buffer's (UI.cpp) own "default" for
  // Emacs's own "Switch to buffer (default ...): " prompt convention.
  // Real Emacs defaults to the most recently *other* selected buffer;
  // without any MRU tracking here, the next one in buffers_'s own order is
  // the closest equivalent, and with only one buffer open there's no
  // "other" to default to at all - "" then, so the prompt falls back to a
  // plain "Switch to buffer: " with nothing to default an empty answer to.
  std::string getDefaultSwitchTarget() const;
  // A buffer name switchToBuffer() is guaranteed not to collide with one
  // already open - "song.xml" the first time, "song-2.xml"/"song-3.xml"/
  // ... after. main.cpp's own startup use only ever needs this once (there's
  // nothing open yet to collide with), but it's still not safe to just
  // hardcode "song.xml" there: switchToBuffer() treats an already-open
  // name as "switch to it", so a hardcoded name would risk silently
  // reattaching to some other buffer that happens to already be called
  // that instead of creating a genuinely new one.
  std::string freshBufferName() const;
  // Closes the active buffer and switches to another open one (name-
  // sorted first remaining) - false, refusing, if it's the only buffer
  // open, since the editor always needs at least one song. Never checks
  // hasUnsavedChanges() itself - same "logic here, confirmation in UI"
  // split openSong()'s own discard-free design already follows;
  // kill-buffer (UI.cpp) is the one that prompts first.
  bool killActiveBuffer();

  bool sendCommand(std::string_view s);

  // Lets the UI layer (which Controller, part of the headless-testable
  // synth_engine lib, must not depend on) supply a fallback for command
  // names sendCommand() doesn't recognize itself - e.g. per-widget Emacs
  // commands like "set-mark" that live in a UIElement's cellui::CommandRegistry.
  void setCommandFallback(std::function<bool(std::string_view)> fn) { command_fallback_ = std::move(fn); }

  // Read-only counterpart to sendCommand()'s fallback chain: every known
  // command name starting with `prefix`, from commands_ below plus
  // whatever setCommandCompleter() reaches - the command palette
  // uses this for its list, never to execute anything. A
  // set, not a list: Controller's own names and whatever the fallback
  // reaches are two independent sources that could in principle name the
  // same command, and ordered so a later phase can show the candidates
  // sorted without a separate sort step.
  std::set<std::string> commandCompletions(std::string_view prefix) const;
  void setCommandCompleter(std::function<std::set<std::string>(std::string_view)> fn) {
    command_completer_ = std::move(fn);
  }

  // What the UI layer learns of without Controller knowing it exists: a
  // widget connects and keeps the Connection for as long as it wants to hear.

  // The active buffer or a buffer's name changed (addBuffer()/
  // renameActiveBuffer()/switchToBuffer()/killActiveBuffer(), every path
  // that can move which buffer is active or rename one, including a
  // Buffers-menu click on a buffer's own row, which resolves entirely inside
  // Controller's commands_ and never otherwise reaches UI). One emit site
  // beats a refresh call scattered at every UI-side buffer command.
  cellui::Signal<> buffers_changed;

  // A message for the status line, from UI-thread code (a command, a widget,
  // the Launchpad). The audio thread's own messages cross over in the UI
  // event queue instead (LogEvent), as nothing off the UI thread may emit.
  cellui::Signal<const cellui::StyledLine &> status_message;
  void log(const std::string & text) { status_message.emit(cellui::StyledLine(text)); }
  // A message whose parts have looks of their own.
  void log(const cellui::StyledLine & line) { status_message.emit(line); }
  // A message that names notes (a note's name, a chord's), each name as the UI styles it, then `rest` as it is.
  void logNotes(const std::string & notes, const std::string & rest = "") {
    auto line = note_styler_ ? note_styler_(notes) : cellui::StyledLine(notes);
    if (!rest.empty()) line.add(rest);
    log(line);
  }
  // How the UI styles text that names notes; with none the names are plain.
  void setNoteStyler(std::function<cellui::StyledLine(const std::string &)> fn) { note_styler_ = std::move(fn); }

  // A clip was opened for step editing on a Launchpad (toggleDrumClipFocus(),
  // right after setFocusedClip(); `opened` true) or closed again (a second
  // press on the clip already open, clearFocusedClip(); `opened` false). The
  // UI moves the shared track cursor and every connected Launchpad's display
  // to show that clip's step grid, or hands them back to Live View.
  cellui::Signal<int, bool> drum_edit_requested; // track_id, opened

  // A clip slot was selected without launching it (a Launchpad's shift +
  // pad): the UI moves the shared track cursor and its clip cursor there,
  // empty slots included, so the slot is where the next recording or paste
  // lands.
  cellui::Signal<int, int> clip_selected; // track_id, clip_index

  // After an undo or redo changed a clip: the UI shows that clip's row (the
  // clip grid's cursor and, in Live View, the pattern editor's position).
  // Row -1 restores a clip length and keeps the editor within the new end.
  cellui::Signal<int, int, int> undo_clip_focused; // track_id, clip_index, row

  // The cell an undo or redo changed: the pattern editor puts its cursor there.
  cellui::Signal<const Song::EditPlace &> undo_cell_focused;

  // A note key (or pad) is down: the notes of one chord land in one undo step,
  // so a group stays open from the first key down to the last one up.
  void setNoteHeld(bool held) {
    if (note_held_ == held) return;
    note_held_ = held;
    updateUndoGroup();
  }
  void focusUndoneCell(const Song::EditPlace & place) {
    undo_cell_focused.emit(place);
  }
  void focusUndoneClip(int track_id, int clip_index, int row) {
    undo_clip_focused.emit(track_id, clip_index, row);
  }
  void selectClipSlot(int track_id, int clip_index) {
    clip_selected.emit(track_id, clip_index);
  }

  // A sample take keeps the selection pinned on its track while it runs (syncTrackPin()).
  std::shared_ptr<AudioBuffer> startRecording() {
    current_sample = std::make_shared<AudioBuffer>(1, 0);
    syncTrackPin();
    return current_sample;
  }

  void stopRecording() {
    current_sample.reset();
    syncTrackPin();
  }
  bool isRecording() const { return current_sample.get() != nullptr; }
  // Per-buffer (which track is armed follows whichever buffer is active -
  // see recording_track_ids_' own comment): a live mirror, swapped for the
  // active buffer's own saved value on every switchToBuffer()/addBuffer()/
  // killActiveBuffer(), same as getPlaybackInfo() below.
  int getRecordingTrackId() const { return recording_track_id; }
  void setRecordingTrackId(int track_id) { recording_track_id = track_id; }
  const AudioBuffer & getCurrentSample() const { return current_sample ? *current_sample : empty_sample; }
  void addToSample(const AudioBuffer & other) {
    if (current_sample) current_sample->append(other);
  }

  // Snapshots where this take actually starts, synchronously, on the UI
  // thread - UI::handleThresholdRecordingTriggeredEvent() calls this once
  // loudness actually crosses the threshold, at the backdated position the
  // pre-roll ring buffer's own span implies (auto-starting playback right
  // afterward when it wasn't already running doesn't move the position,
  // so the take is just as latency-compensable either way). Overwrites
  // whatever an earlier take may have left behind - a fresh call every
  // time capture starts, never a stale leftover. beginSampleCapture()
  // below reads this back for placement; -1 (the construction-time
  // default - "no position to place at") means unplaced, for anything
  // that creates a recording clip without ever calling this.
  void armRecordingStart(int row) { recording_start_row_ = row; }
  // Whether this take has a snapshotted start position at all - UI::
  // handleRecordEvent()'s own guard against creating the clip lazily,
  // uncompensated, for a take that's actually waiting on
  // handleRecordingLatencyEvent() to do it properly instead.
  bool isRecordingArmed() const { return recording_start_row_ >= 0; }

  // Loudness-threshold-armed recording (a SampleTrack's own Record Arm) -
  // waiting for input to actually cross a threshold before the take
  // genuinely begins. Player.cpp's poll loop reads isThresholdArmed()
  // directly (audio-thread-side, same as isRecording()) to decide whether
  // to keep capture running and feed its own pre-roll ring buffer;
  // armThresholdRecording()/disarmThresholdRecording() are the
  // user-facing arm/cancel pair ("toggle-record-arm"'s own SampleTrack
  // branch), clearThresholdArmed() is the audio-thread-triggered "the arm
  // phase is over, genuine recording has begun instead" transition (UI::
  // handleThresholdRecordingTriggeredEvent()) - two distinctly-named call
  // sites for the identical underlying flag flip, since each means
  // something different to whoever's reading the call, not two different
  // mechanisms. Sets recording_track_id, the same field
  // setRecordingTrackId() already maintains - only one take (threshold-
  // armed or otherwise) can ever be in progress at once.
  // An arm selects its track and pins the selection (as a take does), so the track
  // waiting for input is the live one; disarming and cancelling unpin it, and a trigger hands
  // the pin to the take (isRecording()). Arm before starting the slot's clip take, which pins
  // the selection where it is. With another track's take already holding the selection, the
  // selection stays there: the arm waits on a track that is not the live one, and what it
  // monitors is heard a lead late (the take itself is not affected).
  void armThresholdRecording(int track_id) {
    threshold_armed_ = true;
    recording_track_id = track_id;
    if (auto song = getCurrentSong()) song->setCurrentTrackId(track_id);
    syncTrackPin();
  }
  void disarmThresholdRecording() {
    threshold_armed_ = false;
    syncTrackPin();
  }
  void clearThresholdArmed() {
    threshold_armed_ = false;
    syncTrackPin();
  }
  bool isThresholdArmed() const { return threshold_armed_; }

  // The note-track ("everything but SampleTrack") counterpart to the
  // three methods above - "toggle-record-arm"'s own generic branch. A
  // plain global flag, not per-buffer-mirrored, same reasoning
  // threshold_armed_ already has: Record Arm is a single "what's
  // currently being captured" concept, not a per-song one. Consulted by
  // LaunchpadManager (Launchpad arrangement recording) and ClipPlayer
  // (Live-View assign-recording) - their arm/disarm side effects
  // (starting/stopping the transport, clearing launched clips) react to
  // this flag's own rising/falling edge once per frame, not here.
  // Capture needs the one armed track: arming it arms the selected track
  // (kept when one is armed already), and disarming either ends both.
  void armArrangementRecord();
  void disarmArrangementRecord();
  bool isArrangementRecordArmed() const { return arrangement_record_armed_; }
  // Metronome ("toggle-metronome"): a click on every beat while the
  // transport plays, mixed in by the Player and never saved with the song.
  bool isMetronomeOn() const { return metronome_on_; }
  void setMetronomeOn(bool on);

  // The active song's swing (swing.h), clamped; bumps the song version so
  // the audio thread and the info line pick it up. Every swing edit - the
  // swing commands, Add to Song of a swung rhythm, the Launchpad - goes here.
  void setSwing(int percent);
  // The active song's tempo in bpm, clamped to 20-300, taking effect within
  // a block while playing. Same single-path rule as setSwing().
  void setTempo(int bpm);

  // Deletes what a Live slot holds, one layer per call (its clip, then
  // its stop button), clearing the live edit focus if that clip had it.
  // Instant: ClipPlayer::deleteClip() is what waits for the bar while a
  // clip is sounding. Shared by the clip grid and the Launchpad.
  void deleteClipSlot(int track_id, int clip_index);

  // Live View's own Record Arm - a separate concept from
  // isArrangementRecordArmed() above, not a restriction layered on top of it.
  // At most one track is armed, and the armed track is the one live input
  // (notes and audio) goes to: arming a track disarms the previous one, which
  // ends its take. Live View has no master switch of its own - a track either
  // is or isn't the armed one, and "is anything armed" is just whether there
  // is one. Arming itself starts nothing (ClipPlayer::triggerClip() queues the
  // actual record-start, the same way it already queues a plain clip launch).
  // The armed track is also the selected one.
  void armTrack(int track_id);
  // Also stops/finalizes whatever this track is currently recording, if
  // anything - trimClipRecordingClip() below is a no-op when there's
  // no in-flight take, so this is safe to call unconditionally. Baked in
  // here, not left to each caller, since "disarming a track always ends
  // its own take immediately, never queued" has to hold regardless of
  // which caller - the track picker, or a future control-surface's own arm
  // button - actually does the disarming.
  void disarmTrack(int track_id) {
    if (armed_track_ == track_id) {
      armed_track_.reset();
      arrangement_record_armed_ = false;
    }
    clip_player_.dropQueuedTake(track_id);
    trimClipRecordingClip(track_id);
    trimGroupTakes(track_id);
  }
  void toggleTrackArmed(int track_id) {
    // A track armed with its group is disarmed with it.
    if (armed_track_ && isTrackArmed(track_id))
      disarmTrack(*armed_track_);
    else armTrack(track_id);
  }
  // A group with a chord stack is armed as one: its stack's tracks are armed with it.
  bool isTrackArmed(int track_id) const;
  bool hasAnyTrackArmed() const { return armed_track_.has_value(); }
  std::optional<int> getArmedTrack() const { return armed_track_; }

  // Which terminal UI element "toggle-record-arm"'s own arm-something-new
  // branch should target - kept current by UI::renderComponents(), every
  // frame, alongside setClipGridCursor() below (never read by
  // LaunchpadManager directly, which never needs to know: a connected
  // device's own CC19 press dispatches "toggle-record-arm" the same one
  // way regardless, and by the time it runs, UI has already pushed
  // whatever's actually true here). True means "populate the clip slot
  // named below directly - no arrangement placement, no transport start"
  // instead of the ordinary transport-tied/arrangement-placing behavior.
  void setClipGridFocused(bool focused) { clip_grid_focused_ = focused; }
  bool isClipGridFocused() const { return clip_grid_focused_; }
  // Live View's own current cursor (track id + Song::getClips(track_id)
  // index) - meaningless unless isClipGridFocused() is also true.
  void setClipGridCursor(int track_id, int clip_index) { clip_grid_track_id_ = track_id; clip_grid_clip_index_ = clip_index; }

  // Starts (or retargets) `track_id`'s own clip take, at clip slot
  // `clip_index` - several tracks can each have their own in-flight take
  // at once, unlike the SampleTrack-recording family above (still a
  // single "what's currently being captured" concept, not unified
  // with this yet). `clip_ready`/`origin_step` start false/-1, the same
  // "not derived yet" state a fresh take always begins in -
  // ensureClipRecordingClip() below is what actually resolves them,
  // lazily, the first time this take really needs a row number. Called
  // both by "toggle-record-arm"'s own Live-View-focused branch (the
  // currently-selected track) and by LaunchpadManager's own queued-
  // recording resolution (any armed track, once its own press's boundary
  // arrives).
  // `group_tracks`: of a take on a group, every track taking it, which all end at one length.
  void armClipTrackRecording(int track_id, int clip_index, std::vector<int> group_tracks = {}) {
    clip_recording_takes_[track_id] = ClipRecordingTake{clip_index, false, -1, false, std::move(group_tracks)};
    syncTrackPin();
    updateUndoGroup();
  }
  bool isClipRecording(int track_id) const { return clip_recording_takes_.count(track_id) > 0; }
  bool isAnyClipRecording() const { return !clip_recording_takes_.empty(); }
  // The armed group a take of one of its tracks is running on, or none.
  std::optional<int> getTakeGroup() const;
  // A note (or an off) a track of a group take has just played, into its clip where the live clock is.
  // `column` is the one it sounds in (ChordStack::locate()); a voice past the last note column is not recorded.
  void beginTakeGesture();
  void endTakeGesture() { take_gesture_clock_.reset(); }
  void recordTakeNote(int track_id, int column, int value, int velocity, std::optional<double> correction = std::nullopt, int glide_code = -1);
  void recordTakeOff(int track_id, int column);
  // A note of a chord entered on a group while a take runs there. `column` is the stack's, as it sounds; `seconds` is how long
  // after the key it starts.
  struct TakeVoice {
    int column;
    int value;
    int velocity;
    double seconds;
    std::optional<double> correction;
  };
  // Records a chord as one entry, in one edit: every note on the row the key fell on, however its notes are spread, with the
  // time after the key in its delay (a delay ends with its row). A Tenor first replaces what the row holds, as clearTakeTenor().
  // Returns the step recorded at; -1 where no take runs on the group.
  int recordTakeChord(int group_id, const std::vector<TakeVoice> & voices, bool tenor, const std::vector<int> & keep = {});
  // Clears what a note alone in the Tenor replaces on the row being recorded: the Tenor, its closing note where no Alto stands on
  // it, and the stack columns `ended` of the notes it ended.
  void clearTakeForLoneNote(int group_id, const std::vector<int> & ended);
  // The note a stack column has on the row being recorded, and the Alto's.
  std::optional<int> takeValue(int group_id, int column);
  std::vector<std::optional<int>> takeAlto(int group_id);
  // Clears the notes (not the offs) of the Tenor and the Alto, with its closing note, on the row being recorded, less the stack columns `keep`.
  void clearTakeTenor(int group_id, const std::vector<int> & keep = {});
  // The step of the live clock a take on the group records at now; -1 where none runs.
  int takeStep(int group_id) const;
  // Pressure on such a note: stored in the take's rows after it. Returns what to sound.
  short recordTakePressure(int track_id, int column, short pressure);
  // Every track currently mid-take, for a caller (LaunchpadManager's own
  // per-step extendClipRecordingClipIfNeeded() loop) that needs to
  // reach all of them, not just check whether any exist.
  std::vector<int> getClipRecordingTrackIds() const {
    std::vector<int> ids;
    ids.reserve(clip_recording_takes_.size());
    for (auto & [ track_id, unused ] : clip_recording_takes_) ids.push_back(track_id);
    return ids;
  }
  int getClipRecordingClipIndex(int track_id) const {
    auto it = clip_recording_takes_.find(track_id);
    return it != clip_recording_takes_.end() ? it->second.clip_index : -1;
  }

  // Which track/clip a note-based clip take just finished into -
  // pushed once, the moment trimClipRecordingClip() runs for that
  // track (toggle-record-arm's own disarm branch, or a track being
  // individually disarmed while others keep recording), since that
  // track's own entry in clip_recording_takes_ is already gone by the
  // time LaunchpadManager's own refresh() next runs. A real queue, not a
  // single latch - several takes can finish on the exact same quantized
  // step, not just one. Drains one entry per call, so a caller not
  // expecting more than one per frame (today's only caller) still works
  // unchanged; several completions just drain over a couple of frames.
  struct CompletedClipRecording { int track_id; int clip_index; };
  std::optional<CompletedClipRecording> takeCompletedClipRecording() {
    if (completed_clip_recordings_.empty()) return std::nullopt;
    auto result = completed_clip_recordings_.front();
    completed_clip_recordings_.pop_front();
    return result;
  }

  // The live clock step a take's row 0 sits at, or -1 until its first
  // note has fixed it (and for a take that isn't in flight).
  int getClipRecordingOrigin(int track_id) const {
    auto it = clip_recording_takes_.find(track_id);
    return it != clip_recording_takes_.end() ? it->second.origin_step : -1;
  }

  // Overrides where ensureClipRecordingClip()'s own first call for
  // `track_id` would otherwise derive that take's row 0 from
  // (previousBarRow() of that call's own absolute step). Doubles as the
  // overdub signal: calling this before that first call means the target
  // clip is already actively playing (LaunchpadManager already knows the
  // exact boundary step a newly-captured note should land at - the clip's
  // own current loop position there, not a fresh bar-aligned row 0), so
  // ensureClipRecordingClip() treats an already-primed origin as
  // "merge into this clip's existing content," never resetting it the way
  // a fresh take does. A take arming into a genuinely empty/silent slot
  // simply never calls this, leaving the origin at -1 for
  // ensureClipRecordingClip() to derive itself as usual.
  void primeClipRecordingOrigin(int track_id, int absolute_step_origin) {
    auto it = clip_recording_takes_.find(track_id);
    if (it != clip_recording_takes_.end()) it->second.origin_step = absolute_step_origin;
  }

  // Begins a real Clip for the take currently in progress - creates it,
  // shares its SampleContent buffer with current_sample (so every later
  // addToSample() call is visible through the clip automatically, no
  // separate plumbing needed), and places it as an arrangement instance
  // at armRecordingStart()'s own snapshotted position, if one was taken -
  // never a fresh getPlaybackInfo() read here, which by the time this
  // runs reflects wherever the transport has since moved on to, not
  // where the take actually began. `latency_frames` (0 for an
  // uncompensated/freeform take) is the round-trip delay to trim off the
  // clip's own in-point, resolved to seconds against this Controller's
  // own output rate; remembered (recording_latency_frames_) so
  // finishSampleCapture() can subtract it from the final frame count too,
  // not just the in-point.
  //
  // Two callers, each covering one case: UI::handleRecordEvent() calls
  // this lazily, with latency_frames 0, the first time real audio
  // actually arrives for a take that was *never* armed (no position was
  // ever snapshotted for it) - a clip created with a still-empty
  // (0-frame) buffer would show nothing anyway, so creating it any
  // earlier than "there is actually something to show" bought no real
  // visibility benefit. UI::handleRecordingLatencyEvent() calls this
  // instead, with the real measured latency, for an armed take - as soon
  // as that measurement arrives (see its own comment for why that's
  // already effectively "as early as possible", not a regression from
  // the lazy path). Either way this only ever actually runs once per
  // take (hasRecordingClip() already true skips it) - remembers the new
  // clip's own stable id (recording_clip_id_) so finishSampleCapture()
  // can find it again by id, never by list position. A no-op if track_id
  // doesn't resolve or current_sample is empty (the caller is expected
  // to call addToSample() first - see UI::handleRecordEvent()).
  void beginSampleCapture(int track_id, int latency_frames = 0);

  // Whether beginSampleCapture() has already created this take's own
  // clip - UI::handleRecordEvent()/handleRecordingLatencyEvent()'s own
  // shared guard against calling it more than once per take.
  bool hasRecordingClip() const { return !recording_clip_id_.empty(); }

  // Ends a mic-capture take - "toggle-record-arm"'s own SampleTrack
  // branch calls this once already recording.
  // Finalizes the clip beginSampleCapture() already created, if any (its
  // own real length - total captured frames minus whatever latency was
  // already trimmed off the front, now that the final frame count is
  // known - if no audio ever actually arrived this take, beginSampleCapture()
  // was never called at all (hasRecordingClip() still false), so there's
  // nothing to finalize or clean up either, the same "nothing captured,
  // nothing happens" no-op this had before eager creation was tried and
  // dropped. Always calls stopRecording() to clear current_sample/
  // recording_track_id, and resets armRecordingStart()'s own snapshot back
  // to unarmed so a later take that's never armed at all doesn't
  // accidentally inherit this one's position.
  void finishSampleCapture();

  // The UI's end of the other threads' posts, set by the UI while it runs
  // (UI::start()) and null before and after. The UI thread only.
  void setUIInbox(cellui::ThreadInbox * inbox) {
    std::lock_guard<std::mutex> lock(ui_inbox_mutex_);
    ui_inbox_ = inbox;
  }
  // Sends `event` to the UI, handled on the UI thread by the handler the UI
  // installed for E (a snapshot, a log message, a recorded block). Any
  // thread. Dropped while no UI is running (a test with no UI).
  template <class E>
  void postToUI(E event) {
    std::lock_guard<std::mutex> lock(ui_inbox_mutex_);
    if (ui_inbox_) ui_inbox_->post(std::move(event));
  }

  // postToUI() for the audio thread: a lock-free hand-off to a thread that
  // makes the real post, so the callback never waits on the inbox's lock.
  template <class E>
  void postToUIFromAudioThread(E event) {
    auto boxed = std::make_shared<E>(std::move(event));
    ui_forwarder_.post([this, boxed] { postToUI(std::move(*boxed)); });
  }

  MessageQueue<PlaybackControlEvent> & getPlaybackEventQueue() { return playback_event_queue; }
  // Sends the player an event that begins or ends a note someone plays, and keeps liveNotes(). UI thread only.
  void sendNoteEvent(std::unique_ptr<PlaybackControlEvent> event) {
    live_notes_.apply(*event);
    playback_event_queue.push(std::move(event));
  }
  // The same for several the player takes together, such as a chord's; `degree` is LiveNotes::chordDegree().
  void sendNoteEvents(std::vector<std::unique_ptr<PlaybackControlEvent>> events, std::optional<std::size_t> degree = std::nullopt) {
    for (auto & event : events) live_notes_.apply(*event, degree);
    playback_event_queue.pushAll(std::move(events));
  }
  const LiveNotes & liveNotes() const { return live_notes_; }

  // Live View clip launching and its clock - see ClipPlayer.h.
  ClipPlayer & getClipPlayer() { return clip_player_; }
  const ClipPlayer & getClipPlayer() const { return clip_player_; }

  // Audio thread -> VisualizationThread only (see VisualizationThread.h) -
  // carries raw AudioBlockEvents, never anything UI-facing; the thread
  // hands its results to the sinks it is given.
  MessageQueue<AudioBlockEvent> & getVisualizationQueue() { return visualization_queue; }

  // Plain overwrite - used by togglePlaying()/moveEditPosition()/
  // setEditPosition() for their own optimistic local updates (which must
  // always win immediately, no reconciliation needed) as well as anywhere
  // else that just wants to seed the mirror directly. Per-buffer: this is
  // a live mirror of whichever buffer is currently active, swapped for its
  // own saved copy (playback_infos_) on every switchToBuffer()/addBuffer()/
  // killActiveBuffer() - see saveActiveBufferState()'s own comment. Always
  // targets the *active* buffer specifically - a real Player-thread
  // snapshot for some other, non-active buffer (e.g. one still playing in
  // the background) goes through receivePlaybackSnapshot() instead, which
  // routes it into that buffer's own playback_infos_ map slot directly
  // rather than through this live scalar at all.
  void setPlaybackInfo(const PlaybackInfo & info) { playback_info = info; }
  const PlaybackInfo & getPlaybackInfo() const { return playback_info; }

  // The one path a real Player-thread snapshot (PlaybackEvent, forwarded
  // by UI::handlePlaybackEvent()) should come in through, instead of
  // setPlaybackInfo() directly. Player now pushes one snapshot per live
  // SongState every block (see the per-buffer editing/playback-state
  // plan's Part B), not just one for "the" song, so `buffer_name` (from
  // PlaybackEvent::getBufferName()) says which buffer this is a snapshot
  // of. A snapshot for any buffer *other* than the active one just
  // overwrites its own playback_infos_ map slot outright - moveEditPosition()/
  // setEditPosition() only ever run against the active buffer, so there's
  // no local edit-position prediction that could go stale for any other
  // one. For the active buffer specifically: a snapshot generated by the
  // audio thread's own per-block render before it drained a just-pushed
  // MOVE_POSITION/SET_POSITION control event is stale for the edit-position
  // fields specifically (absolute/pattern/row) - applying it would clobber
  // a more recent local prediction moveEditPosition()/setEditPosition()
  // already made, then get silently corrected again once a caught-up
  // snapshot arrives: a visible cursor jump-back-then-forward. Detected via
  // PlaybackInfo::getPositionEditSeq() vs. this Controller's own
  // local_position_edit_seq_ (bumped once per moveEditPosition()/
  // setEditPosition() call, mirroring SongState::getPositionEditSeq(),
  // which that same buffer's live SongState also bumps on every real
  // per-row playback advance, not just on a seek) - everything else in
  // `info` (voice counts, is_playing, meters, ...) is always accepted
  // as-is regardless, same as a plain setPlaybackInfo() would.
  //
  // local_position_edit_seq_ is per-buffer, same swap-on-switch shape as
  // playback_info/getPlaybackInfo() above (see saveActiveBufferState()'s
  // own comment) - it has to track whichever buffer's own live SongState
  // it's being compared against, and since Part B of the per-buffer
  // editing/playback-state plan that's one independent SongState per
  // buffer, each with its own getPositionEditSeq() counter starting fresh
  // at 0. A single counter shared across every buffer would drift out of
  // sync with whichever buffer is currently active - e.g. arrow-key
  // navigation on one buffer bumping the counter past what a different,
  // freshly-live buffer's own SongState has reached, making every real
  // snapshot for that buffer look permanently stale until playback
  // advanced enough rows to catch back up (confirmed: this is what made
  // the playhead/info line stop updating after starting playback).
  void receivePlaybackSnapshot(const std::string & buffer_name, const PlaybackInfo & info);
  // The tempo and running time signature the audio thread reports after a
  // scene launch, copied into that buffer's song once per change.
  void mirrorSceneChange(const std::string & buffer_name, const PlaybackInfo & info);
  // Says on the status line what the master's audio flags report (a note outside the range its
  // instrument has samples for), once for each time one is raised, and not again within
  // kFlagWarningInterval. The flags come with the audio itself, so this is how the warning
  // reaches a song whatever instrument its tracks have been given since the note was written.
  void warnAboutAudioFlags(const std::string & buffer_name, const PlaybackInfo & info);
  static constexpr std::chrono::seconds kFlagWarningInterval{10};

  ChannelConfiguration getChannelConfiguration() const { return channel_config; }

  // Process-wide decoder choice, independent of any particular song (any
  // song can be rendered through any decoder - see MixerType.h). Only
  // meaningful when getChannelConfiguration().getType() == AMBISONIC - a
  // MONO config never attempts binaural decoding regardless of this
  // setting (see MixerFactory.cpp).
  MixerType getMixerType() const { return mixer_type_; }
  void setMixerType(MixerType mixer_type) { mixer_type_ = mixer_type; }

  // --render-threads/--render-lead: render each song's tracks ahead of the
  // playhead on `threads` worker threads (0: all in the audio callback).
  // Set before the audio thread starts.
  // `realtime_tracks` (--realtime-tracks): for measurements, keeps the first N tracks
  // rendered in the callback whatever is selected, as live playing on N tracks would.
  struct RenderBuffering {
    int threads = 0;
    int lead_frames = 2048;
    int realtime_tracks = 0;
  };
  RenderBuffering getRenderBuffering() const { return render_buffering_; }
  void setRenderBuffering(RenderBuffering buffering) { render_buffering_ = buffering; }

  // AMBISONIC_BINAURAL has two underlying implementations - MagLS
  // (AmbisonicMagLSDecoder, the default) and the older virtual-speaker
  // rig (AmbisonicBinauralMixer) - without a third MixerType value for it
  // (see MixerType.h's own comment on why): this is a separate, orthogonal
  // toggle, same shape as --stereo's own force_cardioid, reachable via
  // --legacy-binaural (main.cpp). Ignored entirely unless mixer_type_ is
  // actually AMBISONIC_BINAURAL (see MixerFactory.cpp).
  bool getUseLegacyBinaural() const { return use_legacy_binaural_; }
  void setUseLegacyBinaural(bool use_legacy) { use_legacy_binaural_ = use_legacy; }

  // The HRTF set the binaural decoders share, opened once (on the calling thread, which says which SOFA file it
  // uses) and handed to the decoders the audio and visualization threads make. Null until settleMixerType() or a
  // switch to binaural has opened it, and where there is no SOFA file.
  std::shared_ptr<const SofaHrtf> getHrtf() const {
    std::lock_guard<std::mutex> lock(hrtf_mutex_);
    return hrtf_;
  }
  // Opens the HRTF set for the binaural mixer type, if that is what is chosen, and falls back to the cardioid
  // stereo decode (saying so) when there is none. Call it once the mixer type is settled, before the UI is up, so
  // what it prints comes before the prompt. A no-op for a mono configuration.
  void settleMixerType();

  // Audio/MIDI endpoint choices (see DeviceSettings.h), kept in a per-user
  // file so they survive a restart. main.cpp hands over what it read from
  // that file; a command-line override for one run never reaches this copy,
  // so the file only changes when a device is actually selected.
  struct DeviceChange {
    // False when nothing was changed (refused, or the device wasn't there).
    bool applied = false;
    // For the status line; may be set even when applied (a save that failed).
    std::string message;
  };
  const DeviceSettings & getDeviceSettings() const { return device_settings_; }
  void setDeviceSettings(DeviceSettings settings, std::string path) {
    device_settings_ = std::move(settings);
    device_settings_path_ = std::move(path);
  }
  // Both ask the audio thread to switch (PlaybackControlEvent::
  // SET_CAPTURE_DEVICE/SET_PLAYBACK_DEVICE, which logs and keeps the old
  // device if it can't). "" or "default" is the system default. Capture
  // can't change while recording, threshold-armed or monitoring - the open
  // stream is in use.
  DeviceChange setCaptureDevice(const std::string & name);
  DeviceChange setPlaybackDevice(const std::string & name);
  // Only records the choice: MIDI is read on the UI thread, which makes the
  // connection itself (UI::selectMidiInput()).
  DeviceChange setMidiInput(const std::string & spec);

  bool togglePlaying();

  // Whatever Record Arm currently has active (recording, threshold-armed,
  // or note-capture-armed - the same three "toggle-record-arm" itself
  // checks, same priority order) has nothing left to record into once the
  // transport stops, so togglePlaying() calls this on every transition
  // into the stopped state, not just an explicit "toggle-record-arm"
  // press - a live take is meant to end the moment playback does,
  // regardless of what actually stopped it. Never toggles playback itself
  // (already happening in the caller) - just tears down whichever one is
  // active, exactly like "toggle-record-arm"'s own matching branch, minus
  // that branch's own playback-toggle call.
  void stopAnyActiveRecordArm();

  // Row navigation while stopped (PatternEditor's move-row-up/down,
  // Page Up/Down, note-entry/backspace's own step, kill-region's bounds
  // adjustment, LaunchpadManager's step-entry advance/auto-stop landing
  // spot) goes through here rather than pushing MOVE_POSITION/SET_POSITION
  // directly, for the same reason togglePlaying() above updates its own
  // mirror synchronously instead of only pushing an event: the UI thread's
  // own main loop (InteractiveUI::readInput()) drains every currently-buffered
  // terminal keystroke in one tight loop before ever returning to poll()
  // and giving the Player thread's PlaybackEvent round-trip a chance to be
  // read back - so a burst of terminal-generated key auto-repeat (holding
  // Backspace, or a note key, on a non-Kitty terminal) can call this
  // several times before getPlaybackInfo() ever reflects the first move,
  // making every press in the burst read-and-act-on the same stale row
  // while the rows in between are silently skipped. Updating the local
  // PlaybackInfo mirror immediately - not waiting on the async round trip -
  // means each press in a burst sees the previous one's result right away,
  // exactly like togglePlaying()'s existing synchronous flip. The
  // corresponding MOVE_POSITION/SET_POSITION event is still pushed, purely
  // to keep the audio thread's own SongState in sync for when playback
  // actually starts.
  void moveEditPosition(int delta_rows);
  void setEditPosition(int absolute_row);


  // Which clip (if any) is currently focused for editing, independent of
  // arrangement position/instance placement - ArrangementOps.h's
  // resolveEditTarget()/resolveReadTarget() take this as an override.
  // Empty string means no focus. Only one clip is ever focused at a
  // time, song-wide, not one per track - a clip's own id is already
  // globally unique across the whole song (Song::generateUniqueClipId()),
  // so resolveEditTarget()/resolveReadTarget() naturally apply this only
  // to whichever track's own clip list actually contains it, falling
  // through to ordinary resolution for every other track without this
  // needing to be keyed by track_id itself. Matches the actual use case
  // (pick one clip to look at/edit) rather than letting a clip stay
  // focused on some other track indefinitely after attention has moved
  // on - the same reason PatternEditor's own cursor is only ever on one
  // track at a time. Per-buffer (like getRecordingTrackId() above);
  // never serialized - purely live editing-session state.
  //
  // This is deliberately not the same thing as Live-View style clip
  // *launching* (real multi-track simultaneous performance playback,
  // LaunchpadManager::handleLivePadEvent()/ClipPlayer::advanceToStep()) - a
  // focus is a single, exclusive "what am I currently looking at to
  // edit" pointer, so setting a new one always silences whatever the
  // *previous* focus was actively previewing first (stopFocusedClipPreview()),
  // even when that was on a different track, rather than leaving multiple
  // tracks' worth of preview audio stacking up.
  std::string getFocusedClip() const { return focused_clip_id_; }
  // The focused clip's own leaf track - kept alongside the id purely so
  // a focus change can silence the *previous* focus's track without a
  // reverse clip-id -> track-id scan (every getClips(track_id)-based
  // resolution elsewhere already gets track_id from its own caller and
  // has no need of this). -1 when nothing is focused.
  int getFocusedClipTrackId() const { return focused_clip_track_id_; }
  void setFocusedClip(int track_id, const std::string & clip_id) {
    if (track_id != focused_clip_track_id_ || clip_id != focused_clip_id_) stopFocusedClipPreview();
    focused_clip_track_id_ = track_id;
    focused_clip_id_ = clip_id;
  }
  // Opens (or, if already open, closes) a PercussionTrack's or pitched
  // InstrumentTrack's own clip for direct step-grid editing - the shared
  // logic behind the Launchpad's own CC91-held-as-shift
  // gesture (LaunchpadManager::handleLivePadEvent()'s own comment).
  // The name predates the pitched case - kept rather than renamed,
  // since every caller already reaches it through the shared gesture
  // rather than the function's own name. `clip_index` past the track's own
  // current clip list lazily creates a fresh, empty, looping clip there
  // instead (the same "new take" convenience ensureNoteRecordingClip()
  // already gives a live take), ready to have steps entered directly.
  // Returns false (a pure no-op, nothing opened or closed) when
  // `track_id`/`clip_index` don't address a clip on one of these two
  // track types at all - a caller can fall back to its own ordinary
  // meaning for whatever gesture reached this.
  bool toggleDrumClipFocus(int track_id, int clip_index);

  void clearFocusedClip() {
    stopFocusedClipPreview();
    focused_clip_track_id_ = -1;
    focused_clip_id_.clear();
  }

  // Closes whatever clip is currently focused for step-grid editing, if
  // any - a pure no-op when nothing is (getFocusedClipTrackId() < 0).
  // The Launchpad's own CC95 ("Session") press uses this: pressing it
  // while a clip is open for editing leaves the sequencer entirely, the
  // same "closes it and returns the device to Live View"
  // effect a second press of whatever opened it already has
  // (toggleDrumClipFocus()'s own close branch), just reachable without
  // already knowing which clip that was.
  void closeDrumClipFocus() {
    if (focused_clip_track_id_ < 0) return;
    auto track_id = focused_clip_track_id_;
    clearFocusedClip();
    drum_edit_requested.emit(track_id, false);
  }

  // Single, shared home for "mutate this track's mute/solo/send and keep
  // the already-running playback state in sync" - neither the terminal's
  // `\` key handler nor any Launchpad control (the two ways a user can
  // trigger these today) duplicate this logic; both just resolve which
  // track_id to act on (whichever way is natural for that input source -
  // the shared on-screen cursor, or a Launchpad device's own assigned
  // track) and call these. Returns false (Send setters: no-op) if track_id
  // doesn't name an existing LeafTrack. Each also
  // pushes the matching PlaybackControlEvent so the change actually reaches
  // the running SongState, not just the Track model - see
  // InstrumentTrackState's public setMuted/setSolo/setSendA/setSendB/
  // setSendMain.
  bool toggleTrackMuted(int track_id);
  bool toggleTrackSolo(int track_id);
  // Auto -> In -> Off -> Auto, reported on the status line; a no-op for
  // a non-leaf track.
  void cycleTrackMonitor(int track_id);
  // Whether live input played into `track_id` is heard (its Monitor
  // setting): In always, Off never, Auto while the track is armed - and,
  // for a note track, also while nothing at all is armed, so playing
  // into the current track is heard as usual. Only the note-on is gated;
  // callers always send the release.
  // The track live input (notes) goes to: the selected one
  // (Song::getCurrentTrackId()). A running take pins the selection, so the
  // take's track stays the live one until it is disarmed.
  std::optional<int> getLiveTrackId() const;
  bool isMonitoring(int track_id) const;
  // Pins the active song's selection while a take runs or waits: a clip take, a queued one, a
  // threshold arm, a sample take (isRecording()). A clip take the transport was paused under pins nothing until it plays on.
  void syncTrackPin();
  // Whether a running take keeps the selection from moving to the track; says so on the status line.
  bool refusesSelection(int track_id);
  // Tells the audio thread which SampleTracks of the active buffer hear
  // the live audio input now, sending only what changed. Called once per
  // UI frame, so arming, a Monitor change or a buffer switch all take
  // effect without each having to remember to. Warns about feedback the
  // first time any track starts monitoring.
  void syncMonitoring();
  // The tracks the audio thread should render at the playhead, sorted: any that live input may
  // reach or that hears it now. The selection (live notes, chords and pad presses go to it, and
  // a take pins it), the armed track, the track a threshold arm or a sample take is on, and every
  // sample track that monitors the input (Monitor In on a track that is not selected included).
  // syncMonitoring() sends its changes as SET_REALTIME_TRACK.
  std::vector<int> getRealtimeTrackIds() const;
  // With SYNTH_VERIFY_CONTENT set, compares each open song's published
  // playback content with its model and says so (once) when they differ -
  // a write that never closed a Song::Edit. Part of syncMonitoring()'s
  // per-frame call.
  void verifyPublishedContent();

  // Unlike the pair above, applies to any Track (Track::isCollapsed() is
  // generic, not LeafTrack-only) and pushes no PlaybackControlEvent -
  // purely a pattern-grid display toggle (VisibleTrackInfo::collapsed_),
  // never read by the running SongState. Returns the new collapsed state,
  // or false if track_id doesn't name an existing track.
  bool toggleTrackCollapsed(int track_id);

  // value is in dB (a perceptual/log scale, easier to dial a subtle send
  // with than a linear fraction) - -100 or below is a hard "off", matching
  // the same floor LeafTrack.cpp's XML load/save uses. Converted to
  // the linear multiplier LeafTrack/SendLevels.h actually store right
  // here, before either the model or the PlaybackControlEvent ever see it.
  void setTrackSendA(int track_id, float value);
  void setTrackSendB(int track_id, float value);
  void setTrackSendMain(int track_id, float value);
  void setTrackAzimuth(int track_id, float value);
  // Degrees, and meters (0: no position). Heard from the next note on.
  void setTrackElevation(int track_id, float value);
  void setTrackDistance(int track_id, float value);

  // Song edits between begin and end undo as one step (a drag).
  void beginEffectGesture(const std::string & label);
  void endEffectGesture();
  int getSampleRate() const { return channel_config.getAudioOutSampleRate(); }
  // Holds a performance effect on a track, at `pressure` (0-127), or
  // releases it (performance::kRelease). Only the audio thread's playback
  // changes; the song is untouched.
  void setPerformanceEffect(int track_id, PerformanceEffect effect, int pressure);

  // The server-side-glide counterpart of the three instant setters above -
  // value/duration_seconds in the same dB/wall-clock-seconds units
  // LaunchpadManager::resolveSendFaderTarget()'s own velocity-scaled
  // duration formula already produces. Deliberately does *not* touch the
  // model the way the instant setters do: only the live engine actually
  // glides, toward this target, over this many seconds; the model gets
  // updated the other direction instead, mirroring whatever the engine's
  // own real, possibly-still-gliding value is (receivePlaybackSnapshot(),
  // via TrackInfo::getLiveSendMain()/A()/B()) - so the model never claims
  // to already be at a value the engine hasn't actually reached yet.
  void glideTrackSendA(int track_id, float target_db, float duration_seconds);
  void glideTrackSendB(int track_id, float target_db, float duration_seconds);
  void glideTrackSendMain(int track_id, float target_db, float duration_seconds);

  // Pan's own equivalent of the three above (degrees/seconds, same
  // "engine glides, model follows via TrackInfo::getLiveAzimuth()"
  // shape) - `target_degrees` is the plain destination, not a direction;
  // LeafTrackState::glideAzimuth() is what picks which way around the
  // circle to actually travel.
  void glideTrackAzimuth(int track_id, float target_degrees, float duration_seconds);

  // Note columns (chord/polyphony width, VisibleTrackInfo::num_subtracks_)
  // are otherwise purely derived from actual note data (see Pattern::
  // getTrackInformation()) - these two adjust LeafTrack's own
  // minNoteColumns floor that derivation also takes the max against, a
  // manual override so an empty column can be added ahead of typing into
  // it. No PlaybackControlEvent (unlike the setters above):
  // this only affects display/editing, never audio - the running SongState
  // never reads it.
  void addNoteColumn(int track_id);
  void removeNoteColumn(int track_id);
  // Note columns that follow the notes, not undo steps of their own: at
  // least `columns` (up to LeafTrack::kMaxNoteColumns), and the empty ones
  // at the right end removed again.
  void ensureNoteColumns(int track_id, int columns);
  void trimNoteColumns(int track_id);
  // Saves the current song without the empty note columns at the right end
  // of its tracks; the current track keeps its own in the editor.
  bool saveTrimmed(const std::string & filename);

  // Puts an effect of `kind` with its default settings in slot 0 (A) or 1 (B)
  // of the send bus. It is on or off as the one before it was.
  void setBusEffectKind(int slot, BusEffectKind kind);

  // Single, shared home for the whole-row-replace sweep a realtime
  // recording session (auto-record-while-held, both the terminal keyboard
  // path in PatternEditor and the Launchpad pad path in LaunchpadManager)
  // uses to make a fresh take overwrite a row's old content rather than
  // merging into it. Idempotent per (row, track_id) against `cleared_rows`
  // - `insert().second` is false once a pair's already been cleared this
  // session - so every live-input write site can call this defensively
  // without worrying about which one gets there first or double-clearing.
  // `cleared_rows` (and when it resets) stays owned by the caller rather
  // than moving in here too: PatternEditor's and LaunchpadManager's
  // recording sessions are independent and can be active at the same time
  // (different tracks), so sharing one set here would let one session's
  // end (which clears its own bookkeeping) reset the other's mid-session
  // and cause a stray re-clear that wipes notes the other session already
  // wrote this take.
  void ensureRowCleared(std::set<std::pair<int, int>> & cleared_rows, int row, int track_id);

  // Sweeps ensureRowCleared() over every row the transport has newly
  // passed through since the last call, for every track named in
  // `track_ids` - the onRowAdvanced() half of the realtime auto-record
  // session, shared by PatternEditor and LaunchpadManager the same way
  // ensureRowCleared() itself is (see its own comment for why the session
  // bookkeeping stays owned by the caller). Resyncs to just `new_row`
  // rather than trying to backfill a range if the row went backwards (a
  // jump back) - a range spanning that has no single well-defined
  // meaning. `track_ids`
  // stays a caller-computed parameter rather than something this method
  // resolves itself: PatternEditor derives it from active_keyboard_notes_,
  // LaunchpadManager unions it across every device's own active_notes -
  // different data structures per input source, not shareable here.
  void sweepAutoRecordRows(std::set<std::pair<int, int>> & cleared_rows, int & last_cleared_row, int new_row, const std::vector<int> & track_ids);

  // Generalizes beginSampleCapture()'s own lazy-creation precedent to
  // PatternEditor's/LaunchpadManager's realtime held-note recording: a
  // live take should write into a real, individually-manageable Clip
  // instance, the same as Live-View's own pooled clips, not directly
  // into the track's own background Pattern with no identity of its own.
  // Called right before a live take's own note write, at (track_id, row) -
  // a no-op if a real clip is already active there (resolveInstanceAt()),
  // or if `focused_clip_id` (Controller::getFocusedClip()) overrides
  // resolution entirely - either way the write already lands somewhere
  // real without this. An explicit stop is treated the same as nothing
  // placed at all here (resolveEditTarget()'s own convention already
  // treats the two identically) - it has no Pattern of its own to write
  // into either. `clip_ids` is caller-owned and passed by reference, same
  // reasoning ensureRowCleared()'s own `cleared_rows` parameter already
  // has - PatternEditor's and LaunchpadManager's own recording sessions
  // are independent, so one's own map must never let the other's session
  // affect it.
  void ensureNoteRecordingClip(std::unordered_map<int, std::string> & clip_ids, int track_id, int row);

  // Grows a note-recording clip's own window once the currently-playing
  // row is near its own end, so a long live take is never silently
  // dropped back to the background Pattern mid-take (resolveInstanceAt()'s
  // own one-shot-expiry check would otherwise stop considering it
  // active). Called on every row advance (UI::handlePlaybackEvent()),
  // ungated on who started the transport: a clip this method already
  // knows it created (`clip_ids` non-empty) proves a genuine
  // live-recording write put it there, so a take recorded with the
  // transport started by hand grows the same. `clip_ids` names only the clips *this* caller's
  // own session created (ensureNoteRecordingClip() above) - never a
  // pre-existing, unrelated clip the transport merely happens to be
  // passing over while some other track's session is active, which would
  // otherwise get its own authored length silently mutated every time it
  // loops back around near its end. `held_track_ids` (PatternEditor's/
  // LaunchpadManager's own getActiveNoteTrackIds()) further scopes growth
  // to only a track with a note actually held right now - Record Arm has
  // no auto-stop-on-release the way a keyboard session does, so a clip
  // left ungated on this would otherwise keep growing (and clearing
  // everything in its own path) for as long as the session stays armed,
  // long after the performer actually stopped playing anything.
  void extendRecordingClipsIfNeeded(std::unordered_map<int, std::string> & clip_ids, const std::vector<int> & held_track_ids);

  // ensureNoteRecordingClip()/extendRecordingClipsIfNeeded()'s own twin for
  // Live View recording (isClipRecording()) - writes directly into
  // `track_id`'s own take, at getClipRecordingClipIndex(track_id)
  // (creating it on the first call, same "overwrite in place" rule
  // beginSampleCapture() already applies for the SampleTrack case if that
  // index already holds a clip - see its own comment, and
  // primeClipRecordingOrigin()'s for the overdub exception to it),
  // never calling placeClipInstance() at all. `absolute_step` is the
  // live clock's step (ClipPlayer::quantizedStep(), a Launchpad's
  // NOTE grid being the only way notes reach here today - keyboard note
  // *recording* not being viable without key-release events this
  // terminal doesn't deliver), not getPlaybackInfo().getRowIndex() - the
  // clock launched clips play on, which a seek or pattern break doesn't
  // move.
  //
  // The *first* call for a take is where its own origin_step gets
  // established, unless primeClipRecordingOrigin() already fixed it -
  // snapped back to that bar's own start, not the exact step this first
  // note happened to land on: a performer may deliberately start playing
  // on the bar's second beat rather than its first, and the clip's own row
  // 0 still has to be the bar's start either way, not wherever they first
  // happened to play: `bar_start_step`, the step that bar began at (the
  // live clock isn't bar-aligned after a mid-bar seek), or bars
  // counted from step 0 when it's -1. Every call, first or not, returns this
  // take's own row - -1 when `track_id` has no in-flight take at all
  // (isClipRecording(track_id) false). For a fresh take that's the raw
  // (absolute_step - origin_step), ever-growing alongside
  // extendClipRecordingClipIfNeeded() below; for an overdub (origin_step
  // already primed - see primeClipRecordingOrigin()'s own comment) it's
  // that same value wrapped modulo the clip's own already-fixed length
  // instead - the clip is already looping, in sync with every other
  // track's own shared grid, so playing longer than it just means
  // multiple passes merging more notes into the same loop, never growing
  // it (which would desync it from that shared grid).
  int ensureClipRecordingClip(int track_id, int absolute_step, int bar_start_step = -1);
  // Same growth-loop shape as extendRecordingClipsIfNeeded() above, keyed
  // off `track_id`'s own origin_step (established by
  // ensureClipRecordingClip() above by the time this is ever
  // meaningful) the same way that method is, rather than the transport's
  // own position - grows the clip a bar ahead of `absolute_step` whenever
  // it's getting close to its own current end. A no-op before
  // ensureClipRecordingClip() has run at least once for this track's
  // take (its own clip_ready still false), and for an overdub take (see
  // ensureClipRecordingClip()'s own comment) - an already-looping
  // clip's own length is fixed, nothing to grow.
  void extendClipRecordingClipIfNeeded(int track_id, int absolute_step);
  // Finalizes `track_id`'s own note-recording clip take, called
  // once when it actually ends (toggle-record-arm's own disarm branch, or
  // a single track being individually disarmed while others keep
  // recording). extendClipRecordingClipIfNeeded() above only ever
  // grows the clip a bar ahead of wherever the take currently is, so by
  // the time the performer stops playing and disarms, its length is
  // however far the live clock had gotten to, not however much of
  // it actually holds a note - trimmed back down to the last written row,
  // rounded up to that row's own containing bar (a fresh one-bar clip if
  // nothing ever landed). Also flips it to looping and pushes it via
  // takeCompletedClipRecording() for ClipPlayer to pick up - a
  // fresh take is meant to be heard right back, looping, the instant it's
  // done. A no-op unless a clip actually exists for this track's take
  // (its own clip_ready), and removes the take's own entry either way.
  void trimClipRecordingClip(int track_id);

  // The SampleTrack counterpart to trimClipRecordingClip() above -
  // pure bookkeeping removal of this take's own clip_recording_takes_
  // entry, never trimClipRecordingClip() itself: that one reads the
  // take's own leaf Pattern to derive a trimmed length, which a
  // SampleTrack clip never has any real content in (its own audio lives
  // in getSampleLayers() instead), so it would misread every such take as
  // "nothing was ever recorded" and reset the clip's own real length back
  // to one bar. finishSampleCapture()/disarmThresholdRecording() already
  // finalize/cancel the real audio side; this just clears the matching
  // take-in-progress bookkeeping either way.
  void clearClipRecordingTake(int track_id) {
    clip_recording_takes_.erase(track_id);
    syncTrackPin();
    updateUndoGroup();
  }

  // beginSampleCapture()'s own counterpart to extendRecordingClipsIfNeeded()
  // above - same reasoning, same growth shape, but scoped to the one
  // SampleTrack take a mic capture session can ever have in progress
  // (recording_clip_id_/recording_start_row_), so
  // it needs no clip_ids/held_track_ids parameters of its own. A no-op
  // unless hasRecordingClip() and this take was actually placed
  // (recording_start_row_ >= 0 - an unarmed, freeform take has nothing
  // to grow into either, same as it has nothing to place at all). Same
  // per-row-advance call site as extendRecordingClipsIfNeeded()
  // (UI::handlePlaybackEvent()), ungated on any auto-started-playback
  // flag for the identical reason that method already documents - a live
  // mic take's own existence already proves it's genuine, regardless of
  // who started the transport.
  void extendRecordingSampleClipIfNeeded();

  // Engages the realtime auto-play-while-held session (PatternEditor's
  // keyboard entry and LaunchpadManager's pad entry both offer this):
  // starts the transport and mutes the song's own pattern-driven
  // scheduling (SongState::render()'s own comment has the full reasoning)
  // so only this live take's own PLAY_NOTE/STOP_NOTE/NOTE_PRESSURE stream
  // sounds, then resets the caller's whole-row-replace bookkeeping
  // (`cleared_rows`) and note-recording-clip bookkeeping (`clip_ids`, see
  // ensureNoteRecordingClip()'s own comment) for the fresh session. The
  // caller decides *when* to call this - its own "is this the first held
  // note, and are we not already playing" check (again per-input-source
  // state, not shareable) - so it's only ever called once per session,
  // right before that session's first write.
  void startAutoRecordSession(bool & auto_started_playback, std::set<std::pair<int, int>> & cleared_rows, int & last_cleared_row, std::unordered_map<int, std::string> & clip_ids);

  // Starts the transport for Live-View clip-trigger recording
  // (LaunchpadManager::handleLivePadEvent()'s assign path) - unlike
  // startAutoRecordSession() above, does *not* mute the song's own
  // pattern-driven scheduling (SET_RECORDING_MUTE). A held note has a
  // separate live PLAY_NOTE/STOP_NOTE/NOTE_PRESSURE stream to be heard
  // through while old content stays muted; a triggered clip has no such
  // separate path - the instant placeClipInstance() places it, it *is*
  // the song's own scheduled content, so muting that scheduling would
  // silence the very thing being recorded. Also skips the whole-row-clear
  // bookkeeping reset startAutoRecordSession() does - clip-instance
  // placement already clears any overlapping instance synchronously at
  // press time (ArrangementOps.h's placeClipInstance()), not via a
  // swept-forward-in-time mechanism, so there's nothing here to reset.
  void startAutoRecordPlayback(bool & auto_started_playback);

  // The matching end of startAutoRecordSession(): stops the transport
  // (only if it's still genuinely playing - the user may have manually
  // stopped it mid-hold already, and toggling again here would incorrectly
  // restart it) and lands the cursor just past the final note-off this
  // take wrote, then unmutes the song's own scheduling and clears the
  // session flag/bookkeeping unconditionally either way, so a manual
  // mid-hold stop never leaves recording muted or the flag stuck true.
  // The caller decides when the session is over (its own "last held note
  // just released" check) and passes its current PlaybackInfo snapshot so
  // the landing position is computed from the same snapshot the check
  // itself saw, not a value that may have drifted by the time this runs.
  // `clip_ids` (see ensureNoteRecordingClip()'s own comment) is cleared
  // unconditionally here too, not required for correctness (the next
  // session's own start resets it too) - just don't hold onto a finished
  // session's bookkeeping longer than needed.
  void stopAutoRecordSession(bool & auto_started_playback, std::set<std::pair<int, int>> & cleared_rows, const PlaybackInfo & info, std::unordered_map<int, std::string> & clip_ids);

  // Writes an explicit note-off at `row` for a live take's release, once
  // the transport has moved past the note's own row - shared tail of
  // PatternEditor::keyDown()'s and LaunchpadManager::handlePadEvent()'s
  // RELEASE handling (mirroring handleMidiEvent()'s own NOTE_OFF write).
  // In this tracker's own pattern model, a single line can't hold both a
  // note and its own note-off, so the caller only calls this once it's
  // confirmed `row` isn't still the note's own row - writing here
  // unconditionally would erase the note it belongs to instead of ending
  // it. Sweeps the row clean first (like every other live write site) when
  // this caller's own session started the transport.
  // Only for the entry that still owns the column, and never over a note.
  void writeReleaseOff(std::set<std::pair<int, int>> & cleared_rows, bool auto_started_playback, int row, int track_id, int note_column, int delay, NoteOwner owner);
  // Which entry (a key's note, a chord) wrote a note column last. The key that made it can still be down once another entry has
  // written there: it then has no more say over the column, neither while it is held nor when it is let go.
  NoteOwner newNoteOwner() { return ++last_note_owner_; }
  void claimNoteColumn(int track_id, int note_column, NoteOwner owner);
  bool ownsNoteColumn(int track_id, int note_column, NoteOwner owner) const;
  // Whether an off can be written in place of `at`: not over a note, whoever entered it.
  static bool takesOff(const Note & at) { return !at.isDefined() || at.isOff() || at.isAftertouch(); }
  // Empties one note cell - what a held note clears ahead of its release.
  void clearNoteCell(int row, int track_id, int note_column);

  // Applies a pressure/aftertouch update to an already-written note -
  // shared by PatternEditor::handleMidiEvent()'s NOTE_PRESSURE handling
  // (physical MIDI keyboard input) and LaunchpadManager::handlePadEvent()'s
  // AFTERTOUCH handling. Leaves the caller to bump the song version or set
  // its own row_edited flag afterward, whichever that input path already
  // uses (the two aren't unified - see the one-row partial redraw's own
  // reasoning elsewhere), and to resolve which row/rate-limiting rules
  // apply before calling this - only the actual read-modify-write of the
  // note itself is shared.
  void applyNotePressure(int row, int track_id, int note_column, short velocity, int delay);

  // Takes one raw pressure reading of a held note, at `row` and `delay`
  // (the position inside the row), and returns the pressure to play and
  // record: the time-weighted average over the row, assuming the reading
  // holds to the row's end. Playback holds a stored value for the whole
  // row, so live sound and playback share one value model. A device stops
  // sending once pressure saturates, so a held reading counts for as long
  // as it lasts; rows that got no reading at all are filled with the
  // value held through them. `write_row` (optional) records a row's value
  // (every recorded row gets delay 0, the value being the row's as a whole);
  // empty means play only. While the note is held, tickNotePressure() keeps
  // writing the held value into each new row as the transport enters it,
  // so steady pressure is recorded as it happens; `current_row` gives that
  // row, or -1 when there is none. Both are kept until the note ends, so
  // they must not capture anything shorter-lived than the Controller.
  using PressureWriter = std::function<void(int row, short pressure)>;
  using PressureRowSource = std::function<int()>;
  short notePressure(int row, int track_id, int note_column, short velocity, int delay, const PressureWriter & write_row = {}, const PressureRowSource & current_row = {});
  // Once per UI frame: records the held pressure of every held note into
  // the rows the transport has entered since its last reading.
  void tickNotePressure();
  // Notes played without being written, completed to chords at a wide chord width; ticked once per UI frame.
  ChordPlayer & chordPlayer() { return chord_player_; }
  // The time chord entry, arpeggios and hammer-offs run on: the steady clock unless a test sets its own.
  std::chrono::steady_clock::time_point now() const { return clock_ ? clock_() : std::chrono::steady_clock::now(); }
  void setClock(std::function<std::chrono::steady_clock::time_point()> clock) { clock_ = std::move(clock); }
  // Forgets a note column's pressure state - its note ended or restarted.
  void endNotePressure(int track_id, int note_column) { pressure_states_.erase({ track_id, note_column }); }

  // Emacs prefix-argument style: transient, one-shot context a caller (the
  // Launchpad command-dispatch path, UI::handleLaunchpadButtonEvent) sets
  // right before invoking a named command by string (executeCommand()),
  // for whichever registered command actually wants it (currently
  // "toggle-mute"/"toggle-solo", resolving which track a specific
  // Launchpad device is following - see PatternEditor's constructor) - the
  // caller doesn't need to know which commands care, and a command that
  // doesn't consume it simply leaves it to be overwritten/cleared by the
  // next dispatch. consumePendingCommandTrack() reads and clears in one
  // step, exactly like reading Emacs's current-prefix-arg resets it - so a
  // stale value can never leak into a later, unrelated command (e.g. one
  // invoked from a keybinding or M-x, which never sets this at all and
  // always gets the caller-supplied fallback instead).
  void setPendingCommandTrack(int track_id) { pending_command_track_ = track_id; }
  int consumePendingCommandTrack(int fallback) {
    if (pending_command_track_ < 0) return fallback;
    int track_id = pending_command_track_;
    pending_command_track_ = -1;
    return track_id;
  }

  // The one global octave that drives computer-keyboard note entry
  // (PatternEditor's toMidiNote() calls) and every connected Launchpad's
  // own octave (relative to this, via LaunchpadManager's per-device
  // offset - see LaunchpadLayout::clampOctave/clampOctaveOffset).
  // Ephemeral editing-session state, like pending_command_track_ above -
  // never serialized into the song.
  int getGlobalOctave() const { return global_octave_; }
  void setGlobalOctave(int octave) {
    global_octave_ = std::clamp(octave, constants::MIN_OCTAVE, constants::MAX_OCTAVE);
  }
  // +/-1, same clamp as setGlobalOctave() above - deliberately not
  // LaunchpadLayout::clampOctave() (identical arithmetic): Controller sits
  // below src/launchpad/, which already depends on Controller, and this
  // one-line clamp isn't worth introducing the reverse edge for.
  void octaveUp() { setGlobalOctave(global_octave_ + 1); }
  void octaveDown() { setGlobalOctave(global_octave_ - 1); }

  // The octave the bass keys sound in: two below the keyboard's, where a chord's fundamental lies under its harmonics.
  // Shared by the keyboard's bass row and a root Launchpad.
  int getRootOctave() const { return std::clamp(global_octave_ + kBassOctaveOffset, constants::MIN_OCTAVE, constants::MAX_OCTAVE); }

  const InstrumentProvider & getInstrumentProvider() const { return instrument_provider; }
  // Fills every song made new. The tests replace it with a plain two-track song.
  static inline std::function<void(Song &, const InstrumentProvider &)> new_song_content = fillDefaultSong;

  // Forces `instrument`'s own PadSynth node(s), if any, to build their wavetable for note_value's octave region right
  // now, on the calling thread, so the audio thread never builds one at a first note. Call it on the UI thread before
  // an instrument is heard: right before a preview event, or (prewarmSongInstruments()) as a song takes it. A no-op
  // for an instrument with no PadSynth node or a null pointer.
  void prewarmInstrumentForPreview(const Track * instrument, int note_value, std::optional<Tuning> tuning = std::nullopt) const;
  // The same for every instrument in `song`'s pool, around the song's reference note; a song just opened.
  void prewarmSongInstruments(const Song & song) const;

 private:
  // Running state of one held note's pressure, per (track id, note column).
  // Times are in 1/256 of a row, matching a note's delay.
  struct PressureState {
    int row = -1;
    int start = 0;       // where the row's averaging window begins
    int last_time = 0;   // time of the latest reading in the row
    int last_value = 0;  // the latest reading, held until the next one
    int integral = 0;    // value * time over [start, last_time)
    PressureWriter write_row;
    PressureRowSource current_row;
  };
  std::map<std::pair<int, int>, PressureState> pressure_states_;

  // receivePlaybackSnapshot()'s own model-sync half - see
  // glideTrackSendA()/B()/Main()/glideTrackAzimuth()'s own comment for why
  // this direction (engine's real value -> model) exists at all now,
  // rather than the model just being written at press time the way every
  // other live knob still is. Covers Send Main/A/B and Pan alike - both
  // glide server-side now.
  void syncLiveGlideStateIntoModel(const std::string & buffer_name, const PlaybackInfo & info);

  ChannelConfiguration channel_config;
  MixerType mixer_type_ = MixerType::AMBISONIC_STEREO;
  mutable std::mutex hrtf_mutex_;
  std::shared_ptr<const SofaHrtf> hrtf_;
  // Opens (or reuses) the HRTF set for the output sample rate, announcing the file it opens; false when there is none.
  bool prepareHrtf();
  bool use_legacy_binaural_ = false;
  DeviceSettings device_settings_;
  std::string device_settings_path_;
  // Saves device_settings_; the message is empty on success.
  std::string saveDeviceSettings();

  // Every open buffer by name: a song's is its song id (a real file path, or a
  // freshBufferName()-generated name for a never-yet-saved one), one per song,
  // not just the current one (see current_song_name_ below); the others are
  // not songs (messages_buffer_). How a song is shown (Arrangement or Live
  // View) is UI state, not a buffer of its own.
  std::map<std::string, std::shared_ptr<Buffer>> buffers_;
  std::shared_ptr<MessagesBuffer> messages_buffer_ = std::make_shared<MessagesBuffer>();
  // The song of buffers_[name], null for a name that is none or no song's. Call it under song_mutex_ from another thread.
  std::shared_ptr<Song> songAt(const std::string & name) const {
    auto it = buffers_.find(name);
    return it != buffers_.end() && it->second->kind() == Buffer::Kind::SONG ? static_cast<SongBuffer &>(*it->second).song() : nullptr;
  }
  // The last scene change mirrored into each buffer's song (PlaybackInfo::getSceneSeq()).
  std::map<std::string, int> mirrored_scene_seq_;
  // The same for scenes the audio thread launched by a follow action.
  std::map<std::string, int> mirrored_scene_follow_seq_;
  // hasUnsavedChanges()'s baseline, one per buffers_ entry rather than one
  // shared scalar - each buffer's own unsaved-changes state is independent
  // of whichever buffer happens to be active, so switching the active one
  // must never reset or conflate them. Kept in lockstep with buffers_ (same
  // key added/removed/renamed together) by addBuffer()/renameActiveBuffer()/
  // killActiveBuffer() below.
  std::map<std::string, Song::SaveMark> last_saved_versions_;
  // Which song buffer is current - see getCurrentSongName()/getSong().
  std::string current_song_name_;
  // Which buffer is in front: the current song's, or another kind's.
  std::string active_buffer_name_;
  // Guards buffers_/current_song_name_'s own reassignment (addBuffer()/
  // renameActiveBuffer()/switchToBuffer()/killActiveBuffer()) against
  // Player::play()'s getCurrentSong() call on the audio thread - see that
  // method's own comment for the use-after-free this prevents. mutable so
  // a const Controller& can still lock it there. Every other buffers_/
  // current_song_name_ access (getSong(), getCurrentSongName(), and
  // their many UI-thread callers) needs no lock of its own: they're never
  // concurrent with a reassignment, which is also always on the UI thread.
  mutable std::mutex song_mutex_;
  // Builds the BufferDirectory for the audio thread and swaps it in; called
  // after every change to buffers_/current_song_name_, on the UI thread.
  void publishBufferDirectory();
  std::atomic<const BufferDirectory *> directory_{nullptr};
  std::atomic<const BufferDirectory *> directory_hazard_{nullptr};
  std::unique_ptr<const BufferDirectory> current_directory_;
  std::vector<std::unique_ptr<const BufferDirectory>> retired_directories_;

  // Inserts (song, name) as a new buffers_ entry and makes it active -
  // openSong()'s own tail once it's read a Song from disk. Never removes
  // any other entry (unlike the single-buffer design this replaced) -
  // that's killActiveBuffer()'s job. `saved_version` seeds
  // last_saved_versions_[name] - always song->getVersion() right after
  // a fresh open, but the caller's job to compute since it must be read
  // before this call, not after.
  void addBuffer(std::shared_ptr<Song> song, const std::string & name, Song::SaveMark saved_version);
  // Renames the active buffer's own buffers_/last_saved_versions_ entry to
  // `new_name` (erase old key, insert new, same Song and active either
  // way) - saveSongAs()'s own tail, once it's already called Song::save().
  // `saved_version` is again the caller's job to compute
  // (song->getVersion() right after that save() call) for the same
  // reason addBuffer() takes it as a parameter rather than reading it
  // itself.
  void renameActiveBuffer(const std::string & new_name, Song::SaveMark saved_version);
  // Saves the *currently* active buffer's own live playback_info/
  // recording_track_id/local_position_edit_seq_/focused_clip_id_ into
  // their map slots - a no-op before any buffer has
  // ever been active, at startup. Called right *before* a caller
  // (addBuffer()/switchToBuffer()/killActiveBuffer() below) reassigns
  // current_song_name_ itself under song_mutex_ - kept as its own step
  // rather than folded into a single "set the active buffer" method so it
  // never needs to take that lock itself (these scalars are
  // UI-thread-only, untouched by the audio thread, so they don't need it
  // - but calling in from inside a caller's own already-held lock_guard
  // would deadlock on a plain, non-recursive std::mutex).
  void saveActiveBufferState();
  // The other half of saveActiveBufferState(): loads `name`'s own map
  // slot into the live scalars - each defaults freshly the first
  // time any given buffer name is switched to, via plain
  // std::map::operator[] auto-inserting a default-constructed value, so
  // there's no separate "is this a first visit" case to handle. Called
  // right *after* current_song_name_ has already been reassigned to
  // `name` (so `name` here is expected to equal it).
  void loadActiveBufferState(const std::string & name);
  // Drops `name`'s own playback_info/recording_track_id/
  // local_position_edit_seq_/focused_clip_id_ map slot entirely - killActiveBuffer()'s own tail (nothing worth
  // keeping for a buffer that's gone) and renameActiveBuffer()'s (the
  // live scalars stay authoritative through a mere rename, untouched by
  // save/loadActiveBufferState(); the *old* key's slot would just be
  // stale dead weight otherwise).
  void dropBufferState(const std::string & name);
  // Keeps one "switch-to-buffer:<name>" cellui::CommandRegistry entry per buffers_
  // key in sync with it - see refreshBufferCommands()'s own comment on
  // Controller.cpp. Called after every buffers_ structural change
  // (addBuffer()/renameActiveBuffer()/killActiveBuffer(), and
  // switchToBuffer()'s own create-if-missing branch).
  void refreshBufferCommands();
  // The buffer names refreshBufferCommands() itself registered last time,
  // so it can tell which ones dropped out of buffers_ since and need
  // commands_.undefine()'d - buffers_'s own keys alone can't say that, only
  // what's still open now, not what used to be.
  std::set<std::string> registered_buffer_commands_;
  std::shared_ptr<AudioBuffer> current_sample;
  InstrumentProvider instrument_provider;
  MessageQueue<PlaybackControlEvent> playback_event_queue;
  LiveNotes live_notes_;
  MessageQueue<AudioBlockEvent> visualization_queue;
  std::mutex ui_inbox_mutex_;
  cellui::ThreadInbox * ui_inbox_ = nullptr;
  UIForwarder ui_forwarder_; // after what its tasks use, so it stops first
  // playback_info/recording_track_id/local_position_edit_seq_/
  // focused_clip_id_ below are each a live mirror of whichever buffer is
  // currently active; these maps
  // (mirroring last_saved_versions_' own shape, keyed the same way) hold
  // every *other* open buffer's own saved copy. save/loadActiveBufferState()
  // are the one place that swap between a live scalar and its map slot.
  std::map<std::string, PlaybackInfo> playback_infos_;
  // What the master's audio flags said in the last snapshot of each buffer, and when each was last
  // warned of (warnAboutAudioFlags()).
  struct FlagWarning {
    AudioFlags active;
    std::chrono::steady_clock::time_point warned_at;
    bool ever_warned = false;
  };
  std::map<std::string, FlagWarning> flag_warnings_;
  std::map<std::string, int> recording_track_ids_;
  std::map<std::string, int> local_position_edit_seqs_;
  std::map<std::string, std::string> focused_clip_ids_;
  std::map<std::string, int> focused_clip_track_ids_;
  PlaybackInfo playback_info;
  // How many position-editing control events moveEditPosition()/
  // setEditPosition() have themselves pushed against the active buffer -
  // compared against that buffer's own incoming snapshot
  // PlaybackInfo::getPositionEditSeq() by receivePlaybackSnapshot() to
  // detect a stale one. See that method's own comment. Per-buffer, same
  // swap-on-switch shape as playback_info above (it has to track whatever
  // buffer's own live SongState::getPositionEditSeq() it's paired
  // against, and that's one independent counter per buffer since Part B
  // of the per-buffer editing/playback-state plan).
  int local_position_edit_seq_ = 0;
  int recording_track_id = 0;
  // The clip beginSampleCapture() created for the take in progress -
  // empty when nothing is being sample-captured right now. Looked up by
  // stable id (never list position - Song.h's own comment on why) when
  // finishSampleCapture() needs to find it again.
  std::string recording_clip_id_;
  // Snapshotted synchronously, on the UI thread, the instant a take
  // actually starts (armRecordingStart()'s own callers) - -1 means "not
  // armed this take" (no compensation to apply), reset to that at the
  // *start* of every take rather than only read once, so a later take
  // never accidentally inherits an earlier one's position. See
  // beginSampleCapture()'s own comment for how these get used.
  int recording_start_row_ = -1;
  // The round-trip latency (frames) beginSampleCapture() actually trimmed
  // off this take's own in-point, if any (0 for an uncompensated/freeform
  // take) - finishSampleCapture() needs it again to compute the clip's
  // own post-trim length, not the full captured buffer.
  int recording_latency_frames_ = 0;
  // armThresholdRecording()/isThresholdArmed()'s own flag - see their
  // shared doc comment.
  bool threshold_armed_ = false;
  // armArrangementRecord()/isArrangementRecordArmed()'s own flag - see their shared
  // doc comment.
  bool metronome_on_ = false;
  bool arrangement_record_armed_ = false;
  // armTrack()/disarmTrack()/isTrackArmed()'s own backing set - see their
  // shared doc comment.
  std::optional<int> armed_track_;
  // syncMonitoring()'s last-sent state.
  std::string monitored_buffer_;
  std::map<std::string, std::vector<int>> realtime_sent_; // by buffer: the realtime set last sent (sorted)
  RenderBuffering render_buffering_;
  std::unordered_set<int> monitored_track_ids_;
  std::set<std::string> stale_content_warned_;
  bool monitor_feedback_warned_ = false;
  // Set by "toggle-record-arm"'s own SampleTrack branch when arming a
  // take also had to start the transport itself, so finishing/disarming
  // later knows whether to stop it again.
  bool record_arm_auto_started_playback_ = false;
  // A live take is one undo step: while any clip take or auto-record session
  // is in flight, `undo_group_song_`'s document holds an undo group open
  // (Document::beginGroup), so the notes still land one by one but undo as a
  // whole - and undo itself waits until the take ends. updateUndoGroup()
  // opens or closes it from those two facts, or from arrangement recording being armed
  // while the transport rolls.
  void updateUndoGroup();
  // The audio thread keeps its own live copy of each track's sends, mute, solo
  // and azimuth, set by events and mirrored back into the model; an undo or
  // redo changes only the model, so it sends them again from the restored
  // tracks, or the next mirror would put the old values back.
  void resendTrackStateToAudio();
  bool note_held_ = false;
  bool undo_group_chord_only_ = false; // the open undo group is only the keys of a chord
  std::shared_ptr<Song> undo_group_song_;
  std::shared_ptr<Song> effect_gesture_song_; // the song a drag holds an undo group open on
  int auto_record_sessions_ = 0;
  // setClipGridFocused()/setClipGridCursor()'s own backing fields -
  // see their shared doc comment.
  bool clip_grid_focused_ = false;
  int clip_grid_track_id_ = -1, clip_grid_clip_index_ = -1;
  ClipPlayer clip_player_{*this};
  std::function<std::chrono::steady_clock::time_point()> clock_;
  ChordPlayer chord_player_{*this};
  // armClipTrackRecording()/isClipRecording()/
  // getClipRecordingClipIndex()'s own backing state - one entry per
  // track currently mid-take, so several can be in flight at once (replacing a
  // single-take set of fields). `clip_ready` is
  // ensureClipRecordingClip()'s own "have I already created/reset this
  // take's own clip" latch - the *first* call for a given take creates a
  // fresh clip (an empty slot) or, unless `origin_step` was already primed
  // (see primeClipRecordingOrigin()'s own comment - the overdub case),
  // resets an existing one's own Pattern content back to empty (an
  // occupied slot, "overwrite in place"), and every later call for that
  // same take just finds it already prepared. `origin_step` is this take's
  // own "row 0" - a live clock step, snapped back to that bar's own
  // start (see ensureClipRecordingClip()), the moment
  // the *first real note* actually arrives - not the moment arming
  // happens: a performer needs time to get ready before actually playing
  // anything, and fixing row 0 at arm time would bake however long that
  // took as dead silence into the front of the clip. -1 means not yet
  // established this take (or, for a primed origin, "use this exact step
  // instead of deriving one"). `is_overdub` is set once, alongside
  // `clip_ready`, from whether `origin_step` was already primed at that
  // exact moment - stays stable for the rest of this take even though
  // `origin_step` itself doesn't change meaning afterward, so
  // extendClipRecordingClipIfNeeded()/trimClipRecordingClip() can
  // still tell an overdub apart from a fresh take long after arming.
  struct ClipRecordingTake {
    int clip_index = -1;
    bool clip_ready = false;
    int origin_step = -1;
    bool is_overdub = false;
    std::vector<int> group_tracks = {};
    std::map<int, int> strikes = {}; // by note column: the live clock's step of the last note the take struck there
  };
  void trimGroupTakes(int group_id);
  void trimTakenClip(int track_id, const ClipRecordingTake & take);
  std::unordered_map<int, ClipRecordingTake> clip_recording_takes_;
  std::optional<ClipPlayer::Step> take_gesture_clock_;
  ClipPlayer::Step takeClock() const;
  void writeTakeNote(int track_id, int column, const ClipPlayer::Step & at, int value, int velocity, std::optional<double> correction, int glide_code = -1);
  NoteOwner last_note_owner_ = 0;
  std::map<std::pair<int, int>, NoteOwner> note_owners_; // by (track, note column)
  // takeCompletedClipRecording()'s own backing queue - see its shared
  // doc comment.
  std::deque<CompletedClipRecording> completed_clip_recordings_;
  // See getGlobalOctave()'s own comment - deliberately global, unlike the
  // per-buffer state above.
  int global_octave_ = 4;
  // Controller's own named commands ("save-buffer", ...) - sendCommand()
  // tries this first, then command_fallback_; commandCompletions() reads
  // its prefix index the same way.
  cellui::CommandRegistry commands_;
  std::function<bool(std::string_view)> command_fallback_;
  std::function<cellui::StyledLine(const std::string &)> note_styler_;
  std::function<std::set<std::string>(std::string_view)> command_completer_;
  int pending_command_track_ = -1;
  // Live mirror of the active buffer's own focused_clip_ids_/
  // focused_clip_track_ids_ slots - see getFocusedClip()'s own comment.
  // Swapped the same save/loadActiveBufferState() cycle as the other
  // per-buffer scalars above.
  std::string focused_clip_id_;
  int focused_clip_track_id_ = -1;
  // Silences whatever track the *current* focus (before it's overwritten
  // by setFocusedClip()/clearFocusedClip()) was actively previewing - a
  // plain STOP_ALL_NOTES, the same natural-release convention Live
  // view's own clip stops already use (InstrumentTrackState::
  // stopAllVoices()), not a hard cut. A no-op when nothing was focused.
  void stopFocusedClipPreview();

  static inline AudioBuffer empty_sample;
};

#endif
