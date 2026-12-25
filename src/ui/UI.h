#ifndef _UI_H_
#define _UI_H_

#include <cellui/StyledText.h>
#include "UIElement.h"
#include "Theme.h"
#include "../util/Logger.h"

#include "../launchpad/LaunchpadInput.h"

#include <cellui/EventLoop.h>
#include <cellui/ThreadPosts.h>

class Song;

#include <functional>
#include <memory>
#include <map>
#include <set>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

class AudioAPI;
class LaunchpadIO;
class MidiInput;
class LaunchpadManager;
class PlaybackEvent;
class RecordEvent;
class RecordingLatencyEvent;
class ThresholdRecordingTriggeredEvent;
class LaunchpadChannelPressureEvent;
class LaunchpadPadEvent;
class LaunchpadButtonEvent;
class MidiEvent;
class UI;
class MeterSink;
class SpectrumSink;
class WaveformSink;
class DiracSink;

class StatusLogger : public Logger {
public:
  StatusLogger(UI * ui) : ui_(ui) { }

  void log(std::string s) override;

private:
  UI * ui_;
};

// Toolkit-agnostic top-level application UI - owns nothing widget-shaped
// itself (a concrete subclass, e.g. InteractiveUI, owns its own widget set and
// screen layout), just the app-level lifecycle every backend needs:
// spawning the audio/visualization threads, running until told to quit,
// and reporting status. A future non-terminal UI would subclass this
// directly rather than InteractiveUI.
class UI : public UIElement {
 public:
  // Where the current track is in `track_ids`; a selected group counts as the first track of its chord stack.
  static int currentTrackIndex(const Song & song, const std::vector<int> & track_ids);
  explicit UI() : logger_(this) { initializeCommands(); }

  // Where the visualization thread may draw the channel meter itself (null: it does not).
  virtual std::shared_ptr<MeterSink> meterSink() { return nullptr; }
  virtual std::shared_ptr<SpectrumSink> spectrumSink() { return nullptr; }
  virtual std::shared_ptr<DiracSink> diracSink() { return nullptr; }
  virtual std::shared_ptr<WaveformSink> waveformSink() { return nullptr; }

  // Where a message is shown, once setStatus() has recorded it.
  virtual void showStatus(const cellui::StyledLine & line) = 0;

  virtual void refresh() = 0;
  virtual void render() = 0;

  // Spawns the audio/visualization threads, hands off to startUI() (the
  // concrete backend's own main loop) until it returns, then signals both
  // threads to stop and joins them.
  void start(AudioAPI & audio, MidiInput & midi, LaunchpadIO & launchpad_io, LaunchpadManager & launchpad_manager);

  // Says a message on the status line, and keeps it in the *Messages* buffer's history.
  void setStatus(cellui::StyledLine line);
  void setStatus(std::string s) { setStatus(cellui::StyledLine(std::move(s))); }
  // What find-file does with a file name: opens it, or starts a new file by that name (Controller::findFile()), and
  // says which.
  void findFile(const std::string & filename);
  // The answer to a command that asks something (position?): where a person sees what a command says. A UI with a
  // status line shows it there; the line prompt gives it as the command's reply.
  virtual void reply(const std::string & text) { setStatus(text); }
  virtual void reply(const cellui::StyledLine & line) { setStatus(line); }

  // Shows a modal dialog with Markdown content (see Markdown.h) - what a
  // command like "about" calls, so each backend only renders the text.
  // Switches the colours by name (dark, light, original); false if there is
  // no such theme. Called before initialize() for the --theme option, or
  // from the select-theme command.
  bool setTheme(const std::string & name) {
    Theme theme;
    if (!Theme::byName(name, theme, themeHints())) return false;
    theme_name_ = name;
    applyTheme(theme);
    return true;
  }
  // What the display says about its own colours, for a theme made of them (Theme::ansi16()).
  virtual Theme::Hints themeHints() const { return {}; }
  // The backend takes the colours and redraws.
  virtual void applyTheme(const Theme & /*theme*/) { }
  // Motion off (--reduced-motion): colours change at once and nothing pulses.
  virtual void setReducedMotion(bool /*reduced*/) {}
  virtual void showInfoDialog(const std::string & title, const std::string & markdown) = 0;
  // The page of the song's own settings (songsettings::); a UI with no screen has the commands that set each alone.
  virtual void showSongSettings() { reply("The song settings need a screen: set each with its own command"); }
  // The editor of the effect with this internal id, where its kind has one.
  virtual void showEffectSettings(int /*effect_id*/) { reply("The effect settings need a screen"); }
  // The chords of the song's scale and which lead well to which.
  virtual void showChordGraph() { reply("The chord graph needs a screen"); }

  // The form of the LFO of the instrument track with this internal id (modulationsettings::).
  virtual void showModulationSettings(int /*track_id*/) { reply("The LFO settings need a screen"); }

