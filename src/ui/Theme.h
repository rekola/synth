#pragma once

#include "../model/Color.h"
#include <array>
#include <cellui/Ansi16.h>
#include <cellui/Theme.h>

#include <algorithm>
#include <cmath>
#include <optional>
#include <string>

// How a track's identity colour is made from its ordinal: one OKLCH lightness and, for each of the first eight tracks,
// a hue and a chroma picked to keep the closest two as different as can be on
// the screen and on the Launchpad's pads, with the hues clear of the clip
// state colours: one colour per family (orange, olive, cyan, blue, purple,
// pink) and two greys, without the gamut's pure blue corner;
// later tracks step the hue by the golden ratio over the arcs the states leave
// free, so a track never looks like a playing or a recording clip.
struct TrackPalette {
  enum class Model { OKLCH_TABLE,
                     ANSI };
  Model model = Model::OKLCH_TABLE;
  float lightness = 0.585f;
  float saturation_or_chroma = 0.12f;
  // ANSI: how many entries of kAnsiOrder it cycles through (12 on a 16-colour terminal, the six hues on an 8-colour one).
  int ansi_colours = 12;

  static TrackPalette modern() { return {Model::OKLCH_TABLE, 0.585f, 0.12f}; }
  // A fixed table of the terminal's own colours, in the order that keeps the first N tracks as different as
  // the palette allows for every N: the six hues alternating warm and cool, then their bright forms.
  static TrackPalette ansi16() { return {Model::ANSI, 0.0f, 0.0f, 12}; }
  static TrackPalette ansi8() { return {Model::ANSI, 0.0f, 0.0f, 6}; }

  // The model's own hue, in degrees.
  float hue(int ordinal) const {
    if (model == Model::ANSI) return color(ordinal).hslHue();
    if (ordinal < kTableSize) return kTable[ordinal].hue;
    constexpr float arcs[2][2] = {{62.0f, 110.0f}, {180.0f, 352.0f}};
    float t = std::fmod(0.5f + static_cast<float>(ordinal - kTableSize) * 0.6180339887f, 1.0f);
    float pos = t * ((arcs[0][1] - arcs[0][0]) + (arcs[1][1] - arcs[1][0]));
    for (auto & arc : arcs) {
      if (pos <= arc[1] - arc[0]) return arc[0] + pos;
      pos -= arc[1] - arc[0];
    }
    return arcs[1][1];
  }
  float chroma(int ordinal) const {
    return model == Model::OKLCH_TABLE && ordinal < kTableSize && ordinal >= 0 ? kTable[ordinal].chroma : saturation_or_chroma;
  }
  // The palette index of an ANSI track's colour.
  int ansiIndex(int ordinal) const {
    static constexpr int kAnsiOrder[12] = {3, 4, 1, 6, 5, 2, 11, 12, 9, 14, 13, 10};
    int n = std::clamp(ansi_colours, 1, 12);
    return kAnsiOrder[((ordinal % n) + n) % n];
  }
  Color color(int ordinal) const {
    if (model == Model::ANSI) return cellui::ansi16Color(ansiIndex(ordinal));
    return Color::fromOklchClipped(lightness, chroma(ordinal), hue(ordinal));
  }
  // The same colour's HSL hue, and the saturation a pad shows it with: a pad
  // has only its primaries, so a muted colour is shown less saturated.
  float hslHue(int ordinal) const { return color(ordinal).hslHue(); }
  float padSaturation(int ordinal) const {
    if (model != Model::OKLCH_TABLE) return 0.8f;
    return std::fmin(1.0f, 0.35f + chroma(ordinal) / 0.17f * 0.55f);
  }

 private:
  struct Entry {
    float hue, chroma;
  };
  static constexpr int kTableSize = 8;
  static constexpr Entry kTable[kTableSize] = {
      {205, 0.14f},
      {344, 0.08f},
      {108, 0.19f},
      {263, 0.12f},
      {108, 0.04f},
      {308, 0.12f},
      {69, 0.19f},
      {230, 0.04f},
  };
};

