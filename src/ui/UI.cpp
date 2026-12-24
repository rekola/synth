#include "UI.h"
#include <set>
#include <tuple>
#include <filesystem>
#include "ChoiceMatch.h"
#include "SongSettings.h"

#include <charconv>
#include "ScenePatternSource.h"
#include "AboutText.h"

#include "../audio/AudioAPI.h"
#include "../audio/AudioBuffer.h"
#include "../audio/AudioDevices.h"
#include "../launchpad/LaunchpadIO.h"
#include "../util/ThreadSupport.h"
#include "../midi/MidiInput.h"
#include "../launchpad/LaunchpadManager.h"
#include "../launchpad/LaunchpadChannelPressureEvent.h"
#include "../launchpad/LaunchpadPadEvent.h"
#include "../launchpad/LaunchpadButtonEvent.h"
#include "../launchpad/LaunchpadProtocol.h"
#include "../util/ShutdownSignal.h"
#include "../playback/Player.h"
#include "../playback/PlaybackControlEvent.h"
#include "../playback/AudioBlockEvent.h"
#include "../playback/VisualizationThread.h"
#include <cellui/StageStats.h>
#include "../Controller.h"
#include "../model/Group.h"
#include "../model/InstrumentTrack.h"
#include "../model/PercussionTrack.h"
#include "../model/SampleTrack.h"
#include "../model/ChordStack.h"
#include "../model/Song.h"
#include "../model/Note.h"
#include "../model/TimeSignature.h"
#include "../bus/BusEffectRegistry.h"
#include "../effects/EffectEdits.h"
#include "../model/ArrangementOps.h"
#include "../model/PatternBlockOps.h"
#include "../playback/LogEvent.h"
#include "../util/RtHeap.h"
#include "../playback/MidiEvent.h"
#include "../playback/PlaybackEvent.h"
#include "../playback/RecordEvent.h"
#include "../playback/RecordingLatencyEvent.h"
#include "../playback/ThresholdRecordingTriggeredEvent.h"

#include <algorithm>
#include <iterator>
#include <fmt/format.h>
#include <memory>
#include <thread>

using namespace std;

namespace {

// A handler of E on `root` that always takes the event.
template <class E, class F>
cellui::Connection subscribe(cellui::Widget & root, F fn) {
  return root.on<E>([fn](const E & ev, cellui::EventContext &) {
    fn(ev);
    return cellui::Handled::yes;
  });
}

void audio_thread_func(Controller * controller, AudioAPI * audio) {
  setCurrentThreadName("synth-audio");
  AudioThreadPriority priority;
  rt_heap::enter();
  controller->postToUI(LogEvent(priority.describe()));
  Player player(controller->getChannelConfiguration(), controller);
  player.play(*audio);
  rt_heap::leave();
}

void visualization_thread_func(Controller * controller, int sample_rate, int frame_count, std::shared_ptr<MeterSink> meter_sink, std::shared_ptr<SpectrumSink> spectrum_sink, std::shared_ptr<DiracSink> dirac_sink, std::shared_ptr<WaveformSink> waveform_sink) {
  setCurrentThreadName("synth-visual");
  // What this thread draws for the meter's slot is not the UI frame's cost.
  cellui::StageStats::markWriterThread();
  VisualizationThread visualization_thread(controller);
  visualization_thread.setMeterSink(std::move(meter_sink));
  visualization_thread.setSpectrumSink(std::move(spectrum_sink));
  visualization_thread.setDiracSink(std::move(dirac_sink));
  visualization_thread.setWaveformSink(std::move(waveform_sink));
  visualization_thread.configure(sample_rate, frame_count);
  visualization_thread.run();
}

} // namespace

void
UI::findFile(const std::string & filename) {
  std::string error;
  switch (getController().findFile(filename, &error)) {
    case Controller::FindFileResult::OPENED: reply("Opened " + filename); break;
    case Controller::FindFileResult::CREATED: reply("New file " + filename); break;
    case Controller::FindFileResult::FAILED: reply(error.empty() ? "Could not open " + filename : error); break;
  }
}

void
UI::ask(Question question) {
  reply(question.command + " needs " + question.needs);
}

void
UI::noteTransport(const PlaybackEvent & ev) {
  bool playing = ev.getInfo().isPlaying();
  bool & before = transport_playing_[ev.getBufferName()]; // a buffer not seen yet was stopped
  bool changed = before != playing;
  before = playing;
  if (changed && ev.getBufferName() == getController().getCurrentSongName()) setStatus(playing ? "Playing" : "Paused");
}

void
UI::setStatus(cellui::StyledLine line) {
  if (uiContext() && uiContext()->appContext()) getController().messageLog().add(line);
  showStatus(line);
}

void
UI::syncSceneCommands() {
  auto & song = getController().getSong();
  // Counting the used scenes walks every clip, so only when the song has changed.
  if (&song == scene_commands_song_ && song.getMajorVersion() == scene_commands_major_ && song.getMinorVersion() == scene_commands_minor_) return;
  scene_commands_song_ = &song;
  scene_commands_major_ = song.getMajorVersion();
  scene_commands_minor_ = song.getMinorVersion();
  int count = ScenePatternSource::sceneCount(song);
  for (int scene = scene_command_count_; scene < count; scene++) {
    // The scene is the row, whichever song is active when the command runs.
    commands_.define(cellui::Command{"launch-scene-" + std::to_string(scene + 1)}, [this, scene]() {
      auto & controller = getController();
      controller.getClipPlayer().launchScene(scene, controller.getSong().getPlayableTrackIds());
      setStatus("Scene " + std::to_string(scene + 1) + " queued");
    });
  }
  for (int scene = count; scene < scene_command_count_; scene++) commands_.undefine("launch-scene-" + std::to_string(scene + 1));
  scene_command_count_ = count;
}

int
UI::indexOfTrack(const std::vector<int> & track_ids, int track_id) {
  auto it = std::find(track_ids.begin(), track_ids.end(), track_id);
  return it == track_ids.end() ? 0 : static_cast<int>(it - track_ids.begin());
}

int UI::currentTrackIndex(const Song & song, const std::vector<int> & track_ids) {
  return indexOfTrack(track_ids, ChordStack::leadOf(song, song.getCurrentTrackId()));
}

bool
UI::shouldClose() const {
  return close_ui_ || shutdownRequested();
}