  // Shows a modal list to pick one entry from. `current` is the entry in
  // use, marked and where the selection starts (-1 for none). Calls
  // `on_choose` with the chosen index once, or never if the dialog is
  // cancelled. A backend with no such dialog says so on the status line.
  virtual void showChoiceDialog(const std::string & title, std::vector<std::string> labels, int current,
                                std::function<void(int)> on_choose) = 0;

  // The same with a value of any type behind each label: `on_choose` gets
  // the chosen entry's value. With `skip_current` choosing the entry already
  // in use does nothing. With a non-empty `typed` (a command's argument, at
  // the line prompt) no dialog is shown: the label it names is chosen
  // (matchChoice()), or the reply says why none is.
  template <class T>
  void choose(const std::string & title, std::vector<std::pair<std::string, T>> entries, int current,
              std::function<void(const T &)> on_choose, bool skip_current = false, const std::string & typed = "") {
    std::vector<std::string> labels;
    std::vector<T> values;
    for (auto & [label, value] : entries) {
      labels.push_back(std::move(label));
      values.push_back(std::move(value));
    }
    if (!typed.empty()) {
      int index = pickByName(labels, typed);
      if (index < 0) return;
      if (skip_current && index == current) {
        reply(labels[static_cast<size_t>(index)] + " is already in use");
        return;
      }
      on_choose(values[static_cast<size_t>(index)]);
      return;
    }
    showChoiceDialog(title, std::move(labels), current,
                     [values = std::move(values), current, skip_current, on_choose = std::move(on_choose)](int index) {
                       if (index < 0 || index >= static_cast<int>(values.size())) return;
                       if (skip_current && index == current) return;
                       on_choose(values[static_cast<size_t>(index)]);
                     });
  }
  // The index of the label `typed` names, or -1 after saying why not (none matches, or which several do).
  int pickByName(const std::vector<std::string> & labels, const std::string & typed);

  // Launchpad hardware input isn't tied to any one visual frontend, so its
  // event handling lives here rather than in a concrete backend - this one
  // is a pure passthrough to LaunchpadManager, with no widget dependency of
  // its own. Pad and button events are shared too; the two hooks below
  // (launchpadEditStepSize()/executeLaunchpadCommand()) are the only
  // backend-specific parts.
  void handleLaunchpadChannelPressureEvent(const LaunchpadChannelPressureEvent & ev);
  // Sample recording (live mic takes) is pure Controller bookkeeping, so
  // every backend shares it.
  void handleRecordEvent(const RecordEvent & ev);
  void handleRecordingLatencyEvent(const RecordingLatencyEvent & ev);
  void handleThresholdRecordingTriggeredEvent(const ThresholdRecordingTriggeredEvent & ev);
  // A playback snapshot from the audio thread.
  virtual void handlePlaybackEvent(const PlaybackEvent & ev) = 0;
  void handleLaunchpadPadEvent(const LaunchpadPadEvent & ev);
  void handleLaunchpadButtonEvent(const LaunchpadButtonEvent & ev);
  // MIDI input: what each backend does with it.
  virtual void handleMidiEvent(const MidiEvent & ev) = 0;
  // Events the UI thread read itself (MIDI, Launchpad) go to the same
  // handlers as the posted ones.
  void deliver(const MidiEvent & ev) { postToRoot(ev); }
  void deliver(const LaunchpadInput & ev) {
    std::visit([this](const auto & e) { postToRoot(e); }, ev);
  }
  // True while posted events wait behind the one being handled.
  bool eventsPending() const { return inbox_ && inbox_->pending() > 0; }

  // Which layout the active song is shown in - UI state, independent of
  // which buffer is active. Arrangement: the arrangement overview plus the
  // pattern editor. Live: the clip grid (with the optional outline
  // panel beside it) plus the pattern editor. Rack: the effects, of the send
  // bus and of the tracks.
  enum class View { ARRANGEMENT,
                    LIVE,
                    RACK };
  View getView() const { return view_; }
  // The view the UI starts in (the --view option) - Live unless set
  // before the backend's initialize().
  void setInitialView(View view) { initial_view_ = view; }
  bool isOutlineVisible() const { return outline_visible_; }
  // True once a backend's main loop should end: close_ui_ was set, or a
  // shutdown signal (SIGINT/SIGTERM/SIGHUP) arrived.
  bool shouldClose() const;
  // Start the transport as soon as the threads run (--autoplay), in whatever UI this is.
  void setAutoplay(bool autoplay) { autoplay_ = autoplay; }
  // Keeps one command per scene, "launch-scene-1" and on, in step with the scenes the song has
  // (ScenePatternSource::sceneCount()). Call it where the song may have changed: a tick, a frame, before
  // commands are listed.
  void syncSceneCommands();

protected:
  void setView(View view);
  void setOutlineVisible(bool visible);
  // Called after the view or the outline panel's visibility changes - a
  // backend re-lays out its widgets and moves focus here.
  virtual void viewChanged() { }

