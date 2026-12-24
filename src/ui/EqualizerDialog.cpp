#include "EqualizerDialog.h"

#include "../Controller.h"
#include "EqualizerEditorModel.h"

#include <cellui/DialogPanel.h>
#include <cellui/DragDrop.h>
#include <cellui/Input.h>
#include <cellui/InputEvents.h>

#include <algorithm>
#include <cmath>

namespace Key = cellui::Key;

namespace {

constexpr int kMaxCols = 100, kMarginCols = 2, kAxisCols = 4;
constexpr int kMaxPlotRows = 17;
constexpr int kTableRows = 5; // number, type, frequency, gain, Q
// Rows that are not the plot: the margins, the title, the frequencies, the table, the keys and the gaps.
constexpr int kOtherRows = 7 + kTableRows;
constexpr float kGainStep = 0.5f, kGainPage = 3.0f, kQStep = 1.12f;

using cellui::TextAlign;
using cellui::TextStyle;
const TextStyle kText{cellui::TextFont::PROPORTIONAL, cellui::TextOverflow::ELLIPSIS, cellui::kPlainFace, TextAlign::LEFT};
const TextStyle kTitle{cellui::TextFont::PROPORTIONAL, cellui::TextOverflow::ELLIPSIS, cellui::kBoldFace, TextAlign::LEFT};
const TextStyle kRight{cellui::TextFont::PROPORTIONAL, cellui::TextOverflow::ELLIPSIS, cellui::kPlainFace, TextAlign::RIGHT};
const TextStyle kCenter{cellui::TextFont::PROPORTIONAL, cellui::TextOverflow::ELLIPSIS, cellui::kPlainFace, TextAlign::CENTER};

// "b3" or "b3.q" as the band and what follows the dot; -1 for no band.
std::pair<int, std::string> splitPartId(const std::string & id) {
  if (id.size() < 2 || id[0] != 'b' || id[1] < '1' || id[1] >= '1' + Equalizer::kBands) return {-1, ""};
  if (id.size() == 2) return {id[1] - '1', ""};
  return id[2] == '.' ? std::pair{id[1] - '1', id.substr(3)} : std::pair{-1, std::string{}};
}

} // namespace

EqualizerDialog::EqualizerDialog(cellui::Widget & root, cellui::Plane & screen, cellui::EventLoop & loop, const cellui::Charts & charts,
                                 Controller & controller, int effect_id, std::string title, std::function<bool(const cellui::KeyDown &)> history)
    : ModalDialog(root, screen, loop), charts_(charts), controller_(controller), effect_id_(effect_id), title_(std::move(title)), history_(std::move(history)) {}

EqualizerDialog::~EqualizerDialog() { endDrag(); }

const Equalizer * EqualizerDialog::equalizer() const { return controller_.findEqualizer(effect_id_); }

bool EqualizerDialog::animating() const {
  auto eq = equalizer();
  if (!eq) return true;
  for (int b = 0; b < Equalizer::kBands; b++)
    if (eq->getBand(b) != drawn_[static_cast<size_t>(b)]) return true;
  return false;
}

void EqualizerDialog::select(int band) {
  selected_ = std::clamp(band, 0, Equalizer::kBands - 1);
  relayout();
}

void EqualizerDialog::setBand(int band, const Band & value) {
  controller_.setEqualizerBand(effect_id_, band, value);
  relayout();
}

void EqualizerDialog::endDrag() {
  if (press_ && press_->dragging) controller_.endEqualizerGesture();
  press_.reset();
}

void EqualizerDialog::close() {
  endDrag();
  for (auto & marker : markers_) marker.reset();
  plane_.reset();
}