void UI::selectCaptureDevice(const std::string & name, const std::string & label) {
  auto change = getController().setCaptureDevice(name);
  if (!change.applied)
    reply(change.message);
  else
    reply("Switching capture device to " + label + (change.message.empty() ? "" : " (" + change.message + ")"));
}

void UI::selectPlaybackDevice(const std::string & name, const std::string & label) {
  auto change = getController().setPlaybackDevice(name);
  if (!change.applied)
    reply(change.message);
  else
    reply("Switching playback device to " + label + (change.message.empty() ? "" : " (" + change.message + ")"));
}

void UI::selectMidiInput(const std::string & spec, const std::string & label) {
  if (!midi_) return;
  midi_->setSource(spec, getLogger());
  auto change = getController().setMidiInput(spec);
  if (!change.message.empty()) reply("MIDI input " + label + " (" + change.message + ")");
}

void
UI::start(AudioAPI & audio, MidiInput & midi, LaunchpadIO & launchpad_io, LaunchpadManager & launchpad_manager) {
  audio_ = &audio;
  midi_ = &midi;

  // AlsaAudio::initialize() already logged this to stderr, before this UI
  // (and its StatusLogger) even existed - a failed/missing capture device
  // would otherwise be silently invisible for the rest of the session,
  // leaving "why does nothing ever get recorded" undiagnosable from inside
  // the running app.
  setStatus(audio.hasCaptureDevice() ?
    "Capture device: " + audio.getCaptureDeviceName() :
    "WARNING: no capture device available - recording is disabled");

  launchpad_manager.setLaunchpadIO(&launchpad_io);
  launchpad_manager_ = &launchpad_manager;
  wireLaunchpad(launchpad_manager);

  setCurrentThreadName("synth-ui");
  // What the audio and visualization threads post to the UI arrives here,
  // on this thread, through the loop startUI() runs.
  cellui::ThreadInbox inbox(eventLoop(), *this);
  std::vector<cellui::Connection> subscriptions;
  subscriptions.push_back(subscribe<PlaybackEvent>(*this, [this](const PlaybackEvent & ev) { handlePlaybackEvent(ev); }));
  subscriptions.push_back(subscribe<LogEvent>(*this, [this](const LogEvent & ev) { setStatus(ev.getText()); }));
  subscriptions.push_back(subscribe<RecordEvent>(*this, [this](const RecordEvent & ev) { handleRecordEvent(ev); }));
  subscriptions.push_back(subscribe<RecordingLatencyEvent>(*this, [this](const RecordingLatencyEvent & ev) { handleRecordingLatencyEvent(ev); }));
  subscriptions.push_back(subscribe<ThresholdRecordingTriggeredEvent>(*this, [this](const ThresholdRecordingTriggeredEvent & ev) { handleThresholdRecordingTriggeredEvent(ev); }));
  subscriptions.push_back(subscribe<MidiEvent>(*this, [this](const MidiEvent & ev) { handleMidiEvent(ev); }));
  subscriptions.push_back(subscribe<LaunchpadPadEvent>(*this, [this](const LaunchpadPadEvent & ev) { handleLaunchpadPadEvent(ev); }));
  subscriptions.push_back(subscribe<LaunchpadButtonEvent>(*this, [this](const LaunchpadButtonEvent & ev) { handleLaunchpadButtonEvent(ev); }));
  subscriptions.push_back(subscribe<LaunchpadChannelPressureEvent>(*this, [this](const LaunchpadChannelPressureEvent & ev) { handleLaunchpadChannelPressureEvent(ev); }));
  inbox_ = &inbox;
  getController().setUIInbox(&inbox);

  std::thread audio_thread(audio_thread_func, &(getController()), &audio);
  std::thread visualization_thread(visualization_thread_func, &(getController()), audio.getFrequency(), audio.getFrameCount(), meterSink(), spectrumSink(), diracSink(), waveformSink());

  if (autoplay_) {
    if (!getController().getPlaybackInfo().isPlaying()) getController().togglePlaying();
    setStatus("Autoplay");
  }

  startUI(audio, midi, launchpad_io);

  getController().getPlaybackEventQueue().push(make_unique<PlaybackControlEvent>(PlaybackControlEvent::TERMINATE));
  getController().getVisualizationQueue().push(make_unique<AudioBlockEvent>(AudioBuffer(), AudioBuffer(), AudioBuffer(), AudioBuffer()));

  audio_thread.join();
  visualization_thread.join();
  getController().setUIInbox(nullptr);
  inbox_ = nullptr;
}

void UI::handleLaunchpadChannelPressureEvent(const LaunchpadChannelPressureEvent & ev) {
  if (!launchpad_manager_) return;
  launchpad_manager_->handleChannelPressureEvent(ev, getController());
}