// The colour roles that exist only because this is a tracker: clip and
// transport states, the pattern editor's rows and data columns, track flags,
// locators, note-name arrows. cellui's Theme has the generic roles.
// The effects rack's panels, by the colours they have: the plain ones the
// theme's, the others each a set of its own.
enum class PanelLook { PLAIN,
                       DELAY,
                       GRANULAR,
                       HAZE,
                       FILTER,
                       TREMOLO,
                       CHORUS,
                       PHASER,
                       DISTORTION,
                       TAPE };
constexpr size_t kPanelLooks = 10;
struct PanelColors {
  Color plate, ink, quiet, accent; // what the controls lie on, what is written on it, and what is lit
  Color track;                     // the unlit part of a control
  Color cap, pointer;              // a knob
  Color screen, screen_ink;        // a graph
};

struct SynthPalette {
  // State, each with its dim form (paused; armed or stopping).
  Color state_playing;
  Color state_playing_dim;
  Color state_recording;
  Color state_recording_dim;

  // Pattern editor rows: beat and bar accents, as tones.
  Color grid_beat_fg;
  Color grid_beat_bg;
  Color grid_bar_fg;
  Color grid_bar_bg;

  TrackPalette tracks = TrackPalette::modern();

  // The bar a view's heading is written on.
  Color heading_bg;
  // The border and hatching of the outline's key-hint panel: quieter than a heading's bar.
  Color panel_border;
  // The key chips of the outline's key-hint panel, by what the key does: go somewhere or add, play,
  // stop or delete, choose, explain.
  Color key_go_bg, key_play_bg, key_stop_bg, key_pick_bg, key_info_bg;

  Color command_column;
  // An effect command the engine doesn't accept (Command::isValid()).
  Color invalid_command;
  Color text_on_track;
  // Track flags, the mark on a track Live View has taken over, and locators.
  Color mute;
  Color solo;
  Color monitor;
  Color clip_override;
  Color locator;
  Color locator_bg;
  Color locator_mark;
  // The pattern editor's data columns: local fx, velocity, delay.
  Color data_fx;
  Color data_velocity;
  Color data_delay;
  // The comma arrows of a note name (↑ ↓ and the sharps and flats that carry one).
  Color comma_up;
  Color comma_down;

  std::array<PanelColors, kPanelLooks> panels;

