#pragma once

#include "../model/ChordMovement.h"
#include "../playback/ChordPlayer.h"

#include <cellui/Charts.h>
#include <cellui/Graph.h>
#include <cellui/ModalDialog.h>

#include <memory>
#include <optional>
#include <string>
#include <vector>

class ChordGraphModel;
class Controller;

// The chords that chord entry offers in the song's scale as a graph: each a node named with the notes whose keys enter it, joined to those it
// leads to best, the stronger and nearer the better (chords::movement()). Under it the chord at the cursor and its best
// movements in numbers. Note keys play as in the library preview (ChordPlayer), and the cursor goes to the chord of the
// note, named after what sounds. The mouse button sounds a chord while it is down, Enter and following an edge for a
// moment, each voiced after the one heard before it.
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
  void sound(uint32_t node, bool held = false);
  // True where `e` is a note's key, which the dialog's own plain keys give way to.
  bool playKey(const cellui::KeyDown & e);
  // The chord of the note's key: the node whose degrees hold it.
  std::optional<uint32_t> nodeOfDegree(std::size_t gamut_index) const;
  // Puts the cursor where a key's sound belongs and names the chord after it.
  void show(const ChordPlayer::Sounding & sounding);
  // Names the node under the cursor after what a key sounded there, or after itself again.
  void name(std::optional<ChordPlayer::Sounding> sounding);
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
  std::shared_ptr<ChordGraphModel> model_;
  // The node named after what a key sounded, and that.
  std::optional<std::pair<uint32_t, ChordPlayer::Sounding>> named_;
};
