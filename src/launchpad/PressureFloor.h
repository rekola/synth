#ifndef _PRESSUREFLOOR_H_
#define _PRESSUREFLOOR_H_

#include <algorithm>
#include <cmath>

// A pad has one force sensor, so what it reports just after a hard strike is
// nearly the strike's velocity. The pressure meant is what lies above a floor:
// it starts at the velocity and follows the readings down, never up, for as
// long as the pad is held. The rest of the sensor's range is the whole of the
// pressure, so a pad struck at the maximum has none to give.
class PressureFloor {
 public:
  // All values are 7-bit, as the pad reports them.
  explicit PressureFloor(int velocity = 0) : floor_(static_cast<float>(velocity)), smoothed_(static_cast<float>(velocity)) {}

  int feed(int reading) {
    constexpr float kSmoothing = 0.3f, kMax = 127.0f;
    // Smoothed first, so that one noisy low reading does not drop the floor.
    smoothed_ += kSmoothing * (static_cast<float>(reading) - smoothed_);
    floor_ = std::min(floor_, smoothed_);
    const float room = kMax - floor_;
    if (room <= 0.0f) return 0;
    return std::clamp(static_cast<int>(std::lround((smoothed_ - floor_) / room * kMax)), 0, 127);
  }

 private:
  float floor_, smoothed_;
};

#endif
