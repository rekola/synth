#ifndef _HEADLESSUI_H_
#define _HEADLESSUI_H_

#include "UI.h"
#include "StyleProvider.h"

#include <cellui/Application.h>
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
// It runs on a cellui::Application over the headless, dumb or line platform: no
// screen, the shutdown signals and, on dumb and line, commands read from stdin
// (a line prompt on a terminal, plain lines from a pipe). The application's loop
// is its loop, on every platform.
class HeadlessUI : public UI {
 public:
  explicit HeadlessUI(cellui::Application & app) : app_(&app) {}

  void initialize(std::shared_ptr<Controller> & controller);

  void refresh() override { }
  void render() override { }
  void showStatus(const cellui::StyledLine & line) override;
  // At the line prompt the answer is the command's reply (on stdout, piped or not), not a status line.
  void reply(const std::string & text) override;
  using UI::reply;
  // No dialogs here: the content goes to the log.
  void showInfoDialog(const std::string & title, const std::string & markdown) override;
  void showChoiceDialog(const std::string & title, std::vector<std::string> labels, int current,
                        std::function<void(int)> on_choose) override;

  void handlePlaybackEvent(const PlaybackEvent & ev) override;
  // Plays incoming MIDI live on the current track; while arrangement recording is
  // armed and the transport plays, also records it at the playhead.
  void handleMidiEvent(const MidiEvent & ev) override;
  void handleVisualizationResultEvent(const VisualizationResultEvent &) override {}

 protected:
  void startUI(AudioAPI & audio, MidiInput & midi, LaunchpadIO & launchpad_io) override;
  cellui::EventLoop & eventLoop() override { return app_->backend().eventLoop(); }
  void wireLaunchpad(LaunchpadManager & launchpad_manager) override;
  void closeRequested() override { app_->quit(); }

private:
  // The platforms whose input is command lines: dumb and line (headless takes none).
  bool hasCommandPrompt() const {
    return app_->kind() == cellui::BackendKind::DUMB || app_->kind() == cellui::BackendKind::LINE;
  }
  // The musical/control work a visual backend does independently of presentation.
  void tick();

  cellui::Application * app_; // never null
  StyleProvider styles_;
  MidiNoteInput midi_input_;
  // Clips this UI's own MIDI takes created (Controller::ensureNoteRecordingClip()).
  std::unordered_map<int, std::string> midi_record_clip_ids_;
  // Declared last so the handlers disconnect before the members they use go.
  std::vector<cellui::Connection> controller_connections_;
};

#endif
