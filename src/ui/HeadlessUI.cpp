#include "HeadlessUI.h"

#include <cellui/Plane.h>
#include "WaitSources.h"
#include "CommandDescriptions.h"

#include "../launchpad/LaunchpadIO.h"
#include "../midi/MidiInput.h"
#include "../util/WaitSet.h"
#include "../launchpad/LaunchpadManager.h"
#include "../audio/AudioAPI.h"
#include "../playback/LogEvent.h"
#include "../playback/MidiEvent.h"
#include "../playback/VisualizationResultEvent.h"
#include "../playback/PlaybackControlEvent.h"
#include "../playback/PlaybackEvent.h"
#include "../playback/ClipPlayer.h"
#include "../Controller.h"
#include "../model/Tuning.h"
#include "../model/ArrangementOps.h"
#include "../model/Song.h"


#include <algorithm>
#include <cmath>
#include <chrono>
#include <cstdio>
#include <set>
#include <ctime>

using namespace std;

namespace {

// Draws nothing and takes no input; exists only because UIElement reaches
// the Controller through its plane.
class HeadlessPlane : public cellui::Plane {
 public:
  using cellui::Plane::Plane;

  using cellui::Plane::setBgColor;
  using cellui::Plane::setFgColor;
  void setFgColor(const Color &) override {}
  void setBgColor(const Color &) override {}
  void setUnderline(bool) override {}
  void erase() override { }
  void putstr(int, int, const std::string &, const cellui::TextFace &) override {}
  std::unique_ptr<cellui::Plane> createChild() override { return std::make_unique<HeadlessPlane>(getAppContext(), getStyles()); }
  void drawBorder() override { }
  bool offerKey(const cellui::KeyDown &) override { return false; }
  void showReader(const std::string &, int, int, int, int, const std::string &, std::optional<Color>) override { }
  std::string closeReader() override { return ""; }
  bool readerActive() const override { return false; }
  std::string getReaderContents() const override { return ""; }
  void setReaderContents(const std::string &) override { }
  void showReaderIndicator(int, const std::string &) override { }
  void hideReaderIndicator() override {}
  void refresh() override { }
};

// Roughly a frame at 50 Hz - how often the clip player and Launchpad
// LEDs get serviced when no event wakes the loop sooner.
constexpr int kTickIntervalMs = 20;

} // namespace

void
HeadlessUI::initialize(std::shared_ptr<Controller> & controller) {
  setPlane(std::make_unique<HeadlessPlane>(controller, styles_));
  // Controller-level commands that name something it doesn't know itself
  // (shared UI commands like "toggle-playing") land here.
  controller->setCommandFallback([this](std::string_view name) { return executeCommand(name); });
  controller_connections_.push_back(controller->status_message.connect([this](const cellui::StyledLine & line) { setStatus(line); }));
  // The end of the program (a shutdown signal, the end of the input) ends the loop.
  controller_connections_.push_back(app_->closed.connect([this] { close_ui_ = true; }));
  if (app_->kind() != cellui::BackendKind::DUMB) return;
  // At a line prompt the commands are the Controller's own and this UI's, as M-x reaches them.
  getController().setCommandCompleter([this](std::string_view prefix) {
    syncSceneCommands();
    auto names = commandNames(prefix);
    return std::set<std::string>(names.begin(), names.end());
  });
  cellui::Application::CommandSource source;
  source.names = [this] {
    std::vector<std::string> names;
    for (auto & name : getController().commandCompletions("")) {
      if (name.find(':') == std::string::npos) names.push_back(name);
    }
    return names;
  };
  source.description = [](const std::string & name) { return commandDescription(name); };
  source.execute = [this](const std::string & name) { return getController().sendCommand(name); };
  // A command of this UI's own registry may take the rest of the typed line (find-file's file name).
  source.accepts_args = [this](const std::string & name) { return commands_.acceptsArgs(name); };
  source.execute_with_args = [this](const std::string & name, const std::string & args) {
    if (commands_.acceptsArgs(name)) return commands_.execute(name, args);
    return getController().sendCommand(name);
  };
  app_->setCommandSource(std::move(source));
}

void
HeadlessUI::showStatus(const cellui::StyledLine & line) {
  // No colour here: the text alone.
  const std::string s = line.plain();
  // At a line prompt on a terminal the status goes where the replies go: it never lands in the middle of the
  // prompt, and what a command sets going shows before the next prompt.
  if (app_->hasPrompt()) {
    app_->print(s);
    return;
  }
  using namespace std::chrono;
  auto now = system_clock::now();
  auto ms = duration_cast<milliseconds>(now.time_since_epoch()).count() % 1000;
  time_t t = system_clock::to_time_t(now);
  struct tm tm_buf;
#ifdef _WIN32
  localtime_s(&tm_buf, &t);
#else
  localtime_r(&t, &tm_buf);
#endif
  char stamp[16];
  strftime(stamp, sizeof stamp, "%H:%M:%S", &tm_buf);
  fprintf(stderr, "[%s.%03d] %s\n", stamp, static_cast<int>(ms), s.c_str());
  fflush(stderr);
}

void
HeadlessUI::reply(const std::string & text) {
  if (app_->kind() == cellui::BackendKind::DUMB) app_->print(text);
  else setStatus(text);
}

void
HeadlessUI::showInfoDialog(const std::string & title, const std::string & markdown) {
  setStatus(title + "\n" + markdown);
}