void UI::handleLaunchpadPadEvent(const LaunchpadPadEvent & ev) {
  // Track-picker overlay (opened by CC49 "Stop Clip"/CC39 "Mute"/CC29
  // "Solo" - see LaunchpadManager::handleRawButton()'s own comment) -
  // Live-View-only, so this only ever intercepts the picker row itself
  // while it's open; every other row (Live View's own content) falls
  // through to the normal LIVE handling below unchanged, staying fully
  // interactive underneath the overlay.
  if (launchpad_manager_ && launchpad_manager_->isTrackPickerRow(ev.getDeviceIndex(), ev.getY())) {
    launchpad_manager_->handleTrackPickerPadEvent(ev, getController());
    return;
  }
  // DRAW mode (a plain coloring toy - see LaunchpadManager::
  // pressDrawPad/releaseDrawPad) touches no Song/Track/Pattern data at
  // all, unlike every other pad-event use (note entry, Send A/B/Pan) -
  // handled entirely here, before PatternEditor (which owns actual
  // pattern editing) ever sees the event.
  if (launchpad_manager_ && launchpad_manager_->gridMode(ev.getDeviceIndex()) == LaunchpadManager::GridMode::DRAW) {
    if (ev.getKind() == LaunchpadPadEvent::PRESS) {
      launchpad_manager_->pressDrawPad(ev.getDeviceIndex(), ev.getX(), ev.getY(), ev.getVelocity());
    } else if (ev.getKind() == LaunchpadPadEvent::AFTERTOUCH) {
      launchpad_manager_->updateDrawIntensity(ev.getDeviceIndex(), ev.getX(), ev.getY(), ev.getVelocity());
    } else if (ev.getKind() == LaunchpadPadEvent::RELEASE) {
      launchpad_manager_->releaseDrawPad(ev.getDeviceIndex(), ev.getX(), ev.getY());
    }
    return;
  }
  // The Tempo/Swing views show a number; their pads do nothing.
  if (launchpad_manager_ && (launchpad_manager_->gridMode(ev.getDeviceIndex()) == LaunchpadManager::GridMode::TEMPO ||
                             launchpad_manager_->gridMode(ev.getDeviceIndex()) == LaunchpadManager::GridMode::SWING)) {
    return;
  }
  // GridMode::LIVE: unlike DRAW above, this one does need Controller -
  // an "assign" press writes into the Song directly, and either sub-mode
  // (audition/assign - see handleLivePadEvent()'s own comment) needs
  // the playback event queue.
  if (launchpad_manager_ && launchpad_manager_->gridMode(ev.getDeviceIndex()) == LaunchpadManager::GridMode::LIVE) {
    launchpad_manager_->handleLivePadEvent(ev, getController());
    return;
  }
  if (launchpad_manager_ && launchpad_manager_->gridMode(ev.getDeviceIndex()) == LaunchpadManager::GridMode::CUSTOM) {
    launchpad_manager_->handlePerformancePadEvent(ev, getController());
    return;
  }
  if (!launchpad_manager_) return;
  // handlePadEvent() itself indexes song.getPlayableTrackIds() with this
  // - see indexOfTrack()'s own comment for why a real index, not the bare
  // id, is still what it needs.
  auto track_ids = getController().getSong().getPlayableTrackIds();
  launchpad_manager_->handlePadEvent(ev, getController(),
                                     currentTrackIndex(getController().getSong(), track_ids), launchpadEditStepSize());
}

void UI::handleLaunchpadButtonEvent(const LaunchpadButtonEvent & ev) {
  if (!launchpad_manager_) return;

  auto device_id = ev.getDeviceIndex();

  // Resolves and dispatches whatever command a raw CC number names
  // (LaunchpadProtocol::commandForButton()) - factored out since CC91's
  // own deferred shift-tap below (handleShiftButton()'s own comment)
  // needs to reach this exact same path from a release event instead of
  // the ordinary press-driven call site further down.
  auto dispatch_named_command = [&](int cc_number) {
    auto name = LaunchpadProtocol::commandForButton(cc_number);
    if (!name) return;

    // Emacs prefix-argument style: resolve which track_id this specific
    // physical device currently targets and stash it as a one-shot
    // transient on Controller before dispatching - "toggle-mute" (and any
    // future command that cares) reads-and-clears it, falling back to the
    // shared cursor's own track otherwise (see PatternEditor's constructor,
    // Controller::consumePendingCommandTrack). Harmless to set
    // unconditionally, even for commands that never consume it (octave-up,
    // pad-next-track, ...) - it's a one-shot value, overwritten or cleared by
    // the very next dispatch either way, so it can never leak into a later,
    // unrelated command.
    auto track_ids = getController().getSong().getPlayableTrackIds();
    getController().setPendingCommandTrack(launchpad_manager_->resolveTrackId(device_id, track_ids, currentTrackIndex(getController().getSong(), track_ids)));

    // Pure per-device commands (octave/track-follow - no Song/Track access,
    // no keyboard/M-x equivalent) go through LaunchpadManager's own entry
    // point first; everything else (Song/Track-mutating commands like
    // "toggle-mute", or anything else registered anywhere) falls through to
    // the exact same executeCommand() a keybinding or M-x invocation uses.
    // Deliberately bypassing active_element_/Controller::sendCommand's focus
    // routing either way, to match how pad input already reaches
    // PatternEditor unconditionally (see handleLaunchpadPadEvent above) -
    // these would otherwise silently no-op whenever some other window
    // happens to have focus.
    bool handled = launchpad_manager_->handleCommand(*name, device_id, currentTrackIndex(getController().getSong(), track_ids), static_cast<int>(track_ids.size()), getController());
    if (!handled) handled = executeLaunchpadCommand(*name);

    getController().setPendingCommandTrack(-1);
  };

  // CC98 (Session Record) needs press and release, not just press - its
  // own tap-vs-long-hold gesture (LaunchpadManager::handleRecordButton()):
  // a quick tap overdubs the playing clip (or stops the takes in flight),
  // a long hold is Capture MIDI. Routed here before the press-only filter
  // below, which every other raw-CC button (and every other release)
  // still goes through unchanged.
  if (ev.getCCNumber() == 98) {
    launchpad_manager_->handleRecordButton(device_id, getController(), ev.getKind() == LaunchpadButtonEvent::PRESS);
    return;
  }

  // CC91 ("move-row-up") doubles as a held shift modifier for opening a
  // Live-View clip's own step grid directly instead of triggering it
  // (LaunchpadManager::handleShiftButton(), DeviceState::
  // row_up_shift_held's own comment) - needs press and release too, same
  // reasoning as CC98 above: nothing about a shift-combo can be decided
  // from a press alone. handleShiftButton() itself decides whether
  // "move-row-up" should still fire (a plain tap, nothing combined) -
  // deferred to here, its release, rather than commandForButton()'s own
  // ordinary press-driven call site further down.
  if (ev.getCCNumber() == 91) {
    if (launchpad_manager_->handleShiftButton(device_id, ev.getKind() == LaunchpadButtonEvent::PRESS, getController())) dispatch_named_command(91);
    return;
  }

  // CC92 ("move-row-down") is the Tempo/Swing views' down arrow, whose
  // hold auto-repeats until released.
  if (ev.getCCNumber() == 92 && ev.getKind() != LaunchpadButtonEvent::PRESS) {
    launchpad_manager_->handleArrowRelease(device_id, 92);
    return;
  }

  // Custom: the right column holds its row's performance effect on the
  // master, press and release.
  if (launchpad_manager_->handlePerformanceMasterButton(device_id, ev.getCCNumber(), ev.getKind() == LaunchpadButtonEvent::PRESS, getController())) return;

  // The mixer radio group's own ten CC numbers (Record Arm/Volume/Pan/
  // Send A/Send B/Stop Clip/Mute/Solo, Pro MK3's Mute/Solo twins -
  // LaunchpadManager::isMixerFunctionButton()) need release too, for their
  // own momentary hold-to-preview gesture
  // (LaunchpadManager::handleMixerFunctionRelease()) - same reasoning as
  // CC98 above, just a release-only rather than a press-and-release
  // handler, since the press half is still handleRawButton()'s own
  // press-only entry point below, unchanged.
  if (LaunchpadManager::isMixerFunctionButton(ev.getCCNumber())) {
    if (ev.getKind() != LaunchpadButtonEvent::PRESS) {
      launchpad_manager_->handleMixerFunctionRelease(device_id, ev.getCCNumber(), getController());
      return;
    }
  } else if (ev.getKind() != LaunchpadButtonEvent::PRESS) {
    return;
  }

  // Send A/B: a direct hardware-state toggle (this device's own transient
  // grid-display mode), never a command - intercepted here, by raw CC
  // number, before any command-name resolution happens at all. See
  // LaunchpadManager::handleRawButton's own comment.
  if (launchpad_manager_->handleRawButton(ev.getCCNumber(), device_id, getController())) return;

  dispatch_named_command(ev.getCCNumber());
}

