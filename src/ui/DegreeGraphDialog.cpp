#include "DegreeGraphDialog.h"

#include "../Controller.h"
#include "../model/Gamut.h"
#include "../playback/ChordPlayer.h"
#include "../playback/KeyboardNotes.h"
#include "../playback/NoteRoute.h"
#include "Glyphs.h"

#include <cellui/DialogPanel.h>
#include <cellui/Input.h>
#include <cellui/InputEvents.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <fmt/format.h>

namespace Key = cellui::Key;

namespace {

constexpr int kMaxCols = 140, kMaxRows = 50, kMarginCols = 2;
constexpr int kScreenMarginRows = 3, kScreenMarginCols = 6, kMinRows = 24, kMinCols = 80; // round the dialog; and what it takes of a small screen
constexpr int kMovementRows = 3;
// Rows that are not the graph: the title, the degree, what it leads to, what was played, the keys and the gaps.
constexpr int kOtherRows = 9 + kMovementRows;
constexpr std::size_t kNearestOfEach = 2; // how many of the nearest degrees of each are always joined to it
constexpr int kOctave = 4;                // the octave a degree is first sounded in from the graph
constexpr double kZoomStep = 1.25;

constexpr int kLegendCols = 16, kLegendMinCols = 90;
// The colours of the degrees whose Tenor is built up from the root and of those whose Tenor hangs down from it.
constexpr cellui::Color cellui::StyleProvider::*kUpwardInk = &cellui::StyleProvider::window_accent_fg_color;
constexpr cellui::Color cellui::StyleProvider::*kDownwardInk = &cellui::StyleProvider::emphasis_color;

const cellui::TextStyle kText{cellui::TextFont::PROPORTIONAL, cellui::TextOverflow::ELLIPSIS, cellui::kPlainFace, cellui::TextAlign::LEFT};
const cellui::TextStyle kTitle{cellui::TextFont::PROPORTIONAL, cellui::TextOverflow::ELLIPSIS, cellui::kBoldFace, cellui::TextAlign::LEFT};

std::string namesOf(const chords::ScaleChords & scale, const std::vector<std::size_t> & notes) {
  std::string out;
  for (auto note : notes) out += (out.empty() ? "" : " ") + scale.noteName(note);
  return out;
}

// The keys that move the graph's cursor.
bool movesCursor(int key) {
  return key == Key::Left || key == Key::Right || key == Key::Up || key == Key::Down || key == Key::PageUp || key == Key::PageDown || key == Key::Home || key == Key::End;
}

bool isShiftKey(int key) { return key == Key::LeftShift || key == Key::RightShift; }

} // namespace

class DegreeGraphModel : public cellui::GraphModel {
 public:
  DegreeGraphModel(const chords::ScaleChords & scale, const std::vector<chords::Degree> & degrees) {
    std::vector<uint8_t> all, altos;
    for (auto & degree : degrees) {
      const Ratio ratio = gamut::kExtendedDiamond[degree.ratio].ratio;
      labels_.push_back(fmt::format("{} {}/{}", scale.noteName(degree.ratio), ratio.num, ratio.den));
      keys_.push_back(degree.ratio);
      all.push_back(degree.tenor.notes.size() < 2 ? kPlain : degree.tenor.direction == chords::Direction::DOWNWARD ? kDownward
                                                                                                                   : kUpward);
      altos.push_back(degree.alto ? all.back() : kDimmed);
    }
    all_ = std::make_shared<const std::vector<uint8_t>>(std::move(all));
    altos_ = std::make_shared<const std::vector<uint8_t>>(std::move(altos));
    std::vector<cellui::GraphEdge> joined;
    std::vector<float> weights;
    std::vector<std::size_t> ratios;
    for (auto & degree : degrees) ratios.push_back(degree.ratio);
    for (auto & edge : chords::degreeEdges(ratios, kNearestOfEach)) {
      joined.push_back({static_cast<uint32_t>(edge.a), static_cast<uint32_t>(edge.b)});
      weights.push_back(static_cast<float>(std::clamp(edge.affinity, 0.0, 1.0)));
    }
    topology_ = cellui::GraphTopology::make(static_cast<uint32_t>(degrees.size()), std::move(joined), std::move(weights));
  }
  std::shared_ptr<const cellui::GraphTopology> topology() const override { return topology_; }
  std::string label(uint32_t node) const override { return labels_[node]; }
  std::optional<uint64_t> nodeKey(uint32_t node) const override { return keys_[node]; }
  // Dims the degrees without an Alto. The topology is the same one, so nothing moves.
  void setFiltered(bool filtered, cellui::Color dimmed) {
    filtered_ = filtered;
    dimmed_ = dimmed;
  }
  std::shared_ptr<const std::vector<uint8_t>> nodeColors() const override { return filtered_ ? altos_ : all_; }
  std::vector<Paint> palette() const override { return {kUpwardInk, kDownwardInk, dimmed_}; }

