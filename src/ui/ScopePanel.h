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
  ScopePanel(cellui::Plane & parent, const std::string & title) : Widget(parent), title_(*this), name_(title) { updateTitle(); }

  // Keep the scope's footprint and title, with a quiet text indication.
  void setPaused(bool paused) {
    if (paused_ == paused) return;
    paused_ = paused;
    updateTitle();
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
    setBgColor(getPlane().getStyles().window_bg_color);
    fill();
    title_.resize(std::min(1, rows), cols).move(0, 0);
    updateTitle();
    for (cellui::Widget * widget : fitted_) place(*widget);
  }

 private:
  void updateTitle() {
    title_.setColors(paused_ ? &cellui::StyleProvider::window_fg_color : &cellui::StyleProvider::window_accent_fg_color,
                     &cellui::StyleProvider::heading_bg_color);
    auto text = name_ + (paused_ ? " - Paused" : "");
    if (paused_ && getDim().second <= static_cast<int>(text.size())) text = "Paused";
    title_.setText(" " + text);
  }

  void place(cellui::Widget & widget) {
    auto [rows, cols] = getDim();
    widget.resize(std::max(0, rows - kContentRow), cols).move(kContentRow, 0);
  }

  cellui::Label title_;
  std::string name_;
  bool paused_ = false;
  std::vector<cellui::Widget *> fitted_;
};
