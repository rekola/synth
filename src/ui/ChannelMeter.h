#pragma once

#include <cellui/Charts.h>
#include <cellui/Widget.h>

#include "ChannelLevels.h"

#include <array>
#include <chrono>
#include <string>
#include <vector>

// The scope row's raw per-channel volume meter: one sparkline, a bar for each channel
// with its own smoothing and peak marker, and the legend written over the bars on the bottom row.
// The channels' levels are audio; how a sparkline is drawn is the display's.
class ChannelMeter : public cellui::Widget {
 public:
  // The channels there is room for: order-3 ambisonic plus AuxA/AuxB.
  static constexpr size_t kMaxChannels = ChannelLevels::kMaxChannels;

  ChannelMeter(cellui::Plane & parent, const cellui::Charts & charts) : Widget(parent), charts_(charts) {}

  // A cell renderer selects direct measurements instead of animated ballistics.
  void setMeterBudget(const cellui::Charts * cells) {
    cell_charts_ = cells;
    levels_.setDirect(cells != nullptr);
  }

  // A fresh reading, one linear RMS per channel (missing ones are silent),
  // and the legend for it. Redraws.
  void setLevels(const std::vector<float> & rms, const std::string & label);

  // setLevels() in two parts: feed() takes a reading into the smoothing and the
  // peak hold (cheap, for every reading), show() draws what they hold now.
  void feed(const std::vector<float> & rms);
  void show(const std::string & label);

  // True when every bar and peak marker has fallen to nothing, so a further
  // silent reading would change nothing; until then setLevels() has to keep
  // being called for the bars to keep falling.
  bool atRest() const { return levels_.atRest(); }

  // Forgets every level and peak. Redraws, with the legend `label`.
  void clear(const std::string & label) {
    levels_.clear();
    setLevels({}, label);
  }

 private:
  const cellui::Charts & charts_;
  const cellui::Charts * cell_charts_ = nullptr;
  ChannelLevels levels_;
};
