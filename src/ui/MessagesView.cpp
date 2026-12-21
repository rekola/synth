#include "MessagesView.h"

#include "../Controller.h"
#include "../util/Utf8.h"

#include <algorithm>
#include <cellui/Input.h>
#include <cellui/Utf8.h>
#include <ctime>

namespace {
constexpr int kStampWidth = 10; // "HH:MM:SS  "

std::string stampOf(std::chrono::system_clock::time_point time) {
  std::time_t t = std::chrono::system_clock::to_time_t(time);
  std::tm parts{};
#ifdef _WIN32
  localtime_s(&parts, &t);
#else
  localtime_r(&t, &parts);
#endif
  char text[16];
  std::strftime(text, sizeof text, "%H:%M:%S  ", &parts);
  return text;
}
}  // namespace

MessagesView::MessagesView(cellui::Plane & parent) : UIElement(parent) {
  setName("messages");
  getPlane().setDebugLabel("messages");  // existing visual diagnostics
  auto handled = [](bool taken) { return taken ? cellui::Handled::yes : cellui::Handled::no; };
  connections_.push_back(on<cellui::KeyDown>([this, handled](const cellui::KeyDown & e, cellui::EventContext &) { return handled(keyDown(e)); }));
  connections_.push_back(on<cellui::Wheel>([this, handled](const cellui::Wheel & e, cellui::EventContext &) { return handled(wheel(e)); }));
  connections_.push_back(on<cellui::MouseDown>([this, handled](const cellui::MouseDown & e, cellui::EventContext &) { return handled(mouseDown(e)); }));
  connections_.push_back(on<cellui::MouseMove>([this, handled](const cellui::MouseMove & e, cellui::EventContext &) { return handled(mouseMove(e)); }));
  connections_.push_back(on<cellui::MouseUp>([this, handled](const cellui::MouseUp & e, cellui::EventContext &) { return handled(mouseUp(e)); }));

  // The commands the application's keymap and M-x reach while this is focused; select-all is the application's
  // (it is bound before any widget's own keys) and reaches selectAll() through the active widget.
  commands_.define(cellui::Command{"set-mark"}, [this]() { startMark(); });
  commands_.define(cellui::Command{"keyboard-quit"}, [this]() { clearSelection(); });
  commands_.define(cellui::Command{"kill-ring-save"}, [this]() {
    if (!copySelection()) getController().log("No selection to copy");
  });
  keymap_.bind(cellui::KeymapProfile::TERMINAL, cellui::KeyStroke::pack(' ', true, false, false, false), cellui::Command{"set-mark"});
  keymap_.bind(cellui::KeymapProfile::TERMINAL, cellui::KeyStroke::pack('g', true, false, false, false), cellui::Command{"keyboard-quit"});
  keymap_.bind(cellui::KeymapProfile::DESKTOP, cellui::KeyStroke::pack(cellui::Key::Escape, false, false, false, false), cellui::Command{"keyboard-quit"});
  keymap_.bind(cellui::KeymapProfile::TERMINAL, cellui::KeyStroke::pack('w', false, true, false, false), cellui::Command{"kill-ring-save"});
  keymap_.bind(cellui::KeymapProfile::DESKTOP, cellui::KeyStroke::pack('c', true, false, false, false), cellui::Command{"kill-ring-save"});
  assertCommandBindingsValid();
}

std::string MessagesView::rowText(int row) const {
  if (row < 0 || row >= static_cast<int>(rows_.size())) return "";
  const Row & r = rows_[static_cast<size_t>(row)];
  return r.stamp + r.line.plain();
}

int MessagesView::rowWidth(int row) const { return cellui::utf8::displayWidth(rowText(row)); }

MessagesView::Pos MessagesView::clampPos(Pos pos) const {
  if (rows_.empty()) return {};
  pos.row = std::clamp(pos.row, 0, static_cast<int>(rows_.size()) - 1);
  pos.col = std::clamp(pos.col, 0, rowWidth(pos.row));
  return pos;
}

MessagesView::Pos MessagesView::posAt(int screen_row, int screen_col) const {
  auto [top, left] = screenPosition();
  return clampPos({first_ + screen_row - top, screen_col - left});
}

std::pair<MessagesView::Pos, MessagesView::Pos> MessagesView::bounds() const {
  if (!mark_) return {point_, point_};
  return std::minmax(*mark_, point_);
}

