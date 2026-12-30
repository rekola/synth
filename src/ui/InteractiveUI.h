#ifndef _TERMINALUI_H_
#define _TERMINALUI_H_

#include <cellui/LinkStatus.h>
#include <optional>
#include "PerformanceProfile.h"
#include <cellui/ChoiceModal.h>
#include <cellui/InfoModal.h>
#include <cellui/InputDispatcher.h>
#include "UI.h"
#include "PatternSource.h"
#include "StyleProvider.h"
#include "../playback/InputEvent.h"
#include <cellui/KeyReader.h>
#include <cellui/Signal.h>
#include <cellui/Charts.h>
#include <chrono>
#include <memory>
#include <optional>
#include <set>
#include <string_view>
#include <vector>

#include <cellui/Application.h>
#include <cellui/ImageSlot.h>
#include "MeterSlotSink.h"
#include <cellui/CellSlot.h>
#include "SpectrumSlotSink.h"
#include "WaveformSlotSink.h"
#include "HeatmapSlotSink.h"
#include <cellui/SurfacePlane.h>
#include <cellui/CellBuffer.h>

namespace cellui {
class Backend;
class StatusLine;
}

#include "ScopePanel.h"
#include <cellui/LineChart.h>
#include <cellui/HeatmapChart.h>
#include "ChannelLevels.h"
#include "TrackMeterIntervals.h"
class DegreeGraphPanel;
class InfoLine;
class TransportButton;
class PatternEditor;
class ArrangementGrid;
class ClipGrid;
class OutlineView;
class MessagesView;
class TerminalMenu;
#include <cellui/Spinner.h>

class InteractiveUI : public UI {
 public:
  // Draws on, and reads from, `backend`: a terminal session, or a
  // TestBackend in a test.
  explicit InteractiveUI(cellui::Application & app);
  ~InteractiveUI();

  void initialize(std::shared_ptr<Controller> & controller);

  void refresh() override;
  void clearLastRow();
  void applyTheme(const Theme & theme) override;
  std::shared_ptr<MeterSink> meterSink() override { return meter_sink_; }
  std::shared_ptr<SpectrumSink> spectrumSink() override { return spectrum_sink_; }
  std::shared_ptr<DiracSink> diracSink() override { return heatmap_sink_; }
  std::shared_ptr<WaveformSink> waveformSink() override { return waveform_sink_; }
  Theme::Hints themeHints() const override;
  void setReducedMotion(bool reduced) override;
  // The app's choices for a quality budget (see PerformanceProfile.h).
  void applyProfile();
  // Uses this keymap instead of the one the display declares (the --keymap
  // option). Takes effect in initialize().
  void setKeymapProfile(cellui::KeymapProfile profile) { app_.setKeymapProfile(profile); }
  // Independent display policy pins; empty returns that policy to automatic.
  void setQualityPin(std::optional<cellui::QualityLevel> pin);
  void setCadencePin(std::optional<cellui::CadenceDivisor> pin);
  // Fullscreen on a display with a window of its own; false on one without.
  bool setFullscreen(bool on) { return backend_.setFullscreen(on); }
  void render() override;
  // What the program should exit with, once start() is back: not 0 when the display failed.
  int exitStatus() const { return exit_status_; }

  bool offerInput(const cellui::Input & input);

  void showStatus(const cellui::StyledLine & line) override;
  void showInfoDialog(const std::string & title, const std::string & markdown) override;
  void showChoiceDialog(const std::string & title, std::vector<std::string> labels, int current,
                        std::function<void(int)> on_choose) override;
  void showSongSettings() override;
  void showEffectSettings(int effect_id) override;
  void showDegreeGraph() override;
  void showRoutings(int track_id) override;
  void showContextMenu(const struct OpenContextMenu & request);

  // Checks the active element's registry before UI's own (mirrors Emacs
  // consulting the local keymap before the global one) - this is how
  // StatusLine's M-x path (routed via Controller::sendCommand's fallback,
  // see Controller.h) reaches per-widget commands like "set-mark".
  bool executeCommand(std::string_view name);
  void ask(Question question) override;

  // One turn of the main loop without waiting, for tests: takes the input
  // and the controller's events that are there, lays out, and presents a
  // frame (always, changed or not).
  void step();

