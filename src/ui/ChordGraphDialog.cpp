#include "ChordGraphDialog.h"

#include "../Controller.h"
#include "../playback/ChordPlayer.h"
#include "../playback/KeyboardNotes.h"
#include "Glyphs.h"

#include <cellui/DialogPanel.h>
#include <cellui/Input.h>
#include <cellui/InputEvents.h>

#include <algorithm>
#include <cmath>
#include <fmt/format.h>

namespace Key = cellui::Key;

namespace {

constexpr int kMaxCols = 140, kMaxRows = 50, kMarginCols = 2;
constexpr int kScreenMarginRows = 3, kScreenMarginCols = 6, kMinRows = 24, kMinCols = 80; // round the dialog; and what it takes of a small screen
constexpr int kMovementRows = 3;
// Rows that are not the graph: the title, the chord, its movements, the keys and the gaps.
constexpr int kOtherRows = 8 + kMovementRows;
constexpr std::size_t kBestOfEach = 2; // how many movements of each chord are always shown
constexpr int kOctave = 4;             // the octave a chord is first sounded in
constexpr double kZoomStep = 1.25;

constexpr int kLegendCols = 16, kLegendMinCols = 90;
// The colours of the chords that are built up from their root and of those that hang down from it.
constexpr cellui::Color cellui::StyleProvider::* kUpwardInk = &cellui::StyleProvider::window_accent_fg_color;
constexpr cellui::Color cellui::StyleProvider::* kDownwardInk = &cellui::StyleProvider::emphasis_color;

const cellui::TextStyle kText{cellui::TextFont::PROPORTIONAL, cellui::TextOverflow::ELLIPSIS, cellui::kPlainFace, cellui::TextAlign::LEFT};
const cellui::TextStyle kTitle{cellui::TextFont::PROPORTIONAL, cellui::TextOverflow::ELLIPSIS, cellui::kBoldFace, cellui::TextAlign::LEFT};

std::string namesOf(const chords::ScaleChords & scale, const std::vector<std::size_t> & notes) {
  std::string out;
  for (auto note : notes) out += (out.empty() ? "" : " ") + scale.noteName(note);
  return out;
}

class ChordGraphModel : public cellui::GraphModel {
 public:
  ChordGraphModel(const chords::ScaleChords & scale, const std::vector<chords::ChordNode> & nodes, const std::vector<chords::ChordEdge> & edges) {
    std::vector<uint8_t> colors;
    for (auto & node : nodes) {
      labels_.push_back(node.degrees.empty() ? node.name : node.name + " (" + namesOf(scale, node.degrees) + ")");
      colors.push_back(node.direction == chords::Direction::DOWNWARD ? 1 : 0);
    }
    colors_ = std::make_shared<const std::vector<uint8_t>>(std::move(colors));
    // The scores of one scale lie close together, so the weights spread them over the whole range, the weakest still an edge.
    double low = 1.0, high = 0.0;
    for (auto & edge : edges) {
      low = std::min(low, edge.movement.score);
      high = std::max(high, edge.movement.score);
    }
    std::vector<cellui::GraphEdge> joined;
    std::vector<float> weights;
    for (auto & edge : edges) {
      joined.push_back({static_cast<uint32_t>(edge.a), static_cast<uint32_t>(edge.b)});
      const double part = high > low ? (edge.movement.score - low) / (high - low) : 1.0;
      weights.push_back(static_cast<float>(std::clamp(0.2 + 0.8 * part, 0.0, 1.0)));
    }
    topology_ = cellui::GraphTopology::make(static_cast<uint32_t>(nodes.size()), std::move(joined), std::move(weights));
  }
  std::shared_ptr<const cellui::GraphTopology> topology() const override { return topology_; }
  std::string label(uint32_t node) const override { return labels_[node]; }
  std::shared_ptr<const std::vector<uint8_t>> nodeColors() const override { return colors_; }
  std::vector<Paint> palette() const override { return {kUpwardInk, kDownwardInk}; }

 private:
  std::vector<std::string> labels_;
  std::shared_ptr<const std::vector<uint8_t>> colors_;
  std::shared_ptr<const cellui::GraphTopology> topology_;
};

} // namespace

ChordGraphDialog::ChordGraphDialog(cellui::Widget & root, cellui::Plane & screen, cellui::EventLoop & loop, const cellui::Charts & charts, Controller & controller)
    : ModalDialog(root, screen, loop), root_(root), charts_(charts), controller_(controller), scale_(controller.getSong().getScale(), controller.getSong().getTuning(), controller.getSong().getKey(), controller.getSong().getBorrowedChords()),
      nodes_(chords::chordsOffered(scale_)), edges_(chords::bestMovements(nodes_, kBestOfEach)) {}

ChordGraphDialog::~ChordGraphDialog() = default;