void MessagesView::clearSelection() {
  if (!mark_ && !dragging_) return;
  mark_.reset();
  dragging_ = false;
  selection_version_++;
}

void MessagesView::startMark() {
  // Where the keyboard starts: the first row shown.
  point_ = clampPos({first_, 0});
  mark_ = point_;
  selection_version_++;
}

void MessagesView::revealRow(int row) {
  auto [rows, cols] = getDim();
  if (row < first_) scrollTo(row);
  else if (row >= first_ + rows) scrollTo(row - rows + 1);
}

void MessagesView::movePoint(Pos to) {
  point_ = clampPos(to);
  selection_version_++;
  revealRow(point_.row);
}

void MessagesView::selectAll() {
  if (rows_.empty()) return;
  mark_ = Pos{0, 0};
  point_ = clampPos({static_cast<int>(rows_.size()) - 1, 1 << 20});
  dragging_ = false;
  selection_version_++;
}

std::string MessagesView::selectedText() const {
  if (!hasSelection()) return "";
  auto [from, to] = bounds();
  std::string out;
  for (int row = from.row; row <= to.row; row++) {
    const std::string text = rowText(row);
    const int start = row == from.row ? from.col : 0;
    const int end = row == to.row ? to.col : (1 << 20);
    std::string line;
    int col = 0;
    for (const std::string & cluster : cellui::utf8::clusters(text)) {
      const int width = cellui::utf8::displayWidth(cluster);
      if (col >= start && col < end) line += cluster;
      col += width;
    }
    while (!line.empty() && line.back() == ' ') line.pop_back();
    if (row > from.row) out += '\n';
    out += line;
  }
  return out;
}

bool MessagesView::copySelection() {
  const std::string text = selectedText();
  if (text.empty()) return false;
  if (copy_) copy_(text);
  clearSelection();
  return true;
}

bool MessagesView::mouseDown(const cellui::MouseDown & e) {
  if (e.button != 1 || rows_.empty()) return false;
  point_ = posAt(e.row, e.col);
  mark_ = point_;
  dragging_ = true;
  selection_version_++;
  return true;
}

bool MessagesView::mouseMove(const cellui::MouseMove & e) {
  if (!dragging_ || !(e.buttons & 1)) return false;
  auto [rows, cols] = getDim();
  auto [top, left] = screenPosition();
  // Past the top or bottom edge the view follows the pointer.
  if (e.row < top) scrollBy(-1);
  else if (e.row >= top + rows) scrollBy(1);
  point_ = posAt(e.row, e.col);
  selection_version_++;
  return true;
}

bool MessagesView::mouseUp(const cellui::MouseUp & e) {
  if (e.button != 1 || !dragging_) return false;
  dragging_ = false;
  // A click that went nowhere selects nothing.
  if (mark_ == point_) clearSelection();
  return true;
}

void MessagesView::rebuild(const MessageLog & log, int cols) {
  rows_.clear();
  const int width = std::max(1, cols - kStampWidth);
  for (auto & entry : log.entries()) {
    std::string stamp = stampOf(entry.time);
    // A message of several lines, or one longer than the width, continues on the rows below it.
    for (auto & row : cellui::wrapStyled(entry.line, width)) {
      rows_.push_back({stamp.empty() ? std::string(kStampWidth, ' ') : stamp, std::move(row)});
      stamp.clear();
    }
  }
  built_total_ = log.total();
  built_cols_ = cols;
}

int MessagesView::maxFirst() const {
  auto [rows, cols] = getDim();
  return std::max(0, static_cast<int>(rows_.size()) - rows);
}

int MessagesView::pageRows() const {
  auto [rows, cols] = getDim();
  return std::max(1, rows - 2);
}

void MessagesView::scrollTo(int row) {
  first_ = std::clamp(row, 0, maxFirst());
  follow_ = first_ >= maxFirst();
}

void MessagesView::scrollBy(int rows) { scrollTo(first_ + rows); }