 private:
  // Indices into the palette; it has no kPlain, which is the text's colour.
  static constexpr uint8_t kUpward = 0, kDownward = 1, kDimmed = 2, kPlain = 3;

  std::vector<std::string> labels_;
  std::vector<uint64_t> keys_;
  std::shared_ptr<const std::vector<uint8_t>> all_, altos_;
  std::shared_ptr<const cellui::GraphTopology> topology_;
  bool filtered_ = false;
  cellui::Color dimmed_;
};

DegreeGraphDialog::DegreeGraphDialog(cellui::Widget & root, cellui::Plane & screen, cellui::EventLoop & loop, const cellui::Charts & charts, Controller & controller)
    : ModalDialog(root, screen, loop), root_(root), charts_(charts), controller_(controller), scale_(controller.getSong().getScale(), controller.getSong().getTuning(), controller.getSong().getKey()), degrees_(chords::degreesOf(scale_)) {}

DegreeGraphDialog::~DegreeGraphDialog() = default;

void DegreeGraphDialog::close() {
  activated_.disconnect();
  pressed_.disconnect();
  released_.disconnect();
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
    graph_ = std::make_unique<cellui::Graph>(*plane_, charts_);
    // In the tree for its frames; its keys and the pointer are handed to it here.
    graph_->attach(root_);
    graph_->setDialog(this);
    graph_->postDirect(cellui::FocusIn{});
    graph_->setAccessibleName("Degrees");
    graph_->setOverGlass(true);
    activated_ = graph_->activated.connect([this](uint32_t node) { sound(node, target()); });
    // Like a key of an instrument: it sounds from the press to the release.
    pressed_ = graph_->pressed.connect([this](uint32_t node) {
      const bool goes = isDestination(node, target());
      if (!goes) refused_ = graph_->cursor();
      sound(node, target(), true);
      if (goes) graph_->setCursor(node);
    });
    released_ = graph_->released.connect([this] { controller_.chordPlayer().releaseChord(); });
    moved_ = graph_->selection_changed.connect([this](std::optional<uint32_t>) { drawDetails(); });
  }
  graph_->resize(std::max(1, rows_ - kOtherRows), std::max(1, cols_ - 2 * kMarginCols));
  graph_->placeIn(*plane_, 3, kMarginCols);
  if (first) {
    model_ = std::make_shared<DegreeGraphModel>(scale_, degrees_);
    graph_->setModel(model_);
    if (!degrees_.empty()) graph_->setCursor(0u);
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
  plane_->putText(1, kMarginCols, inner, "Degrees of the " + scaleLabel(scale_.lists()) + " scale: " + (shifted_ ? "those with an Alto" : "their Tenors"), kTitle);
  // What the colours of the degrees are.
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

  int row = rows_ - kMovementRows - 5;
  if (auto at = graph_->cursor()) {
    // What the degree has, which is not what sounds.
    const auto & degree = degrees_[*at];
    std::string has = model_->label(*at) + "   Tenor: " + (degree.tenor.notes.size() < 2 ? "none, the note alone" : degree.tenor.name + ", " + namesOf(scale_, degree.tenor.notes));
    has += "   Alto: " + (degree.alto ? degree.alto->name + ", " + namesOf(scale_, degree.alto->notes) : "none");
    plane_->putText(row, kMarginCols, inner, has, kTitle);
    const auto from = played_from_ && played_from_->first == *at ? played_from_->second : chords::Register::TENOR;
    std::vector<std::pair<uint32_t, chords::Transition>> to;
    for (uint32_t i = 0; i < degrees_.size(); i++) {
      if (i != *at && isDestination(i, target())) to.push_back({i, chords::transition(degree, from, degrees_[i], target())});
    }
    std::stable_sort(to.begin(), to.end(), [](const auto & a, const auto & b) { return a.second.degree > b.second.degree + 1e-9; });
    cellui::dialog::ink(*plane_, fg);
    for (std::size_t i = 0; i < std::min<std::size_t>(to.size(), kMovementRows); i++) {
      const auto & [other, transition] = to[i];
      const auto & movement = transition.alto ? *transition.alto : transition.tenor;
      std::string line = fmt::format("to {}: affinity {:.2f}   Tenor {:.2f}", model_->label(other), transition.degree, transition.tenor.score);
      if (transition.alto) line += fmt::format(", Alto {:.2f}", transition.alto->score);
      line += fmt::format(", {} kept, {}¢ mean / {}¢ max", movement.kept, std::lround(movement.cents), std::lround(movement.largest));
      plane_->putText(row + 1 + static_cast<int>(i), kMarginCols, inner, line, kText);
    }
  }
  if (!played_.empty()) plane_->putText(rows_ - 4, kMarginCols, inner, played_, kTitle);
  cellui::dialog::ink(*plane_, quiet);
  plane_->putText(rows_ - 2, kMarginCols, inner, "Arrows move and play the Tenor, with Shift the Alto  Enter again  Note keys play  Ctrl +-0 zoom  Esc", kText);
  graph_->invalidate();
}

