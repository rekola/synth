#pragma once

#include "../model/DegreeGraph.h"
#include "../playback/ChordPlayer.h"

#include <cellui/Charts.h>
#include <cellui/Graph.h>
#include <cellui/ModalDialog.h>

#include <memory>
#include <optional>
#include <string>
#include <vector>

class DegreeGraphModel;
class Controller;

// The song's scale as a graph of its degrees: one node for each, joined to those nearest to it by the exact
// interval between them (chords::degreeEdges()), whatever the chords on them.
// Moving to a degree plays its Tenor. While Shift is held only the degrees with an Alto are destinations, the others are dimmed,
// and a move plays the Alto; no node moves. Under it the degree at the cursor with what it leads to, and, apart from it, what
// was last played. Note keys play as in the library preview (ChordPlayer), and the cursor goes to the degree of the note. The
// mouse button sounds a degree while it is down, a key for a moment, each voiced after the one heard before it.
class DegreeGraphDialog : public cellui::ModalDialog {
 public:
  DegreeGraphDialog(cellui::Widget & root, cellui::Plane & screen, cellui::EventLoop & loop, const cellui::Charts & charts, Controller & controller);
  ~DegreeGraphDialog() override;

  // Whether there is a degree to show: the scale may have no chords.
  bool empty() const { return degrees_.empty(); }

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
  // What a degree has at a register; none where it has no Alto.
  const chords::RootedChord * structureOf(uint32_t degree, chords::Register at) const;
  // Whether a degree can be gone to at a register: any at the Tenor, those that have an Alto there.
  bool isDestination(uint32_t degree, chords::Register at) const;
  // The register a move plays now.
  chords::Register target() const { return shifted_ ? chords::Register::ALTO : chords::Register::TENOR; }
  // Sounds a degree; one that is no destination says so and sounds nothing.
  void sound(uint32_t degree, chords::Register at, bool held = false);
  void refuse(uint32_t degree);
  // A key that moves the cursor, which goes on past the degrees that are no destination.
  void go(cellui::KeyDown e);
  // True where `e` is a note's key, which the dialog's own plain keys give way to.
  bool playKey(const cellui::KeyDown & e);
  // Puts the cursor on the degree a key played and says what sounds.
  void show(const ChordPlayer::Sounding & sounding);
  void setShifted(bool shifted);
  void drawDetails();

  cellui::Widget & root_;
  const cellui::Charts & charts_;
  Controller & controller_;
  chords::ScaleChords scale_;
  std::vector<chords::Degree> degrees_;

  std::unique_ptr<cellui::Plane> plane_;
  std::unique_ptr<cellui::Graph> graph_;
  cellui::Connection activated_, pressed_, released_, moved_;
  int top_ = 0, left_ = 0, rows_ = 0, cols_ = 0;

  std::shared_ptr<DegreeGraphModel> model_;
  bool shifted_ = false; // Shift is held, as far as the display tells

  // What the graph sounded last, which the next is voiced after.
  struct Heard {
    const chords::RootedChord * chord = nullptr;
    std::vector<int> notes;
  };
  Heard heard_;
  // What was played last, whatever played it, or why nothing was.
  std::string played_;
  // The degree and register of that, where it was a structure of a degree.
  std::optional<std::pair<uint32_t, chords::Register>> played_from_;
  // The pointer went down on a degree that is no destination: where the cursor stays.
  std::optional<std::optional<uint32_t>> refused_;
};
