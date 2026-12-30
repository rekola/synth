#include "SongSettings.h"
#include "ContextMenu.h"
#include "DegreeGraphDialog.h"
#include "DegreeGraphPanel.h"
#include "EffectsRack.h"
#include "../effects/EffectRegistry.h"
#include <cellui/PopupMenu.h>
#include <cellui/FormModal.h>
#include "InteractiveUI.h"

#include "../playback/InputEvent.h"
#include "../Controller.h"
#include "PerformanceProfile.h"
#include <cellui/MenuBarWidget.h>
#include "CommandDescriptions.h"
#include <cellui/HeatmapChart.h>
#include "InfoLine.h"
#include "TransportButton.h"
#include <cellui/StatusLine.h>
#include "PatternEditor.h"
#include "ArrangementGrid.h"
#include "ClipGrid.h"
#include "SpectrumCurve.h"
#include <cellui/LineChart.h>
#include "OutlineView.h"
#include "MessagesView.h"
#include "NoteText.h"
#include <cellui/Spinner.h>
#include "../dsp/DiracAnalyzer.h"
#include "../audio/AudioAPI.h"
#include "../launchpad/LaunchpadIO.h"
#include "../midi/MidiInput.h"
#include "../util/WaitSet.h"
#include "../launchpad/LaunchpadPadEvent.h"
#include "../launchpad/LaunchpadButtonEvent.h"
#include "../launchpad/LaunchpadChannelPressureEvent.h"
#include "../launchpad/LaunchpadProtocol.h"
#include "../launchpad/LaunchpadManager.h"
#include "../util/Utf8.h"
#include <charconv>
#include "../util/constants.h"
#include "../model/ChordStack.h"
#include "../model/Color.h"
#include <cellui/KeyStroke.h>
#include "../playback/Player.h"
#include "../playback/PlaybackEvent.h"
#include "../playback/LogEvent.h"
#include "WaitSources.h"
#include "../playback/RecordEvent.h"
#include "../playback/RecordingLatencyEvent.h"
#include "../model/ArrangementOps.h"
#include "../audio/AudioBuffer.h"
#include "../playback/ThresholdRecordingTriggeredEvent.h"
#include "../playback/PlaybackControlEvent.h"
#include "../playback/AudioBlockEvent.h"
#include "../playback/VisualizationThread.h"
#include "../bus/BusEffectRegistry.h"

#include <cstdio>
#include <ctime>
#include <cstdlib>
#include <clocale>
#include <cassert>
#ifndef _WIN32
#include <fcntl.h>
#include <unistd.h>
#endif
#include <memory>
#include <cmath>
#include <algorithm>
#include <cstring>
#include <map>
#include <vector>
#include <array>
#include <filesystem>
#include <thread>
#include <fmt/core.h>

#include <sys/time.h>

#ifdef _WIN32
#include "../util/StderrCapture.h"
#endif
#include <cellui/MenuBar.h>
#include <cellui/KeyReader.h>
#include <cellui/Charts.h>
#include <cellui/Backend.h>

#ifndef _WIN32
#include <poll.h>
#endif


using namespace std;

namespace {
// SYNTH_UI_STATS=<file>: see startUI().
std::map<std::string, int> g_ui_stats;
bool g_ui_stats_on = false;
void statCount(const std::string & what) { if (g_ui_stats_on) g_ui_stats[what]++; }
// Adds the microseconds of its scope to `what` while the stats are on.
struct StatTimer {
  explicit StatTimer(const char * what) : what_(what), start_(g_ui_stats_on ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{}) {}
  ~StatTimer() {
    if (g_ui_stats_on) g_ui_stats[what_] += static_cast<int>(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start_).count());
  }
  const char * what_;
  std::chrono::steady_clock::time_point start_;
};

#ifndef _WIN32
// Every thread's CPU time so far in clock ticks, by thread name.
std::map<std::string, long> threadCpuTicks() {
  std::map<std::string, long> ticks;
  std::error_code ec;
  for (auto & entry : std::filesystem::directory_iterator("/proc/self/task", ec)) {
    FILE * f = fopen((entry.path() / "stat").c_str(), "r");
    if (!f) continue;
    char line[1024];
    size_t n = fread(line, 1, sizeof line - 1, f);
    fclose(f);
    line[n] = 0;
    // pid (comm) state ppid ... utime stime: fields 14 and 15.
    char *open = strchr(line, '('), *close = strrchr(line, ')');
    if (!open || !close) continue;
    // After the ")": the state, then ppid .. cmajflt (ten more), utime, stime.
    long utime = 0, stime = 0;
    {
      const char * at = close + 1;
      const char * end = line + n;
      auto field = [&](long * out) {
        while (at != end && *at == ' ') at++;
        const char * start = at;
        while (at != end && *at != ' ') at++;
        return out ? std::from_chars(start, at, *out).ec == std::errc() : start != at;
      };
      bool ok = true;
      for (int skipped = 0; skipped < 11 && ok; skipped++) ok = field(nullptr);
      if (!ok || !field(&utime) || !field(&stime)) continue;
    }
    ticks[std::string(open + 1, close)] += utime + stime;
  }
  return ticks;
}
#else
std::map<std::string, long> threadCpuTicks() { return {}; }
#endif
}
using namespace fmt;

struct InteractiveUI::Turn {
  std::chrono::steady_clock::time_point last_frame = std::chrono::steady_clock::now();
  std::chrono::steady_clock::time_point next_controls = std::chrono::steady_clock::now();
  // Input, MIDI, Launchpad or stderr woke the loop, not just a posted event.
  bool other_wake = false;
  // SYNTH_UI_STATS only.
  std::chrono::steady_clock::time_point stats_since;
  timespec stats_cpu_since{};
  std::map<std::string, long> stats_thread_ticks;
};

static inline long long now() {
  struct timeval tv;
  int r = gettimeofday(&tv, 0);
  if (r == 0) {
    return (long long)1000 * tv.tv_sec + tv.tv_usec / 1000;
  } else {
    return 0;
  }
}

// One declarative source for every section/item: adding an item is one line.
// `label == nullptr` is a separator. An item carries only its command; the
// bar shows the command's effective binding for the active profile and focus,
// and the command runs as the palette's choice of that name does. Section
// headers keep real single-letter Alt+<mnemonic> shortcuts.
struct MenuItemSpec {
  const char * label;    // nullptr = separator
  const char * command;  // run when the item is chosen
};
struct MenuSectionSpec {
  const char * name;
  char mnemonic;          // Alt+<mnemonic> opens this section
  vector<MenuItemSpec> items;
};

// The Buffers section's own item list depends on which songs are actually
// open, unlike every other (fixed) section above, so this now builds a
// fresh vector on every call instead of handing back one cached forever -
// see TerminalMenu::rebuild(), which builds `buffer_items` (its own label/
// command strings backed by rebuild()'s local variables, not this
// function's) and passes it straight through here.
static vector<MenuSectionSpec> menuSpec(vector<MenuItemSpec> buffer_items) {
  vector<MenuSectionSpec> spec = {
      {"File", 'f', {
                        {"Open...", "find-file"},
                        {"Save", "save-buffer"},
                        {"Save As...", "save-buffer-as"},
                        {nullptr, nullptr},
                        {"Quit", "save-buffers-kill-terminal"},
                    }},
      {"Edit", 'e', {
                        {"Undo", "undo"},
                        {"Redo", "undo-redo"},
                        {nullptr, nullptr},
                        {"Select All", "mark-whole-buffer"},
                        {"Set Mark", "set-mark"},
                        {"Cut", "kill-region"},
                        {"Copy", "kill-ring-save"},
                        {"Paste", "yank"},
                        {"Cancel", "keyboard-quit"},
                        {nullptr, nullptr},
                        {"Clear Cell", "clear-cell"},
                        {"Clear Cursor", "clear-cursor"},
                        {"Clear Cell and Step Back", "clear-cell-backward"},
                        {"Clear Cursor and Step Back", "clear-cursor-backward"},
                        {"Cut Row", "kill-row"},
                        {nullptr, nullptr},
                        {"Insert Row", "insert-row"},
                        {"Remove Row", "remove-row"},
                        {"Insert Column Cell", "insert-column-cell"},
                        {"Remove Column Cell", "remove-column-cell"},
                        {nullptr, nullptr},
                        {"Transpose Up", "transpose-region-up"},
                        {"Transpose Down", "transpose-region-down"},
                        {"Humanize", "humanize-region"},
                        {nullptr, nullptr},
                        {"Apply Just Intonation", "apply-just-intonation-region"},
                        {"Clear Tuning Corrections", "clear-tuning-correction-region"},
                    }},
      {"Track", 't', {
                         {"Add Instrument Track", "add-instrument-track"},
                         {"Add Percussion Track", "add-percussion-track"},
                         {"Add Sample Track", "add-sample-track"},
                         {"Add Group Track", "add-group-track"},
                         {"Group Track", "group-track"},
                         {"Rename Track...", "rename-track"},
                         {"Delete Track", "delete-track"},
                         {nullptr, nullptr},
                         {nullptr, nullptr},
                         {"Toggle Mute", "toggle-mute"},
                         {"Toggle Solo", "toggle-solo"},
                         {"Cycle Monitor (Auto/In/Off)", "cycle-monitor"},
                         {nullptr, nullptr},
                         {"Add Note Column", "add-note-column"},
                         {"Remove Note Column", "remove-note-column"},
                     }},
      // Clip playback and clip content. Launching is quantized to the bar,
      // like a Launchpad Live-View pad.
      {"Clip", 'c', {
                        {"Launch Clip", "launch-clip"},
                        {"Launch Scene", "launch-scene"},
                        {"Stop Track Clips", "stop-track-clips"},
                        {"Stop All Clips", "stop-all-clips"},
                        {"Back to Arrangement", "back-to-arrangement"},
                        {"Track Back to Arrangement", "track-back-to-arrangement"},
                        {nullptr, nullptr},
                        {"New Clip from Selection", "copy-to-clip"},
                        {"Merge Clip to Background", "merge-clip-to-background"},
                        {nullptr, nullptr},
                        {"Copy Clip", "kill-ring-save"},
                        {"Cut Clip", "kill-region"},
                        {"Paste Clip", "yank"},
                        {"Insert Scene", "insert-scene"},
                        {"Duplicate", "duplicate"},
                        {"Capture MIDI", "capture-midi"},
                        {"Quantize Clip", "quantize-clip"},
                        {"Clip Properties...", "clip-properties"},
                        {"Humanize Clip", "humanize-clip"},
                        {"Set Clip Length...", "set-clip-length"},
                        {"Double Clip Length", "double-clip-length"},
                        {"Halve Clip Length", "halve-clip-length"},
                        {"Toggle Stop Button", "toggle-stop-button"},
                    }},
      // Song-wide settings.
      {"Song", 's', {
                        {"Song Settings...", "song-settings"},
                        {"Degree Graph...", "degree-graph"},
                        {"Toggle Binaural Mixer", "toggle-mixer-type"},
                        {nullptr, nullptr},
                        {"Set Signature Change...", "set-signature-change"},
                        {"Set Tempo Change...", "set-tempo-change"},
                        {"Clear Changes", "clear-arrangement-changes"},
                        {nullptr, nullptr},
                        {"Set Bus Effect A...", "set-bus-effect-a"},
                        {"Set Bus Effect B...", "set-bus-effect-b"},
                    }},
      // How the active song is shown (UI::View) - not a buffer of its own.
      {"View", 'v', {
                        {"Arrangement View", "arrangement-view"},
                        {"Live View", "live-view"},
                        {"Effects Rack", "rack-view"},
                        {"Next View", "next-view"},
                        {"Previous View", "previous-view"},
                        {nullptr, nullptr},
                        {"Outline", "outline-view"},
                        {"Toggle Outline", "toggle-outline"},
                        {"Toggle Scopes", "toggle-scopes"},
                        {"Rendering Quality...", "set-quality"},
                        {"Cadence Divisor...", "set-cadence-divisor"},
                        {nullptr, nullptr},
                        {"Fullscreen", "toggle-fullscreen"},
                    }},
      // Machine-wide, not per song - the choice is remembered across runs.
      {"Devices", 'd', {
                           {"Select Audio Input...", "select-capture-device"},
                           {"Select Audio Output...", "select-playback-device"},
                           {"Select MIDI Input...", "select-midi-input"},
                       }},
  };

  // Emacs-style Buffers menu: every open buffer's name (already display-
  // formatted - basename plus an active-buffer marker, each item's own
  // command already a specific "switch-to-buffer:<full name>" - by
  // rebuild() below; see its own comment for why the label can't just be
  // the command name with a prefix stripped), then the real
  // buffer-management commands. "New" has no separate entry here - see
  // select-named-buffer's own comment in UI.cpp for why.
  buffer_items.push_back({nullptr, nullptr});
  buffer_items.push_back({"Kill Buffer", "kill-buffer"});
  buffer_items.push_back({"Next Buffer", "next-buffer"});
  buffer_items.push_back({"Previous Buffer", "previous-buffer"});
  buffer_items.push_back({"Select Named Buffer...", "select-named-buffer"});
  spec.push_back({ "Buffers", 'b', std::move(buffer_items) });
  spec.push_back({ "Help", 'h', {
      {"About", "about"},
    } });

  return spec;
}

// The menu bar: menuSpec()'s sections on a MenuBarWidget across the top of the
// parent. An item's command runs through the application, as the palette's does,
// once the menu has closed.
class TerminalMenu : public cellui::MenuBarWidget {
 public:
  TerminalMenu(cellui::Widget & parent, vector<string> buffer_names, vector<string> buffer_display_names, string active_buffer_name)
      : MenuBarWidget(cellui::ChildOf(parent)), buffer_names_(std::move(buffer_names)), buffer_display_names_(std::move(buffer_display_names)), active_buffer_name_(std::move(active_buffer_name)) {
    setAccessibleName("Menu bar");
    // The plane spans the tallest section while one is open; below the bar and
    // the section the screen shows through.
    getPlane().makeTransparent();
    rebuild();
  }

  void applyStyles(const cellui::StyleProvider & styles) {
    cellui::MenuBar::Colors colors;
    colors.header_fg = styles.menu_fg_color;
    colors.header_bg = styles.menu_bg_color;
    colors.section_fg = styles.menu_section_fg_color;
    colors.section_bg = styles.menu_section_bg_color;
    colors.selected_fg = styles.highlight_fg_color;
    colors.selected_bg = styles.highlight_bg_color;
    setColors(colors);
  }

  void refreshBuffers(const vector<string> & buffer_names, const vector<string> & buffer_display_names,
		       const string & active_buffer_name) {
    buffer_names_ = buffer_names;
    buffer_display_names_ = buffer_display_names;
    active_buffer_name_ = active_buffer_name;
    rebuild();
  }

  bool isOpen() const { return bar().isOpen(); }

  // Opens the first section, or closes the open one.
  void toggle() {
    if (bar().isOpen())
      bar().close();
    else
      bar().open(0);
    invalidate();
  }

private:
  // Every buffer item's label is its display name (Controller::
  // getBufferDisplayName()'s disambiguated text, from the caller), prefixed
  // with "* " for the active one; its command is "switch-to-buffer:" plus
  // the full name, so an item reaches that buffer even when two show alike.
  void rebuild() {
    vector<string> display_labels, commands;
    for (size_t i = 0; i < buffer_names_.size(); i++) {
      auto & name = buffer_names_[i];
      auto & display_name = i < buffer_display_names_.size() ? buffer_display_names_[i] : name;
      display_labels.push_back((name == active_buffer_name_ ? "* " : "  ") + display_name);
      commands.push_back("switch-to-buffer:" + name);
    }
    vector<MenuItemSpec> buffer_items;
    for (size_t i = 0; i < buffer_names_.size(); i++) {
      buffer_items.push_back({display_labels[i].c_str(), commands[i].c_str()});
    }

    vector<cellui::MenuBar::Section> sections;
    for (auto & section : menuSpec(std::move(buffer_items))) {
      cellui::MenuBar::Section out;
      out.name = section.name;
      out.mnemonic = static_cast<unsigned char>(section.mnemonic);
      for (auto & item : section.items) {
        cellui::MenuBar::Item entry;
        if (!item.label) {
          entry.separator = true;
        } else {
          entry.label = item.label;
          entry.command = cellui::Command{item.command};
        }
        out.items.push_back(std::move(entry));
      }
      sections.push_back(std::move(out));
    }
    setSections(std::move(sections));
  }