const chords::RootedChord * DegreeGraphDialog::structureOf(uint32_t degree, chords::Register at) const {
  if (at == chords::Register::TENOR) return &degrees_[degree].tenor;
  const auto & alto = degrees_[degree].alto;
  return alto ? &*alto : nullptr;
}

bool DegreeGraphDialog::isDestination(uint32_t degree, chords::Register at) const { return structureOf(degree, at) != nullptr; }

void DegreeGraphDialog::setShifted(bool shifted) {
  if (shifted == shifted_ || !model_ || !graph_) return;
  shifted_ = shifted;
  model_->setFiltered(shifted, plane_->getStyles().theme.text_disabled);
  graph_->modelChanged();
  drawDetails();
}

void DegreeGraphDialog::refuse(uint32_t degree) {
  played_ = model_->label(degree) + " has no Alto";
  played_from_.reset();
  drawDetails();
}

void DegreeGraphDialog::sound(uint32_t node, chords::Register at, bool held) {
  const auto * structure = structureOf(node, at);
  if (!structure) return refuse(node);
  const auto & chord = *structure;
  const auto & song = controller_.getSong();
  const int edo = scale_.edo(), key = std::max<int>(song.getKey(), 0);
  auto notes = chords::voicedAfter(scale_, heard_.chord, heard_.notes, chord, (kOctave + 1) * edo, key);
  controller_.chordPlayer().stopAll(); // what the keys hold gives way
  std::vector<chords::Placed> placed;
  for (size_t i = 0; i < notes.size(); i++) placed.push_back({notes[i], chord.notes[i]});
  if (controller_.chordPlayer().soundChord(song.getCurrentTrackId(), at, placed, held)) {
    heard_ = {&chord, std::move(notes)};
    played_ = "Played: " + (chord.notes.size() < 2 ? chord.name : chord.name + ", " + namesOf(scale_, chord.notes));
    played_from_ = {node, at};
  } else {
    played_ = "Choose a pitched track to hear it";
    played_from_.reset();
  }
  drawDetails();
}

