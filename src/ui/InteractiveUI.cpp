#include "SongSettings.h"
#include "ContextMenu.h"
#include <cellui/PopupMenu.h>
#include <cellui/FormModal.h>
#include "InteractiveUI.h"

#include "../playback/InputEvent.h"
#include "../Controller.h"
#include "PerformanceProfile.h"
#include <cellui/UIMenu.h>
#include "CommandDescriptions.h"
#include <cellui/HeatmapChart.h>
#include "InfoLine.h"
#include "TransportButton.h"
#include <cellui/StatusLine.h>
#include "PatternEditor.h"
#include "ArrangementGrid.h"
#include "ClipGrid.h"
#include "ChannelMeter.h"
#include "SpectrumCurve.h"
#include <cellui/LineChart.h>
#include "OutlineView.h"
#include "MessagesView.h"
#include "NoteText.h"
#include <cellui/Spinner.h>
#include <cellui/InlineEditor.h>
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
#include "../playback/VisualizationResultEvent.h"
#include "../playback/VisualizationThread.h"
#include "../bus/BusEffectRegistry.h"

#include <cstdio>
#include <ctime>
#include <cstdlib>
#include <clocale>
#include <cassert>
#ifndef _WIN32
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

static inline long long now() {
  struct timeval tv;
  int r = gettimeofday(&tv, 0);
  if (r == 0) {
    return (long long)1000 * tv.tv_sec + tv.tv_usec / 1000;
  } else {
    return 0;
  }
}

// One declarative source for every section/item, rather than hand-written
// item arrays plus a separately-maintained desc->command map - adding an
// item is one line here, not several coordinated edits. `label == nullptr`
// is a separator (MenuBar draws it as a divider); `binding` is the
// human-readable keybinding shown right-aligned against the item box's
// widest label, e.g. "Save    C-x C-s" - an item has no shortcut of its own
// (one would render as a single bare
// character with no modifier indication, misleading for anything but a
// plain unmodified key, which is nearly nothing real this app binds).
// Section headers keep real single-letter Alt+<mnemonic> shortcuts - a
// bare Alt+letter has no such ambiguity.
struct MenuItemSpec {
  const char * label;    // nullptr = separator
  const char * binding;  // human-readable keybinding shown next to label; "" = none
  const char * command;  // name passed to Controller::sendCommand() on activation
  // Shown instead of `binding` on a display using the desktop keymap; nullptr = the same, "" = none.
  const char * desktop_binding = nullptr;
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
                        {"Open...", "C-x C-f", "find-file", "Ctrl+O"},
                        {"Save", "C-x C-s", "save-buffer", "Ctrl+S"},
                        {"Save As...", "C-x C-w", "save-buffer-as", "Ctrl+Shift+S"},
                        {nullptr, nullptr, nullptr},
                        {"Quit", "C-x C-c", "save-buffers-kill-terminal", "Ctrl+Q"},
                    }},
      {"Edit", 'e', {
                        {"Undo", "C-x u", "undo", "Ctrl+Z"},
                        {"Redo", "C-M-_", "undo-redo", "Ctrl+Shift+Z"},
                        {nullptr, nullptr, nullptr},
                        {"Select All", "C-x h", "mark-whole-buffer", "Ctrl+A"},
                        {"Set Mark", "C-SPC", "set-mark", "Shift+Arrows"},
                        {"Cut", "C-w", "kill-region", "Ctrl+X"},
                        {"Copy", "M-w", "kill-ring-save", "Ctrl+C"},
                        {"Paste", "C-y", "yank", "Ctrl+V"},
                        {"Cancel", "C-g", "keyboard-quit", "Esc"},
                        {nullptr, nullptr, nullptr},
                        {"Transpose Up", "C-S-Up", "transpose-region-up", "Ctrl+Shift+Up"},
                        {"Transpose Down", "C-S-Down", "transpose-region-down", "Ctrl+Shift+Down"},
                        {"Humanize", "", "humanize-region"},
                        {nullptr, nullptr, nullptr},
                        {"Apply Just Intonation", "", "apply-just-intonation-region"},
                        {"Clear Tuning Corrections", "", "clear-tuning-correction-region"},
                    }},
      {"Track", 't', {
                         {"Add Instrument Track", "C-c T", "add-instrument-track", "Ctrl+Shift+T"},
                         {"Add Percussion Track", "C-c d", "add-percussion-track", "Ctrl+Shift+D"},
                         {"Add Sample Track", "C-c t", "add-sample-track", "Ctrl+T"},
                         {"Add Group Track", "C-c g", "add-group-track", "Ctrl+G"},
                         {"Rename Track...", "C-c r", "rename-track", "Ctrl+R"},
                         {"Delete Track", "", "delete-track"},
                         {nullptr, nullptr, nullptr},
                         {nullptr, nullptr, nullptr},
                         {"Toggle Mute", "\\", "toggle-mute"},
                         {"Toggle Solo", "C-\\", "toggle-solo", "Ctrl+\\"},
                         {"Cycle Monitor (Auto/In/Off)", "", "cycle-monitor"},
                         {nullptr, nullptr, nullptr},
                         {"Add Note Column", "", "add-note-column"},
                         {"Remove Note Column", "", "remove-note-column"},
                     }},
      // Clip playback and clip content. Launching is quantized to the bar,
      // like a Launchpad Live-View pad.
      {"Clip", 'c', {
                        {"Launch Clip", "", "launch-clip"},
                        {"Launch Scene", "", "launch-scene"},
                        {"Stop Track Clips", "", "stop-track-clips", "Ctrl+Enter"},
                        {"Stop All Clips", "", "stop-all-clips"},
                        {"Back to Arrangement", "F10", "back-to-arrangement"},
                        {"Track Back to Arrangement", "", "track-back-to-arrangement"},
                        {nullptr, nullptr, nullptr},
                        {"New Clip from Selection", "", "copy-to-clip"},
                        {"Merge Clip to Background", "C-x m", "merge-clip-to-background", ""},
                        {nullptr, nullptr, nullptr},
                        {"Copy Clip", "M-w", "kill-ring-save", "Ctrl+C"},
                        {"Cut Clip", "C-w", "kill-region", "Ctrl+X"},
                        {"Paste Clip", "C-y", "yank", "Ctrl+V"},
                        {"Insert Scene", "", "insert-scene", "Ctrl+I"},
                        {"Duplicate", "", "duplicate", "Ctrl+D"},
                        {"Capture MIDI", "", "capture-midi", "Ctrl+Shift+C"},
                        {"Quantize Clip", "", "quantize-clip", "Ctrl+U"},
                        {"Set Clip Length...", "", "set-clip-length"},
                        {"Double Clip Length", "", "double-clip-length", "Ctrl+Up"},
                        {"Halve Clip Length", "", "halve-clip-length", "Ctrl+Down"},
                        {"Toggle Stop Button", "", "toggle-stop-button", "Ctrl+E"},
                        {"Rename Clip...", "", "rename-clip"},
                    }},
      // Song-wide settings.
      {"Song", 's', {
                        {"Song Settings...", "", "song-settings"},
                        {"Toggle Binaural Mixer", "", "toggle-mixer-type"},
                        {"Toggle Limiter", "", "toggle-limiter"},
                        {nullptr, nullptr, nullptr},
                        {"Set Signature Change...", "", "set-signature-change"},
                        {"Set Tempo Change...", "", "set-tempo-change"},
                        {"Clear Changes", "", "clear-arrangement-changes"},
                        {nullptr, nullptr, nullptr},
                        {"Set Bus Effect A...", "", "set-bus-effect-a"},
                        {"Set Bus Effect B...", "", "set-bus-effect-b"},
                    }},
      // How the active song is shown (UI::View) - not a buffer of its own.
      {"View", 'v', {
                        {"Arrangement View", "", "arrangement-view"},
                        {"Live View", "", "live-view"},
                        {"Toggle Arrangement/Live", "TAB", "toggle-view"},
                        {nullptr, nullptr, nullptr},
                        {"Outline", "", "outline-view"},
                        {"Toggle Outline", "", "toggle-outline"},
                        {"Toggle Scopes", "", "toggle-scopes"},
                        {nullptr, nullptr, nullptr},
                        {"Fullscreen", "F11", "toggle-fullscreen"},
                    }},
      // Machine-wide, not per song - the choice is remembered across runs.
      {"Devices", 'd', {
                           {"Select Audio Input...", "", "select-capture-device"},
                           {"Select Audio Output...", "", "select-playback-device"},
                           {"Select MIDI Input...", "", "select-midi-input"},
                       }},
  };

  // Emacs-style Buffers menu: every open buffer's name (already display-
  // formatted - basename plus an active-buffer marker, each item's own
  // command already a specific "switch-to-buffer:<full name>" - by
  // rebuild() below; see its own comment for why the label can't just be
  // the command name with a prefix stripped), then the real
  // buffer-management commands. "New" has no separate entry here - see
  // select-named-buffer's own comment in UI.cpp for why.
  buffer_items.push_back({ nullptr, nullptr, nullptr });
  buffer_items.push_back({ "Kill Buffer", "C-x k", "kill-buffer", "" });
  buffer_items.push_back({ "Next Buffer", "C-x Right", "next-buffer", "" });
  buffer_items.push_back({ "Previous Buffer", "C-x Left", "previous-buffer", "" });
  buffer_items.push_back({ "Select Named Buffer...", "C-x b", "select-named-buffer", "" });
  spec.push_back({ "Buffers", 'b', std::move(buffer_items) });
  spec.push_back({ "Help", 'h', {
      { "About", "", "about" },
    } });

  return spec;
}

// The menu bar: menuSpec()'s sections on a MenuBar in a plane of its own
// over the whole screen. A menu item has only display text, so this maps an
// activated item to its command.
class TerminalMenu : public cellui::UIMenu {
 public:
  TerminalMenu(cellui::Plane & parent, vector<string> buffer_names, vector<string> buffer_display_names, string active_buffer_name)
      : parent_(parent), plane_(parent.createChild()), bar_(*plane_), buffer_names_(std::move(buffer_names)), buffer_display_names_(std::move(buffer_display_names)), active_buffer_name_(std::move(active_buffer_name)) {
    // The plane spans the tallest section; below the bar and an open
    // section the screen shows through.
    plane_->makeTransparent();
    rebuild();
  }

