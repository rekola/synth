#include "RouteRow.h"

#include <cellui/Utf8.h>

#include <algorithm>

namespace {

cellui::ValueScale depthScale() {
  auto scale = cellui::ValueScale::number(-16.0f, 16.0f, 2, " oct");
  scale.stops = {-8, -6, -5, -4, -3, -2.5f, -2, -1.5f, -1, -0.75f, -0.5f, -0.25f, 0, 0.25f, 0.5f, 0.75f, 1, 1.5f, 2, 2.5f, 3, 4, 5, 6, 8};
  return scale;
}

constexpr int kSourceCols = 12, kDepthCols = 14, kIndent = 2;

} // namespace

RouteRow::RouteRow(cellui::ChildOf parent, std::vector<std::string> sources)
    : Widget(parent), source(cellui::ChildOf{*this}, "Source", std::move(sources)), depth(cellui::ChildOf{*this}, "Depth", depthScale()),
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
