#ifndef _MODULATIONCURVE_H_
#define _MODULATIONCURVE_H_

#include "../model/CurveSpec.h"
#include "RenderContext.h"

#include <algorithm>
#include <cmath>
#include <vector>

// A renderer borrows one slot for each curve used simultaneously. Normal
// device blocks never allocate, including when a routing is first enabled.
// Larger offline blocks can still be rendered.
class ModulationScratch {
 public:
  float * data(int frames) {
    if (frames <= static_cast<int>(realtime_.size())) return realtime_.data();
    overflow_.resize(static_cast<size_t>(frames));
    return overflow_.data();
  }

 private:
  std::array<float, 16384> realtime_{};
  std::vector<float> overflow_;
};

// What a parameter's routings add over one block, at each frame. Its
// value is found every kStep frames counted from the start of the row, with
// straight lines between, so it does not depend on the size of the blocks.
class ModulationCurve {
 public:
  static constexpr int kStep = 64;

  explicit ModulationCurve(int sample_rate) : sample_rate_(sample_rate), ramp_frames_(std::max(1, static_cast<int>(dsp::kLfoJumpSeconds * sample_rate))) {}

  // The routings from the next block on, none with null or an empty one.
  void set(const CurveSpec * spec) {
    const CurveSpec wanted = spec ? *spec : CurveSpec{};
    if (wanted == spec_) return;
    spec_ = wanted;
    if (rendered_) changed_ = true;
  }
  // What is heard is another parameter's: it starts from the base again.
  void restart() {
    last_ = 0.0f;
    ramp_left_ = 0;
  }

  // The offsets for the `frames` frames of the block, or null when there is
  // nothing to add. A changed setting or a jump of the position is crossed in
  // a few milliseconds. Once a block.
  const float * render(int frames, const RenderContext & context, int track_id, ModulationScratch & scratch) {
    rendered_ = true;
    const int free_samples = std::max(1, context.getChannelConfiguration().getSampleInterval(static_cast<int>(context.getBpm(0))));
    if (spec_.empty() && !changed_ && ramp_left_ == 0 && last_ == 0.0f) {
      following_ = false;
      free_rows_ += static_cast<double>(frames) / free_samples;
      return nullptr;
    }
    auto * values = scratch.data(frames);

    auto & rows = context.getRows();
    auto * origins = context.findOrigins(track_id);
    for (int from = 0; from < frames;) {
      const RowStart * row = rows.at(from);
      const PhaseOrigin * origin = origins ? origins->at(from) : nullptr;
      // Before the transport has run, the rows go by at the song's tempo.
      int row_samples = free_samples, anchor = 0;
      double anchor_rows = free_rows_;
      if (row) {
        row_samples = std::max(1, row->row_samples);
        anchor = row->row_frame;
        anchor_rows = origin && origin->launch_clock >= 0 ? row->live_clock - origin->launch_clock : row->row;
      }
      auto position = [&](int frame) { return anchor_rows + static_cast<double>(frame - anchor) / row_samples; };

      const int since = from - anchor;
      const int grid = anchor + (since >= 0 ? since / kStep : -((-since + kStep - 1) / kStep)) * kStep;
      int end = std::min(frames, grid + kStep);
      end = rows.nextAfter(from, end);
      if (origins) end = origins->nextAfter(from, end);

      const double rows_per_second = static_cast<double>(sample_rate_) / row_samples;
      const double tempo_rows_per_second = static_cast<double>(sample_rate_) / free_samples;
      auto value = [&](int frame) {
        float sum = 0.0f;
        for (const auto & term : spec_.terms()) {
          // Hertz count the song's time at its tempo, which swing does not move.
          float wave = sourceValue(term.source, position(frame), timedInSeconds(term.source) ? tempo_rows_per_second : rows_per_second);
          if (!term.two_sided) wave = 0.5f * (wave + 1.0f);
          sum += wave * term.depth;
        }
        return sum;
      };

      // A change of tempo moves where a speed in hertz is in its cycle.
      if (tempo_samples_ != free_samples) {
        for (const auto & term : spec_.terms())
          if (following_ && timedInSeconds(term.source)) changed_ = true;
        tempo_samples_ = free_samples;
      }
      if (changed_ || (following_ && std::fabs(position(from) - expected_rows_) > 0.05)) {
        ramp_from_ = last_;
        ramp_left_ = ramp_frames_;
        changed_ = false;
      }

      const float a = value(grid), b = value(grid + kStep);
      const float step = (b - a) / kStep;
      for (int i = from; i < end; i++) {
        float v = a + step * static_cast<float>(i - grid);
        if (ramp_left_ > 0) {
          v = ramp_from_ + (v - ramp_from_) * (1.0f - static_cast<float>(ramp_left_) / static_cast<float>(ramp_frames_));
          ramp_left_--;
        }
        values[static_cast<size_t>(i)] = v;
      }
      last_ = values[static_cast<size_t>(end - 1)];
      expected_rows_ = position(end);
      following_ = true;
      from = end;
    }
    free_rows_ += static_cast<double>(frames) / free_samples;
    return values;
  }

 private:
  int sample_rate_;
  int ramp_frames_;
  int tempo_samples_ = 0;
  CurveSpec spec_;
  double free_rows_ = 0.0, expected_rows_ = 0.0;
  float last_ = 0.0f, ramp_from_ = 0.0f;
  int ramp_left_ = 0;
  bool rendered_ = false, changed_ = false, following_ = false;
};

#endif