void EqualizerDialog::layout(cellui::Plane & screen, int rows, int cols) {
  auto eq = equalizer();
  if (!eq) {
    done(kClosed);
    return;
  }
  // An odd number of rows, so 0 dB has one of its own.
  plot_rows_ = (std::clamp(rows - 2 - kOtherRows, 3, kMaxPlotRows) - 1) / 2 * 2 + 1;
  rows_ = std::min(plot_rows_ + kOtherRows, rows);
  cols_ = std::min(kMaxCols, cols);
  const auto & styles = screen.getStyles();
  if (!plane_) {
    plane_ = cellui::dialog::create(screen, styles.theme.elevation.modal);
    for (auto & marker : markers_) {
      marker = plane_->createChild();
      marker->resize(1, 1);
    }
  }
  plane_->resize(rows_, cols_);
  cellui::dialog::style(*plane_);
  plane_->erase();
  const auto fg = styles.picker_fg_color, quiet = styles.theme.text_secondary, bg = styles.picker_bg_color;
  cellui::dialog::ink(*plane_, fg);
  for (int y = 0; y < rows_; y++) plane_->putstr(y, 0, std::string(static_cast<size_t>(cols_), ' '));

  const int inner = std::max(1, cols_ - 2 * kMarginCols);
  plane_->putText(1, kMarginCols, inner, title_, kTitle);

  plot_row_ = 2;
  plot_col_ = kMarginCols + kAxisCols;
  plot_cols_ = std::max(1, cols_ - kMarginCols - plot_col_);
  cellui::dialog::ink(*plane_, quiet);
  const int limit = static_cast<int>(eqeditor::kPlotDb);
  plane_->putText(plot_row_, kMarginCols, kAxisCols - 1, "+" + std::to_string(limit), kRight);
  plane_->putText(plot_row_ + plot_rows_ / 2, kMarginCols, kAxisCols - 1, "0", kRight);
  plane_->putText(plot_row_ + plot_rows_ - 1, kMarginCols, kAxisCols - 1, "-" + std::to_string(limit), kRight);
  for (auto [hz, text] : {std::pair{50.0f, "50"}, {100.0f, "100"}, {200.0f, "200"}, {500.0f, "500"}, {1000.0f, "1k"}, {2000.0f, "2k"}, {5000.0f, "5k"}, {10000.0f, "10k"}}) {
    const int at = static_cast<int>(eqeditor::freqToUnit(hz) * static_cast<float>(plot_cols_));
    plane_->putText(plot_row_ + plot_rows_, plot_col_ + std::max(0, at - 1), 3, text, kCenter);
  }

  std::vector<float> curve(static_cast<size_t>(plot_cols_) * 8);
  const auto sample_rate = static_cast<float>(controller_.getChannelConfiguration().getAudioOutSampleRate());
  for (size_t i = 0; i < curve.size(); i++) {
    curve[i] = eq->responseDb(eqeditor::unitToFreq(static_cast<float>(i) / static_cast<float>(curve.size() - 1)), sample_rate);
  }
  cellui::TraceLook look{bg, styles.line_high_color, std::nullopt};
  look.range = std::pair{-eqeditor::kPlotDb, eqeditor::kPlotDb};
  look.line_width = 2.0f;
  charts_.drawTrace(*plane_, plot_row_, plot_col_, plot_rows_, plot_cols_, curve, look, 0, rows_, 1);

  table_row_ = plot_row_ + plot_rows_ + 2;
  band_cols_ = std::max(1, inner / Equalizer::kBands);
  for (int b = 0; b < Equalizer::kBands; b++) {
    const auto & band = eq->getBand(b);
    drawn_[static_cast<size_t>(b)] = band;
    const auto number = std::to_string(b + 1);
    const std::string cells[kTableRows] = {band.on ? number : number + " off", eqeditor::typeName(band.type), eqeditor::freqText(band.freq), eqeditor::gainText(band),
                                           eqeditor::qText(band.q)};
    auto & marker = *markers_[static_cast<size_t>(b)];
    if (b == selected_) {
      plane_->clearFrosted();
      for (auto * plane : {plane_.get(), &marker}) {
        plane->setFgColor(styles.highlight_fg_color);
        plane->setBgColor(styles.highlight_bg_color);
      }
    } else {
      cellui::dialog::ink(*plane_, band.on ? fg : quiet);
      marker.setFgColor(band.on ? fg : quiet);
      marker.setBgColor(bg);
    }
    for (int r = 0; r < kTableRows; r++) {
      const int col = kMarginCols + b * band_cols_;
      if (b == selected_) plane_->putstr(table_row_ + r, col, std::string(static_cast<size_t>(band_cols_), ' '));
      plane_->putText(table_row_ + r, col, std::max(1, band_cols_ - 1), cells[r], r == 0 ? kTitle : kText);
    }
    marker.putstr(0, 0, number, cellui::kBoldFace);
    const auto at = [](float unit, int count) { return std::clamp(static_cast<int>(unit * static_cast<float>(count)), 0, count - 1); };
    marker.move(plot_row_ + at(1.0f - eqeditor::markerGainUnit(band), plot_rows_), plot_col_ + at(eqeditor::freqToUnit(band.freq), plot_cols_));
  }
  markers_[static_cast<size_t>(selected_)]->moveToTop();

  cellui::dialog::ink(*plane_, quiet);
  plane_->putText(table_row_ + kTableRows + 1, kMarginCols, inner, "Arrows band, gain  Shift frequency  [ ] Q  t type  Space on/off  r reset", kText);

  top_ = (rows - rows_) / 2;
  left_ = (cols - cols_) / 2;
  plane_->move(top_, left_);
  plane_->moveToTop();
}