void ChordGraphDialog::close() {
  activated_.disconnect();
  pressed_.disconnect();
  released_.disconnect();
  controller_.chordPlayer().stopChord();
  holder_.reset();
  moved_.disconnect();
  graph_.reset();
  plane_.reset();
}

void ChordGraphDialog::layout(cellui::Plane & screen, int rows, int cols) {
  // The screen shows round it, unless there is little of it.
  rows_ = std::min(std::max(rows - 2 * kScreenMarginRows, std::min(rows, kMinRows)), kMaxRows);
  cols_ = std::min(std::max(cols - 2 * kScreenMarginCols, std::min(cols, kMinCols)), kMaxCols);
  top_ = (rows - rows_) / 2;
  left_ = (cols - cols_) / 2;
  if (!plane_) plane_ = cellui::dialog::create(screen, screen.getStyles().theme.elevation.modal);
  plane_->resize(rows_, cols_);
  plane_->move(top_, left_);
  plane_->moveToTop();
  cellui::dialog::style(*plane_);
  const bool first = !graph_;
  if (first) {
    graph_ = std::make_unique<cellui::Graph>(*plane_, charts_);
    // In the tree for its frames; its keys and the pointer are handed to it here.
    graph_->attach(root_);
    graph_->setDialog(this);
    graph_->postDirect(cellui::FocusIn{});
    graph_->setAccessibleName("Chords");
    graph_->setOverGlass(true);
    activated_ = graph_->activated.connect([this](uint32_t node) { sound(node); });
    // Like a key of an instrument: it sounds from the press to the release.
    pressed_ = graph_->pressed.connect([this](uint32_t node) {
      sound(node, kMouse);
      graph_->setCursor(node);
    });
    released_ = graph_->released.connect([this] { release(kMouse); });
    moved_ = graph_->selection_changed.connect([this](std::optional<uint32_t>) { drawDetails(); });
  }
  graph_->resize(std::max(1, rows_ - kOtherRows), std::max(1, cols_ - 2 * kMarginCols));
  graph_->placeIn(*plane_, 3, kMarginCols);
  if (first) {
    graph_->setModel(std::make_shared<ChordGraphModel>(scale_, nodes_, edges_));
    if (!nodes_.empty()) graph_->setCursor(0u);
  }
  drawDetails();
}

void ChordGraphDialog::drawDetails() {
  if (!plane_ || !graph_) return;
  const auto & styles = plane_->getStyles();
  const auto fg = styles.picker_fg_color, quiet = styles.theme.text_secondary;
  const int inner = std::max(1, cols_ - 2 * kMarginCols);
  plane_->erase();
  cellui::dialog::ink(*plane_, fg);
  for (int y = 0; y < rows_; y++) plane_->putstr(y, 0, std::string(static_cast<size_t>(cols_), ' '));
  plane_->putText(1, kMarginCols, inner, "Chords of the " + scaleLabel(scale_.lists()) + " scale and where they lead", kTitle);
  // What the colours of the chords are.
  if (inner >= kLegendMinCols) {
    cellui::TextStyle right = kText;
    right.align = cellui::TextAlign::RIGHT;
    const std::string up = std::string(glyph::kLegendMark) + " harmonic", down = std::string(glyph::kLegendMark) + " subharmonic";
    cellui::dialog::ink(*plane_, styles.*kUpwardInk);
    plane_->putText(1, cols_ - kMarginCols - 2 * kLegendCols, kLegendCols, up, right);
    cellui::dialog::ink(*plane_, styles.*kDownwardInk);
    plane_->putText(1, cols_ - kMarginCols - kLegendCols, kLegendCols, down, right);
    cellui::dialog::ink(*plane_, fg);
  }

  int row = rows_ - kMovementRows - 4;
  if (auto at = graph_->cursor()) {
    const auto & node = nodes_[*at];
    plane_->putText(row, kMarginCols, inner, node.name + ": " + namesOf(scale_, node.notes) + (silent_ ? "   (choose a pitched track to hear it)" : ""), kTitle);
    std::vector<std::pair<std::size_t, chords::Movement>> to;
    for (std::size_t i = 0; i < nodes_.size(); i++) {
      if (i != *at) to.push_back({i, chords::movement(node, nodes_[i])});
    }
    std::stable_sort(to.begin(), to.end(), [](const auto & a, const auto & b) { return a.second.score > b.second.score; });
    cellui::dialog::ink(*plane_, fg);
    for (std::size_t i = 0; i < std::min<std::size_t>(to.size(), kMovementRows); i++) {
      const auto & [other, movement] = to[i];
      plane_->putText(row + 1 + static_cast<int>(i), kMarginCols, inner,
                      fmt::format("to {}: {} {} kept, a voice moves {} cents on average", nodes_[other].name, movement.kept, movement.kept == 1 ? "note" : "notes", std::lround(movement.cents)), kText);
    }
  }
  cellui::dialog::ink(*plane_, quiet);
  plane_->putText(rows_ - 2, kMarginCols, inner, "Keys/arrows chord  Shift+arrows follow  Enter sound  Ctrl +-0 zoom  Esc close", kText);
  graph_->invalidate();
}