void DegreeGraphDialog::show(const ChordPlayer::Sounding & sounding) {
  if (!sounding.ratio) return;
  played_ = "Played: " + (sounding.notes.size() < 2 ? sounding.name : sounding.name + ", " + namesOf(scale_, sounding.notes));
  played_from_.reset();
  // A bass under a held chord leaves the chord sounding, which the next move still goes on from.
  if (!sounding.over_chord) heard_ = {};
  const auto found = std::find_if(degrees_.begin(), degrees_.end(), [&](const chords::Degree & degree) { return degree.ratio == *sounding.ratio; });
  // A bass under a held chord leaves the cursor with the chord, and the note of an Alto there is none of leaves it where it was.
  if (!sounding.over_chord && found != degrees_.end()) {
    const auto node = static_cast<uint32_t>(found - degrees_.begin());
    const bool alone = sounding.notes.size() < 2;
    for (auto at : {chords::Register::TENOR, chords::Register::ALTO}) {
      const auto * structure = structureOf(node, at);
      if (!structure || sounding.values.size() != structure->notes.size()) continue;
      std::vector<int> values;
      for (auto note : structure->notes) {
        const auto place = std::find(sounding.notes.begin(), sounding.notes.end(), note);
        if (place != sounding.notes.end()) values.push_back(sounding.values[static_cast<size_t>(place - sounding.notes.begin())]);
      }
      if (values.size() != structure->notes.size()) continue;
      heard_ = {structure, std::move(values)};
      if (!alone) played_from_ = {node, at};
      break;
    }
    if (!alone || sounding.bass || isDestination(node, target())) graph_->setCursor(node);
  }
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
  if (!player.listenOn(track, [this](const ChordPlayer::Sounding & sounding) { show(sounding); })) {
    played_ = "Choose a pitched track to hear it";
    played_from_.reset();
    drawDetails();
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
  for (std::size_t i = 0; i < degrees_.size() && now && !isDestination(*now, at) && (i == 0 || now != last); i++) {
    last = now;
    graph_->postDirect(e);
    now = graph_->cursor();
  }
  if (!now) return;
  if (!isDestination(*now, at)) return graph_->setCursor(before);
  if (now != before) sound(*now, at);
}

void DegreeGraphDialog::keyDown(const cellui::KeyDown & e) {
  // Where no release is reported nothing would tell that Shift was let go.
  if (isShiftKey(e.key)) return setShifted(true);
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
    if (const auto now = graph_->cursor()) sound(*now, chords::Register::ALTO);
    return;
  }
  const auto before = graph_->cursor();
  graph_->postDirect(e);
  // The keymap may have other keys that move it.
  if (const auto now = graph_->cursor(); now && now != before) sound(*now, chords::Register::TENOR);
}

void DegreeGraphDialog::keyUp(const cellui::KeyUp & e) {
  if (isShiftKey(e.key)) return setShifted(false);
  const int key = e.base_key > 0 ? e.base_key : e.key;
  if (controller_.chordPlayer().holds(key)) controller_.chordPlayer().release(key);
}

void DegreeGraphDialog::mouseDown(const cellui::MouseDown & e) {
  const int row = e.row - top_, col = e.col - left_;
  if (row < 0 || row >= rows_ || col < 0 || col >= cols_) return done(0); // a click away from the dialog puts it away
  setShifted(e.mods.shift);
  refused_.reset();
  graph_->postDirect(e);
}

void DegreeGraphDialog::mouseMove(const cellui::MouseMove & e) {
  if (e.buttons == 0) setShifted(e.mods.shift);
  graph_->postDirect(e);
}

void DegreeGraphDialog::mouseUp(const cellui::MouseUp & e) {
  graph_->postDirect(e);
  if (refused_) graph_->setCursor(*refused_);
  refused_.reset();
}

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
