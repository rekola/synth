#pragma once

#include "LevelMeter.h"

#include <cellui/SparklineImage.h>

#include <array>
#include <vector>

// The channel meter's state, no drawing: a bar for each channel with its own smoothing and peak marker. The UI
// drawer on the visualization thread (MeterSlotSink) holds one.
class ChannelLevels {
 public:
  // The channels there is room for: order-3 ambisonic plus AuxA/AuxB.
  static constexpr size_t kMaxChannels = 18;
  // The bars fall faster than the other meters', to follow the scope row's quick spectrum.
  static constexpr float kReleaseDbPerSecond = 140.0f;

  // A reading, one linear RMS per channel (missing ones are silent).
  void feed(const std::vector<float> & rms, float block_duration_seconds) {
    // Ballistics follow audio time, not visualization-thread scheduling. A delayed or
    // burst-drained event queue must not turn into a large one-frame release step.
    const float dt = std::clamp(block_duration_seconds, 0.0f, 0.25f);
    for (size_t i = 0; i < kMaxChannels; i++) {
      auto & channel = channels_[i];
      float level = i < rms.size() ? rms[i] : 0.0f;
      channel.latest_rms = level;
      if (direct_) {
        channel.interval.feed(level);
        continue;
      }
      channel.reading.fraction = level_meter::fraction(channel.ballistics.update(level, dt));
      channel.reading.peak = channel.peak_hold.update(channel.reading.fraction, dt);
    }
  }

  void setDirect(bool direct) {
    if (direct_ == direct) return;
    for (auto & channel : channels_) {
      if (direct) {
        channel.interval.feed(channel.latest_rms);
        channel.transition_peak = std::max(channel.transition_peak, channel.reading.peak);
      } else {
        const auto pending = channel.interval.take();
        channel.transition_peak = std::max({channel.transition_peak, channel.reading.peak, pending.peak});
        channel.interval = {};
        channel.ballistics = level_meter::Ballistics{kReleaseDbPerSecond};
        channel.ballistics.update(channel.latest_rms, 0.25f);
        channel.peak_hold = {};
        channel.peak_hold.update(channel.transition_peak, 0.0f);
      }
    }
    direct_ = direct;
  }

  void present() {
    for (auto & channel : channels_) {
      if (direct_) {
        auto reading = channel.interval.take();
        channel.reading = {reading.level, reading.peak};
      }
      channel.reading.peak = std::max(channel.reading.peak, channel.transition_peak);
      channel.transition_peak = 0.0f;
    }
  }

  // Forgets every level and peak.
  void clear() { channels_ = {}; }

  // True when every bar and peak marker has fallen to nothing.
  bool atRest() const {
    return std::all_of(channels_.begin(), channels_.end(), [](const Channel & c) { return c.reading.fraction == 0.0f && c.reading.peak == 0.0f && c.interval.atRest() && c.transition_peak == 0.0f; });
  }

  // The first `count` channels' bars.
  std::vector<cellui::SparklineReading> readings(size_t count) const {
    std::vector<cellui::SparklineReading> out;
    for (size_t i = 0; i < std::min(kMaxChannels, count); i++) out.push_back(channels_[i].reading);
    return out;
  }

 private:
  struct Channel {
    level_meter::Ballistics ballistics{kReleaseDbPerSecond};
    level_meter::PeakHold peak_hold;
    level_meter::IntervalMeter interval;
    cellui::SparklineReading reading;
    float latest_rms = 0.0f, transition_peak = 0.0f;
  };
  std::array<Channel, kMaxChannels> channels_;
  bool direct_ = false;
};