void HeadlessUI::showChoiceDialog(const std::string & title, std::vector<std::string> labels, int current, std::function<void(int)>) {
  if (!app_ || app_->kind() != cellui::BackendKind::DUMB) {
    setStatus(title + ": choosing needs the terminal UI (see --list-devices)");
    return;
  }
  // At the line prompt the list is the answer; the choice is made by typing a label after the command's name.
  std::string text = title + ":";
  for (size_t i = 0; i < labels.size(); i++) text += "\n  " + labels[i] + (static_cast<int>(i) == current ? " *" : "");
  text += "\nGive one of these after the command's name";
  reply(text);
}

void HeadlessUI::handleMidiEvent(const MidiEvent & ev) {
  auto & controller = getController();
  auto & song = controller.getSong();
  int track_id = controller.getLiveTrackId().value_or(-1);

  // The same rule as a Launchpad note take: capture armed, transport
  // running; the note lands at the playhead.
  MidiNoteInput::Options options;
  options.write = controller.isArrangementRecordArmed() && controller.getPlaybackInfo().isPlaying();
  options.pressure_follows_transport = options.write;
  options.delay = controller.getPlaybackInfo().getCurrentDelay();
  midi_input_.handle(ev, controller, track_id, options, [&](int id) {
    int row = controller.getPlaybackInfo().getAbsolutePosition();
    // A live take goes into its own clip instance rather than the track's
    // background pattern.
    controller.ensureNoteRecordingClip(midi_record_clip_ids_, id, row);
    return resolveEditTarget(song, id, row, controller.getFocusedClip());
  });
}

void HeadlessUI::handlePlaybackEvent(const PlaybackEvent & ev) {
  getController().receivePlaybackSnapshot(ev.getBufferName(), ev.getInfo());
  noteTransport(ev);
  if (ev.getBufferName() != getController().getCurrentSongName()) return;

  // Same ordering requirement as the terminal backend: row-advance work
  // runs right after the snapshot lands, before any pad press reads it.
  if (launchpad_manager_) {
    launchpad_manager_->onRowAdvanced(getController());
    getController().extendRecordingClipsIfNeeded(launchpad_manager_->getAutoRecordClipIds(), launchpad_manager_->getActiveNoteTrackIds());
  }
  getController().extendRecordingClipsIfNeeded(midi_record_clip_ids_, midi_input_.heldTrackIds());
  getController().extendRecordingSampleClipIfNeeded();
}

void
HeadlessUI::wireLaunchpad(LaunchpadManager & launchpad_manager) {
  // No overview bar cursor to move here.
  launchpad_manager.setLiveMoveBarCallback([](int) { });
  // The shared track cursor is just Song's current track.
  launchpad_manager.setTrackMoveCallback([this](int new_track_index) {
    auto & song = getController().getSong();
    auto track_ids = song.getPlayableTrackIds();
    if (new_track_index >= 0 && new_track_index < static_cast<int>(track_ids.size())) {
      song.setCurrentTrackId(track_ids[static_cast<size_t>(new_track_index)]);
    }
  });
  getController().getClipPlayer().setAssignPlaybackStarter([this]() { launchpad_manager_->startAssignPlayback(getController()); });
  controller_connections_.push_back(getController().drum_edit_requested.connect([this](int track_id, bool opened) {
    if (opened) {
      getController().getSong().setCurrentTrackId(track_id);
      launchpad_manager_->openStepView();
      if (getController().getPlaybackInfo().isPlaying()) getController().togglePlaying();
      getController().getClipPlayer().silenceAll();
    } else {
      launchpad_manager_->closeStepView();
    }
  }));
}

void
HeadlessUI::tick() {
  auto & controller = getController();
  auto & song = controller.getSong();
  syncSceneCommands();
  controller.syncMonitoring();
  controller.tickNotePressure();
  controller.chordPlayer().tick();
  controller.getClipPlayer().tick();

  if (launchpad_manager_) {
    auto track_ids = song.getPlayableTrackIds();
    LaunchpadManager::LiveWindow live;
    live.track_ids = track_ids;
    launchpad_manager_->refresh(song, track_ids, controller.getPlaybackInfo(),
      track_ids.empty() ? -1 : indexOfTrack(track_ids, song.getCurrentTrackId()), controller, live);
  }
}

void
HeadlessUI::startUI(AudioAPI &, MidiInput & midi, LaunchpadIO & launchpad_io) {
  WaitSet waits;
  auto midi_group = waits.group();
  auto launchpad_group = waits.group();
  midi.addTo(waits, midi_group);
  launchpad_io.addTo(waits, launchpad_group);

  addWaitGroup(app_->backend().eventLoop(), waits, midi_group, [&] {
    for (auto & ev : midi.readEvents()) deliver(ev);
  });
  addWaitGroup(app_->backend().eventLoop(), waits, launchpad_group, [&] {
    for (auto & ev : launchpad_io.pollEvents()) deliver(ev);
  });
  // A turn ends at least every tick; the application ends the run on a shutdown signal or the end of the input.
  app_->setBeforeTurn([] { return kTickIntervalMs; });
  app_->setAfterTurn([this](bool) {
    tick();
    if (shouldClose()) app_->quit();
  });
  if (!shouldClose()) app_->run();
  app_->setBeforeTurn(nullptr);
  app_->setAfterTurn(nullptr);
}