  vector<string> buffer_names_;
  vector<string> buffer_display_names_;
  string active_buffer_name_;
};

InteractiveUI::InteractiveUI(cellui::Application & app)
    : app_(app),
      backend_(app.backend()),
      root_plane_(app.root()),
      charts_(app.charts()),
      styles_(static_cast<StyleProvider &>(app.styles())),
      dispatcher_((app.setRootWidget(*this), app.input())),
      key_reader_(app.keyReader()) {
  // Something that closes on a bare Escape gets it at once, rather than when
  // the next key shows it was no Alt prefix.
  key_reader_.takeEscape = [this](const cellui::Input & escape) {
    escape_taker_.reset();
    auto active = outline_view_ && outline_view_->isModal() ? outline_view_ : active_element_.lock();
    if (app_.commandPaletteOpen()) {
      dispatcher_.offer(escape);  // the palette's handlers on the root close it
      force_next_render_ = true;
    } else if (activeModal()) {
      dispatcher_.offer(escape);
      force_next_render_ = true;
    } else if (dispatcher_.dragging()) {
      dispatcher_.offer(escape);
      force_next_render_ = true;
    } else if (menu_ && menu_->isOpen()) {
      offerInput(escape);  // an open menu closes on it
    } else if (active && active->wantsBareEscape()) {
      escape_taker_ = active;
      offerInput(escape);
    } else {
      return false;
    }
    return true;
  };
  // The pattern editor's Escape is a tap: where releases are reported it is taken when the key is let go,
  // so an Escape held while a key is pressed (Meta) does nothing.
  key_reader_.takeEscapeOnRelease = [this](const cellui::Input &) {
    return !app_.commandPaletteOpen() && !activeModal() && !dispatcher_.dragging() && pattern_editor_ && active_element_.lock().get() == pattern_editor_.get() && pattern_editor_->wantsBareEscape();
  };
  // A key folded into an Escape a widget had taken: that widget undoes what the Escape did.
  key_reader_.escapeFolded = [this](const cellui::Input &) {
    if (auto taker = escape_taker_.lock()) taker->bareEscapeBecameMeta();
    escape_taker_.reset();
  };
  // One that stood alone: the widget says what the "ESC-" echo would have covered, so the echo goes first.
  key_reader_.escapeStood = [this] {
    app_.clearEscapeEcho();
    if (auto taker = escape_taker_.lock()) taker->bareEscapeStood();
    escape_taker_.reset();
  };
}

InteractiveUI::~InteractiveUI() {
  // The application outlives this object.
  app_.setFrameHook(nullptr);
  app_.setBeforeTurn(nullptr);
  app_.setAfterTurn(nullptr);
}

void
InteractiveUI::initialize(std::shared_ptr<Controller> & controller) {
  // Both independent policies are shown in the info line.
  display_connections_.push_back(app_.link_changed.connect([this](const cellui::LinkStatus &) {
    applyProfile();
    app_.requestFrame();
  }));
  applyProfile();
  // The root plane is the application's; this widget draws on a plane of its own over all of it.
  app_.uiContext()->setAppContext(controller);
  // The editors read the time through the controller: the display's UI time, so a stepped program has one clock.
  controller->setClock([this] { return app_.now(); });
  setPlane(root_plane_.createChild());
  resize(app_.rows(), app_.cols());
  // A toolkit widget that changed by itself: a menu closing on a key it took, a tree's last step of scrolling.
  invalidated_ = app_.widgets().on<cellui::Invalidated>([this](const cellui::Invalidated &, cellui::EventContext &) {
    redraw_requested_ = true;
    return cellui::Handled::no;
  });
  app_.setInputHook([this](const cellui::Input & input) {
    input_arrived_ = true;
    redraw_requested_ = true;
    offerInput(input);
    return true;
  });
  app_.setQuitOnClose(false);
  app_.setBeforeRefresh([this] { raiseOverlays(); });
  app_.setFocusName([this] { return focusName(); });
  // The palette lists every registry's commands (the Controller's, the
  // focused widget's, the pattern editor's, this one's) and runs a choice as
  // M-x does. A buffer's own "switch-to-buffer:<name>" is the Buffers menu's
  // (select-named-buffer switches by name), not a command to list.
  cellui::Application::CommandSource source;
  source.names = [this] {
    syncSceneCommands();
    std::vector<std::string> names;
    for (auto & name : getController().commandCompletions("")) {
      if (name.find(':') == std::string::npos) names.push_back(name);
    }
    return names;
  };
  source.description = [](const std::string & name) { return commandDescription(name); };
  source.binding = [this](const std::string & name) { return bindingFor(name); };
  source.execute = [this](const std::string & name) { return getController().sendCommand(name); };
  // A key runs this class's own command (the keymap's names are all in its
  // registry), never a focused widget's of the same name, as M-x would.
  source.run_binding = [this](const std::string & name) { return commands_.execute(name); };
  app_.setCommandSource(std::move(source));
  // The bindings come after the layers of offerKeyLayers() (an open editor, a
  // prompt) and ahead of the focused widget, which offers them the key.
  app_.setKeymapOrder(cellui::Application::KeymapOrder::PROGRAM);
  // M-x and its desktop shortcut cancel a widget's half-typed edit first.
  app_.commands().define(cellui::Command{"command-palette"}, [this] { showCommandPalette(); });
  commands_.define(cellui::Command{"toggle-fullscreen"}, [this]() {
    if (!backend_.setFullscreen(!backend_.fullscreen())) setStatus("Fullscreen needs the window (--ui window)");
  });
  display_connections_.push_back(app_.message.connect([this](const std::string & text) { setStatus(text); }));
  display_connections_.push_back(app_.resized.connect([this](int rows, int cols) {
    resize(rows, cols);
    handleResize();
  }));
  // What a colour looks like depends on the display; a cursor shows only while the window has the focus.
  display_connections_.push_back(app_.display_changed.connect([this] {
    force_next_render_ = true;
    if (meter_rows_ > 0) {
      meter_slot_.setRect(meter_row_, meter_col_, meter_rows_, meter_cols_);  // the cell's size in pixels may differ
      meter_cell_slot_.setRect(meter_row_, meter_col_, meter_rows_, meter_cols_);
    }
    updateMeterSlot();
    updateScopeActivity(true);
  }));
  display_connections_.push_back(app_.focus_changed.connect([this](bool focused) {
    if (!focused) pointer_position_.reset();
    force_next_render_ = true;
  }));
  display_connections_.push_back(app_.pointer_left.connect([this] {
    pointer_position_.reset();
    updateScopeActivity();
  }));
  display_connections_.push_back(app_.closed.connect([this] { close_ui_ = true; }));

  setFgColor(styles_.window_fg_color);
  setBgColor(styles_.window_bg_color);
  fill();

  // Each scope is a panel: a title bar and the scope under it on one plane, so they move, resize and hide together.
  spectrum_panel_ = std::make_shared<ScopePanel>(getPlane(), "Spectrum");
  heatmap_panel_ = std::make_shared<ScopePanel>(getPlane(), "DirAC");
  level_panel_ = std::make_shared<ScopePanel>(getPlane(), "Level");
  waveform_panel_ = std::make_shared<ScopePanel>(getPlane(), "Waveform");
  meter_slot_ = cellui::ImageSlot(level_panel_->contentPlane(), ScopePanel::kContentRow, 0, kScopeHeight, static_cast<int>(ChannelLevels::kMaxChannels / 2), app_.frameRequester());
  // A dialog's blurred backdrop over the picture would be remade for every new one: the picture stays while it is up.
  meter_slot_.setPauseUnderBackdrop(true);
  meter_cell_slot_ = cellui::CellSlot(level_panel_->contentPlane(), ScopePanel::kContentRow, 0, kScopeHeight, static_cast<int>(ChannelLevels::kMaxChannels / 2), app_.frameRequester());
  meter_sink_ = std::make_shared<MeterSlotSink>(meter_slot_.writer(), meter_cell_slot_.writer(), backend_.createCharts());
  spectrum_slot_ = cellui::ImageSlot(spectrum_panel_->contentPlane(), ScopePanel::kContentRow, 0, kScopeHeight, 1, app_.frameRequester());
  spectrum_slot_.setPauseUnderBackdrop(true);
  spectrum_cell_slot_ = cellui::CellSlot(spectrum_panel_->contentPlane(), ScopePanel::kContentRow, 0, kScopeHeight, 1, app_.frameRequester());
  spectrum_sink_ = std::make_shared<SpectrumSlotSink>(spectrum_slot_.writer(), spectrum_cell_slot_.writer(), backend_.createCharts());
  heatmap_slot_ = cellui::ImageSlot(heatmap_panel_->contentPlane(), ScopePanel::kContentRow, 0, kScopeHeight, 1, app_.frameRequester());
  heatmap_slot_.setPauseUnderBackdrop(true);
  heatmap_cell_slot_ = cellui::CellSlot(heatmap_panel_->contentPlane(), ScopePanel::kContentRow, 0, kScopeHeight, 1, app_.frameRequester());
  heatmap_sink_ = std::make_shared<HeatmapSlotSink>(heatmap_slot_.writer(), heatmap_cell_slot_.writer(), backend_.createCharts());
  waveform_slot_ = cellui::ImageSlot(waveform_panel_->contentPlane(), ScopePanel::kContentRow, 0, kScopeHeight, 1, app_.frameRequester());
  waveform_slot_.setPauseUnderBackdrop(true);
  waveform_cell_slot_ = cellui::CellSlot(waveform_panel_->contentPlane(), ScopePanel::kContentRow, 0, kScopeHeight, 1, app_.frameRequester());
  waveform_sink_ = std::make_shared<WaveformSlotSink>(waveform_slot_.writer(), waveform_cell_slot_.writer(), backend_.createCharts());
  for (auto * panel : {waveform_panel_.get(), spectrum_panel_.get(), heatmap_panel_.get(), level_panel_.get()}) panel->setVisible(false);
  degree_panel_ = std::make_shared<DegreeGraphPanel>(getPlane(), charts_, getController());
  degree_struck_ = degree_panel_->struck.connect([this] {
    // Heard, not written, also on an armed track that a chord was just written on.
    degree_source_.kind = DegreeSource::Kind::STRUCK;
    degree_source_.strikes = getController().liveNotes().strikes();
  });
  degree_panel_->attach(*this);
  degree_panel_->setVisible(false);

  initializeWidgets();

  // Live View by default (the --view option); setView() lays out and
  // moves focus to the view's own widget itself.
  if (initial_view_ != View::ARRANGEMENT)
    setView(initial_view_);
  else layout();

  render();
  installTurnHooks();
}

// Every other widget was created after menu_, and layout() can raise a
// widget above its header row, so it is raised before every frame (its open
// section floats at the overlay elevation over everything but a modal
// dialog).
void InteractiveUI::raiseOverlays() {
  menu_->moveToTop();
  // An info dialog takes no clicks: the terminal selects its text instead
  // (the blurred screen behind it has none to select). The messages buffer
  // selects and copies by itself, so the menu and the mouse stay ours there.
  auto modal = activeModal();
  backend_.setNativeSelection(modal && modal->wantsNativeSelection());
}

void
InteractiveUI::render() {
  app_.present();
}

void InteractiveUI::setQualityPin(std::optional<cellui::QualityLevel> pin) {
  backend_.setQualityPin(pin);
}

void InteractiveUI::setCadencePin(std::optional<cellui::CadenceDivisor> pin) {
  backend_.setCadencePin(pin);
}

bool
InteractiveUI::scopePictureFresh() const {
  return meter_slot_.fresh() || meter_cell_slot_.fresh() || spectrum_slot_.fresh() || spectrum_cell_slot_.fresh() || heatmap_slot_.fresh() || heatmap_cell_slot_.fresh() ||
    waveform_slot_.fresh() || waveform_cell_slot_.fresh();
}

bool
InteractiveUI::animating() {
  return (getView() == View::LIVE && (clip_grid_->scrolling() || clip_grid_->isAnimating() || outline_view_->animating())) ||
    arrangement_grid_->animating() || arrangement_grid_->isAnimating() || pattern_editor_->isAnimating() ||
    (activeModal() && activeModal()->animating()) || octave_control_->animating();
}

void
InteractiveUI::step() {
  readInput();
  tickControls();
  // A frame only when something asked for one, as the frame hook does.
  bool pending = renderComponents();
  pending |= redraw_requested_ || audio_redraw_requested_;
  pending |= scopePictureFresh();
  pending |= animating();
  if (pending || !stepped_once_) render();
  stepped_once_ = true;
  redraw_requested_ = audio_redraw_requested_ = false;
}

std::string
InteractiveUI::focusName() const {
  if (app_.commandPaletteOpen()) return "command-palette";
  if (auto modal = const_cast<InteractiveUI *>(this)->activeModal()) {
    return dynamic_cast<cellui::InfoModal *>(modal) ? "info-dialog" : "choice-dialog";
  }
  if (outline_view_ && outline_view_->isModal()) return "outline-view";
  auto active = active_element_.lock();
  if (!active) return "";
  if (active == messages_view_) return "messages";
  if (active == pattern_editor_) return "pattern-editor";
  if (active == arrangement_grid_) return "arrangement-grid";
  if (active == clip_grid_) return "clip-grid";
  if (active == outline_view_) return "outline-view";
  if (active == effects_rack_) return "effects-rack";
  if (active == status_line_) return "status-line";
  return "other";
}

// The command row has no background of its own: the display cannot draw the
// last cell of the last row, so a coloured row would end in a different one.
void
InteractiveUI::clearLastRow() {
  auto [rows, cols] = getDim();
  if (rows < 1) return;
  setBgDefault();
  putstr(rows - 1, 0, std::string(static_cast<size_t>(cols), ' '));
}

Theme::Hints InteractiveUI::themeHints() const {
  return {backend_.display().default_fg, backend_.display().default_bg};
}

void
InteractiveUI::applyTheme(const Theme & theme) {
  styles_.applyTheme(theme);
  app_.stylesChanged();
  if (!hasPlane()) return;
  setFgColor(styles_.window_fg_color);
  setBgColor(styles_.window_bg_color);
  fill();
  clearLastRow();
  if (menu_) menu_->applyStyles(styles_);
  scopes_stale_ = true;
  force_next_render_ = true;
}

void InteractiveUI::setReducedMotion(bool reduced) {
  const bool was = styles_.reducedMotion();
  styles_.reduced_motion = reduced;
  if (was != styles_.reducedMotion()) app_.stylesChanged();
  force_next_render_ = true;
}

// What the link allows: the user's choice of reduced motion stays on whatever the link.
void InteractiveUI::requestAutonomousFrame() {
  audio_redraw_requested_ = true;
  app_.requestAutonomousFrame();
}

void InteractiveUI::applyProfile() {
  profile_ = profileFor(app_.renderingBudget().quality);
  // Basic pointer motion is needed for tooltips and hit testing at all qualities.
  backend_.setPointerDetail(true, profile_.quality.pointer_shapes);
  if (pattern_editor_) {
    pattern_editor_->setPageScroll(profile_.page_scroll);
    pattern_editor_->setMeterBudget(profile_.direct_meters,
        &track_meter_intervals_);
  }
  if (clip_grid_) clip_grid_->setMeterBudget(profile_.direct_meters,
        &track_meter_intervals_);
  if (arrangement_grid_) arrangement_grid_->setPageScroll(profile_.page_scroll);
  if (meter_sink_) meter_sink_->setDirect(profile_.direct_meters);
  updateMeterSlot();
  if (spectrum_sink_ && heatmap_sink_ && waveform_sink_) updateScopeActivity(true);
  force_next_render_ = true;
}

