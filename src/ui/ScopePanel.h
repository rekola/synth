#pragma once

#include <cellui/Label.h>
#include <cellui/StyleProvider.h>
#include <cellui/Widget.h>

#include <algorithm>
#include <memory>
#include <string>
#include <vector>

// A scope under its title bar, on one plane: the title is the first row and the scope's widgets
// (and image slots) are made on `contentPlane()`, below it. The panel is placed, resized and
// shown or hidden as a whole, and what it holds follows (`fit()` widgets fill the rows under the
// title), so no layout code positions a title and its scope separately.
class ScopePanel : public cellui::Widget {
 public:
  ScopePanel(cellui::Plane & parent, const std::string & title) : Widget(parent), title_(*this) {
    title_.setColors(&cellui::StyleProvider::window_accent_fg_color, &cellui::StyleProvider::heading_bg_color);
    title_.setText(" " + title);  // one cell in
  }

  // The plane the scope's widgets and slots are made on; the first row of it is the title's.
  cellui::Plane & contentPlane() { return getPlane(); }
  // Row of the first content row.
  static constexpr int kContentRow = 1;

  // `widget` (made on contentPlane()) always fills the panel under the title.
  void fit(cellui::Widget & widget) {
    fitted_.push_back(&widget);
    place(widget);
  }

 protected:
  void onResize() override {
    auto [rows, cols] = getDim();
    title_.resize(std::min(1, rows), cols).move(0, 0);
    for (cellui::Widget * widget : fitted_) place(*widget);
  }

 private:
  void place(cellui::Widget & widget) {
    auto [rows, cols] = getDim();
    widget.resize(std::max(0, rows - kContentRow), cols).move(kContentRow, 0);
  }

  cellui::Label title_;
  std::vector<cellui::Widget *> fitted_;
};