void UI::handleRecordEvent(const RecordEvent & ev) {
  if (getController().isRecording()) {
    setStatus(fmt::format("recorded {} frames", ev.getData().size()));
    getController().addToSample(ev.getData());
    // Lazily, exactly once per take, but only for a take that was never
    // armed (Controller::isRecordingArmed()) - an armed take's own clip
    // is created by handleRecordingLatencyEvent() below instead, once its
    // own round-trip measurement arrives, so it can be placed/trimmed
    // correctly from the start rather than created here uncompensated
    // and only adjusted afterward.
    if (!getController().hasRecordingClip() && !getController().isRecordingArmed()) {
      getController().beginSampleCapture(getController().getRecordingTrackId());
    }
  }
}

void UI::handleRecordingLatencyEvent(const RecordingLatencyEvent & ev) {
  // Both guards defensive - Player.cpp only ever pushes this once per
  // take (the false -> true edge of Controller::isRecording()), and
  // hasRecordingClip() being already true would mean a second, spurious
  // measurement somehow arrived for the same take - but this is where
  // the clip actually gets created, trimmed, and placed, all as one step,
  // so it stays defensive rather than assuming either can't happen.
  if (getController().isRecording() && !getController().hasRecordingClip()) {
    getController().beginSampleCapture(getController().getRecordingTrackId(), ev.getLatencyFrames());
  }
}

void UI::handleThresholdRecordingTriggeredEvent(const ThresholdRecordingTriggeredEvent & ev) {
  // Defensive, same reasoning as handleRecordingLatencyEvent() above -
  // Player.cpp only ever pushes this once per arm cycle (its own
  // threshold_triggered_this_arm_cycle_ latch).
  if (getController().hasRecordingClip()) return;

  // This is where a threshold-triggered take actually begins, as if it
  // had been recording this whole time - startRecording() first (a fresh
  // current_sample), then (for an ordinary, non-Live-View take - see
  // below) a bar-quantized start row is derived and any gap it opens up
  // is filled with real silence, then the ring buffer's own already-
  // captured lead-in is appended, then the (possibly quantized) start
  // position is armed for beginSampleCapture() to place at.
  getController().startRecording();

  // Never for a clip take (isClipRecording(track_id)) - that
  // populates a clip slot directly with no arrangement position at all,
  // so there's nothing here to quantize or snapshot; beginSampleCapture()
  // already treats recording_start_row_'s own untouched -1 default as
  // "stays unplaced."
  bool is_clip_recording_take = getController().isClipRecording(ev.getTrackId());
  auto start_row = ev.getRow();
  if (!is_clip_recording_take) {
    // Bar-quantized the same way ensureNoteRecordingClip() already
    // quantizes a brand-new live-recorded clip's own origin - rounded
    // back (previousBarRow()), never forward, so the take's own true
    // first frame is never placed later than it was actually captured.
    // Unlike a note's own row (just recomputed relative to the clip's
    // new, earlier origin, preserving its real timing automatically), a
    // SampleTrack clip's raw audio has no such per-frame repositioning -
    // so the gap between the quantized bar and the true (backdated)
    // onset is filled with that many frames of real silence up front
    // instead, keeping the captured content's own timing exactly where
    // it was actually performed rather than shifting the whole take
    // earlier to the bar.
    auto & song = getController().getSong();
    auto quantized_row = previousBarRow(song.getArrangementBars(), ev.getRow());
    auto gap_rows = ev.getRow() - quantized_row;
    if (gap_rows > 0) {
      auto gap_frames = gap_rows * getController().getChannelConfiguration().getSampleInterval(song.getTempo());
      if (gap_frames > 0) {
        AudioBuffer silence(1, gap_frames);
        silence.zero();
        getController().addToSample(silence);
      }
    }
    start_row = quantized_row;
  }

  getController().addToSample(ev.getPreroll());
  if (!is_clip_recording_take) getController().armRecordingStart(start_row);
  getController().beginSampleCapture(ev.getTrackId());
  getController().clearThresholdArmed();
}

int
UI::pickByName(const std::vector<std::string> & labels, const std::string & typed) {
  auto match = matchChoice(labels, typed);
  if (match.index >= 0) return match.index;
  if (match.candidates.empty()) {
    reply("No choice named \"" + typed + "\"");
    return -1;
  }
  std::string text = "\"" + typed + "\" is ambiguous:";
  for (int i : match.candidates) text += "\n  " + labels[static_cast<size_t>(i)];
  reply(text);
  return -1;
}