void EqualizerDialog::keyDown(const cellui::KeyDown & e) {
  const bool plain = !e.mods.ctrl && !e.mods.alt && !e.mods.meta;
  const bool cancel = e.key == Key::Escape || (e.mods.ctrl && e.key == 'g');
  auto eq = equalizer();
  if (!eq) return done(kClosed);
  // Keys wait for the end of a drag, but one that cancels it puts the band back.
  if (press_ && press_->dragging) {
    if (!cancel) return;
    const Band before = press_->band;
    const bool moved = eq->getBand(selected_) != before;
    endDrag();
    if (moved) controller_.sendCommand("undo");
    setBand(selected_, before); // where the drag was no step of its own (a take is being recorded)
    return;
  }
  if (cancel || e.key == Key::Enter || (plain && e.key == 'q')) return done(0);
  if (history_ && history_(e)) return relayout();
  if (!plain) return;

  const Band band = eq->getBand(selected_);
  if (e.key == Key::Left || e.key == Key::Right) {
    const int step = e.key == Key::Left ? -1 : 1;
    if (e.mods.shift)
      setBand(selected_, eqeditor::withFreqOctaves(band, static_cast<float>(step) / 12.0f));
    else
      select(selected_ + step);
  } else if (e.key == Key::Up || e.key == Key::Down) {
    const float step = e.mods.shift ? kGainPage : kGainStep;
    setBand(selected_, eqeditor::withGainDelta(band, e.key == Key::Up ? step : -step));
  } else if (e.key == Key::Home)
    select(0);
  else if (e.key == Key::End)
    select(Equalizer::kBands - 1);
  else if (e.key >= '1' && e.key < '1' + Equalizer::kBands)
    select(e.key - '1');
  else if (e.key == '[')
    setBand(selected_, eqeditor::withQScale(band, 1.0f / kQStep));
  else if (e.key == ']')
    setBand(selected_, eqeditor::withQScale(band, kQStep));
  else if (e.key == 'T' || (e.key == 't' && e.mods.shift))
    setBand(selected_, eqeditor::withNextType(band, -1));
  else if (e.key == 't')
    setBand(selected_, eqeditor::withNextType(band, 1));
  else if (e.key == ' ') {
    Band toggled = band;
    toggled.on = !toggled.on;
    setBand(selected_, toggled);
  } else if (e.key == 'r')
    setBand(selected_, Equalizer().getBand(selected_));
}

void EqualizerDialog::mouseDown(const cellui::MouseDown & e) {
  auto eq = equalizer();
  if (e.button != 1 || press_ || !eq) return;
  const int row = e.row - top_, col = e.col - left_;
  if (row < 0 || row >= rows_ || col < 0 || col >= cols_) return done(0); // a click away from the dialog puts it away
  if (row >= plot_row_ && row < plot_row_ + plot_rows_ && col >= plot_col_ && col < plot_col_ + plot_cols_) {
    // A press only selects: the band moves with the pointer, by as much, from where it is.
    const float x = (static_cast<float>(col - plot_col_) + 0.5f) / static_cast<float>(plot_cols_);
    const float y = 1.0f - (static_cast<float>(row - plot_row_) + 0.5f) / static_cast<float>(plot_rows_);
    const int band = eqeditor::nearestBand(*eq, x, y, plot_cols_, plot_rows_);
    press_ = Press{e.x, e.y, eq->getBand(band)};
    select(band);
    return;
  }
  const int at = (col - kMarginCols) / band_cols_, line = row - table_row_;
  if (col < kMarginCols || at >= Equalizer::kBands || line < 0 || line >= kTableRows) return;
  if (at != selected_) return select(at);
  // On the selected band the number switches it and the type steps.
  Band band = eq->getBand(at);
  if (line == 0)
    band.on = !band.on;
  else if (line == 1)
    band = eqeditor::withNextType(band, 1);
  setBand(at, band);
}

void EqualizerDialog::mouseMove(const cellui::MouseMove & e) {
  if (!press_) return;
  if (!(e.buttons & 1)) return endDrag(); // the release went elsewhere
  if (!press_->dragging) {
    if (!cellui::dragStarted(press_->y, press_->x, e.y, e.x)) return;
    controller_.beginEqualizerGesture();
    press_->dragging = true;
  }
  setBand(selected_, eqeditor::withPlotOffset(press_->band, (e.x - press_->x) / static_cast<float>(plot_cols_), (press_->y - e.y) / static_cast<float>(plot_rows_)));
}