void
InteractiveUI::refresh() {
  backend_.redraw();
}

bool
InteractiveUI::readInput() {
  for (auto & event : backend_.poll()) app_.handle(event);

  cellui::Input input(0, -1, -1, false, false, false, false);
  while (key_reader_.next(&input)) offerInput(input);
  return true;
}

void
InteractiveUI::commitOverviewCell(int track_id, int row) {
  // The whole commit refuses while playing - matches PatternEditor's own
  // move-row-up/move-row-down guard (row navigation only ever runs while
  // stopped), and avoids a commit that silently only did half of what it
  // normally does (move the track but not the playhead) while playing.
  if (getController().getPlaybackInfo().isPlaying()) return;

  auto & song = getController().getSong();
  getController().setEditPosition(row);

  auto track_ids = pattern_editor_->trackIds(song);
  auto it = find(track_ids.begin(), track_ids.end(), track_id);
  if (it != track_ids.end()) {
    pattern_editor_->setCursorTrack(static_cast<int>(it - track_ids.begin()));
  }
  active_element_ = pattern_editor_;
}

void
InteractiveUI::initializeWidgets() {
  // chart and volume are missing
  pattern_editor_ = make_shared<PatternEditor>(getPlane());
  pattern_editor_->setCharts(&charts_);
  arrangement_grid_ = make_shared<ArrangementGrid>(getPlane());
  clip_grid_ = make_shared<ClipGrid>(getPlane());
  clip_grid_->setCharts(&charts_);
  // ClipGrid's own Enter key - acts exactly like a Launchpad Live
  // view pad press on the same cell (ClipPlayer::triggerClip(), same as
  // handleLivePadEvent() itself resolves to).
  clip_grid_->setTriggerCallback([this](int track_id, int clip_index) {
    getController().getClipPlayer().launchSlot(track_id, clip_index);
  });
  clip_grid_->setGroupCallback([this](int group_id) {
    // A group with no chord stack is not one the pattern editor can select: the current track stays.
    if (pattern_editor_->showGroup(group_id)) getController().getSong().setCurrentTrackId(group_id);
  });
  clip_grid_->setSceneCallback([this](int clip_index) {
    getController().getClipPlayer().launchScene(clip_index, getController().getSong().getPlayableTrackIds());
  });
  clip_grid_->setStopAllCallback([this]() { getController().getClipPlayer().stopAllTracks(); });
  clip_grid_->setSelectCallback([this](int track_id, int slot) {
    if (!getController().getClipPlayer().playheads().contains(track_id)) {
      pattern_editor_->focusLiveRow(track_id, slot, 0);
    }
  });
  effects_rack_ = make_shared<EffectsRack>(getPlane(), charts_);
  effects_rack_->setShown(false);
  outline_view_ = make_shared<OutlineView>(getPlane());
  outline_view_->setChooser([this](const std::string & title, std::vector<std::pair<std::string, int>> entries, int current, std::function<void(const int &)> on_choose) {
    choose<int>(title, std::move(entries), current, std::move(on_choose));
  });
  outline_view_->setSettingsOpener([this](int effect_id) { showEffectSettings(effect_id); });
  outline_view_->setRoutingsOpener([this](int track_id) { showRoutings(track_id); });
  // Enter commits the cell under this grid's own (local, passive) cursor
  // to shared state - see ArrangementGrid.h's own comment on why this is a
  // callback rather than the grid reaching for PatternEditor/
  // active_element_ itself (it doesn't know either exists).
  // launchpad_manager_ isn't set yet at this point (wireLaunchpad() assigns
  // it later, after main.cpp's own ui.initialize()/ui.start() call order -
  // see that method for the equivalent Launchpad wiring), so that half of
  // commitOverviewCell()'s callers is wired there instead.
  arrangement_grid_->setCommitCallback([this](int track_id, int row) { commitOverviewCell(track_id, row); });
  messages_view_ = make_shared<MessagesView>(getPlane());
  messages_view_->setVisible(false);
  messages_view_->setCopyHandler([this](const std::string & text) { backend_.setClipboardText(text); });
  info_line_ = make_shared<InfoLine>(getPlane());
  transport_button_ = make_shared<TransportButton>(getPlane());
  status_line_ = make_shared<cellui::StatusLine>(getPlane());
  // See StatusLine::showPrompt()'s own comment: opening any StatusLine
  // reader (M-x included) must take focus away from any widget's own
  // inline editor rather than opening on top of it.
  status_line_->setCommandPaletteCallback([this]() { showCommandPalette(); });
  status_line_->setBeforeShowPromptCallback([this]() {
    pattern_editor_->cancelReaderEdit();
    clip_grid_->cancelReaderEdit();
  });
  // The info bar's own colors - this widget sits inline in that bar (see
  // layout()), and must blend into it.
  octave_control_ = make_shared<cellui::Spinner>(getPlane(), cellui::Spinner::Form::COMPACT, "", constants::MIN_OCTAVE, constants::MAX_OCTAVE, [this] { return getController().getGlobalOctave(); }, [this](int v) { getController().setGlobalOctave(v); }, styles_.info_line_bg_color, styles_.info_line_fg_color);

  // Children of this root, so the dispatcher's hit test finds them and
  // events posted to the root reach them.
  for (cellui::Widget * widget : std::initializer_list<cellui::Widget *>{pattern_editor_.get(), arrangement_grid_.get(), clip_grid_.get(),
                                                                         outline_view_.get(), effects_rack_.get(), messages_view_.get(), info_line_.get(), status_line_.get(),
                                                                         octave_control_.get()}) {
    widget->attach(*this);
  }

  // The layers above the widgets are capture handlers on the root: they see
  // an event first, and the dispatcher sends the rest to the focused widget.
  // They run in the order installed, and the menu bar installs its own when it
  // is built, so it sits between the layers before and after it.
  // While a modal layer or the menu is open the pointer is theirs, and must
  // not reach the widgets underneath. An open menu owns the mouse: its
  // dropdown is drawn over the widgets, and a click on an item must not also
  // reach the widget underneath it (which would move its cursor, and so
  // change what the item's command acts on). A closed one takes the clicks on
  // its bar.
  using cellui::Handled;
  auto yes = [](bool taken) { return taken ? Handled::yes : Handled::no; };
  key_connections_.push_back(on<cellui::KeyDown>([this, yes](const cellui::KeyDown & e, cellui::EventContext &) {
    if (activeModal()) return Handled::no; // the dialog's own handlers take it
    return yes(offerModalKey(e) || offerKeyLayers(e));
  },
                                                 cellui::Phase::capture));
  key_connections_.push_back(on<cellui::KeyUp>([this, yes](const cellui::KeyUp & e, cellui::EventContext &) {
    if (activeModal()) return Handled::no;
    return yes(offerModalKeyUp(e) || offerKeyLayersUp(e));
  },
                                               cellui::Phase::capture));
  key_connections_.push_back(on<cellui::MouseDown>([this, yes](const cellui::MouseDown & e, cellui::EventContext &) {
    if (activeModal()) return Handled::no;
    if (anyModalOpen()) {
      outline_view_->mouseDown(e.row, e.col);
      return Handled::yes;
    }
    return yes(menu_->isOpen());
  },
                                                   cellui::Phase::capture));
  key_connections_.push_back(on<cellui::MouseMove>([this, yes](const cellui::MouseMove & e, cellui::EventContext &) {
    if (activeModal()) return Handled::no;
    if (anyModalOpen() && (e.buttons & 1)) outline_view_->mouseDown(e.row, e.col);
    return yes(anyModalOpen() || menu_->isOpen());
  },
                                                   cellui::Phase::capture));
  key_connections_.push_back(on<cellui::MouseUp>([this](const cellui::MouseUp & e, cellui::EventContext &) {
    if (activeModal()) return Handled::no;
    if (anyModalOpen()) {
      outline_view_->mouseUp(e.row, e.col);
      return Handled::yes;
    }
    // Read before the menu takes the release: one that closes it is still the menu's.
    menu_was_open_ = menu_->isOpen();
    return Handled::no;
  },
                                                 cellui::Phase::capture));
  key_connections_.push_back(on<cellui::Wheel>([this](const cellui::Wheel & e, cellui::EventContext &) {
    if (activeModal() || !anyModalOpen()) return Handled::no;
    outline_view_->wheel(e);
    return Handled::yes;
  },
                                               cellui::Phase::capture));

  {
    auto buffer_names = getController().getBufferNames();
    vector<string> buffer_display_names;
    buffer_display_names.reserve(buffer_names.size());
    for (auto & name : buffer_names) buffer_display_names.push_back(getController().getBufferDisplayName(name));
    menu_ = make_shared<TerminalMenu>(*this, buffer_names, std::move(buffer_display_names), getController().getCurrentSongName());
    menu_->applyStyles(styles_);
  }

  // What the menu bar did not take: the status line's keys, and the rest of the
  // pointer while a section is open.
  key_connections_.push_back(on<cellui::KeyDown>([this, yes](const cellui::KeyDown & e, cellui::EventContext &) {
    if (activeModal()) return Handled::no;
    return yes(status_line_->keyDown(e));
  },
                                                 cellui::Phase::capture));
  key_connections_.push_back(on<cellui::MouseUp>([this, yes](const cellui::MouseUp &, cellui::EventContext &) {
    if (activeModal()) return Handled::no;
    return yes(menu_was_open_);
  },
                                                 cellui::Phase::capture));
  key_connections_.push_back(on<cellui::Wheel>([this, yes](const cellui::Wheel &, cellui::EventContext &) {
    if (activeModal()) return Handled::no;
    return yes(menu_->isOpen());
  },
                                               cellui::Phase::capture));
  // A fresh left press makes the widget under it the active one, and ends
  // an octave edit it leaves; the press itself still reaches that widget.
  key_connections_.push_back(on<cellui::MouseDown>([this](const cellui::MouseDown & e, cellui::EventContext &) {
    // A dialog's clicks are its own: they must not move the focus under it.
    if ((e.button == 1 || e.button == 3) && !activeModal() && !anyModalOpen()) activateAt(e.row, e.col);
    return Handled::no;
  },
                                                   cellui::Phase::capture));
  // A widget's context menu, opened where the pointer is.
  key_connections_.push_back(on<OpenContextMenu>([this](const OpenContextMenu & e, cellui::EventContext &) {
    showContextMenu(e);
    return Handled::yes;
  }));

  // An overview first, not pattern editing - the arrangement grid when
  // starting in Arrangement view; initialize() moves it to the clip grid
  // when starting in Live View.
  active_element_ = arrangement_grid_;

  // toggle-playing/octave-up/octave-down/save-buffer are UI's own now (plain
  // Controller calls, no widget dependency) - octave_control_'s own [-]/[+]
  // buttons call the exact same Controller methods octave-up/-down do.

  commands_.define(cellui::Command{"set-quality"}, [this]() {
    using Level = cellui::QualityLevel;
    using Pin = std::optional<Level>;
    auto status = backend_.linkStatus();
    std::vector<std::pair<std::string, Pin>> choices{{"Automatic", std::nullopt}};
    int current = 0;
    for (auto level : {Level::FULL, Level::ECONOMY, Level::REDUCED, Level::LOW, Level::MINIMAL}) {
      if (status.quality_pinned && level == status.quality_level) current = static_cast<int>(choices.size());
      choices.push_back({cellui::qualityLevelLabel(level), level});
    }
    choose<Pin>("Rendering quality", std::move(choices), current, [this](const Pin & pin) {
      setQualityPin(pin);
      backend_.requestFrame();
    });
  });
  commands_.define(cellui::Command{"set-cadence-divisor"}, [this]() {
    const auto cadence = backend_.linkStatus().cadence;
    if (cadence.kind != cellui::PresentationKind::GRAPHICAL) {
      setStatus("The display has no graphical refresh cadence");
      return;
    }
    status_line_->showPrompt("Cadence divisor (auto or N): ", [this](const std::string & typed) {
      std::optional<cellui::CadenceDivisor> pin;
      if (!cellui::parseCadenceDivisor(typed, pin)) {
        setStatus("Enter auto or a positive cadence divisor");
        return;
      }
      setCadencePin(pin);
      backend_.requestFrame();
    }, cadence.requested_divisor ? std::to_string(*cadence.requested_divisor) : "auto");
  });

  // A time signature or tempo change in the arrangement, at the bar under
  // the arrangement grid's cursor (Arrangement view). Prefilled with what is
  // in force there; clear-arrangement-changes removes both at that bar.
  commands_.define(cellui::Command{"set-signature-change"}, [this]() {
    if (getView() != View::ARRANGEMENT) {
      setStatus("Time signature changes are set in Arrangement view");
      return;
    }
    auto & song = getController().getSong();
    auto row = arrangement_grid_->getCursorRow(song);
    status_line_->showPrompt("Time signature from this bar (n/d): ", [this, row](const std::string & typed) {
      if (typed.empty()) return;
      auto signature = TimeSignature::parse(typed);
      if (!signature || !signature->isSet()) { setStatus("Not a time signature: " + typed); return; }
      auto & edited = getController().getSong();
      Song::Edit edit(edited, "set time signature change");
      edited.setSignatureChange(row, *signature);
      setStatus("Time signature " + signature->toString() + " from bar " + std::to_string(edited.getArrangementBars().barIndex(row) + 1)); }, song.getArrangementBars().gridAt(row).signature.toString());
  });
  commands_.define(cellui::Command{"set-tempo-change"}, [this]() {
    if (getView() != View::ARRANGEMENT) {
      setStatus("Tempo changes are set in Arrangement view");
      return;
    }
    auto & song = getController().getSong();
    auto row = arrangement_grid_->getCursorRow(song);
    status_line_->showPrompt("Tempo from this bar (BPM): ", [this, row](const std::string & typed) {
      if (typed.empty()) return;
      int bpm = 0;
      for (auto c : typed) {
        if (c < '0' || c > '9' || bpm > 1000) { bpm = 0; break; }
        bpm = bpm * 10 + (c - '0');
      }
      if (bpm < 20 || bpm > 300) { setStatus("Not a tempo (20-300): " + typed); return; }
      auto & edited = getController().getSong();
      Song::Edit edit(edited, "set tempo change");
      edited.setTempoChange(row, bpm);
      setStatus("Tempo " + std::to_string(bpm) + " from bar " + std::to_string(edited.getArrangementBars().barIndex(row) + 1)); }, std::to_string(song.getArrangementTempoAt(row)));
  });
  commands_.define(cellui::Command{"clear-arrangement-changes"}, [this]() {
    if (getView() != View::ARRANGEMENT) {
      setStatus("Changes are cleared in Arrangement view");
      return;
    }
    auto & song = getController().getSong();
    auto row = arrangement_grid_->getCursorRow(song);
    Song::Edit edit(song, "clear tempo and time signature changes");
    song.setTempoChange(row, 0);
    song.setSignatureChange(row, {});
    setStatus("Cleared the tempo and time signature change at this bar");
  });

  // C-x C-x (exchange-point-and-mark) is a PatternEditor-owned command (the
  // mark/point state it swaps lives there, alongside set-mark/kill-region -
  // see PatternEditor.cpp's own definition) - forwarded through
  // executeCommand() the same way this class's own active-element fallback
  // would, since the C-x prefix itself is only ever recognized at this
  // level (a bound key runs *this* registry's command, not PatternEditor's -
  // unlike the M-x path, which does go through that fallback chain).
  // Rename is the focused widget's (the pattern editor when that has none).
  commands_.define(cellui::Command{"rename"}, [this]() {
    auto el = active_element_.lock();
    if (!(el && el->executeCommand("rename"))) pattern_editor_->executeCommand("rename");
  });
  commands_.define(cellui::Command{"exchange-point-and-mark"}, [this]() { pattern_editor_->executeCommand("exchange-point-and-mark"); });
  // Same reasoning: the C-x prefix is only recognized here, but the whole
  // song is selected in the pattern editor.
  commands_.define(cellui::Command{"mark-whole-buffer"}, [this]() {
    if (messagesShown()) messages_view_->selectAll();
    else pattern_editor_->executeCommand("mark-whole-buffer");
  });
  // merge-clip-to-background/toggle-record-arm are UI's own now (plain
  // Controller::sendCommand() forwarding, same shape save-buffer's own
  // C-x-reachable wrapper uses) - both target Song::getCurrentTrackId(),
  // not any one widget's own cursor, so they work regardless of which UI
  // widget currently has focus.

  // other-window (C-x o): cycles focus through the current view's
  // focusable widgets (focusableElements()).
  commands_.define(cellui::Command{"other-window"}, [this]() {
    auto elements = focusableElements();
    auto it = std::find(elements.begin(), elements.end(), active_element_.lock());
    if (it != elements.end()) ++it;
    active_element_ = it == elements.end() ? elements.front() : *it;
  });

  commands_.define(cellui::Command{"clip-properties"}, [this]() { showClipProperties(); });
  commands_.define(cellui::Command{"set-clip-length"}, [this]() { showClipProperties(true); });
  commands_.define(cellui::Command{"double-clip-length"}, [this]() { scaleClipLength(true); });
  commands_.define(cellui::Command{"halve-clip-length"}, [this]() { scaleClipLength(false); });
  commands_.define(cellui::Command{"humanize-clip"}, [this]() {
    if (auto target = selectedClip()) runClipAction(*target, ClipAction::HUMANIZE);
  });
  commands_.define(cellui::Command{"duplicate"}, [this]() {
    if (auto target = selectedClip()) runClipAction(*target, ClipAction::DUPLICATE);
  });

  // Live View: launch the pattern editor's current clip (the current
  // track's clip in its scene), or every track's clip in that scene -
  // quantized to the bar, exactly like a Launchpad Live-View pad or
  // scene button.
  commands_.define(cellui::Command{"launch-clip"}, [this]() {
    if (auto target = selectedClip()) return runClipAction(*target, ClipAction::LAUNCH);
    if (!pattern_editor_->isLiveMode()) return;
    auto & song = getController().getSong();
    const auto current = song.getCurrentTrackId();
    if (current == song.getMasterTrack().getInternalId()) return void(commands_.execute("launch-scene")); // the master's slots are the scenes
    const int scene = pattern_editor_->getLiveScene(ChordStack::leadOf(song, current));
    getController().getClipPlayer().launchSlot(current, scene);
  });
  commands_.define(cellui::Command{"launch-scene"}, [this]() {
    if (!pattern_editor_->isLiveMode()) return;
    auto & song = getController().getSong();
    const auto playable = song.getPlayableTrackIds();
    int track_id = ChordStack::leadOf(song, song.getCurrentTrackId());
    // The master has no position of its own: the editor's cursor then stands on the last track's.
    if (track_id == song.getMasterTrack().getInternalId() && !playable.empty()) track_id = playable.back();
    getController().getClipPlayer().launchScene(pattern_editor_->getLiveScene(track_id), playable);
  });
  commands_.define(cellui::Command{"stop-all-clips"}, [this]() {
    getController().getClipPlayer().stopAllTracks();
  });
  // Arrangement view's top band (ArrangementGrid, charts), and
  // Live View's spectrum/heatmap under the outline panel.
  commands_.define(cellui::Command{"toggle-scopes"}, [this]() {
    scopes_visible_ = !scopes_visible_;
    viewChanged();
  });
  // Live View with the outline panel shown and focused - defined here,
  // not with the other view commands in UI.cpp, since it focuses a
  // concrete widget.
  commands_.define(cellui::Command{"outline-view"}, [this]() {
    setOutlineVisible(true);
    setView(View::LIVE);
    active_element_ = outline_view_;
  });

  // Emacs's name for it; the key that opens the bar closes it too.
  commands_.define(cellui::Command{"menu-bar-open"}, [this]() { menu_->toggle(); });

  // Quit/save/open/save-as use Emacs's own C-x C-c/C-x C-s/C-x C-f/C-x C-w
  // bindings and command names (save-buffers-kill-terminal/save-buffer/
  // find-file; save-buffer-as for write-file, which is a buffer's save-as
  // under the name this codebase's M-x already used - see
  // Controller::sendCommand()) rather than
  // one-off single-key shortcuts or made-up names - see
  // the application's keymap (cellui::Application::offerKey()) for the two-key
  // prefix-sequence machinery this needs. No Ctrl-N/"New" binding any
  // more - see select-named-buffer's own comment above for why there's no
  // separate "New" command left to bind.
  auto & keymap = app_.keymap();
  using cellui::Command;
  using cellui::Shortcut;
  keymap.bind(Shortcut{.terminal = "C-x C-c", .desktop = "Ctrl+Q"}, Command{"save-buffers-kill-terminal"});
  keymap.bind(Shortcut{.terminal = "C-x C-s", .desktop = "Ctrl+S"}, Command{"save-buffer"});
  keymap.bind(Shortcut{.terminal = "C-x C-f", .desktop = "Ctrl+O"}, Command{"find-file"});
  keymap.bind(Shortcut{.terminal = "C-x C-w", .desktop = "Ctrl+Shift+S"}, Command{"save-buffer-as"});
  keymap.bind(Shortcut{.terminal = "C-x C-x"}, Command{"exchange-point-and-mark"});
  keymap.bind(Shortcut{.terminal = "C-x h", .desktop = "Ctrl+A"}, Command{"mark-whole-buffer"});
  // The buffer commands' own real Emacs bindings, unlike every C-x C-<letter>
  // above, hold Ctrl for the C-x prefix only, not the second key: kill-buffer
  // is C-x k (plain k), next-buffer/previous-buffer are C-x <right>/C-x
  // <left>, and select-named-buffer (switch-to-buffer) is C-x b.
  keymap.bind(Shortcut{.terminal = "C-x k"}, Command{"kill-buffer"});
  keymap.bind(Shortcut{.terminal = "C-x Right"}, Command{"next-buffer"});
  keymap.bind(Shortcut{.terminal = "C-x Left"}, Command{"previous-buffer"});
  keymap.bind(Shortcut{.terminal = "C-x b"}, Command{"select-named-buffer"});
  keymap.bind(Shortcut{.terminal = "C-h e"}, Command{"view-echo-area-messages"});
  keymap.bind(Shortcut{.terminal = "C-x o"}, Command{"other-window"});
  keymap.bind(Shortcut{.terminal = "C-x m"}, Command{"merge-clip-to-background"});
  keymap.bind(Shortcut{.terminal = "C-x r"}, Command{"toggle-record-arm"});
  // Emacs's own undo bindings: C-x u, plus C-_ and C-/ (a terminal sends the
  // same byte for both). undo-redo (Emacs 28) is on C-M-_.
  keymap.bind(Shortcut{.terminal = "C-x u", .desktop = "Ctrl+Z"}, Command{"undo"});
  keymap.bind(Shortcut{.terminal = "C-_"}, Command{"undo"});
  keymap.bind(Shortcut{.terminal = "C-/"}, Command{"undo"});
  keymap.bind(Shortcut{.terminal = "C-M-_", .desktop = "Ctrl+Shift+Z"}, Command{"undo-redo"});
  // What terminals actually send for them: the single control byte 0x1f
  // (older builds reported it as key 31, no modifiers; with Alt in front for
  // the redo; the parser now decodes it as Ctrl+_), and in the Kitty protocol Ctrl+Shift+- for C-_.
  keymap.bind(cellui::KeymapProfile::TERMINAL, cellui::KeyStroke::pack(31, false, false, false, false), Command{"undo"});
  keymap.bind(cellui::KeymapProfile::TERMINAL, cellui::KeyStroke::pack(31, false, true, false, false), Command{"undo-redo"});
  keymap.bind(Shortcut{.terminal = "C-S--"}, Command{"undo"});
  keymap.bind(Shortcut{.terminal = "C-M-S--"}, Command{"undo-redo"});
  // File commands above have the C-x prefix Emacs-only (Ctrl+X is cut here).
  keymap.bind(Shortcut{.desktop = "Ctrl+Y"}, Command{"undo-redo"});
  keymap.bind(Shortcut{"SPC"}, Command{"toggle-playing"});
  keymap.bind(Shortcut{"["}, Command{"octave-down"});
  keymap.bind(Shortcut{"]"}, Command{"octave-up"});
  keymap.bind(Shortcut{"TAB"}, Command{"next-view"});
  keymap.bind(Shortcut{.terminal = "S-TAB", .desktop = "Shift+Tab"}, Command{"previous-view"});
  // Track creation works from every widget, the same as its Track menu
  // entries. The desktop shortcuts are the usual DAW ones (an audio track is a
  // sample track, a MIDI track an instrument track; Ctrl+Shift+D "Drum" has
  // no such counterpart). The terminal keymap uses the same letters after C-c,
  // the shortcut Emacs leaves to the application; Shift is the capital letter.
  auto ctrl_c = cellui::KeyStroke::pack('c', true, false, false, false);
  keymap.bind(Shortcut{.terminal = "C-c t", .desktop = "Ctrl+T"}, Command{"add-sample-track"});
  keymap.bind(Shortcut{.terminal = "C-c T", .desktop = "Ctrl+Shift+T"}, Command{"add-instrument-track"});
  keymap.bind(Shortcut{.terminal = "C-c g", .desktop = "Ctrl+G"}, Command{"add-group-track"});
  keymap.bind(Shortcut{.terminal = "C-c G", .desktop = "Ctrl+Shift+G"}, Command{"group-track"});
  keymap.bind(Shortcut{.terminal = "C-c d", .desktop = "Ctrl+Shift+D"}, Command{"add-percussion-track"});
  keymap.bind(Shortcut{.terminal = "C-c r"}, Command{"rename"});
  keymap.bind(Shortcut{.terminal = "C-c s", .desktop = "Ctrl+,"}, Command{"song-settings"});
  keymap.bindPrefixed(cellui::KeymapProfile::TERMINAL, ctrl_c, cellui::KeyStroke::pack('T', false, false, true, false), Command{"add-instrument-track"});
  keymap.bindPrefixed(cellui::KeymapProfile::TERMINAL, ctrl_c, cellui::KeyStroke::pack('G', false, false, true, false), Command{"group-track"});
  keymap.bindPrefixed(cellui::KeymapProfile::TERMINAL, ctrl_c, cellui::KeyStroke::pack('g', false, false, true, false), Command{"group-track"});
  // The Ableton shortcuts (docs/user-interface.md): function keys on both keymaps,
  // the rest on the desktop one only, where the terminal keymap has no obvious
  // counterpart. Duplicate and Capture MIDI are reserved, not built yet.
  keymap.bind(Shortcut{"F9"}, Command{"toggle-record-arm"});
  keymap.bind(Shortcut{"F11"}, Command{"toggle-fullscreen"});
  // The menu bar's key on the desktop and in Emacs alike, so Back to Arrangement, which has it in Live, has none.
  keymap.bind(Shortcut{"F10"}, Command{"menu-bar-open"});
  keymap.bind(Shortcut{.desktop = "Ctrl+D"}, Command{"duplicate"});
  keymap.bind(Shortcut{.desktop = "Ctrl+I"}, Command{"insert-scene"});
  // The clip grid binds the same shortcut to quantize-clip; everywhere else it
  // quantizes the region.
  keymap.bind(Shortcut{.desktop = "Ctrl+U"}, Command{"quantize-region"});
  keymap.bind(Shortcut{.desktop = "Ctrl+Shift+C"}, Command{"capture-midi"});
  keymap.bind(Shortcut{.desktop = "Ctrl+Up"}, Command{"double-clip-length"});
  keymap.bind(Shortcut{.desktop = "Ctrl+Down"}, Command{"halve-clip-length"});

  // A name is run from this class's registry or the application's own (command-palette, redraw-screen).
  assert(keymap.allBoundIn({&commands_, &app_.commands()}));

  // Lets StatusLine's M-x path (Controller::sendCommand, which only reaches
  // Controller/Song-level state) also invoke commands owned by this class or
  // by whichever widget is currently active, without Controller depending
  // on any UI type - see Controller.h's command_fallback_.
  getController().setCommandFallback([this](std::string_view name) { return executeCommand(name); });
  // Read-only sibling of the fallback above, wired the same way and for
  // the same reason - StatusLine's M-x autocomplete needs to reach
  // per-widget command names too, not just Controller's own.
  getController().setCommandCompleter([this](std::string_view prefix) { return commandCompletions(prefix); });
  controller_connections_.push_back(getController().undo_cell_focused.connect([this](const Song::EditPlace & place) { pattern_editor_->focusCell(place); }));
  controller_connections_.push_back(getController().undo_clip_focused.connect([this](int track_id, int clip_index, int row) {
    auto & song = getController().getSong();
    auto root_ids = pattern_editor_->trackIds(song);
    auto root = std::find(root_ids.begin(), root_ids.end(), track_id);
    if (root != root_ids.end() && !pattern_editor_->holdsInGroup(track_id)) pattern_editor_->setCursorTrack(static_cast<int>(root - root_ids.begin()));
    clip_grid_->setCursorTrack(track_id);
    clip_grid_->setCursorClipIndex(clip_index);
    pattern_editor_->focusLiveRow(track_id, clip_index, row);
  }));
  // Keeps the Buffers menu's item list/active-buffer marker in sync with
  // every buffer change, not just the ones the commands_ lambdas above
  // trigger directly - a Buffers-menu click straight on a buffer's own
  // row resolves entirely inside Controller's own commands_
  // ("switch-to-buffer:<name>", Controller::refreshBufferCommands()) and
  // never otherwise reaches UI, so relying on each buffer command here to
  // separately call menu_->refreshBuffers() itself missed that path
  // entirely - one listener covers every path uniformly instead.
  getController().setNoteStyler([this](const std::string & text) { return styledNoteText(text, styles_); });
  controller_connections_.push_back(getController().status_message.connect([this](const cellui::StyledLine & line) { setStatus(line); }));
  controller_connections_.push_back(getController().buffers_changed.connect([this]() {
    auto names = getController().getBufferNames();
    vector<string> display_names;
    display_names.reserve(names.size());
    for (auto & name : names) display_names.push_back(getController().getBufferDisplayName(name));
    menu_->refreshBuffers(names, display_names, getController().getActiveBufferName());

    // Cursor/scroll/selection/live-note/locator-editing state - see
    // PatternEditor::handleBufferChanged()'s own comment. The view (UI::
    // View) is untouched: a buffer switch changes which song is shown, not
    // how.
    pattern_editor_->handleBufferChanged();
    syncShownBuffer();
  }));
}

