#pragma once

#include "Glyphs.h"

#include "../playback/ClipPlayer.h"

#include <fmt/format.h>

#include <algorithm>
#include <string>

// What a track's status row under its clips says: whether its stop button has
// anything to stop, the input it monitors, and how far the clip it plays has got.
struct TrackStatus {
  enum class Input { NONE, KEYS, AUDIO };
  static constexpr int kBarCols = 4;

  // The stop button: whether there is a clip for it to stop, or one waiting
  // for its bar to.
  enum class Stop { IDLE, ACTIVE, QUEUED };

  Input input = Input::NONE;
  Stop stop = Stop::IDLE;
  // A looping clip: the pass it is on, the quarter of it reached (a pie) and
  // its length in beats. A one-shot: a bar filling up, and the time left.
  std::string text;
  // Eighths of a cell filled of the one-shot's bar, or -1 where there is no bar.
  int bar_eighths = -1;
  bool paused = false;

  bool operator==(const TrackStatus &) const = default;

  const char * inputGlyph() const {
    return input == Input::KEYS ? glyph::kKeyboard : input == Input::AUDIO ? glyph::kMicrophone
                                                                           : nullptr;
  }

  // The bar as kBarCols cells of text.
  std::string bar() const {
    std::string cells;
    for (int i = 0; i < kBarCols; i++) cells += glyph::kLeftBlocks[std::clamp(bar_eighths - 8 * i, 0, 8)];
    return cells;
  }

  // `length` is the clip's, in rows. Nothing for a take, which has no length
  // yet, or a one-shot that has ended.
  void setPlayback(const ClipPlayer::Playhead & playhead, int length, int rows_per_beat, float row_seconds) {
    if (playhead.elapsed < 0 || playhead.row < 0 || length <= 0) return;
    if (playhead.looping) {
      const char * pie = glyph::kPies[std::clamp(playhead.row * 4 / length, 0, 3)];
      auto beats = length % rows_per_beat ? fmt::format("{:.1f}", static_cast<double>(length) / rows_per_beat) : std::to_string(length / rows_per_beat);
      text = fmt::format("{:>3} {} {}", playhead.elapsed / length + 1, pie, beats);
    } else {
      auto left = static_cast<int>(static_cast<float>(length - playhead.row) * row_seconds + 0.5f);
      bar_eighths = std::clamp(playhead.row * kBarCols * 8 / length, 0, kBarCols * 8);
      text = fmt::format("{}:{:02}", left / 60, left % 60);
    }
  }
};