void ChordGraphDialog::sound(uint32_t node, std::optional<int> holder) {
  const auto & song = controller_.getSong();
  const int edo = scale_.edo(), key = std::max<int>(song.getKey(), 0);
  auto notes = chords::voicedAfter(scale_, heard_ ? &nodes_[*heard_] : nullptr, heard_notes_, nodes_[node], (kOctave + 1) * edo, key);
  silent_ = !controller_.chordPlayer().soundChord(song.getCurrentTrackId(), notes, holder.has_value());
  if (!silent_) {
    holder_ = holder;
    heard_ = node;
    heard_notes_ = std::move(notes);
  }
  drawDetails();
}

void ChordGraphDialog::release(int holder) {
  if (holder_ != holder) return; // a later input's chord sounds on
  controller_.chordPlayer().releaseChord();
  holder_.reset();
}

bool ChordGraphDialog::playKey(const cellui::KeyDown & e) {
  if (e.mods.ctrl || e.mods.alt || e.mods.meta) return false;
  const auto & song = controller_.getSong();
  const int key = e.mods.shift && e.base_key > 0 ? e.base_key : e.key;
  // Root keys too: they go to the chord of the note they name. The octave does not change which chord that is.
  const auto note = keyToNote(key, song.getTuning(), scale_.lists(), song.getKey(), kOctave);
  if (!note) return false;
  if (e.repeat) return true;
  for (std::size_t i = 0; i < nodes_.size(); i++) {
    const auto & degrees = nodes_[i].degrees;
    if (std::find(degrees.begin(), degrees.end(), note->gamut_index) == degrees.end()) continue;
    const auto node = static_cast<uint32_t>(i);
    sound(node, e.release_reported ? std::optional<int>(key) : std::nullopt);
    graph_->setCursor(node);
    break;
  }
  return true;
}

void ChordGraphDialog::keyDown(const cellui::KeyDown & e) {
  if (e.key == Key::Escape || (e.mods.ctrl && e.key == 'g')) return done(0);
  if (e.mods.ctrl && !e.mods.alt && !e.mods.meta) {
    if (e.key == '+' || e.key == '=') return graph_->zoomBy(kZoomStep);
    if (e.key == '-' || e.key == '_') return graph_->zoomBy(1.0 / kZoomStep); // a plain terminal sends Ctrl+- as Ctrl+_
    if (e.key == '0') return graph_->fitView();
  }
  if (playKey(e)) return;
  if (e.key == 'q' && !e.mods.ctrl && !e.mods.alt && !e.mods.meta) return done(0);
  const auto before = graph_->cursor();
  graph_->postDirect(e);
  const bool arrow = e.key == Key::Left || e.key == Key::Right || e.key == Key::Up || e.key == Key::Down;
  if (arrow && e.mods.shift && graph_->cursor() && graph_->cursor() != before) sound(*graph_->cursor());
}

void ChordGraphDialog::keyUp(const cellui::KeyUp & e) { release(e.base_key > 0 ? e.base_key : e.key); }

void ChordGraphDialog::mouseDown(const cellui::MouseDown & e) {
  const int row = e.row - top_, col = e.col - left_;
  if (row < 0 || row >= rows_ || col < 0 || col >= cols_) return done(0); // a click away from the dialog puts it away
  graph_->postDirect(e);
}

void ChordGraphDialog::mouseMove(const cellui::MouseMove & e) { graph_->postDirect(e); }

void ChordGraphDialog::mouseUp(const cellui::MouseUp & e) { graph_->postDirect(e); }

void ChordGraphDialog::wheel(const cellui::Wheel & e) { graph_->postDirect(e); }

cellui::SemanticInfo ChordGraphDialog::semantics() const {
  cellui::SemanticInfo info;
  info.role = cellui::Role::Dialog;
  info.name = "Chord graph";
  return info;
}

std::vector<cellui::SemanticPart> ChordGraphDialog::semanticParts() const {
  auto parts = graph_ ? graph_->semanticParts() : std::vector<cellui::SemanticPart>();
  cellui::SemanticPart close;
  close.id = "close";
  close.role = cellui::Role::Button;
  close.name = "Close";
  close.actions = {cellui::Action::Press};
  parts.push_back(std::move(close));
  return parts;
}

cellui::ActionResult ChordGraphDialog::performPart(const std::string & id, const cellui::ActionRequest & request) {
  if (id != "close") return graph_ ? graph_->performPart(id, request) : cellui::ActionResult::Unavailable;
  if (request.action != cellui::Action::Press) return cellui::ActionResult::Unsupported;
  done(0);
  return cellui::ActionResult::Applied;
}