bool InteractiveUI::messagesShown() const {
  return messages_view_ && getController().getActiveBufferKind() == Buffer::Kind::MESSAGES;
}

void InteractiveUI::syncShownBuffer() {
  const bool shown = messagesShown();
  if (shown == messages_were_shown_) return;
  messages_were_shown_ = shown;
  if (shown) {
    // The song's widgets give up any half-typed edit; the view starts at the newest message.
    pattern_editor_->cancelReaderEdit();
    clip_grid_->cancelReaderEdit();
    messages_view_->reset();
    if (auto active = active_element_.lock(); active && active != effects_rack_) covered_element_ = active;
    active_element_ = messages_view_;
    layout();
    force_next_render_ = true;
  } else {
    // Back to the song: viewChanged() lands the focus on the view's main widget and lays out.
    active_element_.reset();
    viewChanged();
  }
  backend_.requestFrame();
}

bool
InteractiveUI::executeCommand(std::string_view name) {
  // A command reached here other than through M-x's own submission (a menu
  // click, Launchpad-by-name dispatch) always takes focus away from
  // whatever a status-line prompt was reading, same as StatusLine::cancelReader()'s own
  // Ctrl-g - mirrors real Emacs, where clicking a menu item while typing
  // in the minibuffer just aborts the minibuffer read and runs the
  // command, rather than the command running while the minibuffer keeps
  // consuming keystrokes underneath it. A no-op for M-x's own path: by the
  // time a typed command reaches here, submitReader() already closed the
  // reader before ever calling sendCommand().
  if (status_line_->isReaderActive()) status_line_->cancelReader();
  if (auto el = active_element_.lock()) {
    if (el->executeCommand(name)) return true;
  }
  // The pattern editor is the default/main workspace (same precedent
  // offerInput()'s BUTTON1 handling already establishes: a click that
  // lands nowhere else falls back to it) - a command reached through here
  // (M-x, a menu item, a Launchpad-by-name dispatch) rather than a direct
  // keystroke has no click position to fall back from, so it gets the same
  // fallback here instead: whatever's actually focused gets first refusal,
  // but a command that widget doesn't own still reaches the pattern editor
  // rather than failing just because some other, unrelated widget happens
  // to be active. Skipped when the pattern editor already had first
  // refusal above (active_element_ == pattern_editor_) - trying it twice
  // would be harmless but pointless.
  if (auto el = active_element_.lock(); el != pattern_editor_) {
    if (pattern_editor_->executeCommand(name)) return true;
  }
  return UIElement::executeCommand(name);
}

