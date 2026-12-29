#include "DegreeGraphDialog.h"

#include "../Controller.h"
#include "../playback/ChordPlayer.h"
#include "../playback/KeyboardNotes.h"
#include "../playback/NoteRoute.h"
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
// Rows that are not the graph: the title, the degree, what it leads to, what was played, the keys and the gaps.
constexpr int kOtherRows = 9 + kMovementRows;
constexpr double kZoomStep = 1.25;

constexpr int kLegendCols = 16, kLegendMinCols = 90;

const cellui::TextStyle kText{cellui::TextFont::PROPORTIONAL, cellui::TextOverflow::ELLIPSIS, cellui::kPlainFace, cellui::TextAlign::LEFT};
const cellui::TextStyle kTitle{cellui::TextFont::PROPORTIONAL, cellui::TextOverflow::ELLIPSIS, cellui::kBoldFace, cellui::TextAlign::LEFT};

// The keys that move the graph's cursor.
bool movesCursor(int key) {
  return key == Key::Left || key == Key::Right || key == Key::Up || key == Key::Down || key == Key::PageUp || key == Key::PageDown || key == Key::Home || key == Key::End;
}

} // namespace

DegreeGraphDialog::DegreeGraphDialog(cellui::Widget & root, cellui::Plane & screen, cellui::EventLoop & loop, const cellui::Charts & charts, Controller & controller)
    : ModalDialog(root, screen, loop), root_(root), charts_(charts), controller_(controller), scale_(controller.getSong().getScale(), controller.getSong().getTuning(), controller.getSong().getKey()) {}

DegreeGraphDialog::~DegreeGraphDialog() = default;

void DegreeGraphDialog::close() {
  pressed_.disconnect();
  sounded_.disconnect();
  controller_.chordPlayer().stopListening();
  moved_.disconnect();
  graph_.reset();
  plane_.reset();
}

void DegreeGraphDialog::layout(cellui::Plane & screen, int rows, int cols) {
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
    graph_ = std::make_unique<DegreeGraphView>(*plane_, charts_, controller_, DegreeGraphView::Labels::NAME_AND_RATIO);
    // In the tree for its frames; its keys and the pointer are handed to it here.
    graph_->attach(root_);
    graph_->setDialog(this);
    graph_->postDirect(cellui::FocusIn{});
    graph_->setOverGlass(true);
    // The cursor is there from the press on, not only once it has become a click.
    pressed_ = graph_->pressed.connect([this](uint32_t node) {
      if (graph_->isDestination(node, graph_->target())) graph_->setCursor(node);
    });
    sounded_ = graph_->sounded.connect([this](bool) { drawDetails(); });
    moved_ = graph_->selection_changed.connect([this](std::optional<uint32_t>) { drawDetails(); });
  }
  graph_->resize(std::max(1, rows_ - kOtherRows), std::max(1, cols_ - 2 * kMarginCols));
  graph_->placeIn(*plane_, 3, kMarginCols);
  if (first) {
    graph_->setScale(scale_);
    if (!graph_->degrees().empty()) graph_->setCursor(0u);
  }
  drawDetails();
}

