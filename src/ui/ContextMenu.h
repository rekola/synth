#pragma once

#include <cellui/Command.h>

#include <functional>
#include <string>
#include <utility>
#include <vector>

// A context menu a widget asks the root to show where the pointer is (`postToRoot(OpenContextMenu{...})`): the
// root opens a cellui `PopupMenu` there. An item that names an application command runs it through the application
// once the menu has closed, as the palette does; one with only an `action` is a local callback for what depends on
// the context the menu was opened in. A widget names what is on offer, never how it is shown.
struct ContextMenuItem {
  std::string label; // empty with `separator`
  std::function<void()> action;
  bool enabled = true;
  bool separator = false;
  cellui::Command command{};

  static ContextMenuItem line() { return {"", nullptr, true, true}; }
  static ContextMenuItem named(std::string label, std::string command) {
    return {std::move(label), nullptr, true, false, cellui::Command{std::move(command)}};
  }
};

struct OpenContextMenu {
  std::vector<ContextMenuItem> items;
  int row = 0, col = 0; // the screen cell the pointer is on
};