void InteractiveUI::ask(Question question) {
  if (question.file) status_line_->showFilePrompt(question.prompt, question.answer, question.initial);
  else if (question.complete) status_line_->showPromptWithCompletion(question.prompt, question.answer, question.complete, question.initial);
  else status_line_->showPrompt(question.prompt, question.answer, question.initial);
}

std::set<std::string>
InteractiveUI::commandCompletions(std::string_view prefix) const {
  // A set, not a list - more than one source below can legitimately define
  // the same command name (e.g. a widget-local override), and "every known
  // command name" is a set to begin with; ordered so a later phase can show
  // the candidates sorted without a separate sort step.
  set<std::string> result;
  auto append = [&](const vector<std::string> & names) { result.insert(names.begin(), names.end()); };
  if (auto el = active_element_.lock()) {
    append(el->commandNames(prefix));
  }
  if (auto el = active_element_.lock(); el != pattern_editor_) {
    append(pattern_editor_->commandNames(prefix));
  }
  append(UIElement::commandNames(prefix));
  return result;
}

void
InteractiveUI::layout() {
  auto [ rows, cols ] = getDim();
  outline_view_->setScreenSize(rows, cols);

  // Arrangement view shows the scope row unless toggle-scopes hid it
  // (Live View's own scopes sit in its left column, below). A hidden
  // row's widgets move below the screen rather than shrinking away (see
  // the workspace comment below) - resize() tears down a chart's plot
  // plane, so the next one is built there too, off screen.
  // The *Messages* buffer takes the workspace: no song view and no scopes are shown.
  const bool messages = messagesShown();
  bool show_scopes = getView() == View::ARRANGEMENT && scopes_visible_ && !messages;
  int scope_row = 1;
  arrangement_grid_->setShown(show_scopes);

  constexpr int kOutlineWidth = 30;
  // A scope shows while what it shares its space with keeps a usable size:
  // the arrangement grid its width, or the outline its height. They are
  // tried in order of importance, and the first without room ends the row.
  constexpr int kMinGridCols = 40, kMinOutlineRows = 20;
  int live_outline_cols = isOutlineVisible() ? std::min(kOutlineWidth, cols / 2) : 0;
  constexpr int kPanelRows = ScopePanel::kContentRow + kScopeHeight;
  spectrum_on_screen_ = heatmap_on_screen_ = waveform_on_screen_ = level_on_screen_ = false;

  // Live View: the outline panel runs the full workspace height, with
  // the scopes stacked under it, each under its title bar.
  int live_scope_rows = 0;
  if (getView() == View::LIVE && scopes_visible_ && !messages && live_outline_cols > 0) {
    for (bool * on_screen : {&spectrum_on_screen_, &heatmap_on_screen_, &waveform_on_screen_}) {
      if (rows - 3 - live_scope_rows - kPanelRows < kMinOutlineRows) break;
      *on_screen = true;
      live_scope_rows += kPanelRows;
    }
  }

  // Arrangement view's top band: the arrangement grid takes the width, with
  // the scopes side by side at its right, a blank column before each. The
  // band has a fixed height; the grid scrolls its tracks within it.
  constexpr int scope_rows = kPanelRows;
  constexpr int kMeterWidth = static_cast<int>(ChannelLevels::kMaxChannels / 2);
  constexpr int kSpectrumWidth = 36, kWaveformWidth = 36;
  int matrix_width = cols;
  if (show_scopes) {
    for (auto [on_screen, width] : {std::pair{&level_on_screen_, kMeterWidth}, std::pair{&spectrum_on_screen_, kSpectrumWidth},
                                    std::pair{&heatmap_on_screen_, kHeatmapWidth}, std::pair{&waveform_on_screen_, kWaveformWidth}}) {
      if (matrix_width - width - 1 < kMinGridCols) break;
      *on_screen = true;
      matrix_width -= width + 1;
    }
  }
  degree_panel_fits_ = false;
  laid_out_degrees_ = scaleHasDegrees();
  const bool scopes_were_on_screen = scopes_on_screen_;
  scopes_on_screen_ = spectrum_on_screen_ || heatmap_on_screen_ || waveform_on_screen_ || level_on_screen_;
  if (scopes_on_screen_ && !scopes_were_on_screen) scopes_stale_ = true;

  arrangement_grid_->resize(scope_rows, matrix_width).move(scope_row, 0);

  // A panel is its title and its scope on one plane: placed, sized and shown as a whole.
  waveform_panel_->setVisible(waveform_on_screen_);
  spectrum_panel_->setVisible(spectrum_on_screen_);
  heatmap_panel_->setVisible(heatmap_on_screen_);
  level_panel_->setVisible(level_on_screen_);
  if (show_scopes) {
    int x = matrix_width + 1;
    for (auto [panel, on_screen, width] : {std::tuple{waveform_panel_.get(), waveform_on_screen_, kWaveformWidth},
                                           std::tuple{spectrum_panel_.get(), spectrum_on_screen_, kSpectrumWidth},
                                           std::tuple{heatmap_panel_.get(), heatmap_on_screen_, kHeatmapWidth},
                                           std::tuple{level_panel_.get(), level_on_screen_, kMeterWidth}}) {
      if (!on_screen) continue;
      panel->resize(kPanelRows, width).move(scope_row, x);
      x += width + 1;
    }
  }
  meter_row_ = ScopePanel::kContentRow, meter_col_ = 0, meter_rows_ = kScopeHeight, meter_cols_ = kMeterWidth;
  meter_slot_.setRect(meter_row_, meter_col_, meter_rows_, meter_cols_);
  meter_cell_slot_.setRect(meter_row_, meter_col_, meter_rows_, meter_cols_);
  updateMeterSlot();

  // The columns between the grid and the scopes, and between the scopes, are
  // left uncovered: this plane holds only the window background.
  // The workspace below the scope row. A widget the current view doesn't
  // show gets the same rect as a visible one instead of being shrunk to
  // nothing, and moveToTop() raises the visible ones above it.
  int workspace_row = show_scopes ? 1 + scope_rows : 1;
  int workspace_rows = std::max(2, rows - 2 - workspace_row);
  if (getView() == View::LIVE) {
    // Live View: the left column (outline panel, with the scopes under
    // it) takes the full workspace height; beside it the clip grid takes at
    // most half the workspace, the pattern editor the rest.
    laid_out_clip_grid_height_ = clip_grid_->preferredHeight();
    int strip_rows = std::min(laid_out_clip_grid_height_, workspace_rows / 2);
    int outline_cols = live_outline_cols;
    int outline_rows = workspace_rows - live_scope_rows;
    int right_cols = cols - outline_cols;
    clip_grid_->setShown(true);
    outline_view_->setVisible(true);
    // The degree graph is a square at the grid's right, as high as the grid.
    constexpr int kMinClipGridCols = 80, kMinDegreeRows = 14;
    const int degree_cols = degree_panel_->squareCols(strip_rows);
    degree_panel_fits_ = scopes_visible_ && !messages && laid_out_degrees_ && strip_rows >= kMinDegreeRows && right_cols - degree_cols - 1 >= kMinClipGridCols;
    if (degree_panel_fits_) degree_panel_->resize(strip_rows, degree_cols).move(workspace_row, cols - degree_cols);
    clip_grid_->resize(strip_rows, right_cols - (degree_panel_fits_ ? degree_cols + 1 : 0)).move(workspace_row, outline_cols);
    outline_view_->resize(outline_rows, outline_cols > 0 ? outline_cols - 1 : cols).move(workspace_row, 0);
    int panel_row = workspace_row + outline_rows;
    for (auto [panel, on_screen] : {std::pair{waveform_panel_.get(), waveform_on_screen_}, std::pair{spectrum_panel_.get(), spectrum_on_screen_},
                                    std::pair{heatmap_panel_.get(), heatmap_on_screen_}}) {
      if (!on_screen) continue;
      panel->resize(kPanelRows, outline_cols - 1).move(panel_row, 0);
      panel_row += kPanelRows;
    }
    pattern_editor_->resize(workspace_rows - strip_rows, right_cols).move(workspace_row + strip_rows, outline_cols);
    if (outline_cols > 0) outline_view_->moveToTop();
    clip_grid_->moveToTop();
    pattern_editor_->moveToTop();
  } else {
    // Hidden, not only covered: whatever the pattern editor leaves blank
    // for a moment (or a picture its meters left) must not show it.
    clip_grid_->setShown(false);
    outline_view_->setVisible(false);
    clip_grid_->resize(workspace_rows, cols).move(workspace_row, 0);
    outline_view_->resize(workspace_rows, cols).move(workspace_row, 0);
    pattern_editor_->resize(workspace_rows, cols).move(workspace_row, 0);
    pattern_editor_->moveToTop();
  }
  degree_panel_->setVisible(degree_panel_fits_);
  // The song's views stay where they are, hidden, under the messages.
  const bool rack = getView() == View::RACK && !messages;
  pattern_editor_->setVisible(!messages && !rack);
  effects_rack_->setShown(rack);
  effects_rack_->resize(workspace_rows, cols).move(workspace_row, 0);
  if (rack) effects_rack_->moveToTop();
  messages_view_->setVisible(messages);
  if (messages) {
    clip_grid_->setShown(false);
    outline_view_->setVisible(false);
    messages_view_->resize(workspace_rows, cols).move(workspace_row, 0);
    messages_view_->moveToTop();
  }
  info_line_->resize(1, cols).move(rows - 2, 0);
  // Inline in the info bar, right-aligned - a separate plane, created
  // after info_line_ (initializeWidgets()) so it z-orders above whatever
  // info_line_'s own text/padding puts under it (see this file's own
  // menu_->raiseToTop() comment for this codebase's "later-created sits
  // above" plane-stacking rule). If the info bar gets too full for this
  // later, this is the one line to change to move it into a dedicated
  // control bar row instead.
  auto octave_width = octave_control_->preferredWidth();
  info_line_->setRightReserved(octave_width);
  octave_control_->resize(1, octave_width).move(rows - 2, std::max(0, cols - octave_width));
  status_line_->resize(1, cols - 1).move(rows - 1, 0);
  clearLastRow();
  updateScopeActivity(true);
}

bool
InteractiveUI::renderComponents(bool refresh) {
  syncSceneCommands();
  // See force_next_render_'s own comment on InteractiveUI.h - consumed here
  // (the one call site whose own return value actually reaches startUI()'s
  // render() gate), not at whichever earlier, input-handling call site
  // actually requested it.
  const bool messages = messagesShown();
  if (!messages && getView() == View::LIVE && syncLiveView()) force_next_render_ = true;
  updateScopeActivity(refresh || force_next_render_);
  refresh = refresh || force_next_render_;
  force_next_render_ = false;
  bool render = false;
  // Scopes coming back on screen start empty at once: a silent analysis sends
  // nothing more to replace what they held.
  if (scopes_stale_ && scopes_on_screen_) {
    blankScopes();
    render = true;
  }
  if (meter_buffer_ != getController().getCurrentSongName()) {
    track_meter_intervals_.clear();
    meter_buffer_ = getController().getCurrentSongName();
  }
  track_meter_intervals_.present();
  // A dialog moving (a list scrolling) redraws itself each frame.
  if (auto modal = activeModal(); modal && modal->animating()) render = true;
  auto active = active_element_.lock();
  auto & song = getController().getSong();
  // The shared/global track selection - Song's own, not any one widget's
  // cursor (PatternEditor's own root-track-list index doesn't necessarily
  // line up position-for-position with ArrangementGrid's own (color-
  // eligible-only) list, which is why this is passed as a real id below,
  // not a bare index).
  int selected_track_id = song.getCurrentTrackId();

  // Every frame, whichever view shows: a track whose clip stops stays
  // where playback left it.
  std::unordered_map<int, ScenePatternSource::Playhead> playheads;
  auto clip_playheads = getController().getClipPlayer().playheads();
  for (auto & [track_id, playhead] : clip_playheads) {
    if (playhead.clip_index >= 0) playheads[track_id] = { playhead.clip_index, playhead.row, playhead.elapsed, playhead.looping };
  }
  pattern_editor_->setLivePlayheads(std::move(playheads));

  updateDegreeSource();
  if (degree_panel_fits_) updateDegreePanel();

  // Only what the current view shows (see layout()) - a hidden widget
  // drawing would paint over whichever visible one shares its rect.
  if (messages) {
    if (messages_view_->render(styles_, refresh, active == messages_view_)) { render = true; statCount("render:messages_view_"); }
  } else if (getView() == View::LIVE) {
    clip_grid_->setClipStateSource([this](int track_id, int clip_index) {
      return getController().getClipPlayer().clipHighlight(track_id, clip_index);
    });
    clip_grid_->setTrackClipSource([this](int track_id) { return pattern_editor_->getLiveScene(track_id); });
    clip_grid_->setPlayheads(std::move(clip_playheads));
    if (clip_grid_->render(styles_, refresh, active == clip_grid_)) { render = true; statCount("render:clip_grid_"); }
    if (isOutlineVisible()) if (outline_view_->render(styles_, refresh, active == outline_view_)) { render = true; statCount("render:outline_view_"); }
  }
  const bool rack = getView() == View::RACK;
  if (!messages && rack) {
    if (effects_rack_->render(styles_, refresh, active == effects_rack_)) {
      render = true;
      statCount("render:effects_rack_");
    }
    // A control shows that the keys are its before one is pressed.
    if (active == effects_rack_ && !activeModal() && !status_line_->isReaderActive()) dispatcher_.setFocus(effects_rack_->focusTarget());
  }
  if (!messages && !rack && pattern_editor_->render(styles_, refresh, active == pattern_editor_)) {
    render = true;
    statCount("render:pattern_editor_");
  }
  if (!messages && arrangement_grid_->render(styles_, refresh, active == arrangement_grid_, selected_track_id)) {
    render = true;
    statCount("render:arrangement_grid_");
  }
  {
    // The backend distinguishes unmeasured quality, unknown graphical
    // cadence and the absence of presentation information.
    info_line_->setLinkText(cellui::linkStatusText(backend_.linkStatus()));
  }
  if (info_line_->render(styles_, refresh)) { render = true; statCount("render:info_line_"); }
  {
    auto [info_row, info_col] = info_line_->getPosition();
    (void)info_col;
    if (transport_button_->getPosition() != std::make_pair(info_row, info_line_->buttonColumn())) {
      transport_button_->resize(1, TransportButton::kWidth).move(info_row, info_line_->buttonColumn());
      render = true;
    }
  }
  if (transport_button_->render(styles_, refresh)) {
    render = true;
    statCount("render:transport_button_");
  }
  octave_control_->setTooltip("Octave");
  if (octave_control_->render(styles_, refresh)) { render = true; statCount("render:octave_control_"); }

  return render;
}

