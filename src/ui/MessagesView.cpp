#include "MessagesView.h"

#include "../Controller.h"
#include "../util/Utf8.h"

#include <algorithm>
#include <cellui/Input.h>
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
  getPlane().setName("messages");
  auto handled = [](bool taken) { return taken ? cellui::Handled::yes : cellui::Handled::no; };
  connections_.push_back(on<cellui::KeyDown>([this, handled](const cellui::KeyDown & e, cellui::EventContext &) { return handled(keyDown(e)); }));
  connections_.push_back(on<cellui::Wheel>([this, handled](const cellui::Wheel & e, cellui::EventContext &) { return handled(wheel(e)); }));
}

void MessagesView::rebuild(const MessageLog & log, int cols) {
  lines_.clear();
  int width = std::max(1, cols - kStampWidth);
  for (auto & entry : log.entries()) {
    std::string stamp = stampOf(entry.time);
    const std::string & text = entry.text;
    size_t start = 0;
    while (start <= text.size()) {
      size_t end = text.find('\n', start);
      std::string part = text.substr(start, end == std::string::npos ? std::string::npos : end - start);
      // A line longer than the width continues on the rows below it.
      do {
        std::string head = Utf8::truncateToWidth(part, width);
        if (head.empty() && !part.empty()) head = part.substr(0, 1); // a glyph wider than the view
        lines_.push_back((stamp.empty() ? std::string(kStampWidth, ' ') : stamp) + head);
        stamp.clear();
        part = part.substr(head.size());
      } while (!part.empty());
      if (end == std::string::npos) break;
      start = end + 1;
    }
  }
  built_total_ = log.total();
  built_cols_ = cols;
}

int MessagesView::maxFirst() const {
  auto [rows, cols] = getDim();
  return std::max(0, static_cast<int>(lines_.size()) - rows);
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
  if (e.key == Key::Up || (m.ctrl && e.key == 'p')) scrollBy(-1);
  else if (e.key == Key::Down || (m.ctrl && e.key == 'n')) scrollBy(1);
  else if (e.key == Key::PageUp || (m.alt && e.key == 'v')) scrollBy(-pageRows());
  else if (e.key == Key::PageDown || (m.ctrl && e.key == 'v')) scrollBy(pageRows());
  else if (e.key == Key::Home || (m.alt && e.key == '<')) scrollToStart();
  else if (e.key == Key::End || (m.alt && e.key == '>')) scrollToEnd();
  else if (plain && e.key == 'q') getController().killActiveBuffer();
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
  if (changed) rebuild(log, cols);
  if (follow_) first_ = maxFirst();
  else first_ = std::min(first_, maxFirst());
  if (!refresh && !changed && drawn_ && first_ == drawn_first_ && focused == drawn_focus_) return false;

  setBgColor(styles.window_bg_color);
  setFgColor(styles.window_fg_color);
  fill();
  for (int row = 0; row < rows; row++) {
    size_t index = static_cast<size_t>(first_ + row);
    if (index >= lines_.size()) break;
    const std::string & line = lines_[index];
    setFgColor(styles.window_border_color.blend(0.5f, styles.window_fg_color));
    putstr(row, 0, line.substr(0, kStampWidth));
    setFgColor(styles.window_fg_color);
    putstr(row, kStampWidth, line.substr(kStampWidth));
  }
  drawn_ = true;
  drawn_first_ = first_;
  drawn_focus_ = focused;
  return true;
}