void
UI::initializeCommands() {
  // Every command defined here has no widget-specific dependency (a plain
  // Controller call, or setStatus() - already virtual) - shared between
  // every UI backend, so each backend's own keybindings (Emacs-style
  // shortcuts here, whatever a future GUI uses there) just need to bind a key
  // to one of these names rather than redefine what it does. A command
  // that does need a backend-specific dialog/prompt, or reaches into a
  // concrete widget, stays defined in that backend instead (e.g.
  // InteractiveUI::initializeWidgets()).
  // Every song-wide setting on one page; the commands below set each alone.
  commands_.define(cellui::Command{"song-settings"}, [this]() { showSongSettings(); });
  commands_.define(cellui::Command{"edit-equalizer"}, [this]() {
    auto & song = getController().getSong();
    // The innermost, else one that is around everything.
    for (int track : {song.getCurrentTrackId(), song.getMasterTrack().getInternalId()})
      for (int id : effectedit::chainOf(song, track))
        if (effectedit::element(song, EffectPlace::track(id)) == "equalizer") return showEffectSettings(id);
    reply("There is no equalizer on the current track");
  });
  commands_.define(cellui::Command{"about"}, [this]() { showInfoDialog(kAboutTitle, kAboutMarkdown); });

  // The device pickers list what is available right now (read fresh each
  // time, so a device plugged in a moment ago shows) with the one in use
  // marked. Choosing that one again changes nothing.
  using Device = std::pair<std::string, std::string>; // label, name
  auto chooseDevice = [this](const std::string & title, std::vector<Device> devices, const std::string & current,
                             std::function<void(const Device &)> apply, const std::string & typed) {
    int current_index = -1;
    std::vector<std::pair<std::string, Device>> entries;
    for (size_t i = 0; i < devices.size(); i++) {
      auto & name = devices[i].second;
      if (current_index < 0 && (name == current || (isDefaultDevice(name) && isDefaultDevice(current)))) current_index = static_cast<int>(i);
      entries.push_back({devices[i].first, devices[i]});
    }
    choose<Device>(title, std::move(entries), current_index, std::move(apply), true, typed);
  };
  // Names where the list comes from. The card list is much shorter than the
  // audio server's own, so a missing device may just mean this build can't
  // see the server.
  auto deviceDialogTitle = [](const std::string & what) {
#ifdef _WIN32
    return what + " (Windows audio)";
#else
    return what + (pipeWireAvailable() ? " (PipeWire)" : " (ALSA sound cards)");
#endif
  };
  commands_.defineWithArgs(cellui::Command{"select-capture-device"}, "", [this, chooseDevice, deviceDialogTitle](const std::string & typed) {
    std::vector<Device> devices;
    for (auto & device : listCaptureDevices()) devices.push_back({device.label, device.name});
    chooseDevice(deviceDialogTitle("Audio input"), std::move(devices), getController().getDeviceSettings().capture,
                 [this](const Device & device) { selectCaptureDevice(device.second, device.first); }, typed);
  });
  commands_.defineWithArgs(cellui::Command{"select-playback-device"}, "", [this, chooseDevice, deviceDialogTitle](const std::string & typed) {
    std::vector<Device> devices;
    for (auto & device : listPlaybackDevices()) devices.push_back({device.label, device.name});
    chooseDevice(deviceDialogTitle("Audio output"), std::move(devices), getController().getDeviceSettings().playback,
                 [this](const Device & device) { selectPlaybackDevice(device.second, device.first); }, typed);
  });
  commands_.defineWithArgs(cellui::Command{"select-midi-input"}, "", [this, chooseDevice](const std::string & typed) {
    std::vector<Device> sources;
    sources.push_back({"None", ""});
    for (auto & source : listMidiSources()) sources.push_back({source.label, source.spec});
    chooseDevice("MIDI input", std::move(sources), getController().getDeviceSettings().midi_input,
                 [this](const Device & source) { selectMidiInput(source.second, source.first); }, typed);
  });
  // The song's scale: which degrees the step view steps through, and the
  // ratios of a just scale's notes, so the notes that carry a tuning
  // correction are retuned for it in the same edit.
  commands_.defineWithArgs(cellui::Command{"set-song-scale"}, "", [this](const std::string & typed) {
    std::vector<std::pair<std::string, Scale>> choices;
    int current = -1;
    auto tuning = getController().getSong().getTuning();
    for (auto scale : kAllScales) {
      if (!scaleSupportsTuning(scale, tuning)) continue; // it would play out of tune
      if (scale == getController().getSong().getScale()) current = static_cast<int>(choices.size());
      choices.push_back({scaleLabel(scale), scale});
    }
    choose<Scale>("Scale", std::move(choices), current, [this](const Scale & scale) {
      auto & song = getController().getSong();
      Song::Edit edit(song, "set scale");
      song.setScale(scale);
      int retuned = retuneSong(song);
      auto what = scaleGamut(scale).empty() ? "corrections removed" : "tuned notes retuned";
      reply("Scale " + scaleLabel(scale) + (retuned > 0 ? fmt::format(", {} {}", retuned, what) : "")); }, true, typed);
  });
  // The song's key, a note name of its tuning; empty leaves it as it is. The settings page's own check and apply, with
  // the other fields as the song has them.
  auto setKey = [this](const std::string & typed) {
    if (typed.empty()) return;
    auto & song = getController().getSong();
    std::vector<std::string> values;
    for (auto & field : songsettings::fieldsFor(song)) values.push_back(field.initial);
    values[songsettings::KEY] = typed;
    if (auto problem = songsettings::check(values); !problem.empty()) {
      reply(problem);
      return;
    }
    reply(songsettings::apply(song, values));
  };
  commands_.defineWithArgs(cellui::Command{"set-song-key"}, "", [this, setKey](const std::string & typed) {
    if (!typed.empty()) setKey(typed);
    else {
      auto & song = getController().getSong();
      ask({"set-song-key", "a note name (C, F#, Bb ...)", "Key: ", Note::keyToString(song.getTuning(), song.getKey()), false, {}, setKey});
    }
  });
  // Converts the song by pitch: notes move to the nearest step of the new
  // tuning, and tuned notes keep what is left as their correction.
  commands_.defineWithArgs(cellui::Command{"set-song-tuning"}, "", [this](const std::string & typed) {
    std::vector<std::pair<std::string, Tuning>> choices;
    int current = -1;
    for (auto tuning : kPitchedTunings) {
      if (tuning == getController().getSong().getTuning()) current = static_cast<int>(choices.size());
      choices.push_back({songsettings::tuningLabel(tuning), tuning});
    }
    choose<Tuning>("Tuning", std::move(choices), current, [this](const Tuning & tuning) {
      auto & song = getController().getSong();
      Song::Edit edit(song, "set tuning");
      int converted = convertSongTuning(song, tuning);
      auto status = fmt::format("Tuning {}-EDO, {} notes converted", edoStepsFor(tuning), converted);
      if (!scaleSupportsTuning(song.getScale(), tuning)) status += fmt::format("; the {} scale is out of tune in it", scaleLabel(song.getScale()));
      reply(status); }, true, typed);
  });
  // The colours: the modern look in dark or light, or the terminal's own 16 or 8.
  commands_.defineWithArgs(cellui::Command{"select-theme"}, "", [this](const std::string & typed) {
    static const char * const kNames[] = {"dark", "light", "ansi16", "ansi8"};
    std::vector<std::pair<std::string, std::string>> choices;
    int current = -1;
    for (auto name : kNames) {
      if (theme_name_ == name) current = static_cast<int>(choices.size());
      choices.push_back({name, name});
    }
    choose<std::string>("Theme", std::move(choices), current, [this](const std::string & name) {
      if (setTheme(name)) reply("Theme " + name); }, true, typed);
  });
  commands_.define(cellui::Command{"view-echo-area-messages"}, [this]() { getController().switchToBuffer(MessagesBuffer::kName); });
  commands_.define(cellui::Command{"next-buffer"}, [this]() {
    getController().cycleBuffer(true);
  });
  commands_.define(cellui::Command{"previous-buffer"}, [this]() {
    getController().cycleBuffer(false);
  });
  // How the active song is shown - see UI::View. The live-sequencer
  // convention of one key going round them is next-view; the
  // outline panel only exists in Live View, so showing it switches
  // there.
  commands_.define(cellui::Command{"arrangement-view"}, [this]() { setView(View::ARRANGEMENT); });
  commands_.define(cellui::Command{"live-view"}, [this]() { setView(View::LIVE); });
  commands_.define(cellui::Command{"cycle-monitor"}, [this]() { getController().cycleTrackMonitor(getController().getSong().getCurrentTrackId()); });
  commands_.define(cellui::Command{"rack-view"}, [this]() { setView(View::RACK); });
  // The views in a ring, so either way is one step from any to any other.
  commands_.define(cellui::Command{"next-view"}, [this]() { setView(view_ == View::LIVE ? View::ARRANGEMENT : view_ == View::ARRANGEMENT ? View::RACK
                                                                                                                                         : View::LIVE); });
  commands_.define(cellui::Command{"previous-view"}, [this]() { setView(view_ == View::LIVE ? View::RACK : view_ == View::RACK ? View::ARRANGEMENT
                                                                                                                               : View::LIVE); });
  commands_.define(cellui::Command{"toggle-outline"}, [this]() {
    bool show = !(outline_visible_ && view_ == View::LIVE);
    setOutlineVisible(show);
    if (show) setView(View::LIVE);
  });
  // The transport commands change it and say nothing: noteTransport() reports what the engine then does.
  commands_.define(cellui::Command{"toggle-playing"}, [this]() { getController().togglePlaying(); });
  // The transport by name, for a prompt or a script: neither toggles, so saying one twice is harmless.
  // Pausing keeps launched clips and the position; play carries on from there.
  commands_.define(cellui::Command{"play"}, [this]() {
    if (!getController().getPlaybackInfo().isPlaying()) getController().togglePlaying();
  });
  commands_.define(cellui::Command{"pause"}, [this]() {
    if (getController().getPlaybackInfo().isPlaying()) getController().togglePlaying();
  });
  // Commands whose input is a line of text. Given it as the argument (a line prompt types it after the name) a command
  // acts on it; given none, it asks (ask(): the interactive UI shows a prompt). One command, in every UI.
  commands_.defineWithArgs(cellui::Command{"find-file"}, "", [this](const std::string & filename) {
    if (!filename.empty()) {
      findFile(filename);
      return;
    }
    // Emacs's find-file name: the active buffer's own directory, so a bare file name opens a sibling of the open song.
    auto dir = std::filesystem::path(getController().getCurrentSongName()).parent_path().string();
    if (!dir.empty()) dir += "/";
    ask({"find-file", "a file name", "Find file: ", dir, true, {}, [this](const std::string & name) {
      if (!name.empty()) findFile(name);
    }});
  });
  auto saveAs = [this](const std::string & filename) {
    if (filename.empty()) return;
    if (getController().saveSongAs(filename)) reply("Saved " + filename);
  };
  commands_.defineWithArgs(cellui::Command{"save-buffer-as"}, "", [this, saveAs](const std::string & filename) {
    if (!filename.empty()) saveAs(filename);
    else ask({"save-buffer-as", "a file name", "Save as: ", getController().getCurrentSongName(), false, {}, saveAs});
  });
  // A name that is no open buffer starts a new blank one, as Emacs's switch-to-buffer does ("New" is this command); an
  // empty answer is the default target.
  auto switchTo = [this](const std::string & name) {
    auto target = name.empty() ? getController().getDefaultSwitchTarget() : name;
    if (!target.empty()) getController().switchToBuffer(target);
  };
  commands_.defineWithArgs(cellui::Command{"select-named-buffer"}, "", [this, switchTo](const std::string & name) {
    if (!name.empty()) {
      switchTo(name);
      return;
    }
    auto default_name = getController().getDefaultSwitchTarget();
    ask({"select-named-buffer", default_name.empty() ? "a buffer name" : "a buffer name (default " + default_name + ")",
         default_name.empty() ? "Switch to buffer: " : "Switch to buffer (default " + default_name + "): ", "", false,
         [this](const std::string & prefix) {
           std::set<std::string> result;
           for (auto & buffer : getController().getBufferNames()) {
             if (buffer.compare(0, prefix.size(), prefix) == 0) result.insert(buffer);
           }
           return result;
         },
         switchTo});
  });
  // Where the answer to a question is only a confirmation, the argument is that answer: "kill-buffer yes".
  auto yes = [](const std::string & answer) { return answer == "y" || answer == "Y" || answer == "yes" || answer == "Yes"; };
  commands_.defineWithArgs(cellui::Command{"kill-buffer"}, "", [this, yes](const std::string & confirmation) {
    auto kill = [this]() {
      auto name = getController().getActiveBufferName();
      reply(getController().killActiveBuffer() ? "Killed " + name : "Can't kill the only open buffer");
    };
    if (!getController().hasUnsavedChanges() || yes(confirmation)) {
      kill();
      return;
    }
    ask({"kill-buffer", "\"yes\" to kill a modified buffer", "Buffer modified - kill anyway? (y/n) ", "", false, {},
         [kill, yes](const std::string & answer) {
           if (yes(answer)) kill();
         }});
  });
  auto quit = [this, yes](const std::string & confirmation) {
    if (!getController().hasAnyUnsavedChanges() || yes(confirmation)) {
      requestClose();
      return;
    }
    ask({"save-buffers-kill-terminal", "\"yes\" to quit with unsaved changes",
         "Unsaved changes in one or more buffers - discard and quit? (y/n) ", "", false, {}, [this, yes](const std::string & answer) {
           if (yes(answer)) requestClose();
         }});
  };
  commands_.defineWithArgs(cellui::Command{"save-buffers-kill-terminal"}, "", quit);
  // The toolkit has a quit of its own, which leaves without asking: this takes its place.
  commands_.defineWithArgs(cellui::Command{"quit"}, "", quit);
  // The song's time signature, which the arrangement counts its bars in. Starts as the current one, so Enter alone
  // changes nothing.
  auto setSignature = [this](const std::string & typed) {
    if (typed.empty()) return;
    auto signature = TimeSignature::parse(typed);
    if (!signature || !signature->isSet()) {
      reply("Not a time signature: " + typed);
      return;
    }
    auto & song = getController().getSong();
    Song::Edit edit(song, "set time signature");
    song.setTimeSignature(*signature);
    reply("Time signature " + signature->toString());
  };
  commands_.defineWithArgs(cellui::Command{"set-time-signature"}, "", [this, setSignature](const std::string & typed) {
    if (!typed.empty()) setSignature(typed);
    else ask({"set-time-signature", "a time signature (n/d)", "Time signature (n/d): ", getController().getSong().getTimeSignature().toString(), false, {}, setSignature});
  });
  // How many rows a queued launch waits for; 0 is the next bar.
  auto setQuantization = [this](const std::string & typed) {
    if (typed.empty()) return;
    int rows = 0;
    auto [end, error] = std::from_chars(typed.data(), typed.data() + typed.size(), rows);
    if (error != std::errc() || end != typed.data() + typed.size() || rows < 0 || rows > Song::kMaxLaunchQuantization) {
      reply("Not a number of rows (0-" + std::to_string(Song::kMaxLaunchQuantization) + "): " + typed);
      return;
    }
    auto & song = getController().getSong();
    Song::Edit edit(song, "set launch quantization");
    song.setLaunchQuantization(rows);
    reply(rows == 0 ? std::string("Launch quantization: next bar") : "Launch quantization: " + std::to_string(rows) + " rows");
  };
  commands_.defineWithArgs(cellui::Command{"set-launch-quantization"}, "", [this, setQuantization](const std::string & typed) {
    if (!typed.empty()) setQuantization(typed);
    else ask({"set-launch-quantization", "a number of rows (0 = bar)", "Launch quantization (rows, 0 = bar): ", std::to_string(getController().getSong().getLaunchQuantization()), false, {}, setQuantization});
  });
  // How many note columns played notes are completed to a chord of (1, 3, 6, 7 or 13); 1 plays them as played.
  auto setChordWidth = [this](const std::string & typed) {
    if (typed.empty()) return;
    int width = 0;
    auto [end, error] = std::from_chars(typed.data(), typed.data() + typed.size(), width);
    if (error != std::errc() || end != typed.data() + typed.size() || width < 1 || width > ChordPlayer::kMaxWidth) {
      reply("Not a chord width (1-" + std::to_string(ChordPlayer::kMaxWidth) + "): " + typed);
      return;
    }
    getController().chordPlayer().setWidth(width);
    // Only the widths of the stack exist: another is the next one down.
    reply("Chord width: " + std::to_string(getController().chordPlayer().width()));
  };
  commands_.defineWithArgs(cellui::Command{"set-chord-width"}, "", [this, setChordWidth](const std::string & typed) {
    if (!typed.empty())
      setChordWidth(typed);
    else
      ask({"set-chord-width", "a number of columns (1-" + std::to_string(ChordPlayer::kMaxWidth) + ")", "Chord width (columns, 1 = none): ", std::to_string(getController().chordPlayer().width()), false, {}, setChordWidth});
  });
  commands_.define(cellui::Command{"toggle-hammer-voice-leading"}, "", [this]() {
    auto & player = getController().chordPlayer();
    player.setVoiceLeading(!player.voiceLeading());
    reply(player.voiceLeading() ? "Hammer: each voice slides to the nearest note of the new chord" : "Hammer: every note slides as far as the root");
  });
  // The two bus effect slots: a name from the fixed registry (none, reverb, delay, ...), which findBusEffectDescriptor()
  // checks. Controller::setBusEffectKind() updates the song and the live state alike.
  auto setBusEffect = [this](int slot, const char * label, const std::string & typed) {
    if (typed.empty()) return;
    auto * descriptor = findBusEffectDescriptor(typed);
    if (!descriptor) {
      reply("Unknown bus effect: " + typed);
      return;
    }
    getController().setBusEffectKind(slot, descriptor->kind);
    reply(std::string("Bus Effect ") + label + " set to " + descriptor->xmlName);
  };
  for (auto [name, slot, label] : {std::tuple{"set-bus-effect-a", 0, "A"}, std::tuple{"set-bus-effect-b", 1, "B"}}) {
    commands_.defineWithArgs(name, "", [this, setBusEffect, name = std::string(name), slot, label](const std::string & typed) {
      if (!typed.empty()) {
        setBusEffect(slot, label, typed);
        return;
      }
      ask({name, "a bus effect name", std::string("Bus Effect ") + label + ": ", findBusEffectDescriptor(getController().getSong().getBusSlotKind(slot)).xmlName, false,
           [](const std::string & prefix) {
             std::set<std::string> result;
             for (auto & entry : busEffectRegistry()) {
               std::string effect = entry.xmlName;
               if (effect.compare(0, prefix.size(), prefix) == 0) result.insert(effect);
             }
             return result;
           },
           [setBusEffect, slot, label](const std::string & answer) { setBusEffect(slot, label, answer); }});
    });
  }
  // The transport's position as the info line shows it, "bar.beat.sixteenth" (each from 1). Live View's tracks each
  // have a position of their own; this is the transport's.
  commands_.define(cellui::Command{"position?"}, [this]() {
    auto & controller = getController();
    reply(controller.getSong().formatPosition(controller.getPlaybackInfo().getAbsolutePosition()));
  });
  // Tracks Live View took over follow the arrangement again from the
  // next bar - every one, or just the current track.
  commands_.define(cellui::Command{"back-to-arrangement"}, [this]() { getController().getClipPlayer().returnAllToArrangement(); });
  commands_.define(cellui::Command{"track-back-to-arrangement"}, [this]() {
    getController().getClipPlayer().returnToArrangement(getController().getSong().getCurrentTrackId());
  });
  // Global, not any one widget's own - both computer-keyboard note entry
  // and every connected Launchpad's own octave read
  // Controller::getGlobalOctave(), so these two should work regardless of
  // which widget currently has focus.
  commands_.define(cellui::Command{"octave-up"}, [this]() { getController().octaveUp(); });
  commands_.define(cellui::Command{"octave-down"}, [this]() { getController().octaveDown(); });
  // Two tracks selected play together: the lower one the root keys, the other the chord keys.
  auto addTrackToSelection = [this](int direction) {
    auto & controller = getController();
    auto playable = controller.getSong().getPlayableTrackIds();
    auto selected = controller.getSelectedTrackIds();
    if (selected.empty() || playable.empty()) return;
    auto edge = std::find(playable.begin(), playable.end(), direction > 0 ? selected.back() : selected.front());
    auto next = edge + direction;
    if (edge == playable.end() || next < playable.begin() || next >= playable.end()) return;
    controller.toggleSplitTrack(*next);
    auto split = controller.getKeySplit();
    setStatus(split.active() ? "Two tracks selected: roots on the lower, chords on the other" : "Selection: " + std::to_string(controller.getSelectedTrackIds().size()) + " track(s); a split takes two");
  };
  commands_.define(cellui::Command{"add-next-track-to-selection"}, [addTrackToSelection]() { addTrackToSelection(1); });
  commands_.define(cellui::Command{"add-previous-track-to-selection"}, [addTrackToSelection]() { addTrackToSelection(-1); });
  // Two Launchpads grouped: one plays the roots (an octave offset of its own, the root keys'), the other the chords.
  commands_.define(cellui::Command{"group-launchpads"}, [this]() {
    if (!launchpad_manager_) return setStatus("No Launchpad");
    setStatus(launchpad_manager_->groupDevices() ? "Launchpads grouped: roots on the first, chords on the second" : "Grouping takes two connected Launchpads");
  });
  commands_.define(cellui::Command{"ungroup-launchpads"}, [this]() {
    if (launchpad_manager_) launchpad_manager_->ungroupDevices();
    setStatus("Launchpads follow the cursor each");
  });
  commands_.define(cellui::Command{"swap-launchpad-roles"}, [this]() {
    setStatus(launchpad_manager_ && launchpad_manager_->swapRoles() ? "Root and chord Launchpads exchanged" : "The Launchpads are not grouped");
  });
  commands_.define(cellui::Command{"clear-track-selection"}, [this]() { getController().clearSplitTracks(); });
  commands_.define(cellui::Command{"save-buffer"}, [this]() {
    getController().sendCommand("save-buffer");
  });
  // Controller-level command (Controller.cpp's own definition) - targets
  // Song::getCurrentTrackId(), not any one widget's own cursor, so it
  // works regardless of which UI widget currently has focus.
  commands_.define(cellui::Command{"merge-clip-to-background"}, [this]() { getController().sendCommand("merge-clip-to-background"); });
  commands_.define(cellui::Command{"toggle-record-arm"}, [this]() { getController().sendCommand("toggle-record-arm"); });
  commands_.define(cellui::Command{"undo"}, [this]() { getController().sendCommand("undo"); });
  commands_.define(cellui::Command{"undo-redo"}, [this]() { getController().sendCommand("undo-redo"); });

  // Clip menu entries not built yet - say so rather than failing as an
  // unknown command.
  for (auto name : {"capture-midi", "quantize-region", "insert-scene"}) {
    commands_.define(name, [this, name]() { setStatus(std::string(name) + ": not implemented yet"); });
  }

  // Track commands act on Song::getCurrentTrackId(), the one current track
  // every widget keeps in sync, so they work the same from any widget and
  // from the menu. A new track lands right after the current one, under
  // whatever its real parent is (Song::addTrack()'s after_track_id) - or at the
  // very end when there's no current track. addTrack() bumps the version
  // itself.
  auto add_track = [this](std::unique_ptr<Track> track) {
    auto & song = getController().getSong();
    song.addTrack(std::move(track), song.getCurrentTrackId());
  };
  commands_.define(cellui::Command{"add-instrument-track"}, [add_track]() { add_track(std::make_unique<InstrumentTrack>(0)); });
  // Creating a SampleTrack and starting a take into one are separate
  // actions ("toggle-record-arm" is the latter).
  commands_.define(cellui::Command{"add-sample-track"}, [add_track]() { add_track(std::make_unique<SampleTrack>()); });
  commands_.define(cellui::Command{"add-percussion-track"}, [add_track]() { add_track(std::make_unique<PercussionTrack>()); });
  // A plain container track with no audio of its own.
  commands_.define(cellui::Command{"add-group-track"}, [add_track]() { add_track(std::make_unique<Group>()); });

  // The last playable track stays (Song::removeTrack() refuses it).
  commands_.define(cellui::Command{"delete-track"}, [this]() {
    auto & controller = getController();
    auto & song = controller.getSong();
    auto track_id = controller.consumePendingCommandTrack(song.getCurrentTrackId());
    auto ids = song.getRootTrackIds();
    auto position = std::find(ids.begin(), ids.end(), track_id) - ids.begin();
    if (!song.removeTrack(track_id)) return;
    if (controller.getRecordingTrackId() == track_id) controller.setRecordingTrackId(0);
    // The track now at the deleted one's position becomes current.
    ids = song.getRootTrackIds();
    if (!ids.empty()) song.setCurrentTrackId(ids[static_cast<size_t>(std::min<ptrdiff_t>(position, static_cast<ptrdiff_t>(ids.size()) - 1))]);
  });
}

void
UI::setView(View view) {
  if (view == view_) return;
  view_ = view;
  viewChanged();
}

void
UI::setOutlineVisible(bool visible) {
  if (visible == outline_visible_) return;
  outline_visible_ = visible;
  viewChanged();
}

void
StatusLogger::log(std::string s) {
  ui_->setStatus(std::move(s));
}
