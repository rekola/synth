#include "RouteRow.h"

#include "../model/SongSource.h"

#include <cellui/Utf8.h>

#include <algorithm>

namespace {

cellui::ValueScale depthScale(ParameterDescriptor::Offset offset) {
  using Offset = ParameterDescriptor::Offset;
  const float limit = maxRoutingDepth(offset);
  const char * unit = offset == Offset::CENTS ? " ct" : offset == Offset::DECIBELS ? " dB" : " oct";
  auto scale = cellui::ValueScale::number(-limit, limit, offset == Offset::OCTAVES ? 2 : 0, unit);
  std::vector<float> up;
  if (offset == Offset::CENTS) up = {5, 10, 15, 20, 30, 40, 50, 75, 100, 200, 300, 500, 700, 1200, 2400};
  else if (offset == Offset::DECIBELS) up = {1, 2, 3, 4, 6, 9, 12, 18, 24, 36, 48};
  else up = {0.25f, 0.5f, 0.75f, 1, 1.5f, 2, 2.5f, 3, 4, 5, 6, 8};
  for (auto it = up.rbegin(); it != up.rend(); ++it) scale.stops.push_back(-*it);
  scale.stops.push_back(0);
  scale.stops.insert(scale.stops.end(), up.begin(), up.end());
  return scale;
}

constexpr int kSourceCols = 12, kDepthCols = 14, kIndent = 2;

} // namespace

RouteRow::RouteRow(cellui::ChildOf parent, std::vector<std::string> sources, ParameterDescriptor::Offset offset)
    : Widget(parent), source(cellui::ChildOf{*this}, "Source", std::move(sources)), depth(cellui::ChildOf{*this}, "Depth", depthScale(offset)),
      sides(cellui::ChildOf{*this}, "Sides", {"One side", "Both"}), remove(cellui::ChildOf{*this}, "Remove") {
  depth.setDefaultValue(0.0f);
}

void RouteRow::setText(std::string title, std::string note) {
  if (title == title_ && note == note_) return;
  title_ = std::move(title);
  note_ = std::move(note);
  draw();
}

void RouteRow::show(int chosen, const Routing & routing) {
  source.select(chosen);
  if (!depth.turning()) depth.setValue(routing.depth);
  sides.setSelected(routing.two_sided ? 1 : 0);
  sides.setVisible(routing.source != kAftertouchSource); // pressure has one side
}

void RouteRow::restyle(const cellui::ControlSkin & skin, const cellui::Color & quiet) {
  bg_ = skin.background.value_or(bg_);
  ink_ = skin.ink.value_or(ink_);
  quiet_ = quiet;
  depth.setSkin(skin);
  sides.setSkin(skin);
  draw();
}

void RouteRow::arrange(int cols) {
  resize(kRows, cols);
  int col = kIndent;
  const auto put = [&](cellui::Widget & widget, int width) {
    widget.resize(1, width);
    widget.place(1, col);
    col += width + 1;
  };
  put(source, kSourceCols);
  put(depth, kDepthCols);
  put(sides, sides.preferredWidth());
  put(remove, remove.preferredWidth());
}

std::vector<cellui::Widget *> RouteRow::controls() { return {&source, &depth, &sides, &remove}; }

void RouteRow::draw() {
  const auto [rows, cols] = getDim();
  if (rows <= 0 || cols <= kIndent) return;
  setBgColor(bg_);
  erase();
  fill();
  setFgColor(ink_);
  putstr(0, kIndent, cellui::utf8::truncateToWidth(title_, cols - kIndent));
  const int at = kIndent + cellui::utf8::displayWidth(title_) + 2;
  if (at < cols) {
    setFgColor(quiet_);
    putstr(0, at, cellui::utf8::truncateToWidth(note_, cols - at));
  }
}
