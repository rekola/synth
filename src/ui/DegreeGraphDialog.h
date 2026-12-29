#pragma once

#include "DegreeGraphView.h"

#include <cellui/Charts.h>
#include <cellui/ModalDialog.h>

#include <memory>
#include <string>
#include <vector>

class Controller;

// The song's scale as a DegreeGraphView with the keys. Moving to a degree plays its Tenor. While Shift is held only the degrees with
// an Alto are destinations, and a move plays the Alto; no node moves. Under it the degree at the cursor with what it leads to, and,
// apart from it, what was last played. Note keys play as in the library preview (ChordPlayer), and the cursor goes to the degree of
// the note.
class DegreeGraphDialog : public cellui::ModalDialog {
 public:
  DegreeGraphDialog(cellui::Widget & root, cellui::Plane & screen, cellui::EventLoop & loop, const cellui::Charts & charts, Controller & controller);
  ~DegreeGraphDialog() override;

  // Whether there is a degree to show: the scale may have no chords.
  bool empty() const { return chords::degreesOf(scale_).empty(); }

  // A Dialog with the graph's node at the cursor (any other by its id: Select, and Press to sound it) and a "close" button.
  cellui::SemanticInfo semantics() const override;
  std::vector<cellui::SemanticPart> semanticParts() const override;
  cellui::ActionResult performPart(const std::string & id, const cellui::ActionRequest & request) override;

 protected:
  void layout(cellui::Plane & screen, int rows, int cols) override;
  void keyDown(const cellui::KeyDown & e) override;
  void keyUp(const cellui::KeyUp & e) override;
  void mouseDown(const cellui::MouseDown & e) override;
  void mouseMove(const cellui::MouseMove & e) override;
  void mouseUp(const cellui::MouseUp & e) override;
  void wheel(const cellui::Wheel & e) override;
  void close() override;

 private:
  // A key that moves the cursor, which goes on past the degrees that are no destination.
  void go(cellui::KeyDown e);
  // True where `e` is a note's key, which the dialog's own plain keys give way to.
  bool playKey(const cellui::KeyDown & e);
  void setShifted(bool shifted);
  void drawDetails();

  cellui::Widget & root_;
  const cellui::Charts & charts_;
  Controller & controller_;
  chords::ScaleChords scale_;

  std::unique_ptr<cellui::Plane> plane_;
  std::unique_ptr<DegreeGraphView> graph_;
  cellui::Connection pressed_, sounded_, moved_;
  int top_ = 0, left_ = 0, rows_ = 0, cols_ = 0;
};