void DegreeGraphDialog::drawDetails() {
  if (!plane_ || !graph_) return;
  const auto & styles = plane_->getStyles();
  const auto fg = styles.picker_fg_color, quiet = styles.theme.text_secondary;
  const int inner = std::max(1, cols_ - 2 * kMarginCols);
  plane_->erase();
  cellui::dialog::ink(*plane_, fg);
  for (int y = 0; y < rows_; y++) plane_->putstr(y, 0, std::string(static_cast<size_t>(cols_), ' '));
  plane_->putText(1, kMarginCols, inner, "Degrees of the " + scaleLabel(scale_.lists()) + " scale: " + (graph_->shifted() ? "those with an Alto" : "their Tenors"), kTitle);
  // What the colours of the degrees are.
  if (inner >= kLegendMinCols) {
    cellui::TextStyle right = kText;
    right.align = cellui::TextAlign::RIGHT;
    const std::string up = std::string(glyph::kLegendMark) + " harmonic", down = std::string(glyph::kLegendMark) + " subharmonic";
    cellui::dialog::ink(*plane_, styles.*DegreeGraphView::kUpwardInk);
    plane_->putText(1, cols_ - kMarginCols - 2 * kLegendCols, kLegendCols, up, right);
    cellui::dialog::ink(*plane_, styles.*DegreeGraphView::kDownwardInk);
    plane_->putText(1, cols_ - kMarginCols - kLegendCols, kLegendCols, down, right);
    cellui::dialog::ink(*plane_, fg);
  }

  int row = rows_ - kMovementRows - 5;
  if (auto at = graph_->cursor()) {
    // What the degree has, which is not what sounds.
    const auto & degrees = graph_->degrees();
    const auto & degree = degrees[*at];
    std::string has = graph_->model()->label(*at) + "   Tenor: " + (degree.tenor.notes.size() < 2 ? "none, the note alone" : degree.tenor.name + ", " + degreeNames(scale_, degree.tenor.notes));
    has += "   Alto: " + (degree.alto ? degree.alto->name + ", " + degreeNames(scale_, degree.alto->notes) : "none");
    plane_->putText(row, kMarginCols, inner, has, kTitle);
    const auto & played = graph_->playedFrom();
    const auto from = played && played->first == *at ? played->second : chords::Register::TENOR;
    std::vector<std::pair<uint32_t, chords::Transition>> to;
    for (uint32_t i = 0; i < degrees.size(); i++) {
      if (i != *at && graph_->isDestination(i, graph_->target())) to.push_back({i, chords::transition(degree, from, degrees[i], graph_->target())});
    }
    std::stable_sort(to.begin(), to.end(), [](const auto & a, const auto & b) { return a.second.degree > b.second.degree + 1e-9; });
    cellui::dialog::ink(*plane_, fg);
    for (std::size_t i = 0; i < std::min<std::size_t>(to.size(), kMovementRows); i++) {
      const auto & [other, transition] = to[i];
      const auto & movement = transition.alto ? *transition.alto : transition.tenor;
      std::string line = fmt::format("to {}: affinity {:.2f}   Tenor {:.2f}", graph_->model()->label(other), transition.degree, transition.tenor.score);
      if (transition.alto) line += fmt::format(", Alto {:.2f}", transition.alto->score);
      line += fmt::format(", {} kept, {}¢ mean / {}¢ max", movement.kept, std::lround(movement.cents), std::lround(movement.largest));
      plane_->putText(row + 1 + static_cast<int>(i), kMarginCols, inner, line, kText);
    }
  }
  if (!graph_->played().empty()) plane_->putText(rows_ - 4, kMarginCols, inner, graph_->played(), kTitle);
  cellui::dialog::ink(*plane_, quiet);
  plane_->putText(rows_ - 2, kMarginCols, inner, "Arrows move and play the Tenor, with Shift the Alto  Enter again  Note keys play  Ctrl +-0 zoom  Esc", kText);
  graph_->invalidate();
}

void DegreeGraphDialog::setShifted(bool shifted) {
  if (!graph_ || shifted == graph_->shifted()) return;
  graph_->setShifted(shifted);
  drawDetails();
}

bool DegreeGraphDialog::playKey(const cellui::KeyDown & e) {
  if (e.mods.ctrl || e.mods.alt || e.mods.meta) return false;
  const auto & song = controller_.getSong();
  const bool shifted = e.mods.shift;
  const int key = shifted && e.base_key > 0 ? e.base_key : e.key;
  // Bass keys sound in the root octave, as in the pattern editor.
  const bool root = isRootKey(key, scale_.lists());
  const auto note = keyToNote(key, song.getTuning(), scale_.lists(), song.getKey(), routeKey(-1, root, controller_.getGlobalOctave()).octave);
  if (!note) return false;
  if (e.repeat) return true;
  auto & player = controller_.chordPlayer();
  const int track = song.getCurrentTrackId();
  if (!player.listenOn(track, [this](const ChordPlayer::Sounding & sounding) { graph_->follow(sounding); })) {
    graph_->refuse(DegreeGraphView::kNoTrack);
    return true;
  }
  player.stopChord(); // the mouse's or Enter's gives way
  player.press(key, track, 0, note->value, note->gamut_index, e.release_reported, root, shifted);
  return true;
}