  virtual void startUI(AudioAPI & audio, MidiInput & midi, LaunchpadIO & launchpad_io) = 0;
  // The loop startUI() runs; other threads post to the UI through it
  // (Controller::postToUI()).
  virtual cellui::EventLoop & eventLoop() = 0;

  // Hook for a concrete UI to wire up whatever per-widget Launchpad
  // callbacks it needs (session/track-move, drum-edit request, ...) -
  // default no-op, since a UI backend with no Launchpad-aware widgets of
  // its own needs none of them. launchpad_manager_ is already set (see
  // start()) by the time this runs.
  virtual void wireLaunchpad(LaunchpadManager & launchpad_manager) { }

  // Rows a Launchpad note-entry press advances the edit position by.
  virtual int launchpadEditStepSize() const { return 1; }
  // Runs a command named by a Launchpad button; a backend overrides this to
  // route it through its own focus-aware dispatch.
  virtual bool executeLaunchpadCommand(std::string_view name) { return executeCommand(name); }

  // Song::getCurrentTrackId()'s own id, converted to whichever index-space
  // `track_ids` uses - every LaunchpadManager call still takes a plain
  // index (a real per-list position, needed for arithmetic like "move one
  // track over" and for auto-growing a brand-new song up to a target
  // count), just no longer sourced from any one widget's own cursor. Falls
  // back to 0 (not -1) when the id isn't found (unset, or a track this
  // list doesn't include) - the same "just pick the first one" fallback
  // PatternEditor's own cursor starts at.
  static int indexOfTrack(const std::vector<int> & track_ids, int track_id);

  Logger & getLogger() { return logger_; }

  // Device selection shared by every backend; each runs the choice through
  // the Controller (which persists it) and tells the user what happened on
  // the status line. `name`/`spec` are DeviceSettings values; `label` is
  // what the user picked it by.
  void selectCaptureDevice(const std::string & name, const std::string & label);
  void selectPlaybackDevice(const std::string & name, const std::string & label);
  // MIDI is read on the UI thread, so this connects it directly.
  void selectMidiInput(const std::string & spec, const std::string & label);

  bool close_ui_ = false;
  // Ends the program (the quit commands): the flag every UI's loop watches, and a UI whose input is a stream of lines
  // (the line prompt) stops reading at once, so the lines after a quit are not run.
  void requestClose() {
    close_ui_ = true;
    closeRequested();
  }
  virtual void closeRequested() { }
  // What a command asks when it was given no argument and the answer is a line of text: a UI with a prompt asks it
  // (the interactive UI's status line), any other says what the command needs (a line prompt has the argument).
  struct Question {
    std::string command;  // "find-file"
    std::string needs;    // "a file name": what to say it needs, where there is no prompt
    std::string prompt;   // "Find file: "
    std::string initial;  // what the answer starts as
    bool file = false;    // the answer completes as a file name
    std::function<std::set<std::string>(const std::string &)> complete;  // else, if set, against these
    std::function<void(const std::string &)> answer;
  };
  virtual void ask(Question question);
  // Says the transport started or paused, from the engine's own snapshot: the one place that reports it, whatever
  // changed it (a command, a key, a pad, autoplay). Each buffer's state is remembered, so switching to a buffer that is
  // already playing says nothing. Call it for every snapshot, before any filter on the active buffer.
  void noteTransport(const PlaybackEvent & ev);

  // Set once in start(), before wireLaunchpad() runs - shared here (rather
  // than duplicated per backend) since any UI frontend, GUI included, reads
  // it just as much as InteractiveUI does today (device-state toggles, per-
  // device command resolution, handleLaunchpadChannelPressureEvent() above).
  LaunchpadManager * launchpad_manager_ = nullptr;

  // Set once in start(). Only MIDI touches it from the UI thread
  // (selectMidiInput()); every other audio change goes through the audio
  // thread's own event queue.
  AudioAPI * audio_ = nullptr;
  MidiInput * midi_ = nullptr;
  cellui::ThreadInbox * inbox_ = nullptr;

 private:
  void initializeCommands();
  int scene_command_count_ = 0;
  std::map<std::string, bool> transport_playing_; // by buffer name, as the last snapshot said
  bool autoplay_ = false;
  // The song and version the scene commands were last made for.
  const void * scene_commands_song_ = nullptr;
  int scene_commands_major_ = -1, scene_commands_minor_ = -1;

  StatusLogger logger_;
  View view_ = View::ARRANGEMENT;
protected:
  View initial_view_ = View::LIVE;
  std::string theme_name_ = "dark";
private:
  bool outline_visible_ = true;
};

#endif