// These are musical/control deadlines, not display work. A slow or
// occluded display must not delay clip recording, arpeggios or Launchpad.
void InteractiveUI::tickControls() {
  auto active = active_element_.lock();
  auto & song = getController().getSong();
  // "toggle-record-arm"'s own arm-something-new branch reads these two
  // (Controller::isClipGridFocused()/setClipGridCursor()) at the
  // moment it actually arms, which can happen from a Launchpad's own CC19
  // press just as easily as from here - dispatched straight to Controller,
  // bypassing this class entirely - so both need to already be correct by
  // then, not computed on demand only when this class itself handles the
  // keypress. Pushed here, on each control tick, rather than only on an
  // explicit focus change: simplest way to guarantee "always current"
  // without a second, easy-to-miss update path for every place focus or
  // Live View's own cursor can change.
  bool clip_grid_focused = getView() == View::LIVE && active == clip_grid_;
  getController().setClipGridFocused(clip_grid_focused);
  getController().syncMonitoring();
  getController().tickNotePressure();
  getController().chordPlayer().tick();
  pattern_editor_->tickControl();
  if (clip_grid_focused) {
    if (auto track_id = clip_grid_->getCursorTrackId(); track_id >= 0) {
      getController().setClipGridCursor(track_id, clip_grid_->getCursorClipIndex());
    }
  }

  auto & clip_player = getController().getClipPlayer();
  clip_player.setAssignRow(arrangement_grid_->getCursorRow(song));
  clip_player.tick();

  if (launchpad_manager_) {
    auto track_ids = song.getPlayableTrackIds();
    // Populated every call regardless of which UI element actually has
    // focus - a Launchpad's own Live View (CC95/96, per-device) is
    // independent of that now, so this always needs to be ready with
    // wherever a press would actually land (see LaunchpadManager::
    // LiveWindow's own comment).
    LaunchpadManager::LiveWindow live;
    live.track_ids = song.getClipColumnIds();
    launchpad_manager_->refresh(song, track_ids, getController().getPlaybackInfo(),
                                track_ids.empty() ? -1 : currentTrackIndex(song, track_ids), getController(), live);
  }
}

bool
InteractiveUI::syncLiveView() {
  auto & song = getController().getSong();

  // The track: the shared current track, in each widget's own index space.
  int track_id = song.getCurrentTrackId();
  if (track_id != synced_track_id_) {
    clip_grid_->setCursorTrack(track_id);
    auto roots = pattern_editor_->trackIds(song);
    auto it = std::find(roots.begin(), roots.end(), track_id);
    if (it != roots.end() && pattern_editor_->getCursorTrackIndex() != it - roots.begin()) pattern_editor_->setCursorTrack(static_cast<int>(it - roots.begin()));
    synced_track_id_ = track_id;
  }

  // No clip row is shared: the clip grid's cursor is its own, and never
  // moves a track's position (only the pattern editor, or a launched clip
  // starting to play, does) - the cursor track's clip being edited is
  // marked instead (setTrackClipSource()).

  if (clip_grid_->preferredHeight() == laid_out_clip_grid_height_ && scaleHasDegrees() == laid_out_degrees_) return false;
  layout();
  return true;
}

bool InteractiveUI::scaleHasDegrees() const {
  const auto & song = getController().getSong();
  return chords::ScaleChords(song.getScale(), song.getTuning(), song.getKey()).hasChords();
}

void InteractiveUI::updateDegreeSource() {
  using Kind = DegreeSource::Kind;
  const auto & song = getController().getSong();
  const auto & live = getController().liveNotes();
  const auto & entered = pattern_editor_->lastEntered();
  auto & source = degree_source_;
  std::vector<std::pair<int, RowAddress>> positions;
  for (int track_id : song.getPlayableTrackIds()) {
    if (pattern_editor_->selectedLiveScene(track_id)) positions.emplace_back(track_id, pattern_editor_->getLivePosition(track_id));
  }
  const bool moved = positions != source.positions && entered.steps == source.steps;
  if (getController().getPlaybackInfo().isPlaying() || source.song != &song) {
    source.kind = Kind::POSITIONS;
  } else if (entered.notes != source.notes) {
    source.kind = Kind::ENTERED;
  } else if (live.strikes() != source.strikes) {
    // Notes written sound too, some of them later than they are written.
    const bool written = source.kind == Kind::ENTERED && pattern_editor_->writesNotes() &&
                         std::any_of(entered.at.begin(), entered.at.end(), [&](const auto & at) { return at.first == live.lastTrack(); });
    if (!written) source.kind = Kind::STRUCK;
  } else if (moved) {
    source.kind = Kind::POSITIONS;
  }
  source.song = &song;
  source.strikes = live.strikes();
  source.notes = entered.notes;
  source.steps = entered.steps;
  source.positions = std::move(positions);
}

// The song's position for the degree graph: with the transport running, what each track plays, a clip or the arrangement;
// stopped, what degree_source_ says.
void InteractiveUI::updateDegreePanel() {
  const auto & song = getController().getSong();
  const auto & info = getController().getPlaybackInfo();
  const auto playheads = getController().getClipPlayer().playheads();
  std::vector<DegreeGraphPanel::TrackRow> places;
  auto addClip = [&](int track_id, int index, int row) {
    const auto clips = song.getClips(track_id);
    if (index < 0 || row < 0 || index >= static_cast<int>(clips.size())) return;
    const auto clip = clips[static_cast<size_t>(index)];
    const int length = std::max(clip.getLength(), 1);
    if (clip.hasSample() || (row >= length && !clip.isLooping())) return;
    places.push_back({track_id, {clip.getLeafPattern(), row % length, length, clip.isLooping()}});
  };
  if (degree_source_.kind == DegreeSource::Kind::STRUCK) {
    const auto & live = getController().liveNotes();
    const bool on_degrees = live.lastTrack() == LiveNotes::kPreview || chords::playsDegrees(song, live.lastTrack());
    degree_panel_->show(song, places, &live, on_degrees ? live.chordDegree() : std::nullopt);
    return;
  }
  if (degree_source_.kind == DegreeSource::Kind::ENTERED) {
    const auto & entered = pattern_editor_->lastEntered();
    for (auto & [track_id, at] : entered.at) addClip(track_id, at.block, at.row);
    const bool on_degrees = std::any_of(entered.at.begin(), entered.at.end(), [&](const auto & at) { return chords::playsDegrees(song, at.first); });
    degree_panel_->show(song, places, nullptr, on_degrees ? entered.degree : std::nullopt);
    return;
  }
  for (int track_id : song.getPlayableTrackIds()) {
    if (auto playhead = playheads.find(track_id); playhead != playheads.end() && playhead->second.row >= 0) {
      addClip(track_id, playhead->second.clip_index, playhead->second.row);
    } else if (!info.isPlaying()) {
      if (!pattern_editor_->selectedLiveScene(track_id)) continue;
      const auto at = pattern_editor_->getLivePosition(track_id);
      addClip(track_id, at.block, at.row);
    } else if (auto * live = info.getLiveTrack(track_id); !live || !live->isTakenOver()) {
      const int row = info.getAbsolutePosition();
      // A placed clip has a playhead, and a placed stop silences the track's own notes.
      if (resolveInstanceAt(song, track_id, row).clip_index != ArrangementView::kNoInstance) continue;
      const auto target = resolveReadTarget(song, track_id, row);
      if (target.pattern) places.push_back({track_id, {target.pattern, target.effective_row}});
    }
  }
  degree_panel_->show(song, places);
}

std::vector<std::shared_ptr<cellui::Widget>>
InteractiveUI::focusableElements() const {
  if (messagesShown()) return { messages_view_ };
  if (getView() == View::RACK) return {effects_rack_};
  if (getView() == View::ARRANGEMENT) {
    if (!scopes_visible_) return { pattern_editor_ };
    return { pattern_editor_, arrangement_grid_ };
  }
  // Screen order, the way Emacs cycles windows: the outline panel
  // (top-left), the clip grid beside it, then the pattern editor below.
  std::vector<std::shared_ptr<cellui::Widget>> elements;
  if (isOutlineVisible()) elements.push_back(outline_view_);
  elements.push_back(clip_grid_);
  elements.push_back(pattern_editor_);
  return elements;
}

void
InteractiveUI::viewChanged() {
  auto active = active_element_.lock();
  auto elements = focusableElements();
  if (std::find(elements.begin(), elements.end(), active) == elements.end()) {
    // Focus was on a widget this view no longer shows - go back to the one
    // the rack or the messages covered, else land on the view's own main widget.
    std::shared_ptr<cellui::Widget> covered;
    if (getView() != View::RACK)
      covered = std::exchange(covered_element_, {}).lock();
    else if (active)
      covered_element_ = active;
    if (covered && std::find(elements.begin(), elements.end(), covered) != elements.end()) {
      active_element_ = covered;
    } else if (getView() == View::LIVE) {
      clip_grid_->setCursorTrack(getController().getSong().getCurrentTrackId());
      active_element_ = clip_grid_;
    } else if (getView() == View::RACK) {
      active_element_ = effects_rack_;
    } else {
      active_element_ = pattern_editor_;
    }
  }
  // An inline editor left open on a widget that's no longer shown would
  // keep swallowing keys.
  if (getView() != View::LIVE) clip_grid_->cancelReaderEdit();
  if (getView() != View::LIVE || !isOutlineVisible()) outline_view_->closeInfoPopup();
  outline_view_->setShown(getView() == View::LIVE && isOutlineVisible());
  // Live View edits clips one scene at a time; Arrangement view edits
  // the arrangement and placed clips.
  pattern_editor_->cancelReaderEdit();
  // (The rack shows neither, and leaves the pattern editor as it was.)
  if (getView() != View::RACK) pattern_editor_->setLiveMode(getView() == View::LIVE);
  // Entering Live View, the clip grid and the pattern editor start on
  // the same track (syncLiveView() keeps them together from here).
  synced_track_id_ = -1;
  layout();
  // Not a direct renderComponents(true) call here - see
  // force_next_render_'s own comment on InteractiveUI.h.
  force_next_render_ = true;
}

bool InteractiveUI::modalLayerOpen(int key, const cellui::Modifiers & mods) const {
  if (key == Key::Resize || (mods.ctrl && key == 'l')) return false;
  return anyModalOpen();
}

// The application's command palette is not among them: its own handlers on the
// root take every event ahead of these while it is open.
bool InteractiveUI::anyModalOpen() const {
  return outline_view_ && outline_view_->isModal();
}

// Hands a key to the topmost modal layer; true when one took it.
bool InteractiveUI::offerModalKey(const cellui::KeyDown & e) {
  if (!modalLayerOpen(e.key, e.mods)) return false;
  outline_view_->keyDown(e);
  return true;
}

// A key's release reaches the outline's popup (it stops a held preview note).
bool InteractiveUI::offerModalKeyUp(const cellui::KeyUp & e) {
  if (!anyModalOpen()) return false;
  outline_view_->keyUp(e);
  return true;
}

// What sees a key before the menu bar: the octave editor and the commands
// bound on the active widget and the app. The status line comes after the menu.
bool InteractiveUI::offerKeyLayers(const cellui::KeyDown & e) {
  if (octave_control_->isEditing() && octave_control_->key(e)) return true;
  // A command (undo, save, ...) must see a half-typed velocity or delay.
  if (e.mods.ctrl || e.mods.alt) pattern_editor_->commitPendingValue();
  // No open reader (a StatusLine prompt, any widget's inline editor) may let a
  // global keybinding steal a keystroke meant for it.
  bool reader_active = status_line_->isReaderActive() || pattern_editor_->isReaderActive() || clip_grid_->isReaderActive() || (active_element_.lock() == effects_rack_ && effects_rack_->isReaderActive());
  auto active = active_element_.lock();
  bool resize_shortcut = app_.uiContext()->keymapProfile() == cellui::KeymapProfile::DESKTOP &&
                         e.mods.ctrl && !e.mods.alt && !e.mods.shift && !e.mods.meta &&
                         (e.key == Key::Up || e.key == Key::Down);
  bool clip_workspace = getView() == View::LIVE && !messagesShown() &&
                        (active == clip_grid_ || active == pattern_editor_);
  if (!reader_active && (!resize_shortcut || clip_workspace) && app_.offerKey(e)) return true;
  return false;
}

bool InteractiveUI::offerKeyLayersUp(const cellui::KeyUp & e) {
  if (octave_control_->isEditing() && octave_control_->keyUp()) return true;
  return status_line_->keyUp(e);
}

// A left press makes the widget under it the active one, falling back to the
// pattern editor where none claims the cell.
void InteractiveUI::activateAt(int row, int col) {
  auto previous_active_element = active_element_.lock();
  cellui::Widget * hit_widget = dispatcher_.hitTest(row, col);

  // The octave stepper is edited in place: a press on it, while editing, stays
  // with it, and the arrows act without taking the focus.
  if (hit_widget == octave_control_.get() && (octave_control_->isEditing() || octave_control_->hitsArrow(row, col))) return;

  active_element_.reset();
  // status_line_ deliberately isn't a click-activation candidate: it takes the
  // M-x trigger and its reader whatever is active, and as the active element it
  // would stop plain keys reaching the pattern editor (its row spans the
  // screen's bottom). Only the widgets the current view shows - a hidden one
  // can share a visible one's rect (see layout()).
  bool activated = false;
  auto candidates = focusableElements();
  candidates.push_back(octave_control_);
  for (cellui::Widget * hit = hit_widget; hit && !activated; hit = hit->parent()) {
    auto candidate = std::find_if(candidates.begin(), candidates.end(), [hit](const auto & e) { return e.get() == hit; });
    if (candidate == candidates.end()) continue;
    active_element_ = *candidate;
    activated = true;
  }

  // Where no widget claims the click (the scope strip, the dividers) the
  // pattern editor takes it, or every key would find no active element. A
  // click on the menu bar (the top row) leaves the focus where it was.
  bool on_menu = row == 0;
  if (!activated) active_element_ = (on_menu && previous_active_element) ? previous_active_element : messagesShown()       ? std::static_pointer_cast<cellui::Widget>(messages_view_)
                                                                                                 : getView() == View::RACK ? std::static_pointer_cast<cellui::Widget>(effects_rack_)
                                                                                                                           : std::static_pointer_cast<cellui::Widget>(pattern_editor_);

  // Leaving the octave stepper mid-edit discards the half-typed value.
  if (octave_control_->isEditing() && active_element_.lock() != octave_control_) octave_control_->cancelEditing();
}

void InteractiveUI::handleResize() {
  // The screen and the root plane already have the new size; the terminal
  // reflowed, so the next frame redraws everything.
  refresh();
  // The plane kept its old cells and the new ones are blank: it holds nothing
  // but the window background (every widget has a plane of its own), so paint that.
  setFgColor(styles_.window_fg_color);
  setBgColor(styles_.window_bg_color);
  fill();
  clearLastRow();
  layout();
  if (auto modal = activeModal()) modal->relayout();
  // Deferred, not a direct renderComponents(true) call - see
  // force_next_render_'s own comment on InteractiveUI.h: this runs from
  // inside event handling, before the frame hook's own renderComponents()
  // call (the one that decides whether a frame is shown) - a direct call
  // here would draw everything correctly into the planes, then report
  // "nothing left to redraw" right back to that call, which would then skip
  // the frame and never actually show it.
  force_next_render_ = true;
}

