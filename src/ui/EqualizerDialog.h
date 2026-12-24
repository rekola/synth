#pragma once

#include "../effects/Equalizer.h"

#include <cellui/Charts.h>
#include <cellui/ModalDialog.h>

#include <array>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

class Controller;

// The equalizer's editor: the combined response over a log frequency axis with a numbered marker for each band, and
// a column of each band's settings under it. Every change goes to the song at once and is heard while it plays; a
// drag is one undo step. It follows the song, so an undo shows too, and closes if the equalizer goes.
class EqualizerDialog : public cellui::ModalDialog {
 public:
  // `history` runs the song's undo or redo when the key is bound to one, and says whether it was.
  EqualizerDialog(cellui::Widget & root, cellui::Plane & screen, cellui::EventLoop & loop, const cellui::Charts & charts,
                  Controller & controller, int effect_id, std::string title, std::function<bool(const cellui::KeyDown &)> history);
  ~EqualizerDialog() override;

  int selectedBand() const { return selected_; }

  // A Dialog named by its title with a Group for each band (its value whether it is selected; Select selects it, Toggle
  // switches it on or off) holding its Type, Frequency, Gain (where the type has one) and Q, and a "close" button.
  cellui::SemanticInfo semantics() const override;
  std::vector<cellui::SemanticPart> semanticParts() const override;
  cellui::ActionResult performPart(const std::string & id, const cellui::ActionRequest & request) override;

 protected:
  bool animating() const override; // the song has another setting than the one drawn
  void layout(cellui::Plane & screen, int rows, int cols) override;
  void keyDown(const cellui::KeyDown & e) override;
  void mouseDown(const cellui::MouseDown & e) override;
  void mouseMove(const cellui::MouseMove & e) override;
  void mouseUp(const cellui::MouseUp & e) override;
  void wheel(const cellui::Wheel & e) override;
  void close() override;

 private:
  using Band = Equalizer::Band;

  const Equalizer * equalizer() const;
  void select(int band);
  void setBand(int band, const Band & value);
  void endDrag();

  const cellui::Charts & charts_;
  Controller & controller_;
  int effect_id_;
  std::string title_;
  std::function<bool(const cellui::KeyDown &)> history_;
  int selected_ = 2; // the first peak
  std::array<Band, Equalizer::kBands> drawn_;

  // The left button went down on the plot: where, and the band as it was. It moves once the pointer has.
  struct Press {
    float x, y;
    Band band;
    bool dragging = false;
  };
  std::optional<Press> press_;

  std::unique_ptr<cellui::Plane> plane_;
  std::array<std::unique_ptr<cellui::Plane>, Equalizer::kBands> markers_; // over the plot, which may be a picture
  // Where it is on the screen, and the plot and the band columns in it.
  int top_ = 0, left_ = 0, rows_ = 0, cols_ = 0;
  int plot_row_ = 0, plot_col_ = 0, plot_rows_ = 1, plot_cols_ = 1;
  int table_row_ = 0, band_cols_ = 1;
};
