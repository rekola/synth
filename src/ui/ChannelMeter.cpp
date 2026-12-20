#include "ChannelMeter.h"

#include <cellui/Plane.h>
#include <cellui/StyleProvider.h>

#include <algorithm>

void ChannelMeter::setLevels(const std::vector<float> & rms, const std::string & label) {
  feed(rms);
  show(label);
}

void ChannelMeter::feed(const std::vector<float> & rms) { levels_.feed(rms, std::chrono::steady_clock::now()); }

void ChannelMeter::show(const std::string & label) {
  auto [rows, cols] = getDim();
  if (rows <= 0 || cols <= 0) return;
  auto & styles = getPlane().getStyles();
  setBgColor(styles.window_bg_color);
  erase();
  fill();

  // The bars take every row; the legend is the chart's own, over the bottom one.
  cellui::SparklineLook look{styles.window_bg_color, std::nullopt, label};
  // One sparkline, two bars to a cell, as many as fit.
  levels_.present();
  auto readings = levels_.readings(static_cast<size_t>(2 * cols));
  (cell_charts_ ? *cell_charts_ : charts_).drawSparkline(getPlane(), 0, 0, rows, readings, look, 0, rows, 1);
}
