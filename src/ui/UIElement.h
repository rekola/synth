#ifndef _UIELEMENT_H_
#define _UIELEMENT_H_

#include "../playback/InputEvent.h"
#include <cellui/Plane.h>

#include "../model/Color.h"
#include <cellui/KeyStroke.h>
#include <cellui/Keymap.h>
#include <cellui/CommandRegistry.h>

#include "StyleProvider.h"
#include <cellui/Widget.h>

class Controller;

// The library's widget, plus what ties it to the app: the app's input
// event and the controller.
class UIElement : public cellui::Widget {
 public:
  UIElement() { }
  explicit UIElement(cellui::Plane & parent) : cellui::Widget(parent), host_(&parent) {}

  // The plane's theme with the tracker's roles; every plane of the app is made
  // with one (InteractiveUI's and HeadlessUI's styles_).
  const StyleProvider & synthStyles() const { return ::synthStyles(getPlane()); }

  // What a plane that must reach past this widget's own (a drag ghost, a pop-up)
  // is made from: the plane the widget was made on, which a nested tree does not
  // clip to the widget.
  cellui::Plane & overlayParent() { return host_ ? *host_ : getPlane(); }

  Controller & getController() const { return *static_cast<Controller *>(getPlane().getAppContext().get()); }

 private:
  cellui::Plane * host_ = nullptr;
};

#endif