  // Read-only counterpart to executeCommand(), same active-element-then-
  // pattern-editor-then-own chain, but collecting every match instead of
  // stopping at the first hit - StatusLine's M-x autocomplete needs the
  // whole candidate set, not just whichever registry answers first. A set
  // (not a list) since more than one of those registries could define the
  // same name.
  std::set<std::string> commandCompletions(std::string_view prefix) const;

  void handlePlaybackEvent(const PlaybackEvent & ev) override;
  cellui::EventLoop & eventLoop() override;
  void handleMidiEvent(const MidiEvent & ev) override;
  // handleLaunchpadChannelPressureEvent() is UI's own now - a pure
  // LaunchpadManager passthrough, with no widget dependency to override
  // here.
  // A chord is still sounding out (arpeggio, audition, hammer-back wait): the control clock runs tighter.
  bool musicalTimersActive() const;

  // Connects a Launchpad's gestures to the widgets; UI::start() calls it for the program's.
  void wireLaunchpad(LaunchpadManager & launchpad_manager) override;

 protected:
  void startUI(AudioAPI & audio, MidiInput & midi, LaunchpadIO & launchpad_io) override;
  int launchpadEditStepSize() const override;
  bool executeLaunchpadCommand(std::string_view name) override { return executeCommand(name); }
  void viewChanged() override;
  bool readInput();
  // Which widget takes the keys, by name (for a test backend's frames).
  std::string focusName() const;

  // The screen changed size: lays out again and redraws everything.
  void handleResize();

  // Constructs every widget (menu_ through octave_control_ below) and
  // defines every UI-level command/keybinding - called once from
  // initialize(), after the backend-specific widgets (chart_/
  // volume_meter_/heatmap_) it also depends on are already in place.
  void initializeWidgets();

  void layout();
  bool renderComponents(bool refresh = false);
  void tickControls();
  // Live View: keeps the clip grid and the pattern editor on the same
  // scene and track, whichever of them moved, and re-lays out when the
  // clip grid's height changes with the scene count. Returns whether the
  // layout changed.
  bool syncLiveView();
  // Shared by arrangement_grid_'s own Enter commit and a Launchpad "assign"
  // pad press in GridMode::LIVE (see wireLaunchpad()/initializeWidgets()
  // for how each is wired to this) - one implementation of "commit this
  // (track, row) cell", not two competing ones. See
  // ArrangementGrid.h's own comment on why ArrangementGrid itself never
  // calls this directly.
  void commitOverviewCell(int track_id, int row);
  // The widgets the current view shows that can take focus, in C-x o
  // (other-window) order.
  std::vector<std::shared_ptr<cellui::Widget>> focusableElements() const;

 private:
  struct ClipTarget {
    int track_id;
    int slot;
  };
  enum class ClipAction { NONE,
                          DOUBLE,
                          HALVE,
                          FIT,
                          QUANTIZE,
                          HUMANIZE,
                          DUPLICATE,
                          LAUNCH,
                          STOP,
                          COPY,
                          CUT,
                          PASTE,
                          DELETE_CLIP,
                          MERGE,
                          SAMPLE_DETAILS };
  std::optional<ClipTarget> selectedClip() const;
  void showClipProperties(bool focus_length = false);
  void scaleClipLength(bool double_length);
  void setClipLength(ClipTarget target, int length);
  void runClipAction(ClipTarget target, ClipAction action);

  // The display, its root plane, charts, theme, input dispatcher and key reader are the application's.
  cellui::Application & app_;
  cellui::Backend & backend_;
  // A handler of something another thread posted wants the screen redrawn.
  bool stepped_once_ = false;
  int exit_status_ = 0;
  // Whether a widget is mid-animation and wants another frame.
  bool animating();
  // A scope picture was published and no frame has loaded it yet.
  bool scopePictureFresh() const;
  bool redraw_requested_ = false;
  cellui::Connection invalidated_; // sets it
  // Audio/visualization changes are coalesced until the autonomous frame is due.
  bool audio_redraw_requested_ = false;
  void requestAutonomousFrame();
  cellui::SurfacePlane & root_plane_;

  // Installs the application's turn hooks (initialize() calls it).
  void installTurnHooks();
  struct Turn;
  std::unique_ptr<Turn> turn_;