bool MessagesView::keyDown(const cellui::KeyDown & e) {
  using namespace cellui;
  const auto & m = e.mods;
  const bool plain = !m.ctrl && !m.alt && !m.meta;
  if (dispatchCommand(e.key, e.mods)) return true;
  // With a selection (or Shift held) the movement keys move its end, else they scroll the view.
  const bool extend = m.shift && plain;
  if (extend && !mark_) startMark();
  const bool moving = mark_.has_value();
  const int last = static_cast<int>(rows_.size()) - 1;
  if (e.key == Key::Up || (m.ctrl && e.key == 'p')) {
    if (moving) movePoint({point_.row - 1, point_.col});
    else scrollBy(-1);
  } else if (e.key == Key::Down || (m.ctrl && e.key == 'n')) {
    if (moving) movePoint({point_.row + 1, point_.col});
    else scrollBy(1);
  } else if (moving && (e.key == Key::Left || (m.ctrl && e.key == 'b'))) {
    if (point_.col > 0) movePoint({point_.row, point_.col - 1});
    else if (point_.row > 0) movePoint({point_.row - 1, 1 << 20});
  } else if (moving && (e.key == Key::Right || (m.ctrl && e.key == 'f'))) {
    if (point_.col < rowWidth(point_.row)) movePoint({point_.row, point_.col + 1});
    else if (point_.row < last) movePoint({point_.row + 1, 0});
  } else if (e.key == Key::PageUp || (m.alt && e.key == 'v')) {
    if (moving) movePoint({point_.row - pageRows(), point_.col});
    else scrollBy(-pageRows());
  } else if (e.key == Key::PageDown || (m.ctrl && e.key == 'v')) {
    if (moving) movePoint({point_.row + pageRows(), point_.col});
    else scrollBy(pageRows());
  } else if (e.key == Key::Home || (m.alt && e.key == '<')) {
    if (moving) movePoint({0, 0});
    else scrollToStart();
  } else if (e.key == Key::End || (m.alt && e.key == '>')) {
    if (moving) movePoint({last, 1 << 20});
    else scrollToEnd();
  } else if (plain && !m.shift && e.key == 'q') getController().killActiveBuffer();
  else return false;
  return true;
}

bool MessagesView::wheel(const cellui::Wheel & e) {
  if (e.dy != 0) scrollBy(e.dy > 0 ? -3 : 3);
  return true;
}

bool MessagesView::render(const StyleProvider & styles, bool refresh, bool focused) {
  auto & log = getController().messageLog();
  auto [rows, cols] = getDim();
  bool changed = log.total() != built_total_ || cols != built_cols_;
  // A new width wraps the rows afresh, so a selection of the old ones means nothing.
  if (changed && cols != built_cols_) clearSelection();
  if (changed) rebuild(log, cols);
  if (mark_) {
    mark_ = clampPos(*mark_);
    point_ = clampPos(point_);
  }
  if (follow_) first_ = maxFirst();
  else first_ = std::min(first_, maxFirst());
  if (!refresh && !changed && drawn_ && first_ == drawn_first_ && focused == drawn_focus_ && selection_version_ == drawn_selection_) return false;

  setBgColor(styles.window_bg_color);
  setFgColor(styles.window_fg_color);
  fill();
  for (int row = 0; row < rows; row++) {
    size_t index = static_cast<size_t>(first_ + row);
    if (index >= rows_.size()) break;
    const Row & shown = rows_[index];
    setFgColor(styles.window_border_color.blend(0.5f, styles.window_fg_color));
    setUnderline(false);
    putstr(row, 0, shown.stamp);
    cellui::putStyledLine(*this, row, kStampWidth, shown.line, cols - kStampWidth, styles);
  }
  // The selection: its cells again in the highlight.
  if (hasSelection()) {
    auto [from, to] = bounds();
    setFgColor(focused ? styles.highlight_fg_color : styles.window_fg_color);
    setBgColor(focused ? styles.highlight_bg_color : styles.highlight_unfocused_bg_color);
    for (int row = std::max(from.row, first_); row <= std::min(to.row, first_ + rows - 1); row++) {
      const int start = row == from.row ? from.col : 0;
      const int end = row == to.row ? to.col : (1 << 20);
      int col = 0;
      for (const std::string & cluster : cellui::utf8::clusters(rowText(row))) {
        if (col >= start && col < end && col < cols) putstr(row - first_, col, cluster);
        col += cellui::utf8::displayWidth(cluster);
      }
    }
  }
  setUnderline(false);
  drawn_ = true;
  drawn_first_ = first_;
  drawn_focus_ = focused;
  drawn_selection_ = selection_version_;
  return true;
}
