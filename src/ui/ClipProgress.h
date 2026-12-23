#ifndef _CLIPPROGRESS_H_
#define _CLIPPROGRESS_H_

#include "../playback/ClipPlayer.h"

#include <algorithm>
#include <cmath>
#include <optional>
#include <string>

#include <fmt/format.h>

// How far a track's clip has played, as its track status says it: a looping clip has a pass that comes round again
// (a pie, the passes played before it, the loop's length in beats), a one-shot runs out (a bar, the time left).
struct ClipProgress {
  bool looping = false;
  float fraction = 0.0f; // of the pass, or of the one-shot
  std::string before, after; // the text at the left and the right of the gauge

  bool operator==(const ClipProgress & o) const = default;
};

// None for a track with no clip playing: nothing launched, a one-shot that has ended, or a fresh take, whose length
// is not known yet. `beat_rows` is the rows in a beat, `row_seconds` how long a row lasts.
inline std::optional<ClipProgress> clipProgress(const ClipPlayer::Playhead & playhead, int beat_rows, float row_seconds) {
  if (playhead.clip_index < 0 || playhead.row < 0 || playhead.elapsed < 0) return std::nullopt;
  const int length = std::max(1, playhead.length);
  ClipProgress progress;
  progress.looping = playhead.looping;
  progress.fraction = std::clamp(static_cast<float>(playhead.row) / static_cast<float>(length), 0.0f, 1.0f);
  if (playhead.looping) {
    progress.before = std::to_string(playhead.elapsed / length);
    progress.after = fmt::format("{:.4g}", static_cast<double>(length) / std::max(1, beat_rows));
  } else {
    // Rounded up, so it says 0:00 only at the end.
    const int seconds = static_cast<int>(std::ceil(static_cast<float>(std::max(0, length - playhead.row)) * row_seconds - 1e-3f));
    progress.after = fmt::format("{}:{:02}", seconds / 60, seconds % 60);
  }
  return progress;
}

#endif
