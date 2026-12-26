#pragma once

#include "../model/ChordMovement.h"

#include <cellui/Charts.h>
#include <cellui/Graph.h>
#include <cellui/ModalDialog.h>

#include <memory>
#include <optional>
#include <string>
#include <vector>

class Controller;

// The chords that chord entry offers in the song's scale as a graph: each a node named with the notes whose keys enter it, joined to those it
// leads to best, the stronger and nearer the better (chords::movement()). Under it the chord at the cursor and its best
// movements in numbers. A note's key goes to the chord that entry would give it and sounds it, held as long as the
// key where its release is reported; so does the mouse button on a chord. Enter and following an edge sound it for a
// moment. Each chord is voiced after the one heard before it.
class ChordGraphDialog : public cellui::ModalDialog {
 public:
  ChordGraphDialog(cellui::Widget & root, cellui::Plane & screen, cellui::EventLoop & loop, const cellui::Charts & charts, Controller & controller);
  ~ChordGraphDialog() override;

  // Whether there is a chord to show: the scale may have none, or the tuning hold none of them.
  bool empty() const { return nodes_.empty(); }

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
  // With a `holder`, the chord sounds until that input lets go; else for a moment.
  void sound(uint32_t node, std::optional<int> holder = {});
  void release(int holder);
  // True where `e` is a note's key, which the dialog's own plain keys give way to.
  bool playKey(const cellui::KeyDown & e);
  void drawDetails();

  cellui::Widget & root_;
  const cellui::Charts & charts_;
  Controller & controller_;
  chords::ScaleChords scale_;
  std::vector<chords::ChordNode> nodes_;
  std::vector<chords::ChordEdge> edges_;

  std::unique_ptr<cellui::Plane> plane_;
  std::unique_ptr<cellui::Graph> graph_;
  cellui::Connection activated_, pressed_, released_, moved_;
  int top_ = 0, left_ = 0, rows_ = 0, cols_ = 0;

  // The chord heard last, and its notes.
  std::optional<uint32_t> heard_;
  std::vector<int> heard_notes_;
  bool silent_ = false; // the current track could not sound it
  // The input whose chord is held: a key's id, or kMouse.
  static constexpr int kMouse = -1;
  std::optional<int> holder_;
};