  static PanelColors plainPanel(const cellui::Theme & t) {
    return {t.surface_raised, t.text_primary, t.text_secondary, t.accent, t.surface_base.blend(0.3f, t.text_disabled), t.surface_panel, t.text_primary, t.surface_base, t.text_secondary};
  }
  // Every set in the order of PanelLook, the first the theme's own.
  static std::array<PanelColors, kPanelLooks> darkPanels(const cellui::Theme & t) {
    auto c = [](const char * hex) { return Color(hex); };
    return {plainPanel(t),
            PanelColors{c("#1d4a4c"), c("#e6f2ee"), c("#9cc4bf"), c("#6fe3d2"), c("#12302f"), c("#0f2526"), c("#f3ead2"), c("#0b1f20"), c("#8fc9c0")},
            PanelColors{c("#35285a"), c("#efeaff"), c("#b5a6e0"), c("#b993ff"), c("#1f1739"), c("#4b3b7c"), c("#ffffff"), c("#140e26"), c("#a894dc")},
            PanelColors{c("#7a3d17"), c("#fbeed3"), c("#e2bb8c"), c("#ffd08a"), c("#4a230b"), c("#2a1507"), c("#fbeed3"), c("#2a1507"), c("#e2bb8c")},
            PanelColors{c("#5b6d80"), c("#f4f8fc"), c("#c4d2df"), c("#9fdcff"), c("#3a4754"), c("#26303a"), c("#ffffff"), c("#18212a"), c("#a9bccd")},
            PanelColors{c("#d9cba6"), c("#33291a"), c("#6d5d40"), c("#a3411f"), c("#b3a47d"), c("#4a3c26"), c("#fff6df"), c("#33291a"), c("#d9cba6")},
            PanelColors{c("#1f4391"), c("#edf3ff"), c("#a5bdf0"), c("#8fc1ff"), c("#122a60"), c("#0d1c42"), c("#ffffff"), c("#0a1734"), c("#90aee8")},
            PanelColors{c("#7a2560"), c("#ffeefa"), c("#e2a3cd"), c("#ff9be0"), c("#4b1239"), c("#2f0a24"), c("#ffffff"), c("#250519"), c("#d793bf")},
            PanelColors{c("#c9a41c"), c("#1c1705"), c("#574913"), c("#1c1705"), c("#97790f"), c("#1c1705"), c("#ffe27a"), c("#1c1705"), c("#e0c04a")},
            PanelColors{c("#4a2f1e"), c("#f4e6c8"), c("#c5a67f"), c("#f0c987"), c("#2d1b10"), c("#efe0bf"), c("#4a2f1e"), c("#20120a"), c("#cdb08a")}};
  }
  static std::array<PanelColors, kPanelLooks> lightPanels(const cellui::Theme & t) {
    auto c = [](const char * hex) { return Color(hex); };
    return {plainPanel(t),
            PanelColors{c("#a9d8d3"), c("#0d3436"), c("#3a6b6c"), c("#0b6f6d"), c("#7db7b1"), c("#1f5557"), c("#f3ead2"), c("#e4f4f1"), c("#2f6263")},
            PanelColors{c("#d3c6f2"), c("#291a55"), c("#62529a"), c("#6a37d6"), c("#ab9adb"), c("#5a43a0"), c("#ffffff"), c("#f3eeff"), c("#5d4b97")},
            PanelColors{c("#ecae78"), c("#3b1c06"), c("#7a4519"), c("#9c3c00"), c("#c98853"), c("#5b2c0c"), c("#fbeed3"), c("#fdf0e0"), c("#7a4519")},
            PanelColors{c("#c3d0dc"), c("#1b2732"), c("#4e6070"), c("#1a6f9e"), c("#9badbd"), c("#3d4d5b"), c("#ffffff"), c("#eef4f9"), c("#4e6070")},
            PanelColors{c("#efe4c6"), c("#33291a"), c("#74643f"), c("#a3411f"), c("#cdbe94"), c("#5a4a2f"), c("#fff6df"), c("#fffaf0"), c("#74643f")},
            PanelColors{c("#b3c9f5"), c("#10275c"), c("#42609f"), c("#1a4fc0"), c("#85a4e0"), c("#234a98"), c("#ffffff"), c("#ecf2ff"), c("#42609f")},
            PanelColors{c("#f0b7dc"), c("#4b1239"), c("#8c4574"), c("#ad1f82"), c("#d187b8"), c("#7a2560"), c("#ffffff"), c("#ffeefa"), c("#8c4574")},
            PanelColors{c("#ecc93c"), c("#1c1705"), c("#6a5a17"), c("#1c1705"), c("#bf9f23"), c("#1c1705"), c("#ffe27a"), c("#fff6d2"), c("#6a5a17")},
            PanelColors{c("#c9a27c"), c("#2f1b0d"), c("#6b492c"), c("#7a3d10"), c("#a27b56"), c("#f4e6c8"), c("#4a2f1e"), c("#f8ecd8"), c("#6b492c")}};
  }