bool
InteractiveUI::offerInput(const cellui::Input & input) {
  bool handled = false;
  if (input.getId() == Key::Motion)
    pointer_position_ = std::pair{input.getY(), input.getX()};
  cellui::Modifiers mods{input.hasShift(), input.hasCtrl(), input.hasAlt(), input.hasMeta()};
  bool plain_key = input.getId() != Key::Resize && !(mods.ctrl && input.getId() == 'l');

  // A modal dialog has everything but a resize: its own handlers take the
  // event from the dispatcher.
  if (activeModal() && plain_key) {
    dispatcher_.offer(input);
    force_next_render_ = true;
    return true;
  }

  // Every pointer event goes through the dispatcher first, whatever takes it
  // below: it keeps the held buttons and which widget the press went down on.
  bool pointer = input.getId() >= Key::Motion && input.getId() <= Key::Button11;
  bool pointer_taken = pointer && dispatcher_.offer(input) == cellui::Handled::yes;

  // A key goes to the dispatcher alone: the modal layers and the layers in
  // offerKeyLayers() are capture handlers on the root, ahead of the focused widget.
  if (!pointer && plain_key) {
    auto active = active_element_.lock();
    dispatcher_.setFocus(active == effects_rack_ ? effects_rack_->focusTarget() : active.get());
    bool taken = dispatcher_.offer(input) == cellui::Handled::yes;
    return taken || modalLayerOpen(input.getId(), mods);
  }

  // The pointer is the modal layers' too, through the same capture handlers.
  if (pointer && anyModalOpen()) return true;

  // A resize or the redraw key.
  if (input.getId() == Key::Resize) {
    handleResize();
  } else if (mods.ctrl && input.getId() == 'l') {
    refresh();
  }

  handled |= pointer_taken;

  return handled;
}

void
InteractiveUI::showStatus(const cellui::StyledLine & line) {
  if (status_line_) {
    status_line_->setMessage(line);
    if (eventLoop().depth() > 0) {
      redraw_requested_ = true;
      backend_.requestFrame();
    } else {
      render();
    }
  }
}

void
InteractiveUI::showInfoDialog(const std::string & title, const std::string & markdown) {
  redraw_requested_ = true;
  backend_.requestFrame();
  cellui::InfoModal dialog(*this, getPlane(), eventLoop(), title, markdown);
  dialog.showModal();
  force_next_render_ = true;
}

void InteractiveUI::showChoiceDialog(const std::string & title, std::vector<std::string> labels, int current,
                                     std::function<void(int)> on_choose) {
  if (labels.empty()) {
    setStatus(title + ": nothing to choose from");
    return;
  }
  int index;
  {
    redraw_requested_ = true;
    backend_.requestFrame();
    cellui::ChoiceModal dialog(*this, getPlane(), eventLoop(), title, std::move(labels), current);
    index = dialog.showModal();
  }
  force_next_render_ = true;
  // Called once the dialog is gone: it may report on the status line.
  if (index >= 0 && on_choose) on_choose(index);
}

void InteractiveUI::showSongSettings() {
  auto & song = getController().getSong();
  std::vector<cellui::FormField> fields;
  for (auto & spec : songsettings::fieldsFor(song)) {
    cellui::FormField field{spec.label, spec.checkbox ? cellui::FieldKind::CHECKBOX : spec.options.empty() ? cellui::FieldKind::TEXT : spec.wheel ? cellui::FieldKind::SPINNER : cellui::FieldKind::CHOICE, spec.initial, spec.hint};
    field.options = spec.options;
    fields.push_back(std::move(field));
  }
  bool accepted;
  std::vector<std::string> values;
  {
    redraw_requested_ = true;
    backend_.requestFrame();
    cellui::FormModal form(*this, getPlane(), eventLoop(), "Song settings", std::move(fields));
    form.setCheck(songsettings::check);
    // The key's names follow the tuning chosen in the form.
    auto key_names = songsettings::keyNames(song.getTuning());
    form.setSummary([&form, &key_names](const std::vector<std::string> & now) {
      if (auto names = songsettings::keyNamesFor(now); !names.empty() && names != key_names) {
        form.setOptions(songsettings::KEY, names);
        key_names = std::move(names);
      }
      return songsettings::summary(now);
    });
    accepted = form.showModal() == 0;
    values = form.texts();
  }
  force_next_render_ = true;
  // Applied once the dialog is gone: it reports on the status line.
  if (accepted) reply(songsettings::apply(song, values));
}

void InteractiveUI::showRoutings(int track_id) {
  setView(View::RACK);
  effects_rack_->showRoutings(track_id);
  active_element_ = effects_rack_;
  force_next_render_ = true;
}

void InteractiveUI::showEffectSettings(int effect_id) {
  auto & song = getController().getSong();
  auto effect = song.getMasterTrack().getChildByInternalId(effect_id);
  if (!effect) return;
  setView(View::RACK);
  effects_rack_->showEffect(EffectPlace::track(effect_id));
  active_element_ = effects_rack_;
  force_next_render_ = true;
}

void InteractiveUI::showDegreeGraph() {
  {
    DegreeGraphDialog dialog(*this, getPlane(), eventLoop(), charts_, getController());
    if (dialog.empty()) {
      reply(chords::hasChords(getController().getSong().getScale()) ? "The tuning holds none of the scale's chords" : "The scale has no chords: otonal, utonal and diamond have");
      return;
    }
    redraw_requested_ = true;
    backend_.requestFrame();
    dialog.showModal();
  }
  force_next_render_ = true;
}

void InteractiveUI::showContextMenu(const OpenContextMenu & request) {
  std::vector<cellui::PopupMenu::Item> items;
  int widest = 0;
  for (auto & item : request.items) {
    items.push_back({item.label, item.separator, item.enabled, item.command});
    // The menu sets an item's binding after its label, three cells apart.
    auto binding = item.separator ? std::string{} : app_.bindingFor(item.command);
    widest = std::max(widest, static_cast<int>(item.label.size()) + (binding.empty() ? 0 : 3 + static_cast<int>(binding.size())));
  }
  if (items.empty()) return;
  int chosen;
  {
    redraw_requested_ = true;
    backend_.requestFrame();
    cellui::PopupMenu menu(*this, getPlane(), eventLoop(), std::move(items));
    // The anchor is the menu's right edge: ask for it far enough right that its left edge is at the pointer.
    menu.setAnchor(request.row, request.col + widest + 3);
    chosen = menu.showModal();
  }
  force_next_render_ = true;
  backend_.requestFrame();
  // A named item has run as the menu closed; a local action runs now that it is gone, and may open a prompt or report on the status line.
  if (chosen < 0 || chosen >= static_cast<int>(request.items.size())) return;
  auto & chosen_item = request.items[static_cast<size_t>(chosen)];
  if (chosen_item.command.empty() && chosen_item.action) chosen_item.action();
}

// How the active widgets bind `command` on this display, the focused one first.
std::string InteractiveUI::bindingFor(const std::string & command) const {
  if (auto active = active_element_.lock()) {
    if (auto binding = active->bindingFor(command); !binding.empty()) return binding;
  }
  if (auto binding = pattern_editor_->bindingFor(command); !binding.empty()) return binding;
  if (auto binding = clip_grid_->bindingFor(command); !binding.empty()) return binding;
  return app_.keymap().bindingFor(command, keymapProfile());
}

void InteractiveUI::showCommandPalette() {
  // Opening it aborts a widget's own half-typed edit, like any prompt.
  pattern_editor_->cancelReaderEdit();
  clip_grid_->cancelReaderEdit();
  app_.openCommandPalette();
  force_next_render_ = true;
}

cellui::EventLoop &
InteractiveUI::eventLoop() {
  return backend_.eventLoop();
}

void InteractiveUI::handlePlaybackEvent(const PlaybackEvent & ev) {
  // Reconciled, not a plain setPlaybackInfo() - see Controller::
  // receivePlaybackSnapshot()'s own comment: this snapshot's own
  // edit-position fields can be stale relative to a more recent local
  // moveEditPosition()/setEditPosition() prediction.
  // The transport report first: a warning in the same snapshot must stay the last message.
  noteTransport(ev);
  getController().receivePlaybackSnapshot(ev.getBufferName(), ev.getInfo());

  // Every remaining reaction below (auto-record row-sweep, redraw) is only
  // meaningful for whichever buffer is currently being looked at/edited -
  // Player now pushes one snapshot per live buffer every block (see the
  // per-buffer editing/playback-state plan's Part B), and a snapshot for
  // some other buffer (e.g. one still playing in the background while a
  // different one is active) already landed in its own map slot above,
  // with nothing on screen that depends on it right now.
  if (ev.getBufferName() != getController().getCurrentSongName()) return;
  if (meter_buffer_ != ev.getBufferName()) {
    track_meter_intervals_.clear();
    meter_buffer_ = ev.getBufferName();
  }
  track_meter_intervals_.feed(ev.getInfo());

  // Must run right after receivePlaybackSnapshot() above, before any other event
  // (a pad press, a keystroke) that might read the just-updated row and
  // write a note there - a no-op outside an active realtime-recording
  // session, and cheap even then (only rows the playhead actually just
  // passed get touched). This ordering is what makes the whole-row-clear
  // feature race-free: by the time any note write can possibly see the
  // new row, the clear for it (if any) has already happened, all within
  // this same synchronous call - see LaunchpadManager::onRowAdvanced()'s
  // own comment for the full reasoning.
  if (launchpad_manager_) launchpad_manager_->onRowAdvanced(getController());
  if (pattern_editor_) pattern_editor_->onRowAdvanced(getController());

  // Each caller's own note-recording clips (Controller::
  // ensureNoteRecordingClip()) grow independently - see
  // extendRecordingClipsIfNeeded()'s own comment on why this needs no
  // gate. Each call's own held-track-ids argument scopes growth to a
  // track with a note actually held right now.
  if (pattern_editor_) getController().extendRecordingClipsIfNeeded(pattern_editor_->getAutoRecordClipIds(), pattern_editor_->getActiveNoteTrackIds());
  if (launchpad_manager_) getController().extendRecordingClipsIfNeeded(launchpad_manager_->getAutoRecordClipIds(), launchpad_manager_->getActiveNoteTrackIds());
  // A live mic take's own counterpart to the two calls above - see
  // extendRecordingSampleClipIfNeeded()'s own comment for why it needs no
  // clip_ids/held_track_ids of its own.
  getController().extendRecordingSampleClipIfNeeded();

  // Redraw only for a snapshot that shows something new: a block of idle
  // audio repeats the last one.
  auto signature = ev.getInfo().signature();
  if (g_ui_stats_on && signature != last_playback_signature_) {
    // Which part of the snapshot differs, for SYNTH_UI_STATS.
    auto parts = ev.getInfo().signatureParts();
    for (size_t i = 0; i < parts.size() && i < last_playback_parts_.size(); i++) {
      if (parts[i].second != last_playback_parts_[i]) statCount(std::string("changed:") + parts[i].first);
    }
    last_playback_parts_.clear();
    for (auto & part : parts) last_playback_parts_.push_back(part.second);
  }
  if (signature != last_playback_signature_) {
    last_playback_signature_ = signature;
    requestAutonomousFrame();
  }
}

// Shows the scopes empty and forgets what they held, so the next result
// redraws them whatever it equals.
void
InteractiveUI::blankScopes() {
  scopes_stale_ = false;
  meter_slot_.clear();
  meter_cell_slot_.clear();
  meter_sink_->reset();
  spectrum_slot_.clear();
  spectrum_cell_slot_.clear();
  spectrum_sink_->reset();
  heatmap_slot_.clear();
  heatmap_cell_slot_.clear();
  heatmap_sink_->reset();
  clearWaveform();
}

void InteractiveUI::updateMeterSlot() {
  if (!meter_sink_ || !meter_slot_.open()) return;
  const bool shown = level_on_screen_;
  // Only the display's geometry determines the transport, never the quality level.
  const bool pictures = meter_slot_.geometry().cell_width > 0;
  const bool allow = shown && pictures;
  const bool allow_cells = shown && !pictures && meter_cell_slot_.open();
  if (!allow) {
    // Effective visibility can already be false because the parent is hidden.
    // Disallow the slot itself to discard its picture.
    meter_slot_.setAllowed(false);
  } else if (!meter_slot_.allowed()) {
    meter_sink_->reset();
    meter_slot_.setAllowed(true);
  }
  if (!allow_cells) {
    meter_cell_slot_.setAllowed(false);
  } else if (!meter_cell_slot_.allowed()) {
    meter_sink_->reset();
    meter_cell_slot_.setAllowed(true);
  }
  meter_sink_->setLive(allow || allow_cells);
}

void InteractiveUI::clearSpectrum() {
  spectrum_slot_.clear();
  spectrum_cell_slot_.clear();
  spectrum_sink_->reset();
}

void InteractiveUI::clearHeatmap() {
  heatmap_slot_.clear();
  heatmap_cell_slot_.clear();
  heatmap_sink_->reset();
}

void InteractiveUI::clearWaveform() {
  waveform_slot_.clear();
  waveform_cell_slot_.clear();
  waveform_sink_->reset();
}

void InteractiveUI::updateScopeActivity(bool layout_changed) {
  if (!spectrum_sink_ || !heatmap_sink_ || !waveform_sink_) return;
  // A menu/dialog owns the pointer. A scope cannot become live through it.
  if (profile_.scopes == ScopeMode::HOVER && (anyModalOpen() || activeModal() || app_.commandPaletteOpen() || (menu_ && menu_->isOpen())))
    pointer_position_.reset();
  auto hovered = [&](const cellui::Widget & widget) {
    if (!pointer_position_) return false;
    auto [y, x] = *pointer_position_;
    auto [row, col] = widget.screenPosition();
    auto [rows, cols] = widget.getDim();
    return y >= row && y < row + rows && x >= col && x < col + cols;
  };
  bool spectrum = spectrum_on_screen_ && scopeRuns(profile_.scopes, hovered(*spectrum_panel_));
  bool heatmap = heatmap_on_screen_ && scopeRuns(profile_.scopes, hovered(*heatmap_panel_));
  bool waveform = waveform_on_screen_ && scopeRuns(profile_.scopes, hovered(*waveform_panel_));
  bool changed = spectrum != spectrum_live_ || heatmap != heatmap_live_ || waveform != waveform_live_;
  if (!changed && !layout_changed) return;
  spectrum_sink_->setUpdatePeriod(profile_.scope_period);
  heatmap_sink_->setUpdatePeriod(profile_.scope_period);
  waveform_sink_->setUpdatePeriod(profile_.scope_period);
  if (spectrum != spectrum_live_) {
    spectrum_sink_->setLive(false);
    spectrum_slot_.setAllowed(false);
    spectrum_cell_slot_.setAllowed(false);
    clearSpectrum();
  }
  if (heatmap != heatmap_live_) {
    heatmap_sink_->setLive(false);
    heatmap_slot_.setAllowed(false);
    heatmap_cell_slot_.setAllowed(false);
    clearHeatmap();
  }
  if (waveform != waveform_live_) {
    waveform_sink_->setLive(false);
    waveform_slot_.setAllowed(false);
    waveform_cell_slot_.setAllowed(false);
    clearWaveform();
  }
  spectrum_live_ = spectrum;
  heatmap_live_ = heatmap;
  waveform_live_ = waveform;
  updateSpectrumSlot();
  updateHeatmapSlot();
  updateWaveformSlot();
  spectrum_panel_->setPaused(!spectrum_live_);
  heatmap_panel_->setPaused(!heatmap_live_);
  waveform_panel_->setPaused(!waveform_live_);
  if (changed) force_next_render_ = true;
}

namespace {

// Lays a scope's two slots over its panel's content and allows the one this display uses while the scope is live: the
// picture slot where the display has pictures, else the cell slot.
template <class Sink>
void updateScopeSlots(ScopePanel & panel, cellui::ImageSlot & slot, cellui::CellSlot & cell_slot, Sink & sink, bool on_screen, bool live) {
  if (on_screen) {
    const auto [rows, cols] = panel.getDim();
    const int content_rows = std::max(0, rows - ScopePanel::kContentRow);
    slot.setRect(ScopePanel::kContentRow, 0, content_rows, cols);
    cell_slot.setRect(ScopePanel::kContentRow, 0, content_rows, cols);
  }
  sink.setLive(live);
  const bool pictures = slot.geometry().cell_width > 0;
  const bool picture_live = live && pictures, cell_live = live && !pictures && cell_slot.open();
  if (slot.allowed() != picture_live) slot.setAllowed(picture_live);
  if (cell_slot.allowed() != cell_live) cell_slot.setAllowed(cell_live);
}

} // namespace

