#pragma once

#include <functional>
#include <string>
#include <vector>

// A context menu a widget asks the root to show where the pointer is (`postToRoot(OpenContextMenu{...})`): the
// root opens a cellui `PopupMenu` there and runs the chosen item's action once the menu has closed. A widget names
// what is on offer, never how it is shown.
struct ContextMenuItem {
  std::string label; // empty with `separator`
  std::function<void()> action;
  bool enabled = true;
  bool separator = false;

  static ContextMenuItem line() { return {"", nullptr, true, true}; }
};

struct OpenContextMenu {
  std::vector<ContextMenuItem> items;
  int row = 0, col = 0; // the screen cell the pointer is on
};