  // What the modern looks start from: the first look's roles.
  static SynthPalette base() {
    SynthPalette p;
    p.state_playing = Color("#50e070");
    p.state_playing_dim = Color("#2e7a3e");
    p.state_recording = Color("#ff3c3c");
    p.state_recording_dim = Color("#a04040");
    p.grid_beat_fg = Color("#c4c4c4");
    p.grid_beat_bg = Color("#232323");
    p.grid_bar_fg = Color("#ffffff");
    p.grid_bar_bg = Color("#323232");
    p.command_column = Color("#c67610");
    p.invalid_command = Color("#ff3c3c");
    p.text_on_track = Color("#ffffff");
    p.mute = Color("#ff5a5a");
    p.solo = Color("#ffdc5a");
    p.monitor = Color("#5ad2ff");
    p.clip_override = Color("#ff9a3c");
    p.locator = Color("#e03030");
    p.locator_bg = Color("#702020");
    p.locator_mark = Color("#c8c8c8");
    p.data_fx = Color("#d65cd6");
    p.data_velocity = Color("#bfa426");
    p.data_delay = Color("#42c1ea");
    p.comma_up = Color("#ff8a3d");
    p.comma_down = Color("#5ea0ff");
    return p;
  }

  // The modern look, given the generic theme it goes with (some roles are
  // that theme's own tones).
  static SynthPalette dark(const cellui::Theme & t) {
    SynthPalette p = base();
    p.tracks = TrackPalette::modern();
    p.panels = darkPanels(t);
    p.state_playing = Color("#009722");
    p.state_playing_dim = Color("#668666");
    p.state_recording = Color("#e23532");
    p.state_recording_dim = Color("#a46a64");
    p.text_on_track = Color("#010204");
    p.grid_beat_fg = t.text_secondary;
    p.grid_beat_bg = t.surface_panel;
    p.grid_bar_fg = t.text_primary;
    p.grid_bar_bg = t.surface_raised;
    p.heading_bg = Color("#384047");
    p.panel_border = Color("#22282d");
    p.key_go_bg = Color("#1f5663");
    p.key_play_bg = Color("#245a37");
    p.key_stop_bg = Color("#662d2d");
    p.key_pick_bg = Color("#473a6e");
    p.key_info_bg = Color("#62501f");
    p.command_column = Color("#d4963c");
    p.invalid_command = Color("#e23532");
    p.mute = Color("#e8746a");
    p.solo = Color("#e6ad00");
    p.monitor = t.accent;
    p.clip_override = Color("#e09036");
    p.locator = t.text_primary;
    p.locator_bg = t.surface_raised;
    p.locator_mark = t.text_secondary;
    p.data_fx = Color("#c58be0");
    p.data_velocity = Color("#d4b03c");
    p.data_delay = Color("#6cc4e0");
    p.comma_up = Color("#ff9a52");
    p.comma_down = Color("#6aa8ff");
    return p;
  }

  static SynthPalette light(const cellui::Theme & t) {
    SynthPalette p = dark(t);
    p.panels = lightPanels(t);
    p.heading_bg = t.surface_raised;
    p.panel_border = Color("#d2d4da");
    p.key_go_bg = Color("#bfe4ee");
    p.key_play_bg = Color("#c8e9cf");
    p.key_stop_bg = Color("#f4cbc8");
    p.key_pick_bg = Color("#ddd2f4");
    p.key_info_bg = Color("#f3e1b2");
    p.grid_bar_bg = Color("#dde0e7");
    p.command_column = Color("#c76a00");
    p.invalid_command = Color("#d01f1f");
    p.mute = Color("#ff3b30");
    p.solo = Color("#ff9500");
    p.clip_override = Color("#d97706");
    p.data_fx = Color("#9b3fc7");
    p.data_velocity = Color("#8a5a00");
    p.data_delay = Color("#0070a0");
    p.comma_up = Color("#b84a00");
    p.comma_down = Color("#1f55c4");
    return p;
  }