  void applyStyles(const cellui::StyleProvider & styles) override {
    cellui::MenuBar::Colors colors;
    colors.header_fg = styles.menu_fg_color;
    colors.header_bg = styles.menu_bg_color;
    colors.section_fg = styles.menu_section_fg_color;
    colors.section_bg = styles.menu_section_bg_color;
    colors.selected_fg = styles.highlight_fg_color;
    colors.selected_bg = styles.highlight_bg_color;
    bar_.setColors(colors);
    bar_.draw();
  }

  void refreshBuffers(const vector<string> & buffer_names, const vector<string> & buffer_display_names,
		       const string & active_buffer_name) override {
    buffer_names_ = buffer_names;
    buffer_display_names_ = buffer_display_names;
    active_buffer_name_ = active_buffer_name;
    rebuild();
  }

  bool mouseUp(int screen_y, int screen_x) override { return took(bar_.mouseUp(screen_y, screen_x)); }
  bool keyDown(const cellui::KeyDown & e) override { return took(bar_.keyDown(e)); }
  bool wheel(bool up) override { return took(bar_.wheel(up)); }

  // Notes what an event the bar took activated.
  bool took(bool taken) {
    if (!taken) return false;
    if (auto activated = bar_.takeActivated()) {
      activated_command_ = commands_[static_cast<size_t>(activated->first)][static_cast<size_t>(activated->second)];
    }
    return true;
  }

  std::string takeActivatedCommand() override {
    string c = std::move(activated_command_);
    activated_command_.clear();
    return c;
  }

  // Also follows the screen's width, which a resize changes.
  void raiseToTop() override {
    if (parent_.getDim().second != cols_) {
      cols_ = parent_.getDim().second;
      bar_.layout(cols_);
    }
    plane_->moveToTop();
  }

  bool isOpen() const override { return bar_.isOpen(); }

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
      buffer_items.push_back({ display_labels[i].c_str(), "", commands[i].c_str() });
    }
    auto spec = menuSpec(std::move(buffer_items));

    // An item's binding is shown against the panel's right edge (MenuBar::Item::shortcut).
    vector<cellui::MenuBar::Section> sections;
    commands_.clear();
    bool desktop = parent_.keymapProfile() == cellui::KeymapProfile::DESKTOP;
    for (auto & section : spec) {
      cellui::MenuBar::Section out;
      out.name = section.name;
      out.mnemonic = static_cast<unsigned char>(section.mnemonic);
      vector<string> section_commands;
      for (auto & item : section.items) {
        cellui::MenuBar::Item entry;
        if (!item.label) {
          entry.separator = true;
          section_commands.emplace_back();
        } else {
          entry.label = item.label;
          const char * binding = desktop && item.desktop_binding ? item.desktop_binding : item.binding;
          if (binding) entry.shortcut = binding;
          section_commands.emplace_back(item.command ? item.command : "");
        }
        out.items.push_back(std::move(entry));
      }
      sections.push_back(std::move(out));
      commands_.push_back(std::move(section_commands));
    }
    bar_.setSections(std::move(sections));
    cols_ = parent_.getDim().second;
    bar_.layout(cols_);
  }

  cellui::Plane & parent_;
  unique_ptr<cellui::Plane> plane_;
  cellui::MenuBar bar_;
  int cols_ = 0;
  vector<string> buffer_names_;
  vector<string> buffer_display_names_;
  string active_buffer_name_;
  vector<vector<string>> commands_;  // by section, then item
  string activated_command_;
};

class ClipLengthStrip : public UIElement {
 public:
  explicit ClipLengthStrip(cellui::Plane & parent) : UIElement(parent) {}

  bool render(const StyleProvider & styles, bool refresh, const std::string & identity,
              const std::string & duration, int length) {
    auto cols = getDim().second;
    std::string label = identity.empty() ? "" : Utf8::truncateToWidth(identity, std::max(0, cols - 25));
    if (!label.empty()) label += "  ";
    field_col_ = length > 0 ? Utf8::displayWidth(label) + 8 : -1;
    auto digits = std::to_string(length);
    if (editor_.isOpen()) digits = Utf8::padToWidth(digits, kDigits);
    auto text = length > 0 ? label + fmt::format("Length [{}] rows ({})", digits, duration) : "";
    bool editor_redraw = editor_.consumeRedrawRequest();
    if (!refresh && !editor_redraw && text == last_text_) return false;
    last_text_ = std::move(text);
    setFgColor(styles.info_line_fg_color);
    setBgColor(styles.info_line_bg_color);
    putstr(0, 0, Utf8::padToWidth(Utf8::truncateToWidth(last_text_, cols), cols));
    editor_.paintBackdrop();
    return true;
  }

  void setShown(bool shown) {
    shown_ = shown;
    setVisible(shown);
  }
  bool isShown() const { return shown_; }

  bool hitsField(int col) const {
    return field_col_ >= 0 && col >= field_col_ - 1 &&
           col <= field_col_ + kDigits && col < getDim().second;
  }

  bool edit(int length, std::function<void(std::string)> commit) {
    int width = getDim().second - field_col_;
    if (!isShown() || field_col_ < 0 || width < kDigits) return false;
    cellui::InlineEditor::Field field;
    field.col = field_col_;
    field.width = kDigits;
    field.initial_text = std::to_string(length);
    field.replace_on_type = true;
    field.text_color = synthStyles().info_line_fg_color;
    field.backdrop = synthStyles().info_line_bg_color;
    return editor_.open(field, std::move(commit));
  }

  bool isEditing() const { return editor_.isOpen(); }
  bool key(const cellui::KeyDown & e) { return editor_.key(e); }
  void cancel() { editor_.cancel(); }

 private:
  static constexpr int kDigits = 5; // Song::kMaxArrangementRows
  bool shown_ = false;
  int field_col_ = -1;
  std::string last_text_;
  cellui::InlineEditor editor_{getPlane()};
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
    } else if (clip_length_strip_ && clip_length_strip_->isEditing()) {
      offerInput(escape);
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
}