void DegreeGraphDialog::go(cellui::KeyDown e) {
  const auto at = e.mods.shift ? chords::Register::ALTO : chords::Register::TENOR;
  e.mods.shift = false; // it says the register, not the way
  const auto before = graph_->cursor();
  auto last = before;
  graph_->postDirect(e);
  // From the first or the last degree the way goes on inward.
  if (e.key == Key::Home) e.key = Key::PageDown;
  if (e.key == Key::End) e.key = Key::PageUp;
  auto now = graph_->cursor();
  for (std::size_t i = 0; i < graph_->degrees().size() && now && !graph_->isDestination(*now, at) && (i == 0 || now != last); i++) {
    last = now;
    graph_->postDirect(e);
    now = graph_->cursor();
  }
  if (!now) return;
  if (!graph_->isDestination(*now, at)) return graph_->setCursor(before);
  if (now != before) graph_->sound(*now, at);
}

void DegreeGraphDialog::keyDown(const cellui::KeyDown & e) {
  // Where no release is reported nothing would tell that Shift was let go.
  if (cellui::isShiftKey(e.key)) {
    setShifted(true);
    if (!e.repeat && !e.mods.ctrl && !e.mods.alt && !e.mods.meta) controller_.chordPlayer().raise();
    return;
  }
  setShifted(e.mods.shift && e.release_reported);
  if (e.key == Key::Escape || (e.mods.ctrl && e.key == 'g')) return done(0);
  if (e.mods.ctrl && !e.mods.alt && !e.mods.meta) {
    if (e.key == '+' || e.key == '=') return graph_->zoomBy(kZoomStep);
    if (e.key == '-' || e.key == '_') return graph_->zoomBy(1.0 / kZoomStep); // a plain terminal sends Ctrl+- as Ctrl+_
    if (e.key == '0') return graph_->fitView();
  }
  if (playKey(e)) return;
  if (e.key == 'q' && !e.mods.ctrl && !e.mods.alt && !e.mods.meta) return done(0);
  if (movesCursor(e.key)) return go(e);
  if (e.key == Key::Enter && e.mods.shift) {
    if (const auto now = graph_->cursor()) graph_->sound(*now, chords::Register::ALTO);
    return;
  }
  const auto before = graph_->cursor();
  graph_->postDirect(e);
  // The keymap may have other keys that move it.
  if (const auto now = graph_->cursor(); now && now != before) graph_->sound(*now, chords::Register::TENOR);
}

void DegreeGraphDialog::keyUp(const cellui::KeyUp & e) {
  if (cellui::isShiftKey(e.key)) {
    setShifted(false);
    controller_.chordPlayer().lower();
    return;
  }
  const int key = e.base_key > 0 ? e.base_key : e.key;
  if (controller_.chordPlayer().holds(key)) controller_.chordPlayer().release(key);
}

void DegreeGraphDialog::mouseDown(const cellui::MouseDown & e) {
  const int row = e.row - top_, col = e.col - left_;
  if (row < 0 || row >= rows_ || col < 0 || col >= cols_) return done(0); // a click away from the dialog puts it away
  setShifted(e.mods.shift);
  graph_->postDirect(e);
}

void DegreeGraphDialog::mouseMove(const cellui::MouseMove & e) {
  if (e.buttons == 0) setShifted(e.mods.shift);
  graph_->postDirect(e);
}

void DegreeGraphDialog::mouseUp(const cellui::MouseUp & e) { graph_->postDirect(e); }

void DegreeGraphDialog::wheel(const cellui::Wheel & e) { graph_->postDirect(e); }

cellui::SemanticInfo DegreeGraphDialog::semantics() const {
  cellui::SemanticInfo info;
  info.role = cellui::Role::Dialog;
  info.name = "Degree graph";
  return info;
}

std::vector<cellui::SemanticPart> DegreeGraphDialog::semanticParts() const {
  auto parts = graph_ ? graph_->semanticParts() : std::vector<cellui::SemanticPart>();
  cellui::SemanticPart close;
  close.id = "close";
  close.role = cellui::Role::Button;
  close.name = "Close";
  close.actions = {cellui::Action::Press};
  parts.push_back(std::move(close));
  return parts;
}

cellui::ActionResult DegreeGraphDialog::performPart(const std::string & id, const cellui::ActionRequest & request) {
  if (id != "close") return graph_ ? graph_->performPart(id, request) : cellui::ActionResult::Unavailable;
  if (request.action != cellui::Action::Press) return cellui::ActionResult::Unsupported;
  done(0);
  return cellui::ActionResult::Applied;
}
