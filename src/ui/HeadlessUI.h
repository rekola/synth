#ifndef _HEADLESSUI_H_
#define _HEADLESSUI_H_

#include "UI.h"
#include "StyleProvider.h"

#include <cellui/Application.h>
#include <cellui/PlatformEventLoop.h>
#include <cellui/Signal.h>
#include <memory>
#include <vector>
#include "../playback/MidiNoteInput.h"

#include <string>
#include <unordered_map>
#include <string>

// UI backend with no screen: plays the song and keeps the Launchpad working,
// reporting status as timestamped lines on stderr.
//
// Given a cellui::Application (the headless and dumb platforms: no screen, the
// shutdown signals and, on dumb, a line prompt on stdin that runs the
// Controller's commands), it runs on the application's loop. Without one (a
// platform cellui has no no-screen backend for yet) it runs a loop of its own.
class HeadlessUI : public UI {
 public:
  explicit HeadlessUI(cellui::Application * app = nullptr) : app_(app) {}

  void initialize(std::shared_ptr<Controller> & controller);

  void refresh() override { }
  void render() override { }
  void setStatus(std::string s) override;
  // At the line prompt the answer is the command's reply (on stdout, piped or not), not a status line.
  void reply(const std::string & text) override;
  // No dialogs here: the content goes to the log.
  void showInfoDialog(const std::string & title, const std::string & markdown) override;
  void showChoiceDialog(const std::string & title, std::vector<std::string> labels, int current,
                        std::function<void(int)> on_choose) override;

  void handlePlaybackEvent(const PlaybackEvent & ev) override;
  // Plays incoming MIDI live on the current track; while note capture is
  // armed and the transport plays, also records it at the playhead.
  void handleMidiEvent(const MidiEvent & ev) override;
  void handleVisualizationResultEvent(const VisualizationResultEvent &) override {}

 protected:
  void startUI(AudioAPI & audio, MidiInput & midi, LaunchpadIO & launchpad_io) override;
  cellui::EventLoop & eventLoop() override { return app_ ? app_->backend().eventLoop() : loop_; }
  void wireLaunchpad(LaunchpadManager & launchpad_manager) override;
  void closeRequested() override { app_->quit(); }

private:
  // The once-per-frame work a visual backend does in renderComponents().
  void tick();

  cellui::Application * app_;
  cellui::PlatformEventLoop loop_;
  StyleProvider styles_;
  MidiNoteInput midi_input_;
  // Clips this UI's own MIDI takes created (Controller::ensureNoteRecordingClip()).
  std::unordered_map<int, std::string> midi_record_clip_ids_;
  // Declared last so the handlers disconnect before the members they use go.
  std::vector<cellui::Connection> controller_connections_;
};

#endif