void InteractiveUI::updateHeatmapSlot() {
  if (heatmap_sink_) updateScopeSlots(*heatmap_panel_, heatmap_slot_, heatmap_cell_slot_, *heatmap_sink_, heatmap_on_screen_, heatmap_live_);
}

void InteractiveUI::updateSpectrumSlot() {
  if (spectrum_sink_) updateScopeSlots(*spectrum_panel_, spectrum_slot_, spectrum_cell_slot_, *spectrum_sink_, spectrum_on_screen_, spectrum_live_);
}

void InteractiveUI::updateWaveformSlot() {
  if (waveform_sink_) updateScopeSlots(*waveform_panel_, waveform_slot_, waveform_cell_slot_, *waveform_sink_, waveform_on_screen_, waveform_live_);
}

// The scopes are drawn by the visualization thread through their slots (the sinks), so a result needs nothing here.

void InteractiveUI::handleMidiEvent(const MidiEvent & ev) {
  pattern_editor_->handleMidiEvent(ev);
}

int
InteractiveUI::launchpadEditStepSize() const {
  return pattern_editor_->getEditStepSize();
}

void
InteractiveUI::wireLaunchpad(LaunchpadManager & launchpad_manager) {
  // launchpad_manager_ itself is already set by UI::start() before this
  // hook runs.
  // "move-row-up"/"move-row-down" while in GridMode::LIVE move
  // ArrangementGrid's own bar cursor instead of scrolling a pad-grid row
  // window - see LaunchpadManager::live_move_bar_callback_'s own
  // comment for why.
  launchpad_manager.setLiveMoveBarCallback([this](int delta) { arrangement_grid_->moveCursorBar(delta); });
  // "pad-next-track"/"pad-prev-track" outside GridMode::LIVE move the one
  // shared cursor every connected Launchpad follows - see
  // LaunchpadManager::track_move_callback_'s own comment for why. Also
  // moves ClipGrid's own cursor, kept in step the same way it already
  // seeds from PatternEditor's cursor when Live View first opens
  // (setCursorTrackIndex()'s own comment) - a track change made on the
  // Launchpad has to be reflected there too, not just in PatternEditor,
  // regardless of which one currently has terminal focus. backend_ids
  // (the same track_ids getPlayableTrackIds() column order is keyed by)
  // isn't available here, but PatternEditor's own cursor is already an
  // index into that identical ordering, so no translation is needed.
  launchpad_manager.setTrackMoveCallback([this](int new_track_index) {
    pattern_editor_->setCursorTrack(new_track_index);
    auto playable = getController().getSong().getPlayableTrackIds();
    if (new_track_index >= 0 && new_track_index < static_cast<int>(playable.size())) clip_grid_->setCursorTrack(playable[static_cast<size_t>(new_track_index)]);
  });
  // A NOTES pad is entered in the pattern editor whichever widget has the keyboard (armed it writes; disarmed it only plays, chords completed).
  launchpad_manager.setEditorNoteInput([this](int note_value, int velocity, bool press, int pad_id, std::optional<std::size_t> ratio, bool root, chords::Register at) {
    if (press && (activeModal() || app_.commandPaletteOpen() || status_line_->isReaderActive())) return false;
    return pattern_editor_->padNoteInput(note_value, velocity, press, pad_id, ratio, root, at);
  });
  launchpad_manager.setEditorPadPressure([this](int pad_id, int velocity) { pattern_editor_->padPressure(pad_id, velocity); });
  // A launch that writes into the arrangement starts the transport the
  // way a Launchpad recording does, so disarming stops it again.
  getController().getClipPlayer().setAssignPlaybackStarter([this]() { launchpad_manager_->startAssignPlayback(getController()); });
  // Opening a clip for step editing on a Launchpad
  // (Controller::toggleDrumClipFocus()) - focusing it (Controller::setFocusedClip()) moves
  // the shared track cursor to it (so PatternEditor's/the Launchpad's own
  // fallback_track_index-following resolve there next), switches the
  // Launchpad that opened it to the step grid and starts it from a
  // known page and octave (LaunchpadManager::openStepView()); closing one
  // (a second press on the clip already open -
  // Controller::clearFocusedClip()) hands that device back to Live View
  // instead, rather than leaving it stuck showing a step grid with nothing
  // left focused to edit there.
  controller_connections_.push_back(getController().clip_selected.connect([this](int track_id, int clip_index) {
    auto & song = getController().getSong();
    auto root_ids = pattern_editor_->trackIds(song);
    auto root = std::find(root_ids.begin(), root_ids.end(), track_id);
    if (root != root_ids.end()) pattern_editor_->setCursorTrack(static_cast<int>(root - root_ids.begin()));
    clip_grid_->setCursorTrack(track_id);
    clip_grid_->setCursorClipIndex(clip_index);
  }));
  controller_connections_.push_back(getController().drum_edit_requested.connect([this](int track_id, bool opened) {
    if (opened) {
      auto & song = getController().getSong();
      auto track_ids = pattern_editor_->trackIds(song);
      auto it = std::find(track_ids.begin(), track_ids.end(), track_id);
      if (it != track_ids.end()) pattern_editor_->setCursorTrack(static_cast<int>(it - track_ids.begin()));
      launchpad_manager_->openStepView();
      // Meant to be heard in isolation - stops the transport if it
      // happens to be running (the focused-clip audition below only ever
      // engages while stopped anyway - LaunchpadManager::refresh()'s own
      // audition_active) and releases whatever any other track's own
      // Live-View-triggered clip was still sounding, rather than
      // layering the drum edit preview under either one.
      if (getController().getPlaybackInfo().isPlaying()) getController().togglePlaying();
      getController().getClipPlayer().silenceAll();
    } else {
      launchpad_manager_->closeStepView();
    }
  }));
}

void
InteractiveUI::startUI(AudioAPI &, MidiInput & midi, LaunchpadIO & launchpad_io) {
#ifndef _WIN32
  int out_pipe[2];

  if (pipe(out_pipe) != 0) { // make a pipe
    exit(1);
  }

  // stderr always gets redirected into the pipe below (so it can be shown
  // on the status line) - but if the caller already redirected it
  // themselves (2> some.log, or piped into another process), that
  // destination is the one place a person can actually go read a full,
  // unbounded, post-mortem log after the fact; the status line only ever
  // shows the latest single line, and only while the UI is still up. Save
  // a duplicate of it here, before it's overwritten, so every future write
  // to fd 2 can still reach it too (see the out_pipe-draining branch
  // below) - a real terminal (isatty true, ordinary interactive use, no
  // redirection) has no such separate destination to preserve, so nothing
  // is duplicated there while the UI is up.
  const bool mirror_stderr = !isatty(STDERR_FILENO);
  const int real_stderr_fd = dup(STDERR_FILENO);

  dup2(out_pipe[1], STDERR_FILENO); // redirect stderr to the pipe
  close(out_pipe[1]);
#endif

  // The application's loop reads the display; these are the program's own
  // sources, in the order the loop handles them after the display's.
  WaitSet waits;
  auto stderr_group = waits.group();
  auto midi_group = waits.group();
  auto launchpad_group = waits.group();

#ifdef _WIN32
  StderrCapture stderr_capture;
  if (stderr_capture.active()) waits.add(stderr_group, stderr_capture.notifier());
#else
  waits.addFd(stderr_group, out_pipe[0]);
#endif
  midi.addTo(waits, midi_group);
  launchpad_io.addTo(waits, launchpad_group);

  applyProfile(); // policy pinned before the widgets existed
  tickControls();
  renderComponents(true);

  // The turn itself (hooks and pacing) is installed by initialize(); a source here
  // only marks it as woken by the program's own input.
  string waiting_stderr;
  auto & loop = backend_.eventLoop();
  std::vector<cellui::Connection> sources;
  auto add_source = [&](WaitSet::Group group, cellui::EventLoop::Handler handler) {
    sources.push_back(addWaitGroup(loop, waits, group, std::move(handler)));
  };
  add_source(stderr_group, [&] {
    statCount("fd" + std::to_string(stderr_group));
    turn_->other_wake = true;
#ifdef _WIN32
    // Already mirrored to the caller's stderr by the capture.
    waiting_stderr += stderr_capture.take();
#else
    char buffer[4096];
    int r = read(out_pipe[0], buffer, 4096);
    if (mirror_stderr && real_stderr_fd >= 0 && r > 0) {
      // Raw bytes, not the line-split/status-line text below - this
      // is a faithful mirror of what stderr would have received
      // without the redirect above, not a reformatted copy. Loops to
      // cover a partial write (a real possibility for a pipe/socket
      // destination); best-effort otherwise - a write() failure here
      // (e.g. the destination process on the other end of a pipe
      // already exited) must never take the whole UI down with it.
      int written = 0;
      while (written < r) {
        auto n = write(real_stderr_fd, buffer + written, static_cast<size_t>(r - written));
        if (n <= 0) break;
        written += static_cast<int>(n);
      }
    }
    waiting_stderr += string(buffer, static_cast<size_t>(r));
#endif
    while (1) {
      auto pos = waiting_stderr.find('\n');
      if (pos != string::npos) {
        setStatus(waiting_stderr.substr(0, pos));
        waiting_stderr.erase(0, pos + 1);
      } else {
        break;
      }
    }
  });
  add_source(midi_group, [&] {
    statCount("fd" + std::to_string(midi_group));
    turn_->other_wake = true;
    auto evs = midi.readEvents();
    // setStatus("got midi events: " + to_string(evs.size()));

    for (auto & ev : evs) deliver(ev);
  });
  add_source(launchpad_group, [&] {
    statCount("fd" + std::to_string(launchpad_group));
    turn_->other_wake = true;
    auto evs = launchpad_io.pollEvents();

    for (auto & ev : evs) deliver(ev);
  });

  if (!shouldClose()) exit_status_ = app_.run();

#ifndef _WIN32
  // Give stderr back. What the loop had no turn left to read goes to a redirected stderr as before, and
  // to a terminal when the display failed: that is the reason the program ends, and no status line shows it.
  if (real_stderr_fd >= 0) {
    fflush(stderr);
    dup2(real_stderr_fd, STDERR_FILENO);
    close(real_stderr_fd);
    fcntl(out_pipe[0], F_SETFL, fcntl(out_pipe[0], F_GETFL) | O_NONBLOCK);
    char buffer[4096];
    for (ssize_t n; (n = read(out_pipe[0], buffer, sizeof buffer)) > 0;) {
      if (mirror_stderr || exit_status_ != 0) fwrite(buffer, 1, static_cast<size_t>(n), stderr);
    }
  }
#endif
}

// One turn of the application's loop, whoever drives it (run(), step(), settle()):
// the control clock, the frame logic and the idle probe.
void InteractiveUI::installTurnHooks() {
  // Only the backend decides when autonomous and input-driven frames run.
  // Request another opportunity while a visual animation is still active.
  using Clock = std::chrono::steady_clock;
  turn_ = std::make_unique<Turn>();
  // The control clock is independent of the screen. The idle probe checks
  // for unannounced state changes, but never forces a presentation.
  static constexpr auto kControlInterval = std::chrono::milliseconds(20);
  auto controlInterval = [this]() {
    // The chord players have 6 ms arpeggio steps. An active musical
    // timer needs a tighter bound than ordinary control bookkeeping.
    return musicalTimersActive() ? std::chrono::milliseconds(5) : kControlInterval;
  };
  static constexpr auto kIdleProbeInterval = std::chrono::milliseconds(100);

  // SYNTH_UI_STATS=<file>: once a second, what woke the UI thread and what it
  // drew, to find where idle CPU goes.
  const char * stats_path = getenv("SYNTH_UI_STATS");
  g_ui_stats_on = stats_path != nullptr;
  turn_->stats_since = Clock::now();
  clock_gettime(CLOCK_THREAD_CPUTIME_ID, &turn_->stats_cpu_since);
  if (stats_path) turn_->stats_thread_ticks = threadCpuTicks();

  // When the display lets a frame start: draws what changed, and shows the
  // frame only when something did.
  app_.setFrameHook([this, stats_path]() {
    turn_->last_frame = Clock::now();
    auto t2 = std::chrono::steady_clock::now();
    bool components = renderComponents();
    if (stats_path) g_ui_stats["us:renderComponents"] += static_cast<int>(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t2).count());
    statCount("frame");
    if (components) statCount("frame:components-asked-redraw");
    // Drawing the components can ask as well.
    bool render_pending = components || redraw_requested_ || audio_redraw_requested_;
    redraw_requested_ = audio_redraw_requested_ = false;
    // The meter's picture published since the last frame.
    render_pending |= scopePictureFresh();
    if (animating()) app_.requestAutonomousFrame();
    if (!render_pending) return false;
    statCount("present");
    return true;
  });

  app_.setBeforeTurn([this, stats_path]() -> int {
    input_arrived_ = false;
    turn_->other_wake = false;
    if (stats_path && std::chrono::steady_clock::now() - turn_->stats_since >= std::chrono::seconds(1)) {
      timespec cpu_now{};
      clock_gettime(CLOCK_THREAD_CPUTIME_ID, &cpu_now);
      g_ui_stats["cpu_us"] = static_cast<int>((cpu_now.tv_sec - turn_->stats_cpu_since.tv_sec) * 1000000L + (cpu_now.tv_nsec - turn_->stats_cpu_since.tv_nsec) / 1000L);
      turn_->stats_cpu_since = cpu_now;
#ifndef _WIN32
      // Every thread's share of a CPU over the second, in percent.
      auto thread_ticks = threadCpuTicks();
      for (auto & [name, t] : thread_ticks) {
        auto it = turn_->stats_thread_ticks.find(name);
        if (it != turn_->stats_thread_ticks.end()) g_ui_stats["cpu%:" + name] = static_cast<int>(100 * (t - it->second) / std::max(1L, sysconf(_SC_CLK_TCK)));
      }
      turn_->stats_thread_ticks = std::move(thread_ticks);
#endif
      if (FILE * f = fopen(stats_path, "a")) {
        for (auto & [what, n] : g_ui_stats) fprintf(f, "%s=%d ", what.c_str(), n);
        fputs("\n", f);
        fclose(f);
      }
      g_ui_stats.clear();
      turn_->stats_since = std::chrono::steady_clock::now();
    }

    // Wake for musical/control deadlines even if no frame can be shown.
    auto wait = std::chrono::ceil<std::chrono::milliseconds>(turn_->next_controls - Clock::now());
    return static_cast<int>(std::clamp(wait, std::chrono::milliseconds(0), kControlInterval).count());
  });

  app_.setAfterTurn([this, controlInterval](bool woken) {
    if (shouldClose()) {
      app_.quit();
      return;
    }
    // The display's input (the application's own source, or a held key it
    // settled when its grace ran out).
    if (input_arrived_) {
      statCount("input");
      turn_->other_wake = true;
      woken = true;
    }
    statCount(woken ? "wake" : "timeout");

    auto now = Clock::now();
    if (turn_->other_wake || now >= turn_->next_controls) {
      tickControls();
      turn_->next_controls = Clock::now() + controlInterval();
    }
    if (turn_->other_wake) {
      // MIDI/Launchpad/stderr changes are just as urgent as display input.
      backend_.requestFrame();
    } else if (woken && now - turn_->last_frame >= kIdleProbeInterval) {
      // Only a probe: the frame hook may find nothing to show. The backend
      // coalesces it with any pending producer work and enforces cadence.
      app_.requestAutonomousFrame();
    }
  });
}

bool InteractiveUI::musicalTimersActive() const {
  return getController().chordPlayer().active() || pattern_editor_->timedControlActive();
}