  std::shared_ptr<TerminalMenu> menu_;
  bool menu_was_open_ = false; // at the pointer release being delivered
  // The visualization thread publishes the meter through one of these slots
  // (MeterSlotSink.h), according to the display's geometry.
  cellui::ImageSlot meter_slot_;
  // Over the same rectangle, for a display that consumes cell grids.
  cellui::CellSlot meter_cell_slot_;
  std::shared_ptr<MeterSlotSink> meter_sink_;
  cellui::ImageSlot spectrum_slot_;
  cellui::CellSlot spectrum_cell_slot_;
  std::shared_ptr<SpectrumSlotSink> spectrum_sink_;
  cellui::ImageSlot heatmap_slot_;
  cellui::CellSlot heatmap_cell_slot_;
  std::shared_ptr<HeatmapSlotSink> heatmap_sink_;
  cellui::ImageSlot waveform_slot_;
  cellui::CellSlot waveform_cell_slot_;
  std::shared_ptr<WaveformSlotSink> waveform_sink_;
  int meter_row_ = 0, meter_col_ = 0, meter_rows_ = 0, meter_cols_ = 0;
  // The scopes in the versions this terminal shows.
  const cellui::Charts & charts_;
  TrackMeterIntervals track_meter_intervals_;
  std::string meter_buffer_;
  std::shared_ptr<cellui::StatusLine> status_line_;

  StyleProvider & styles_;

  std::vector<uint64_t> last_playback_parts_; // SYNTH_UI_STATS only
  uint64_t last_playback_signature_ = 0;      // of the last playback snapshot that was drawn

