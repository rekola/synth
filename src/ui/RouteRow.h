#ifndef _ROUTEROW_H_
#define _ROUTEROW_H_

#include "StyleProvider.h"

#include "../model/Routing.h"

#include <cellui/Button.h>
#include <cellui/ControlSkin.h>
#include <cellui/DropDown.h>
#include <cellui/SegmentedControl.h>
#include <cellui/Stepper.h>

#include <string>
#include <vector>

// A routing at its destination, in two rows: what it moves and where it is
// kept, then the source, the depth, the sides and the way to remove it.
class RouteRow : public cellui::Widget {
 public:
  // `sources`: what can be chosen, by the names shown.
  RouteRow(cellui::ChildOf parent, std::vector<std::string> sources, ParameterDescriptor::Offset offset);

  static constexpr int kRows = 2;

  void setText(std::string title, std::string note);
  void show(int source, const Routing & routing);
  void restyle(const cellui::ControlSkin & skin, const cellui::Color & quiet);
  void arrange(int cols);
  std::vector<cellui::Widget *> controls();

  cellui::DropDown source;
  cellui::Stepper depth;
  cellui::SegmentedControl sides;
  cellui::Button remove;

 protected:
  void onResize() override { draw(); }

 private:
  void draw();

  std::string title_, note_;
  cellui::Color bg_, ink_, quiet_;
};

#endif