  // The tracker's roles in the terminal's 16 colours (8 with `eight`), as the generic theme `t` made them
  // (Theme::ansi16()): light or dark by that theme's text against its background.
  static SynthPalette ansi16(const cellui::Theme & t, bool eight = false) {
    auto luma = [](const Color & c) { return 0.2126 * c.getRed() + 0.7152 * c.getGreen() + 0.0722 * c.getBlue(); };
    bool light = luma(t.surface_base) > luma(t.text_primary);
    auto c = [&](int i) { return cellui::ansi16Color(eight && i >= 8 ? (i == 8 ? 0 : i - 8) : i); };
    SynthPalette p = dark(t);
    // Sixteen colours have no hues to spare: every panel is the theme's.
    p.panels.fill({t.surface_panel, t.text_primary, t.text_secondary, t.accent, t.text_disabled, t.surface_raised, t.text_primary, t.surface_base, t.text_secondary});
    p.tracks = eight ? TrackPalette::ansi8() : TrackPalette::ansi16();
    p.heading_bg = t.surface_raised;
    p.panel_border = t.text_disabled;
    p.key_go_bg = p.key_play_bg = p.key_stop_bg = p.key_pick_bg = p.key_info_bg = t.button_bg;
    p.grid_beat_fg = t.text_primary;
    p.grid_beat_bg = t.surface_panel;
    p.command_column = c(3);
    p.text_on_track = c(0);
    p.data_fx = light ? c(5) : c(13);
    p.data_velocity = c(3);
    p.data_delay = c(6);
    if (!light) {
      // With 8 colours the bright forms are gone: a paused or stopping state takes the text colour or
      // another hue, and the bar rows blue, to stay apart from what they are the dim of.
      p.state_playing = c(10);
      p.state_playing_dim = eight ? c(7) : c(2);
      p.state_recording = c(9);
      p.state_recording_dim = eight ? c(5) : c(1);
      p.grid_bar_fg = c(15);
      p.grid_bar_bg = eight ? c(4) : c(8);
      p.mute = c(9);
      p.solo = c(11);
      p.monitor = c(14);
      p.clip_override = c(3);
      p.locator = c(15);
      p.locator_bg = c(8);
      p.locator_mark = c(7);
      p.comma_up = c(11);
      p.comma_down = c(12);
    } else {
      p.state_playing = c(2);
      p.state_playing_dim = eight ? c(0) : c(10);
      p.state_recording = c(1);
      p.state_recording_dim = eight ? c(5) : c(9);
      p.grid_bar_fg = t.text_primary;
      p.grid_bar_bg = c(7);
      p.mute = c(1);
      p.solo = c(3);
      p.monitor = c(4);
      p.clip_override = c(3);
      p.locator = t.text_primary;
      p.locator_bg = c(7);
      p.locator_mark = c(8);
      p.comma_up = c(3);
      p.comma_down = c(4);
    }
    p.invalid_command = p.mute; // red in both branches
    return p;
  }
};

// A generic theme with the tracker's palette that goes with it.
struct Theme {
  cellui::Theme base;
  SynthPalette palette;

  static Theme dark() {
    auto t = cellui::Theme::dark();
    return {t, SynthPalette::dark(t)};
  }
  static Theme light() {
    auto t = cellui::Theme::light();
    return {t, SynthPalette::light(t)};
  }
  // The terminal's own 16 colours (8 with `eight`); its text and background colours where it said what they are.
  static Theme ansi16(const std::optional<Color> & default_fg = std::nullopt, const std::optional<Color> & default_bg = std::nullopt,
                      bool eight = false) {
    auto t = cellui::Theme::ansi16(default_fg, default_bg, eight);
    return {t, SynthPalette::ansi16(t, eight)};
  }

  // What the display says about itself that a theme can use: the terminal's own text and background colours.
  struct Hints {
    std::optional<Color> default_fg, default_bg;
  };

  // The names a setting or command line can give. "ansi16" and "ansi8" take the terminal's own colours from `hints`.
  static bool byName(const std::string & name, Theme & out, const Hints & hints = {}) {
    if (name == "dark")
      out = dark();
    else if (name == "light")
      out = light();
    else if (name == "ansi16")
      out = ansi16(hints.default_fg, hints.default_bg, false);
    else if (name == "ansi8")
      out = ansi16(hints.default_fg, hints.default_bg, true);
    else
      return false;
    return true;
  }
};
