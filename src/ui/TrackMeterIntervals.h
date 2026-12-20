#pragma once

#include "../state/PlaybackInfo.h"
#include "LevelMeter.h"

#include <unordered_map>

// One set of accumulated measurements for all views of a track. A snapshot
// arrives independently of the display rate; every view sees the same peak.
class TrackMeterIntervals {
 public:
  void feed(const PlaybackInfo & info) {
    for (auto & [id, meter] : pending_)
      if (!info.trackInfos().contains(id)) meter.feed(0.0f);
    for (auto & [id, track] : info.trackInfos())
      pending_[id].feed(track.getMeterValue(), track.isClipping());
  }

  void present() {
    readings_.clear();
    for (auto & [id, meter] : pending_) readings_[id] = meter.take();
  }

  bool hasReading(int id) const { return readings_.contains(id); }

  level_meter::IntervalReading reading(int id) const {
    auto it = readings_.find(id);
    return it == readings_.end() ? level_meter::IntervalReading{} : it->second;
  }

  void clear() {
    pending_.clear();
    readings_.clear();
  }

 private:
  std::unordered_map<int, level_meter::IntervalMeter> pending_;
  std::unordered_map<int, level_meter::IntervalReading> readings_;
};