void
InteractiveUI::initialize(std::shared_ptr<Controller> & controller) {
  // A change of the link's class shows in the info line, so a frame is wanted.
  backend_.setLinkHandler([this](const cellui::LinkStatus & status) {
    applyProfile(status.cls);
    backend_.requestFrame();
  });
  applyProfile(backend_.linkStatus().cls);
  // The root plane is the application's; this widget draws on a plane of its own over all of it.
  root_plane_.setAppContext(controller);
  setPlane(root_plane_.createChild());
  resize(app_.rows(), app_.cols());
  app_.setInputHook([this](const cellui::Input & input) {
    input_arrived_ = true;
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
  app_.commands().define("command-palette", [this] { showCommandPalette(); });
  commands_.define("toggle-fullscreen", [this]() {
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
    if (meter_rows_ > 0) meter_slot_.setRect(meter_row_, meter_col_, meter_rows_, meter_cols_);  // the cell's size in pixels may differ
    updateMeterSlot();
    updateSpectrumSlot();
    updateHeatmapSlot();
  }));
  display_connections_.push_back(app_.focus_changed.connect([this](bool) { force_next_render_ = true; }));
  display_connections_.push_back(app_.closed.connect([this] { close_ui_ = true; }));

  setFgColor(styles_.window_fg_color);
  setBgColor(styles_.window_bg_color);
  fill();

  {
    auto buffer_names = controller->getBufferNames();
    vector<string> buffer_display_names;
    buffer_display_names.reserve(buffer_names.size());
    for (auto & name : buffer_names) buffer_display_names.push_back(controller->getBufferDisplayName(name));
    menu_ = make_shared<TerminalMenu>(getPlane(), buffer_names, std::move(buffer_display_names), controller->getCurrentSongName());
    menu_->applyStyles(styles_);
  }

  chart_ = std::make_shared<cellui::LineChart>(getPlane(), charts_);
  volume_meter_ = std::make_shared<ChannelMeter>(getPlane(), charts_);
  meter_slot_ = cellui::ImageSlot(getPlane(), 0, 0, kScopeHeight, static_cast<int>(ChannelMeter::kMaxChannels / 2), app_.frameRequester());
  // A dialog's blurred backdrop over the picture would be remade for every new one: the picture stays while it is up.
  meter_slot_.setPauseUnderBackdrop(true);
  meter_sink_ = std::make_shared<MeterSlotSink>(meter_slot_.writer());
  spectrum_slot_ = cellui::ImageSlot(getPlane(), 0, 0, kScopeHeight, 1, app_.frameRequester());
  spectrum_slot_.setPauseUnderBackdrop(true);
  spectrum_sink_ = std::make_shared<SpectrumSlotSink>(spectrum_slot_.writer());
  heatmap_slot_ = cellui::ImageSlot(getPlane(), 0, 0, kScopeHeight, 1, app_.frameRequester());
  heatmap_slot_.setPauseUnderBackdrop(true);
  heatmap_sink_ = std::make_shared<HeatmapSlotSink>(heatmap_slot_.writer());
  heatmap_ = charts_.heatmap(getPlane(), DiracAnalyzer::kAzimuthBins, DiracAnalyzer::kElevationBins);

  // The scopes' title bars: labels of their own, so a resize redraws them.
  auto make_title = [this](const char * text) {
    auto title = std::make_shared<cellui::Label>(getPlane());
    title->setColors(&cellui::StyleProvider::window_accent_fg_color, &cellui::StyleProvider::heading_bg_color);
    title->setText(std::string(" ") + text);
    title->setVisible(false);
    return title;
  };
  spectrum_title_ = make_title("Spectrum");
  heatmap_title_ = make_title("DirAC");
  level_title_ = make_title("Level");

  // The heatmap's axis extremes, written over the grid: elevation at the top
  // and bottom edges, azimuth at the left and right edges.
  heatmap_->setLabels({
      {0.5f, 1.0f, "+90", 0.5f, 1.0f},
      {0.5f, 0.0f, "-90", 0.5f, 0.0f},
      {0.0f, 0.5f, "-180", 0.0f, 0.5f},
      {1.0f, 0.5f, "+180", 1.0f, 0.5f},
  });

  initializeWidgets();

  // Live View by default (the --view option); setView() lays out and
  // moves focus to the view's own widget itself.
  if (initial_view_ == View::LIVE) setView(View::LIVE);
  else layout();

  render();
}

// Every other widget was created after menu_, and layout() can raise a
// widget above its header row, so it is raised before every frame (its open
// section floats at the overlay elevation over everything but a modal
// dialog).
void InteractiveUI::raiseOverlays() {
  menu_->raiseToTop();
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

void InteractiveUI::setLinkPin(std::optional<cellui::LinkClass> pin) {
  backend_.setLinkPin(pin);
}

void
InteractiveUI::step() {
  readInput();
  renderComponents();
  render();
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
  user_reduced_motion_ = reduced;
  const bool changed = styles_.reduced_motion != (user_reduced_motion_ || profile_.reduced_motion);
  styles_.reduced_motion = user_reduced_motion_ || profile_.reduced_motion;
  if (changed) app_.stylesChanged();
  force_next_render_ = true;
}

// What the link allows: the user's choice of reduced motion stays on whatever the link.
void InteractiveUI::applyProfile(cellui::LinkClass cls) {
  auto previous = profile_;
  profile_ = profileFor(cls);
  auto now = std::chrono::steady_clock::now();
  if (previous.scopes && !profile_.scopes) scopes_off_since_ = now, scopes_cleared_ = false;
  if (previous.meter && !profile_.meter) meter_off_since_ = now, meter_cleared_ = false;
  updateMeterSlot();
  updateSpectrumSlot();
  updateHeatmapSlot();
  backend_.setPointerDetail(profile_.hover, profile_.pointer_shapes);
  if (pattern_editor_) pattern_editor_->setPageScroll(profile_.page_scroll);
  if (arrangement_grid_) arrangement_grid_->setPageScroll(profile_.page_scroll);
  bool reduced = user_reduced_motion_ || profile_.reduced_motion;
  if (reduced == styles_.reduced_motion) return;
  styles_.reduced_motion = reduced;
  app_.stylesChanged();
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
  clip_length_strip_ = make_shared<ClipLengthStrip>(getPlane());
  outline_view_ = make_shared<OutlineView>(getPlane());
  outline_view_->setChooser([this](const std::string & title, std::vector<std::pair<std::string, int>> entries, int current, std::function<void(const int &)> on_choose) {
    choose<int>(title, std::move(entries), current, std::move(on_choose));
  });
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
    clip_length_strip_->cancel();
  });
  // The info bar's own colors - this widget sits inline in that bar (see
  // layout()), and must blend into it.
  octave_control_ = make_shared<cellui::Spinner>(getPlane(), cellui::Spinner::Form::COMPACT, "", constants::MIN_OCTAVE, constants::MAX_OCTAVE, [this] { return getController().getGlobalOctave(); }, [this](int v) { getController().setGlobalOctave(v); }, styles_.info_line_bg_color, styles_.info_line_fg_color);

  // Children of this root, so the dispatcher's hit test finds them and
  // events posted to the root reach them.
  for (cellui::Widget * widget : std::initializer_list<cellui::Widget *>{pattern_editor_.get(), arrangement_grid_.get(), clip_grid_.get(),
                                                                         outline_view_.get(), messages_view_.get(), info_line_.get(), status_line_.get(),
                                                                         octave_control_.get(), clip_length_strip_.get()}) {
    widget->attach(*this);
  }

  // The layers above the widgets are capture handlers on the root: they see
  // an event first, and the dispatcher sends the rest to the focused widget.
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
    if (menu_->isOpen()) return Handled::yes;
    if (dispatcher_.hitTest(e.row, e.col) == clip_length_strip_.get()) {
      if (e.button == 1) {
        int col = clip_length_strip_->screenPosition().second;
        if (clip_length_strip_->hitsField(e.col - col) && !clip_length_strip_->isEditing()) {
          changeClipLength(ClipLengthAction::SET);
        }
      }
      return Handled::yes;
    }
    clip_length_strip_->cancel();
    return Handled::no;
  },
                                                   cellui::Phase::capture));
  key_connections_.push_back(on<cellui::MouseMove>([this, yes](const cellui::MouseMove & e, cellui::EventContext &) {
    if (activeModal()) return Handled::no;
    if (anyModalOpen() && (e.buttons & 1)) outline_view_->mouseDown(e.row, e.col);
    return yes(anyModalOpen() || menu_->isOpen());
  },
                                                   cellui::Phase::capture));
  key_connections_.push_back(on<cellui::MouseUp>([this, yes](const cellui::MouseUp & e, cellui::EventContext &) {
    if (activeModal()) return Handled::no;
    if (anyModalOpen()) {
      outline_view_->mouseUp(e.row, e.col);
      return Handled::yes;
    }
    bool open = menu_->isOpen();
    return yes((e.button == 1 && offerMenuCommand(menu_->mouseUp(e.row, e.col))) || open);
  },
                                                 cellui::Phase::capture));
  key_connections_.push_back(on<cellui::Wheel>([this, yes](const cellui::Wheel & e, cellui::EventContext &) {
    if (activeModal()) return Handled::no;
    if (anyModalOpen()) {
      outline_view_->wheel(e);
      return Handled::yes;
    }
    bool open = menu_->isOpen();
    return yes((e.dy != 0 && offerMenuCommand(menu_->wheel(e.dy > 0))) || open);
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

  // How fast the link to the display is taken to be: measured, or pinned to a class.
  commands_.define("set-link-class", [this]() {
    static const cellui::LinkClass kClasses[] = {cellui::LinkClass::FULL, cellui::LinkClass::HZ_30, cellui::LinkClass::HZ_15,
                                                 cellui::LinkClass::HZ_5, cellui::LinkClass::HZ_1};
    auto status = backend_.linkStatus();
    using Pin = std::optional<cellui::LinkClass>;
    std::vector<std::pair<std::string, Pin>> choices;
    choices.push_back({"Measured", std::nullopt});
    int current = 0;
    for (auto cls : kClasses) {
      if (status.pinned && cls == status.cls) current = static_cast<int>(choices.size());
      choices.push_back({cellui::linkClassLabel(cls), cls});
    }
    choose<Pin>("Link speed", std::move(choices), current, [this](const Pin & pin) {
      backend_.setLinkPin(pin);
      backend_.requestFrame();
    });
  });

  // A time signature or tempo change in the arrangement, at the bar under
  // the arrangement grid's cursor (Arrangement view). Prefilled with what is
  // in force there; clear-arrangement-changes removes both at that bar.
  commands_.define("set-signature-change", [this]() {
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
  commands_.define("set-tempo-change", [this]() {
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
  commands_.define("clear-arrangement-changes", [this]() {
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
  commands_.define("rename", [this]() {
    auto el = active_element_.lock();
    if (!(el && el->executeCommand("rename"))) pattern_editor_->executeCommand("rename");
  });
  commands_.define("exchange-point-and-mark", [this]() { pattern_editor_->executeCommand("exchange-point-and-mark"); });
  // Same reasoning: the C-x prefix is only recognized here, but the whole
  // song is selected in the pattern editor.
  commands_.define("mark-whole-buffer", [this]() {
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
  commands_.define("other-window", [this]() {
    auto elements = focusableElements();
    auto it = std::find(elements.begin(), elements.end(), active_element_.lock());
    if (it != elements.end()) ++it;
    active_element_ = it == elements.end() ? elements.front() : *it;
  });

  commands_.define("set-clip-length", [this]() { changeClipLength(ClipLengthAction::SET); });
  commands_.define("double-clip-length", [this]() { changeClipLength(ClipLengthAction::DOUBLE); });
  commands_.define("halve-clip-length", [this]() { changeClipLength(ClipLengthAction::HALVE); });

  // Live View: launch the pattern editor's current clip (the current
  // track's clip in its scene), or every track's clip in that scene -
  // quantized to the bar, exactly like a Launchpad Live-View pad or
  // scene button.
  commands_.define("launch-clip", [this]() {
    if (!pattern_editor_->isLiveMode()) return;
    auto track_id = getController().getSong().getCurrentTrackId();
    getController().getClipPlayer().triggerClip(track_id, pattern_editor_->getLiveScene(track_id));
  });
  commands_.define("launch-scene", [this]() {
    if (!pattern_editor_->isLiveMode()) return;
    auto & song = getController().getSong();
    getController().getClipPlayer().launchScene(pattern_editor_->getLiveScene(song.getCurrentTrackId()), song.getPlayableTrackIds());
  });
  commands_.define("stop-all-clips", [this]() {
    getController().getClipPlayer().stopAllTracks();
  });
  // Arrangement view's top band (ArrangementGrid, charts), and
  // Live View's spectrum/heatmap under the outline panel.
  commands_.define("toggle-scopes", [this]() {
    scopes_visible_ = !scopes_visible_;
    viewChanged();
  });
  // Live View with the outline panel shown and focused - defined here,
  // not with the other view commands in UI.cpp, since it focuses a
  // concrete widget.
  commands_.define("outline-view", [this]() {
    setOutlineVisible(true);
    setView(View::LIVE);
    active_element_ = outline_view_;
  });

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
  app_.keymap().bind(cellui::KeymapProfile::TERMINAL, "C-x C-c", "save-buffers-kill-terminal");
  app_.keymap().bind(cellui::KeymapProfile::TERMINAL, "C-x C-s", "save-buffer");
  app_.keymap().bind(cellui::KeymapProfile::TERMINAL, "C-x C-f", "find-file");
  app_.keymap().bind(cellui::KeymapProfile::TERMINAL, "C-x C-w", "save-buffer-as");
  app_.keymap().bind(cellui::KeymapProfile::TERMINAL, "C-x C-x", "exchange-point-and-mark");
  app_.keymap().bind(cellui::KeymapProfile::TERMINAL, "C-x h", "mark-whole-buffer");
  // The buffer commands' own real Emacs bindings, unlike every C-x C-<letter>
  // above, hold Ctrl for the C-x prefix only, not the second key: kill-buffer
  // is C-x k (plain k), next-buffer/previous-buffer are C-x <right>/C-x
  // <left>, and select-named-buffer (switch-to-buffer) is C-x b.
  app_.keymap().bind(cellui::KeymapProfile::TERMINAL, "C-x k", "kill-buffer");
  app_.keymap().bind(cellui::KeymapProfile::TERMINAL, "C-x Right", "next-buffer");
  app_.keymap().bind(cellui::KeymapProfile::TERMINAL, "C-x Left", "previous-buffer");
  app_.keymap().bind(cellui::KeymapProfile::TERMINAL, "C-x b", "select-named-buffer");
  app_.keymap().bind(cellui::KeymapProfile::TERMINAL, "C-h e", "view-echo-area-messages");
  app_.keymap().bind(cellui::KeymapProfile::TERMINAL, "C-x o", "other-window");
  app_.keymap().bind(cellui::KeymapProfile::TERMINAL, "C-x m", "merge-clip-to-background");
  app_.keymap().bind(cellui::KeymapProfile::TERMINAL, "C-x r", "toggle-record-arm");
  // Emacs's own undo bindings: C-x u, plus C-_ and C-/ (a terminal sends the
  // same byte for both). undo-redo (Emacs 28) is on C-M-_.
  app_.keymap().bind(cellui::KeymapProfile::TERMINAL, "C-x u", "undo");
  app_.keymap().bind(cellui::KeymapProfile::TERMINAL, "C-_", "undo");
  app_.keymap().bind(cellui::KeymapProfile::TERMINAL, "C-/", "undo");
  app_.keymap().bind(cellui::KeymapProfile::TERMINAL, "C-M-_", "undo-redo");
  // What terminals actually send for them: the single control byte 0x1f
  // (older builds reported it as key 31, no modifiers; with Alt in front for
  // the redo; the parser now decodes it as Ctrl+_), and in the Kitty protocol Ctrl+Shift+- for C-_.
  app_.keymap().bind(cellui::KeymapProfile::TERMINAL, cellui::KeyStroke::pack(31, false, false, false, false), "undo");
  app_.keymap().bind(cellui::KeymapProfile::TERMINAL, cellui::KeyStroke::pack(31, false, true, false, false), "undo-redo");
  app_.keymap().bind(cellui::KeymapProfile::TERMINAL, "C-S--", "undo");
  app_.keymap().bind(cellui::KeymapProfile::TERMINAL, "C-M-S--", "undo-redo");
  // The desktop ones.
  // File commands, with the C-x prefix Emacs-only (Ctrl+X is cut here).
  app_.keymap().bind(cellui::KeymapProfile::DESKTOP, "Ctrl+S", "save-buffer");
  app_.keymap().bind(cellui::KeymapProfile::DESKTOP, "Ctrl+Shift+S", "save-buffer-as");
  app_.keymap().bind(cellui::KeymapProfile::DESKTOP, "Ctrl+O", "find-file");
  app_.keymap().bind(cellui::KeymapProfile::DESKTOP, "Ctrl+Q", "save-buffers-kill-terminal");
  app_.keymap().bind(cellui::KeymapProfile::DESKTOP, "Ctrl+Z", "undo");
  app_.keymap().bind(cellui::KeymapProfile::DESKTOP, "Ctrl+Shift+Z", "undo-redo");
  app_.keymap().bind(cellui::KeymapProfile::DESKTOP, "Ctrl+Y", "undo-redo");
  app_.keymap().bind("SPC", "toggle-playing");
  app_.keymap().bind("[", "octave-down");
  app_.keymap().bind("]", "octave-up");
  app_.keymap().bind("TAB", "toggle-view");
  // Track creation works from every widget, the same as its Track menu
  // entries. The desktop shortcuts are the usual DAW ones (an audio track is a
  // sample track, a MIDI track an instrument track; Ctrl+Shift+D "Drum" has
  // no such counterpart). The terminal keymap uses the same letters after C-c,
  // the shortcut Emacs leaves to the application; Shift is the capital letter.
  auto ctrl_c = cellui::KeyStroke::pack('c', true, false, false, false);
  app_.keymap().bind(cellui::KeymapProfile::DESKTOP, "Ctrl+T", "add-sample-track");
  app_.keymap().bind(cellui::KeymapProfile::DESKTOP, "Ctrl+Shift+T", "add-instrument-track");
  app_.keymap().bind(cellui::KeymapProfile::DESKTOP, "Ctrl+G", "add-group-track");
  app_.keymap().bind(cellui::KeymapProfile::DESKTOP, "Ctrl+Shift+D", "add-percussion-track");
  app_.keymap().bind(cellui::KeymapProfile::TERMINAL, "C-c r", "rename");
  app_.keymap().bind(cellui::KeymapProfile::TERMINAL, "C-c s", "song-settings");
  app_.keymap().bind(cellui::KeymapProfile::DESKTOP, "Ctrl+,", "song-settings");
  app_.keymap().bind(cellui::KeymapProfile::TERMINAL, "C-c t", "add-sample-track");
  app_.keymap().bind(cellui::KeymapProfile::TERMINAL, "C-c T", "add-instrument-track");
  app_.keymap().bindPrefixed(cellui::KeymapProfile::TERMINAL, ctrl_c, cellui::KeyStroke::pack('T', false, false, true, false), "add-instrument-track");
  app_.keymap().bind(cellui::KeymapProfile::TERMINAL, "C-c g", "add-group-track");
  app_.keymap().bind(cellui::KeymapProfile::TERMINAL, "C-c d", "add-percussion-track");
  // The Ableton shortcuts (docs/user-interface.md): function keys on both keymaps,
  // the rest on the desktop one only, where the terminal keymap has no obvious
  // counterpart. Duplicate and Capture MIDI are reserved, not built yet.
  app_.keymap().bind("F9", "toggle-record-arm");
  app_.keymap().bind("F11", "toggle-fullscreen");
  app_.keymap().bind("F10", "back-to-arrangement");
  app_.keymap().bind(cellui::KeymapProfile::DESKTOP, "Ctrl+A", "mark-whole-buffer");
  app_.keymap().bind(cellui::KeymapProfile::DESKTOP, "Ctrl+D", "duplicate");
  app_.keymap().bind(cellui::KeymapProfile::DESKTOP, "Ctrl+I", "insert-scene");
  // The clip grid binds the same shortcut to quantize-clip; everywhere else it
  // quantizes the region.
  app_.keymap().bind(cellui::KeymapProfile::DESKTOP, "Ctrl+U", "quantize-region");
  app_.keymap().bind(cellui::KeymapProfile::DESKTOP, "Ctrl+Shift+C", "capture-midi");
  app_.keymap().bind(cellui::KeymapProfile::DESKTOP, "Ctrl+Up", "double-clip-length");
  app_.keymap().bind(cellui::KeymapProfile::DESKTOP, "Ctrl+Down", "halve-clip-length");

  // A name is run from this class's registry or the application's own (command-palette, redraw-screen).
  assert(app_.keymap().allBoundIn({&commands_, &app_.commands()}));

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
    if (root != root_ids.end()) pattern_editor_->setCursorTrack(static_cast<int>(root - root_ids.begin()));
    auto playable = song.getPlayableTrackIds();
    auto column = std::find(playable.begin(), playable.end(), track_id);
    if (column != playable.end()) clip_grid_->setCursorTrackIndex(static_cast<int>(column - playable.begin()));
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
    clip_length_strip_->cancel();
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

std::optional<InteractiveUI::ClipLengthTarget>
InteractiveUI::clipLengthTarget() const {
  if (getView() != View::LIVE || messagesShown()) return std::nullopt;
  const auto & song = getController().getSong();
  const auto active = active_element_.lock();
  if (active == clip_grid_) {
    auto tracks = song.getPlayableTrackIds();
    int column = clip_grid_->getCursorTrackIndex();
    if (column < 0 || column >= static_cast<int>(tracks.size())) return std::nullopt;
    int slot = clip_grid_->getCursorClipIndex();
    if (slot < 0) return std::nullopt;
    return ClipLengthTarget{tracks[static_cast<size_t>(column)], slot};
  }
  if (active == pattern_editor_) {
    int track_id = song.getCurrentTrackId();
    if (auto scene = pattern_editor_->selectedLiveScene(track_id)) return ClipLengthTarget{track_id, *scene};
  }
  return std::nullopt;
}

void InteractiveUI::changeClipLength(ClipLengthAction action) {
  auto target = clipLengthTarget();
  auto song = getController().getCurrentSong();
  if (!target || !song) return setStatus("Select a clip in Live View");
  auto clip = song->getClips(target->track_id)[static_cast<size_t>(target->slot)];
  if (!clip || clip.isEmpty()) return setStatus("Select a populated clip");
  if (getController().getClipPlayer().clipInUse(target->track_id, target->slot)) {
    return setStatus("Stop the clip before changing its length");
  }

  auto apply = [this, buffer = std::weak_ptr<Song>(song), track_id = target->track_id,
                node = clip.node(), id = std::string(clip.getId())](int length) {
    if (length < 1 || length > Song::kMaxArrangementRows) {
      return setStatus(fmt::format("Clip length must be 1–{} rows", Song::kMaxArrangementRows));
    }
    auto edit_song = buffer.lock();
    if (!edit_song || edit_song != getController().getCurrentSong()) return;
    auto clips = edit_song->getClips(track_id);
    for (size_t slot = 0; slot < clips.size(); ++slot) {
      auto current = clips[slot];
      if (current.node() != node || current.getId() != id || current.isEmpty()) continue;
      if (getController().getClipPlayer().clipInUse(track_id, static_cast<int>(slot))) {
        return setStatus("Stop the clip before changing its length");
      }
      if (length == std::max(1, current.getLength())) return;
      {
        Song::Edit edit(*edit_song, "change clip length");
        current.setLength(length);
      }
      pattern_editor_->clipLengthChanged(track_id, static_cast<int>(slot), length);
      return setStatus(fmt::format("Clip length: {} rows", length));
    }
    setStatus("The selected clip has changed");
  };

  int length = std::max(1, clip.getLength());
  if (action == ClipLengthAction::DOUBLE) {
    if (length > Song::kMaxArrangementRows / 2) return setStatus("Doubling would exceed the maximum clip length");
    return apply(length * 2);
  }
  if (action == ClipLengthAction::HALVE) return apply(std::max(1, length / 2));
  auto commit = [this, apply](std::string value) {
    int rows = 0;
    const auto * end = value.data() + value.size();
    auto result = std::from_chars(value.data(), end, rows);
    if (result.ec != std::errc{} || result.ptr != end) {
      return setStatus(fmt::format("Enter a whole number from 1 to {}", Song::kMaxArrangementRows));
    }
    apply(rows);
  };
  pattern_editor_->cancelReaderEdit();
  clip_grid_->cancelReaderEdit();
  if (!clip_length_strip_->edit(length, commit)) {
    ask({"set-clip-length", "a number of rows", "Clip length (rows): ", std::to_string(length), false, {}, std::move(commit)});
  }
}

bool InteractiveUI::renderClipLength(bool refresh) {
  auto target = clipLengthTarget();
  const auto & song = getController().getSong();
  auto clip = target ? song.getClips(target->track_id)[static_cast<size_t>(target->slot)] : ClipView{};
  if (!clip || clip.isEmpty()) return clip_length_strip_->render(styles_, refresh, "", "", 0);
  int length = std::max(1, clip.getLength());
  auto track = song.getMasterTrack().getChildByInternalId(target->track_id);
  auto name = clip.getName().empty() ? std::to_string(target->slot + 1) : clip.getName();
  auto track_name = track ? track->getDisplayName() : "";
  if (track_name.empty()) {
    auto tracks = song.getPlayableTrackIds();
    auto index = std::find(tracks.begin(), tracks.end(), target->track_id) - tracks.begin();
    track_name = fmt::format("T{}", index);
  }
  auto identity = fmt::format("{} · {}{}", track_name, name, clip.isLooping() ? " ↻" : "");
  int bar = std::max(1, song.getSceneBarRows(target->slot));
  int beat = std::max(1, song.getSceneBeatRows(target->slot));
  std::string duration;
  auto append = [&duration](int count, const char * unit) {
    if (count > 0) duration += fmt::format("{}{} {}{}", duration.empty() ? "" : " ", count, unit, count == 1 ? "" : "s");
  };
  append(length / bar, "bar");
  append(length % bar / beat, "beat");
  append(length % bar % beat, "row");
  return clip_length_strip_->render(styles_, refresh, identity, duration, length);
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

void InteractiveUI::placeScopeTitle(cellui::Label & title, bool shown, int row, int col, int width) {
  title.setVisible(shown);
  if (!shown) return;
  title.resize(1, std::max(0, width)).move(row, col);
}

void
InteractiveUI::layout() {
  auto [ rows, cols ] = getDim();
  outline_view_->setScreenSize(rows, cols);

  // The dividers below are drawn once on this plane. A resize keeps the old
  // cells and adds unpainted ones, so wipe it first: what a previous layout
  // drew elsewhere must not stay, and the new area needs its background.
  setFgColor(styles_.window_fg_color);
  setBgColor(styles_.window_bg_color);
  fill();
  clearLastRow();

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
  volume_meter_->setVisible(show_scopes);

  constexpr int kOutlineWidth = 30;
  // Live View: the outline panel runs the full workspace height, with
  // the spectrum and heatmap stacked under it (and a divider row above
  // each). Dropped when the terminal is too short to leave the outline a
  // usable height.
  int live_outline_cols = isOutlineVisible() ? std::min(kOutlineWidth, cols / 2) : 0;
  int live_scope_rows = 2 * kScopeHeight + 2;
  bool live_scopes = getView() == View::LIVE && scopes_visible_ && !messages && live_outline_cols > 0
    && std::max(2, rows - 3) - live_scope_rows >= 6;
  const bool scopes_were_on_screen = scopes_on_screen_;
  scopes_on_screen_ = show_scopes || live_scopes;
  if (scopes_on_screen_ && !scopes_were_on_screen) scopes_stale_ = true;

  // Arrangement view's top band: the arrangement grid takes the width, with a
  // row of scopes beside it: the spectrum, the DirAC heatmap and the channel
  // meter, side by side. The band has a fixed height; the grid scrolls its
  // tracks within it.
  constexpr int scope_rows = kScopeHeight + 1;
  constexpr int kMeterWidth = static_cast<int>(ChannelMeter::kMaxChannels / 2);
  constexpr int kSpectrumWidth = 36;
  int column_x = cols - kSpectrumWidth - 1 - kHeatmapWidth - 1 - kMeterWidth;
  int heatmap_x = column_x + kSpectrumWidth + 1;
  int meter_x = heatmap_x + kHeatmapWidth + 1;
  int matrix_divider_x = column_x - 1;
  int matrix_width = std::max(1, matrix_divider_x);
  arrangement_grid_->resize(scope_rows, matrix_width).move(scope_row, 0);

  // Each scope has a title bar over it, as in Live View, and its height there.
  int band_chart_row = scope_row + 1;
  if (getView() == View::ARRANGEMENT) {
    chart_->setVisible(show_scopes);
    heatmap_->setVisible(show_scopes);
    chart_->resize(kScopeHeight, kSpectrumWidth).move(band_chart_row, column_x);
    heatmap_->resize(kScopeHeight, kHeatmapWidth).move(band_chart_row, heatmap_x);
  }
  volume_meter_->resize(kScopeHeight, kMeterWidth).move(band_chart_row, meter_x);
  meter_row_ = band_chart_row, meter_col_ = meter_x, meter_rows_ = kScopeHeight, meter_cols_ = kMeterWidth;
  meter_slot_.setRect(meter_row_, meter_col_, meter_rows_, meter_cols_);
  updateMeterSlot();
  updateSpectrumSlot();
  updateHeatmapSlot();

  // Single-column dividers between the grid and the scopes and between the
  // heatmap and the meter, and the scopes' dividers - drawn once here
  // rather than per-frame, since these cells fall outside every scope's own
  // resized rectangle, so nothing else ever repaints over them. (When hidden,
  // the workspace below covers these rows instead.)
  setFgColor(styles_.window_border_color);
  setBgColor(styles_.window_bg_color);
  const char * divider_glyph = " ";
  for (int row = 0; show_scopes && row < scope_rows; row++) putstr(scope_row + row, matrix_divider_x, divider_glyph);
  for (int row = scope_row; show_scopes && row <= band_chart_row + kScopeHeight - 1; row++) {
    putstr(row, heatmap_x - 1, divider_glyph);
    putstr(row, meter_x - 1, divider_glyph);
  }
  placeScopeTitle(*spectrum_title_, show_scopes, scope_row, column_x, kSpectrumWidth);
  placeScopeTitle(*heatmap_title_, show_scopes, scope_row, heatmap_x, kHeatmapWidth);
  placeScopeTitle(*level_title_, show_scopes, scope_row, meter_x, kMeterWidth);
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
    int outline_rows = live_scopes ? workspace_rows - live_scope_rows : workspace_rows;
    int right_cols = cols - outline_cols;
    clip_grid_->setShown(true);
    outline_view_->setVisible(true);
    clip_grid_->resize(strip_rows, right_cols).move(workspace_row, outline_cols);
    outline_view_->resize(outline_rows, outline_cols > 0 ? outline_cols - 1 : cols).move(workspace_row, 0);
    if (outline_cols > 0) {
      // The column's last cell is a divider, drawn here on the plane
      // underneath (static, like the scope row's dividers); its top cell
      // carries the header row's backdrop across to the clip grid's.
      setFgColor(styles_.window_border_color);
      for (int row = 0; row < workspace_rows; row++) {
        setBgColor(styles_.window_bg_color);
        putstr(workspace_row + row, outline_cols - 1, divider_glyph);
      }
    }
    chart_->setVisible(live_scopes);
    heatmap_->setVisible(live_scopes);
    if (!live_scopes) {
      placeScopeTitle(*spectrum_title_, false, 0, 0, 0);
      placeScopeTitle(*heatmap_title_, false, 0, 0, 0);
      placeScopeTitle(*level_title_, false, 0, 0, 0);
    }
    if (live_scopes) {
      int scope_x_width = outline_cols - 1;
      int chart_row = workspace_row + outline_rows + 1;
      int heatmap_row = chart_row + kScopeHeight + 1;
      // A title bar above each scope, like the outline's heading.
      placeScopeTitle(*spectrum_title_, true, chart_row - 1, 0, scope_x_width);
      placeScopeTitle(*heatmap_title_, true, heatmap_row - 1, 0, scope_x_width);
      chart_->resize(kScopeHeight, scope_x_width).move(chart_row, 0);
      heatmap_->resize(kScopeHeight, scope_x_width).move(heatmap_row, 0);
    } else {
      // Hidden above; the size is only kept sensible for when they return.
      chart_->resize(kScopeHeight, std::max(1, cols / 2));
      heatmap_->resize(kScopeHeight, kHeatmapWidth);
    }
    int detail_rows = workspace_rows >= 5 ? 1 : 0;
    clip_length_strip_->cancel();
    clip_length_strip_->setShown(detail_rows > 0 && !messages);
    clip_length_strip_->resize(1, right_cols).move(workspace_row + strip_rows, outline_cols);
    clip_length_strip_->moveToTop();
    pattern_editor_->resize(workspace_rows - strip_rows - detail_rows, right_cols)
        .move(workspace_row + strip_rows + detail_rows, outline_cols);
    if (outline_cols > 0) outline_view_->moveToTop();
    clip_grid_->moveToTop();
    pattern_editor_->moveToTop();
  } else {
    // Hidden, not only covered: whatever the pattern editor leaves blank
    // for a moment (or a picture its meters left) must not show it.
    clip_grid_->setShown(false);
    clip_length_strip_->cancel();
    clip_length_strip_->setShown(false);
    outline_view_->setVisible(false);
    clip_grid_->resize(workspace_rows, cols).move(workspace_row, 0);
    outline_view_->resize(workspace_rows, cols).move(workspace_row, 0);
    pattern_editor_->resize(workspace_rows, cols).move(workspace_row, 0);
    pattern_editor_->moveToTop();
  }
  // The song's views stay where they are, hidden, under the messages.
  pattern_editor_->setVisible(!messages);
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
  refresh = refresh || force_next_render_;
  force_next_render_ = false;
  bool render = false;
  // Scopes coming back on screen start empty at once: a silent analysis sends
  // nothing more to replace what they held.
  if (scopes_stale_ && scopes_on_screen_) {
    blankScopes();
    render = true;
  }
  if (drawPendingScopes()) render = true;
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

  // "toggle-record-arm"'s own arm-something-new branch reads these two
  // (Controller::isClipGridFocused()/setClipGridCursor()) at the
  // moment it actually arms, which can happen from a Launchpad's own CC19
  // press just as easily as from here - dispatched straight to Controller,
  // bypassing this class entirely - so both need to already be correct by
  // then, not computed on demand only when this class itself handles the
  // keypress. Pushed here, once every frame, rather than only on an
  // explicit focus change: simplest way to guarantee "always current"
  // without a second, easy-to-miss update path for every place focus or
  // Live View's own cursor can change.
  bool clip_grid_focused = getView() == View::LIVE && active == clip_grid_;
  getController().setClipGridFocused(clip_grid_focused);
  getController().syncMonitoring();
  getController().tickNotePressure();
  getController().chordPlayer().tick();
  if (clip_grid_focused) {
    auto track_ids = song.getPlayableTrackIds();
    auto track_index = clip_grid_->getCursorTrackIndex();
    if (track_index >= 0 && track_index < static_cast<int>(track_ids.size())) {
      getController().setClipGridCursor(track_ids[static_cast<size_t>(track_index)], clip_grid_->getCursorClipIndex());
    }
  }

  // Every frame, whichever view shows: a track whose clip stops stays
  // where playback left it.
  std::unordered_map<int, ScenePatternSource::Playhead> playheads;
  for (auto & [ track_id, playhead ] : getController().getClipPlayer().playheads()) {
    if (playhead.clip_index >= 0) playheads[track_id] = { playhead.clip_index, playhead.row, playhead.elapsed, playhead.looping };
  }
  pattern_editor_->setLivePlayheads(std::move(playheads));

  // Only what the current view shows (see layout()) - a hidden widget
  // drawing would paint over whichever visible one shares its rect.
  if (messages) {
    if (messages_view_->render(styles_, refresh, active == messages_view_)) { render = true; statCount("render:messages_view_"); }
  } else if (getView() == View::LIVE) {
    clip_grid_->setClipStateSource([this](int track_id, int clip_index) {
      return getController().getClipPlayer().clipHighlight(track_id, clip_index);
    });
    clip_grid_->setTrackClipSource([this](int track_id) { return pattern_editor_->getLiveScene(track_id); });
    if (clip_grid_->render(styles_, refresh, active == clip_grid_)) { render = true; statCount("render:clip_grid_"); }
    if (clip_length_strip_->isShown() && renderClipLength(refresh)) render = true;
    if (isOutlineVisible()) if (outline_view_->render(styles_, refresh, active == outline_view_)) { render = true; statCount("render:outline_view_"); }
  }
  if (!messages && pattern_editor_->render(styles_, refresh, active == pattern_editor_)) { render = true; statCount("render:pattern_editor_"); }
  if (!messages && arrangement_grid_->render(styles_, refresh, active == arrangement_grid_, selected_track_id)) {
    render = true;
    statCount("render:arrangement_grid_");
  }
  {
    // Always shown: "n/a" until the backend has a figure.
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
    live.track_ids = arrangement_grid_->getVisibleTrackIds(song);
    launchpad_manager_->refresh(song, track_ids, getController().getPlaybackInfo(),
      track_ids.empty() ? -1 : indexOfTrack(track_ids, song.getCurrentTrackId()), getController(), live);
  }

  return render;
}

bool
InteractiveUI::syncLiveView() {
  auto & song = getController().getSong();

  // The track: the shared current track, in each widget's own index space.
  int track_id = song.getCurrentTrackId();
  if (track_id != synced_track_id_) {
    auto playable = song.getPlayableTrackIds();
    if (std::find(playable.begin(), playable.end(), track_id) != playable.end()) clip_grid_->setCursorTrackIndex(indexOfTrack(playable, track_id));
    auto roots = pattern_editor_->trackIds(song);
    auto it = std::find(roots.begin(), roots.end(), track_id);
    if (it != roots.end() && pattern_editor_->getCursorTrackIndex() != it - roots.begin()) pattern_editor_->setCursorTrack(static_cast<int>(it - roots.begin()));
    synced_track_id_ = track_id;
  }

  // No clip row is shared: the clip grid's cursor is its own, and never
  // moves a track's position (only the pattern editor, or a launched clip
  // starting to play, does) - the cursor track's clip being edited is
  // marked instead (setTrackClipSource()).

  if (clip_grid_->preferredHeight() == laid_out_clip_grid_height_) return false;
  layout();
  return true;
}

std::vector<std::shared_ptr<cellui::Widget>>
InteractiveUI::focusableElements() const {
  if (messagesShown()) return { messages_view_ };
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
    // Focus was on a widget this view no longer shows - land on the view's
    // own main widget.
    if (getView() == View::LIVE) {
      auto playable = getController().getSong().getPlayableTrackIds();
      clip_grid_->setCursorTrackIndex(indexOfTrack(playable, getController().getSong().getCurrentTrackId()));
      active_element_ = clip_grid_;
    } else {
      active_element_ = pattern_editor_;
    }
  }
  // An inline editor left open on a widget that's no longer shown would
  // keep swallowing keys.
  if (getView() == View::ARRANGEMENT) clip_grid_->cancelReaderEdit();
  if (getView() != View::LIVE || !isOutlineVisible()) outline_view_->closeInfoPopup();
  outline_view_->setShown(getView() == View::LIVE && isOutlineVisible());
  // Live View edits clips one scene at a time; Arrangement view edits
  // the arrangement and placed clips.
  pattern_editor_->cancelReaderEdit();
  pattern_editor_->setLiveMode(getView() == View::LIVE);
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

// What sees a key before the focused widget: the octave editor, the commands
// bound on the active widget and the app, the menu, the status line.
bool InteractiveUI::offerKeyLayers(const cellui::KeyDown & e) {
  if (clip_length_strip_->key(e)) return true;
  if (octave_control_->isEditing() && octave_control_->key(e)) return true;
  // A command (undo, save, ...) must see a half-typed velocity or delay.
  if (e.mods.ctrl || e.mods.alt) pattern_editor_->commitPendingValue();
  // No open reader (a StatusLine prompt, any widget's inline editor) may let a
  // global keybinding steal a keystroke meant for it.
  bool reader_active = status_line_->isReaderActive() || pattern_editor_->isReaderActive() || clip_grid_->isReaderActive();
  auto active = active_element_.lock();
  bool resize_shortcut = root_plane_.keymapProfile() == cellui::KeymapProfile::DESKTOP &&
                         e.mods.ctrl && !e.mods.alt && !e.mods.shift && !e.mods.meta &&
                         (e.key == Key::Up || e.key == Key::Down);
  bool clip_workspace = getView() == View::LIVE && !messagesShown() &&
                        (active == clip_grid_ || active == pattern_editor_);
  if (!reader_active && (!resize_shortcut || clip_workspace) && app_.offerKey(e)) return true;
  if (offerMenuCommand(menu_->keyDown(e))) return true;
  return status_line_->keyDown(e);
}

bool InteractiveUI::offerKeyLayersUp(const cellui::KeyUp & e) {
  if (octave_control_->isEditing() && octave_control_->keyUp()) return true;
  return status_line_->keyUp(e);
}

// The menu tracks an item's display text, not any notion of a command:
// TerminalMenu::offerInput() maps activation (a click on an item, or Enter
// while one is highlighted) to a command name itself, and it is run here.
// Through Controller::sendCommand() - not executeCommand() directly - so the
// Controller-level commands (toggle-mixer-type, ...) are tried first and a
// stale name is reported as M-x reports it.
bool InteractiveUI::offerMenuCommand(bool taken) {
  if (!taken) return false;
  if (auto cmd = menu_->takeActivatedCommand(); !cmd.empty()) {
    if (!getController().sendCommand(cmd)) setStatus("Invalid command");
  }
  return true;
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
  if (!activated) active_element_ = (on_menu && previous_active_element) ? previous_active_element : messagesShown() ? std::static_pointer_cast<cellui::Widget>(messages_view_) : std::static_pointer_cast<cellui::Widget>(pattern_editor_);

  // Leaving the octave stepper mid-edit discards the half-typed value.
  if (octave_control_->isEditing() && active_element_.lock() != octave_control_) octave_control_->cancelEditing();
}

void InteractiveUI::handleResize() {
  // The screen and the root plane already have the new size; the terminal
  // reflowed, so the next frame redraws everything.
  refresh();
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
    dispatcher_.setFocus(active_element_.lock().get());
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
    render();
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

void InteractiveUI::showContextMenu(const OpenContextMenu & request) {
  std::vector<cellui::PopupMenu::Item> items;
  int widest = 0;
  for (auto & item : request.items) {
    items.push_back({item.label, item.separator, item.enabled});
    widest = std::max(widest, static_cast<int>(item.label.size()));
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
  // Once the menu is gone: the action may open a prompt or report on the status line.
  if (chosen >= 0 && chosen < static_cast<int>(request.items.size()) && request.items[static_cast<size_t>(chosen)].action) request.items[static_cast<size_t>(chosen)].action();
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
  clip_length_strip_->cancel();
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
  getController().receivePlaybackSnapshot(ev.getBufferName(), ev.getInfo());
  noteTransport(ev);

  // Every remaining reaction below (auto-record row-sweep, redraw) is only
  // meaningful for whichever buffer is currently being looked at/edited -
  // Player now pushes one snapshot per live buffer every block (see the
  // per-buffer editing/playback-state plan's Part B), and a snapshot for
  // some other buffer (e.g. one still playing in the background while a
  // different one is active) already landed in its own map slot above,
  // with nothing on screen that depends on it right now.
  if (ev.getBufferName() != getController().getCurrentSongName()) return;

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
    redraw_requested_ = true;
    backend_.requestFrame();
  }
}

// Shows the scopes empty and forgets what they held, so the next result
// redraws them whatever it equals.
void
InteractiveUI::blankScopes() {
  scopes_stale_ = false;
  chart_->clear();
  heatmap_->setGrid(std::vector<float>(DiracAnalyzer::kGridSize, 0.0f), std::vector<float>(DiracAnalyzer::kGridSize, 0.0f));
  heatmap_->commit();
  volume_meter_->clear(last_meter_label_);
  meter_slot_.clear();
  meter_sink_->reset();
  spectrum_slot_.clear();
  spectrum_sink_->reset();
  heatmap_slot_.clear();
  heatmap_sink_->reset();
  last_fft_.clear();
  last_brightness_.clear();
  last_saturation_.clear();
  last_loudness_.clear();
  fft_pending_ = grid_pending_ = meter_pending_ = false;
  dirac_running_max_ = 0.0f;
  spectrum_blank_ = dirac_blank_ = true;
}

void InteractiveUI::updateMeterSlot() {
  if (!meter_sink_ || !meter_slot_.open()) return;
  // Shown where Arrangement view shows its scope row; a meter the link switched off keeps its picture for the
  // hold and is then cleared, as the cell meter is.
  const bool shown = getView() == View::ARRANGEMENT && scopes_visible_ && scopes_on_screen_;
  const bool allow = shown && (profile_.meter || !meter_cleared_);
  if (allow && !meter_slot_.allowed()) meter_sink_->reset();
  meter_sink_->setLive(profile_.meter);
  meter_slot_.setAllowed(allow);
}

void InteractiveUI::updateHeatmapSlot() {
  if (!heatmap_sink_ || !heatmap_slot_.open()) return;
  const bool allow = scopes_on_screen_ && (profile_.scopes || !scopes_cleared_);
  if (allow) {
    auto [row, col] = heatmap_->getPosition();
    auto [rows, cols] = heatmap_->getDim();
    heatmap_slot_.setRect(row, col, rows, cols);
  }
  if (allow && !heatmap_slot_.allowed()) heatmap_sink_->reset();
  heatmap_sink_->setLive(profile_.scopes);
  heatmap_slot_.setAllowed(allow);
  if (heatmapOnSlot()) heatmap_->setVisible(false);
}

void InteractiveUI::updateSpectrumSlot() {
  if (!spectrum_sink_ || !spectrum_slot_.open()) return;
  // Over the chart's own place, in whichever view shows it; a spectrum the link switched off keeps its picture for
  // the hold and is then cleared, as the cell chart is.
  const bool allow = scopes_on_screen_ && (profile_.scopes || !scopes_cleared_);
  if (allow) {
    auto [row, col] = chart_->getPosition();
    auto [rows, cols] = chart_->getDim();
    spectrum_slot_.setRect(row, col, rows, cols);
  }
  if (allow && !spectrum_slot_.allowed()) spectrum_sink_->reset();
  spectrum_sink_->setLive(profile_.scopes);
  spectrum_slot_.setAllowed(allow);
  // The picture is the spectrum's: the cell chart under it stays out of the way.
  if (spectrumOnSlot()) chart_->setVisible(false);
}

bool InteractiveUI::drawPendingScopes() {
  bool drawn = false;
  if (meter_pending_) {
    meter_pending_ = false;
    volume_meter_->show(last_meter_label_);
    drawn = true;
    statCount("scope:meter");
  }
  if (fft_pending_) {
    fft_pending_ = false;
    if (chart_->setValues(spectrum_curve::values(pending_fft_, pending_fft_hz_, std::max<size_t>(static_cast<size_t>(2 * std::max(chart_->getDim().second, 0)), 8)))) {
      drawn = true;
      statCount("scope:spectrum");
    }
  }
  if (grid_pending_) {
    grid_pending_ = false;
    heatmap_->setGrid(pending_brightness_, pending_saturation_);
    heatmap_->commit();
    drawn = true;
    statCount("scope:heatmap");
  }
  return drawn;
}

void InteractiveUI::handleVisualizationResultEvent(const VisualizationResultEvent & ev) {
  StatTimer timer("us:results");
  // Every result is applied, none skipped: the spectrum and the DirAC grid
  // come in only some of them, so dropping one that has a newer event behind
  // it would drop that update and make the scope stutter.
  bool changed = false;
  // Scopes that are off screen aren't updated at all.
  if (scopes_on_screen_) {
    if (scopes_stale_) {
      blankScopes();
      changed = true;
    }
    last_meter_label_ = ev.getMeterLabel();
    // Raw, pre-mixdown per-channel levels (ambisonic bus, then always
    // AuxA/AuxB last - see VisualizationThread.cpp) rather than the final
    // decoded L/R output.
    // A reading equal to the last still has to go in while the bars fall.
    auto now = std::chrono::steady_clock::now();
    // Switched off by the link, they keep their picture a moment and then go blank.
    if (!profile_.scopes && !scopes_cleared_ && holdExpired(now - scopes_off_since_)) {
      scopes_cleared_ = true;
      chart_->clear();
      heatmap_->setGrid(std::vector<float>(DiracAnalyzer::kGridSize, 0.0f), std::vector<float>(DiracAnalyzer::kGridSize, 0.0f));
      heatmap_->commit();
      spectrum_slot_.clear();
      spectrum_sink_->reset();
      heatmap_slot_.clear();
      heatmap_sink_->reset();
      updateSpectrumSlot();
      updateHeatmapSlot();
      last_fft_.clear();
      last_brightness_.clear();
      last_saturation_.clear();
      fft_pending_ = grid_pending_ = false;
      dirac_running_max_ = 0.0f;
      spectrum_blank_ = dirac_blank_ = true;
      changed = true;
    }
    if (!profile_.meter && !meter_cleared_ && holdExpired(now - meter_off_since_)) {
      meter_cleared_ = true;
      volume_meter_->clear(last_meter_label_);
      last_loudness_.clear();
      meter_pending_ = false;
      updateMeterSlot();
      changed = true;
    }
    if (profile_.meter && getView() == View::ARRANGEMENT && !meterOnSlot() && (ev.getChannelLoudness() != last_loudness_ || !volume_meter_->atRest())) {
      last_loudness_ = ev.getChannelLoudness();
      volume_meter_->feed(ev.getChannelLoudness());
      meter_pending_ = true;
      changed = true;
    }

    if (profile_.scopes && !spectrumOnSlot() && !ev.getFFT().empty() && ev.getFFT() != last_fft_) {
      last_fft_ = ev.getFFT();
      // Everything under the curve's range draws as an empty curve: painted once, then left alone.
      bool silent = *std::max_element(last_fft_.begin(), last_fft_.end()) < -spectrum_curve::kRangeDb;
      if (!silent || !spectrum_blank_) {
        pending_fft_ = last_fft_;
        pending_fft_hz_ = ev.getFFTBinHz();
        fft_pending_ = true;
        changed = true;
      }
      spectrum_blank_ = silent;
    }

    if (profile_.scopes && !heatmapOnSlot() && ev.hasDiracGrid()) {
      // displayed[cell] = the grid's own
      // directional energy plus the per-band diffuse haze, spread
      // uniformly across every cell (one shared scalar summed from all 8
      // bands, not a separate per-band-per-cell splat).
      auto & grid = ev.getDiracGrid();
      auto & diffuse_energy = ev.getDiracDiffuseEnergy();
      float diffuse_sum = 0.0f;
      for (auto e : diffuse_energy) diffuse_sum += e;
      float local_diffuse = diffuse_sum / static_cast<float>(DiracAnalyzer::kGridSize);

      std::array<float, DiracAnalyzer::kGridSize> displayed;
      float frame_max = 0.0f;
      for (size_t i = 0; i < DiracAnalyzer::kGridSize; i++) {
        displayed[i] = grid[i] + local_diffuse;
        if (displayed[i] > frame_max) frame_max = displayed[i];
      }

      // No direction to show: the empty grid, painted once and then left alone.
      if (frame_max < DiracAnalyzer::kDisplayFloor) {
        dirac_running_max_ = 0.0f;
        if (!dirac_blank_) {
          dirac_blank_ = true;
          last_brightness_.clear();
          last_saturation_.clear();
          pending_brightness_.assign(DiracAnalyzer::kGridSize, 0.0f);
          pending_saturation_.assign(DiracAnalyzer::kGridSize, 0.0f);
          grid_pending_ = true;
          changed = true;
        }
      } else {
        dirac_blank_ = false;
        // Auto-scaling brightness reference, tracked across events rather
        // than derived fresh each time: jumps up immediately on a new peak
        // (so a loud transient doesn't clip the display), decays slowly
        // otherwise (~2s time constant at this event's ~86Hz delivery
        // rate) so a quiet passage
        // doesn't suddenly wash the whole grid out to full brightness the
        // instant a loud part ends.
        if (frame_max > dirac_running_max_)
          dirac_running_max_ = frame_max;
        else
          dirac_running_max_ += (frame_max - dirac_running_max_) * 0.0058f;

        // log1p applied to the *ratio* to dirac_running_max_ (not to the raw
        // absolute displayed[i]/dirac_running_max_ values themselves) - taking
        // log1p of an un-normalized absolute magnitude made the compression
        // severity (and so the perceived fade time of a decaying cell) scale
        // with how loud the audio was: log1pf(displayed)/log1pf(max) only
        // approaches 0 once displayed drops below O(1) in absolute terms, so a
        // louder passage (larger running_max, in arbitrary energy units) left
        // a decayed cell sitting at a substantial fraction of full brightness
        // long after its energy had genuinely fallen away - e.g. at 1% of
        // peak it could still read ~35% bright. Normalizing to a ratio first
        // ties the curve to *relative* loudness instead, so "decayed to 1% of
        // peak" always maps to roughly the same low brightness regardless of
        // the absolute scale - kRatioCompression trades off shadow detail
        // against how quickly a decaying cell now visibly reads as "gone".
        constexpr float kRatioCompression = 16.0f;
        float log_max = log1pf(kRatioCompression);
        std::vector<float> brightness(DiracAnalyzer::kGridSize), saturation(DiracAnalyzer::kGridSize);
        for (size_t i = 0; i < DiracAnalyzer::kGridSize; i++) {
          float ratio = dirac_running_max_ > 0.0f ? displayed[i] / dirac_running_max_ : 0.0f;
          brightness[i] = log1pf(kRatioCompression * ratio) / log_max;
          if (brightness[i] > 1.0f) brightness[i] = 1.0f;
          saturation[i] = displayed[i] > 1e-12f ? grid[i] / displayed[i] : 0.0f;
        }
        // Compared at 1/512 and redrawn only when a cell has moved by 4 of those from what is shown (about
        // two colour levels): the gain that follows a decaying level keeps nudging every cell otherwise.
        auto quantize = [](const std::vector<float> & v) { std::vector<int> q(v.size()); for (size_t i = 0; i < v.size(); i++) q[i] = static_cast<int>(v[i] * 512.0f + 0.5f); return q; };
        auto quantized_brightness = quantize(brightness), quantized_saturation = quantize(saturation);
        auto moved = [](const std::vector<int> & a, const std::vector<int> & b) {
          if (a.size() != b.size()) return true;
          for (size_t i = 0; i < a.size(); i++)
            if (std::abs(a[i] - b[i]) >= 4) return true;
          return false;
        };
        if (moved(quantized_brightness, last_brightness_) || moved(quantized_saturation, last_saturation_)) {
          last_brightness_ = std::move(quantized_brightness);
          last_saturation_ = std::move(quantized_saturation);
          pending_brightness_ = std::move(brightness);
          pending_saturation_ = std::move(saturation);
          grid_pending_ = true;
          changed = true;
        }
      }
    }
  }

  if (changed) {
    redraw_requested_ = true;
    backend_.requestFrame();
  }
}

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
    clip_grid_->setCursorTrackIndex(new_track_index);
  });
  // A NOTES pad is entered in the pattern editor whichever widget has the keyboard (armed it writes; disarmed it only plays, chords completed).
  launchpad_manager.setEditorNoteInput([this](int note_value, int velocity, bool press, int pad_id, std::optional<std::size_t> ratio, bool root) {
    if (press && (activeModal() || app_.commandPaletteOpen() || status_line_->isReaderActive())) return false;
    return pattern_editor_->padNoteInput(note_value, velocity, press, pad_id, ratio, root);
  });
  // ClipGrid's own Enter key - acts exactly like a Launchpad Live
  // view pad press on the same cell (ClipPlayer::triggerClip(), same as
  // handleLivePadEvent() itself resolves to).
  clip_grid_->setTriggerCallback([this](int track_id, int clip_index) {
    getController().getClipPlayer().triggerClip(track_id, clip_index);
  });
  clip_grid_->setSceneCallback([this](int clip_index) {
    getController().getClipPlayer().launchScene(clip_index, getController().getSong().getPlayableTrackIds());
  });
  clip_grid_->setStopAllCallback([this]() { getController().getClipPlayer().stopAllTracks(); });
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
    auto playable = song.getPlayableTrackIds();
    auto column = std::find(playable.begin(), playable.end(), track_id);
    if (column != playable.end()) clip_grid_->setCursorTrackIndex(static_cast<int>(column - playable.begin()));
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
  // redirection) has no such separate destination to preserve, so this
  // stays -1 and nothing is duplicated.
  int real_stderr_fd = isatty(STDERR_FILENO) ? -1 : dup(STDERR_FILENO);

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

  applyProfile(backend_.linkStatus().cls); // a class pinned before the widgets existed
  renderComponents(true);

  string waiting_stderr;
  // Playback and visualization events arrive with every audio block (about
  // 190 a second). The UI never decides when a frame is drawn: it asks the
  // backend for one (requestFrame()), which calls frameHandler below when it
  // is time (the window's frame clock, the terminal link's pace), and the
  // requests made before then are one frame.
  auto animating = [&]() { return (clip_grid_ && getView() == View::LIVE && clip_grid_->scrolling()) || (arrangement_grid_ && arrangement_grid_->animating()) || (outline_view_ && outline_view_->animating()) || (activeModal() && activeModal()->animating()) || octave_control_->animating(); };
  auto last_frame = std::chrono::steady_clock::now();
  bool render_pending = false; // a redraw asked for, drawn by the next frame
  // Between events that ask for nothing, frames come this seldom: the widgets
  // have nothing new to find, and the audio thread wakes the loop ~190 times
  // a second even when paused.
  constexpr auto kIdleFrameInterval = std::chrono::milliseconds(100);

  // SYNTH_UI_STATS=<file>: once a second, what woke the UI thread and what it
  // drew, to find where idle CPU goes.
  const char * stats_path = getenv("SYNTH_UI_STATS");
  g_ui_stats_on = stats_path != nullptr;
  auto stats_since = std::chrono::steady_clock::now();
  timespec stats_cpu_since {};
  clock_gettime(CLOCK_THREAD_CPUTIME_ID, &stats_cpu_since);
  auto stats_thread_ticks = stats_path ? threadCpuTicks() : std::map<std::string, long>{};
  auto count = [](const std::string & what) { statCount(what); };

  // A turn: what the handlers below and the input hook set, then the frame
  // logic in the after hook. The loop is the application's (app_.run()),
  // which reads the display, asks for a frame when the display reported
  // something, and settles a held Escape and the "ESC-" echo.
  bool other_wake = false; // input, MIDI, Launchpad or stderr woke the loop, not just a posted event
  auto & loop = backend_.eventLoop();
  auto add_source = [&](WaitSet::Group group, cellui::EventLoop::Handler handler) {
    addWaitGroup(loop, waits, group, std::move(handler));
  };
  add_source(stderr_group, [&] {
    count("fd" + std::to_string(stderr_group));
    other_wake = true;
#ifdef _WIN32
    // Already mirrored to the caller's stderr by the capture.
    waiting_stderr += stderr_capture.take();
#else
    char buffer[4096];
    int r = read(out_pipe[0], buffer, 4096);
    if (real_stderr_fd >= 0 && r > 0) {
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
    count("fd" + std::to_string(midi_group));
    other_wake = true;
    auto evs = midi.readEvents();
    // setStatus("got midi events: " + to_string(evs.size()));

    for (auto & ev : evs) deliver(ev);
  });
  add_source(launchpad_group, [&] {
    count("fd" + std::to_string(launchpad_group));
    other_wake = true;
    auto evs = launchpad_io.pollEvents();

    for (auto & ev : evs) deliver(ev);
  });

  // When the display lets a frame start: draws what changed, and shows the
  // frame only when something did.
  app_.setFrameHook([&]() {
    last_frame = std::chrono::steady_clock::now();
    if (redraw_requested_) render_pending = true;
    redraw_requested_ = false;
    auto t2 = std::chrono::steady_clock::now();
    bool components = renderComponents();
    if (stats_path) g_ui_stats["us:renderComponents"] += static_cast<int>(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t2).count());
    count("frame");
    if (components) count("frame:components-asked-redraw");
    render_pending |= components;
    // The meter's picture published since the last frame.
    render_pending |= meter_slot_.fresh() || spectrum_slot_.fresh() || heatmap_slot_.fresh();
    // A colour still easing needs the next frame even if nothing else wakes
    // the loop.
    if ((getView() == View::LIVE && (clip_grid_->isAnimating() || outline_view_->isAnimating())) || pattern_editor_->isAnimating() || getController().chordPlayer().active() ||
        arrangement_grid_->isAnimating()) backend_.requestFrame();
    if (!render_pending) return false;
    render_pending = false;
    count("present");
    return true;
  });

  app_.setBeforeTurn([&]() -> int {
    input_arrived_ = false;
    other_wake = false;
    if (stats_path && std::chrono::steady_clock::now() - stats_since >= std::chrono::seconds(1)) {
      timespec cpu_now{};
      clock_gettime(CLOCK_THREAD_CPUTIME_ID, &cpu_now);
      g_ui_stats["cpu_us"] = static_cast<int>((cpu_now.tv_sec - stats_cpu_since.tv_sec) * 1000000L + (cpu_now.tv_nsec - stats_cpu_since.tv_nsec) / 1000L);
      stats_cpu_since = cpu_now;
#ifndef _WIN32
      // Every thread's share of a CPU over the second, in percent.
      auto thread_ticks = threadCpuTicks();
      for (auto & [name, t] : thread_ticks) {
        auto it = stats_thread_ticks.find(name);
        if (it != stats_thread_ticks.end()) g_ui_stats["cpu%:" + name] = static_cast<int>(100 * (t - it->second) / std::max(1L, sysconf(_SC_CLK_TCK)));
      }
      stats_thread_ticks = std::move(thread_ticks);
#endif
      if (FILE * f = fopen(stats_path, "a")) {
        for (auto & [what, n] : g_ui_stats) fprintf(f, "%s=%d ", what.c_str(), n);
        fputs("\n", f);
        fclose(f);
      }
      g_ui_stats.clear();
      stats_since = std::chrono::steady_clock::now();
    }

    // A view still moving toward where it was scrolled to asks for the next frame.
    if (animating()) backend_.requestFrame();
    // At least once a second, so a quit asked for by a signal is seen.
    constexpr int kTurnTimeoutMs = 1000;
    return kTurnTimeoutMs;
  });

  app_.setAfterTurn([&](bool woken) {
    if (shouldClose()) {
      app_.quit();
      return;
    }
    // The display's input (the application's own source, or a held key it
    // settled when its grace ran out).
    if (input_arrived_) {
      count("input");
      other_wake = true;
      woken = true;
    }
    count(woken ? "wake" : "timeout");

    if (woken) {
      render_pending |= input_arrived_;
      // A wake nothing asked a redraw of (the audio blocks, ~190 a second)
      // looks for news at most this often.
      auto now = std::chrono::steady_clock::now();
      if (!frameDue(now - last_frame, other_wake || redraw_requested_, render_pending, profile_, kIdleFrameInterval)) {
        count("idle-wake-skipped");
        return;
      }
      backend_.requestFrame();
    }
  });

  if (!shouldClose()) app_.run();
  // The hooks hold this function's state.
  app_.setFrameHook(nullptr);
  app_.setBeforeTurn(nullptr);
  app_.setAfterTurn(nullptr);
}
