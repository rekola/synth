#pragma once

#include <cellui/CellSlot.h>
#include <cellui/SurfacePlane.h>

#include <memory>

// A private plane the visualization thread draws cells on and publishes as a grid to a CellSlot: made again for a
// new size or style, never part of the application's tree, and used from one thread only.
class CellCanvas {
 public:
  // The plane to draw on, erased to the window colour, for the snapshot's size and style. `fresh` says it was just made.
  cellui::SurfacePlane & begin(const cellui::WriterSnapshot & snapshot, bool & fresh) {
    const int rows = snapshot.size.rows, cols = snapshot.size.cols;
    fresh = !plane_ || style_ != snapshot.style || buffer_->rows() != rows || buffer_->cols() != cols;
    if (fresh) {
      attached_.reset();
      plane_.reset();
      buffer_ = std::make_unique<cellui::CellBuffer>(rows, cols);
      style_ = snapshot.style;
      plane_ = std::make_unique<cellui::SurfacePlane>(*buffer_, *style_);
    }
    plane_->setBgColor(style_->window_bg_color);
    plane_->erase();
    return *plane_;
  }
  const cellui::StyleProvider & style() const { return *style_; }

  // False when the slot refused the grid (paused or closed since wanted()).
  bool publish(cellui::CellSlotWriter & slot) {
    plane_->refresh();
    return slot.publish(cellui::scene::CellGrid::make(*buffer_));
  }
  // The grid is drawn again from scratch the next time.
  void forget() {
    attached_.reset();
    plane_.reset();
  }

  // Something made on the plane (a chart widget) is let go of when the plane is made again, and before it goes.
  void attach(std::shared_ptr<void> thing) { attached_ = std::move(thing); }

 private:
  std::unique_ptr<cellui::CellBuffer> buffer_;
  std::shared_ptr<const cellui::StyleProvider> style_;
  std::unique_ptr<cellui::SurfacePlane> plane_;
  std::shared_ptr<void> attached_;  // after the plane, so it goes first
};