  std::shared_ptr<InfoLine> info_line_;
  std::shared_ptr<TransportButton> transport_button_;
  std::shared_ptr<PatternEditor> pattern_editor_;
  // Always visible in the scope row's leftmost columns (see layout()),
  // sharing that row's real estate with chart_/heatmap_/volume_meter_.
  std::shared_ptr<ArrangementGrid> arrangement_grid_;
  // Shown only in Live View (UI::View), above pattern_editor_, with
  // outline_view_ as an optional panel on its left (see layout()/
  // renderComponents()) - both stay real, constructed objects the whole
  // time; only which ones are on screen changes.
  std::shared_ptr<ClipGrid> clip_grid_;
  std::shared_ptr<OutlineView> outline_view_;
  // All of the workspace in the rack view.
  std::shared_ptr<class EffectsRack> effects_rack_;
  // Opens the application's command palette (M-x and its desktop shortcut)
  // over the commands of every registry (commandCompletions()).
  void showCommandPalette();
  bool anyModalOpen() const;
  bool modalLayerOpen(int key, const cellui::Modifiers & mods) const;
  // The layers that see a key before the focused widget, and the pointer
  // events while a modal layer or the menu is up (all capture handlers on the
  // root). True when one took the event.
  bool offerModalKey(const cellui::KeyDown & e);
  bool offerModalKeyUp(const cellui::KeyUp & e);
  bool offerKeyLayers(const cellui::KeyDown & e);
  bool offerKeyLayersUp(const cellui::KeyUp & e);
  void activateAt(int row, int col);
  std::string bindingFor(const std::string & command) const;
  void raiseOverlays();
  // Arrangement view's scope row (toggle-scopes); Live View never
  // shows it - see layout().
  PerformanceProfile profile_;
  std::optional<std::pair<int, int>> pointer_position_;
  bool spectrum_live_ = false, heatmap_live_ = false, waveform_live_ = false;
  void updateScopeActivity(bool layout_changed = false);
  void clearSpectrum();
  void clearHeatmap();
  void clearWaveform();
  bool scopes_visible_ = true;
  // What the slot and its drawer may do now: from the view, the link's profile and the hold after it went off.
  void updateMeterSlot();
  // The same for the spectrum, whose slot lies over its panel's content in either view.
  void updateSpectrumSlot();
  // The same for the heatmap.
  void updateHeatmapSlot();
  // The same for the waveform.
  void updateWaveformSlot();
  // Whether any scope is on screen, as of the last layout(), and which: each only where there is room for it.
  bool scopes_on_screen_ = true;
  bool spectrum_on_screen_ = false, heatmap_on_screen_ = false, waveform_on_screen_ = false, level_on_screen_ = false;
  // Set when the scopes come back on screen: what they hold is from before
  // they were hidden, and a silent analysis sends nothing more to replace
  // it, so the next result starts them empty.
  bool scopes_stale_ = false;
  void blankScopes();
  // What syncLiveView() last left both widgets showing.
  int synced_track_id_ = -1, laid_out_clip_grid_height_ = -1;
  // Set by a handler that changes what's on screen (the view changing,
  // Key::Resize) from *inside* input handling - before this
  // class's own main loop (startUI()) reaches its own renderComponents()
  // call, the one that actually decides whether to call render() (the
  // real terminal update). Calling renderComponents(true) directly from in
  // here would draw everything correctly into the planes, but its return
  // value (and every widget's own now-freshly-updated "did I already draw
  // this" memoized state) would be consumed right then and discarded - by
  // the time the outer loop makes its own renderComponents() call a moment
  // later, every widget correctly reports "nothing new to draw," so
  // render() never actually runs and the content never reaches the
  // terminal.
  // Setting this instead defers the forced refresh to that one outer
  // call, so its own return value (and therefore the flush) reflects it.
  bool force_next_render_ = false;
  // Each scope is this tall (rows) in both views, the heatmap this wide
  // (20 * 1.5, rounded up to the nearest odd width) in Arrangement view.
  static constexpr int kScopeHeight = 5;
  static constexpr int kHeatmapWidth = 31;
  // A scope with its title bar, the same in both views: one plane that layout() places as a whole.
  std::shared_ptr<ScopePanel> waveform_panel_, spectrum_panel_, heatmap_panel_, level_panel_;
  // The map of the scale's degrees beside Live View's clip grid, where there is room for it and the scale has chords.
  std::shared_ptr<DegreeGraphPanel> degree_panel_;
  cellui::Connection degree_struck_;
  bool degree_panel_fits_ = false;
  // Whether the scale the layout was made for has degrees to show.
  bool laid_out_degrees_ = false;
  bool scaleHasDegrees() const;
  void updateDegreePanel();
  // What the degree graph follows while the transport is stopped: the tracks' positions until something is played or written,
  // and then that, until the user moves a position.
  struct DegreeSource {
    enum class Kind { POSITIONS,
                      STRUCK,
                      ENTERED };
    Kind kind = Kind::POSITIONS;
    const Song * song = nullptr;
    unsigned long long strikes = 0, notes = 0, steps = 0; // seen so far
    std::vector<std::pair<int, RowAddress>> positions;
  };
  DegreeSource degree_source_;
  void updateDegreeSource();
  // The global octave stepper - see Spinner.h and Controller::
  // getGlobalOctave(). Lives inline in the info bar's own row (see
  // layout()), always-on and click-activatable like pattern_editor_.
  std::shared_ptr<cellui::Spinner> octave_control_;
  // Finds the widget under the pointer from the last frame's hit areas.
  cellui::InputDispatcher & dispatcher_;
  std::weak_ptr<cellui::Widget> active_element_;
  // What had the focus before the rack or the messages took the screen: it gets it back where the next view shows it.
  std::weak_ptr<cellui::Widget> covered_element_;
  // The *Messages* buffer's view, shown in place of the song's views while that buffer is in front.
  std::shared_ptr<MessagesView> messages_view_;
  bool messages_were_shown_ = false;
  bool messagesShown() const;
  // The shown buffer changed between a song and *Messages*: swaps the views and the focus.
  void syncShownBuffer();
  // The widget that was given the Escape now pending, for bareEscapeBecameMeta().
  std::weak_ptr<cellui::Widget> escape_taker_;

  // launchpad_manager_ itself is UI's own now (set once in UI::start(),
  // before wireLaunchpad() runs) - the Launchpad command-dispatch path
  // (handleLaunchpadButtonEvent below) still reads it directly (device-
  // state toggles, per-device command resolution); PatternEditor's own
  // copy is separate and only used for actual pattern editing (note
  // entry).

  // The terminal's inputs as the widgets see them, Escape as Meta included.
  cellui::KeyReader & key_reader_;
  // An input reached the widgets in this turn of the loop: the next frame shows it.
  bool input_arrived_ = false;
  // Declared last so the handlers disconnect before the members they use go.
  std::vector<cellui::Connection> controller_connections_;
  // Gives a widget the keys the dispatcher sends it, as the Input they came from.
  std::vector<cellui::Connection> key_connections_;
  std::vector<cellui::Connection> display_connections_;
};

#endif