void EqualizerDialog::mouseUp(const cellui::MouseUp & e) {
  if (e.button == 1) endDrag();
}

void EqualizerDialog::wheel(const cellui::Wheel & e) {
  auto eq = equalizer();
  if (!eq || press_ || e.dy == 0) return;
  const auto & band = eq->getBand(selected_);
  const auto steps = static_cast<float>(e.dy);
  setBand(selected_, e.mods.shift ? eqeditor::withGainDelta(band, steps * kGainStep) : eqeditor::withQScale(band, std::pow(kQStep, steps)));
}

cellui::SemanticInfo EqualizerDialog::semantics() const {
  cellui::SemanticInfo info;
  info.role = cellui::Role::Dialog;
  info.name = title_;
  return info;
}

std::vector<cellui::SemanticPart> EqualizerDialog::semanticParts() const {
  using cellui::Action;
  using cellui::Role;
  std::vector<cellui::SemanticPart> parts;
  auto eq = equalizer();
  for (int b = 0; eq && b < Equalizer::kBands; b++) {
    const auto & band = eq->getBand(b);
    const auto id = "b" + std::to_string(b + 1);
    cellui::SemanticPart part;
    part.id = id;
    part.role = Role::Group;
    part.name = "Band " + std::to_string(b + 1);
    part.state.selected = b == selected_;
    part.state.checked = band.on;
    part.actions = {Action::Select, Action::Toggle};
    auto add = [&](const char * key, const char * name, cellui::Value value) {
      cellui::SemanticPart child;
      child.id = id + "." + key;
      child.role = Role::SpinButton;
      child.name = name;
      child.value = std::move(value);
      child.actions = {Action::SetValue};
      part.children.push_back(std::move(child));
    };
    add("type", "Type", std::string(eqeditor::typeName(band.type)));
    add("freq", "Frequency", cellui::RangeValue{band.freq, Equalizer::kMinFreq, Equalizer::kMaxFreq, {}});
    if (band.hasGain()) add("gain", "Gain", cellui::RangeValue{band.gain_db, Equalizer::kMinGainDb, Equalizer::kMaxGainDb, kGainStep});
    add("q", "Q", cellui::RangeValue{band.q, Equalizer::kMinQ, band.maxQ(), {}});
    parts.push_back(std::move(part));
  }
  cellui::SemanticPart close;
  close.id = "close";
  close.role = Role::Button;
  close.name = "Close";
  close.actions = {Action::Press};
  parts.push_back(std::move(close));
  return parts;
}

cellui::ActionResult EqualizerDialog::performPart(const std::string & id, const cellui::ActionRequest & request) {
  using cellui::Action;
  using cellui::ActionResult;
  if (id == "close") {
    if (request.action != Action::Press) return ActionResult::Unsupported;
    done(0);
    return ActionResult::Applied;
  }
  auto [at, key] = splitPartId(id);
  auto eq = equalizer();
  if (at < 0 || !eq || press_) return ActionResult::Unavailable;
  Band band = eq->getBand(at);
  if (key.empty()) {
    if (request.action == Action::Select) {
      select(at);
      return ActionResult::Applied;
    }
    if (request.action != Action::Toggle) return ActionResult::Unsupported;
    band.on = !band.on;
    setBand(at, band);
    return ActionResult::Applied;
  }
  if (request.action != Action::SetValue) return ActionResult::Unsupported;
  if (key == "type") {
    auto name = std::get_if<std::string>(&request.argument);
    for (auto type : eqeditor::kTypeCycle) {
      if (!name || *name != eqeditor::typeName(type)) continue;
      band.type = type;
      setBand(at, band);
      return ActionResult::Applied;
    }
    return ActionResult::InvalidArgument;
  }
  float value;
  if (auto i = std::get_if<int64_t>(&request.argument))
    value = static_cast<float>(*i);
  else if (auto d = std::get_if<double>(&request.argument))
    value = static_cast<float>(*d);
  else
    return ActionResult::InvalidArgument;
  if (key == "freq")
    band.freq = value;
  else if (key == "gain" && band.hasGain())
    band.gain_db = value;
  else if (key == "q")
    band.q = value;
  else
    return ActionResult::Unavailable;
  if (!std::isfinite(value) || Equalizer::clamped(band) != band) return ActionResult::InvalidArgument;
  setBand(at, band);
  return ActionResult::Applied;
}
