#ifndef _MESSAGESVIEW_H_
#define _MESSAGESVIEW_H_

#include "UIElement.h"
#include "../util/MessageLog.h"

#include <cellui/InputEvents.h>
#include <cellui/Signal.h>
#include <string>
#include <vector>

// The *Messages* buffer: the history of the status line's messages, oldest
// first, a time stamp and the text, wrapped to the width. It is a read-only
// view that follows the newest message while it is at the end.
class MessagesView : public UIElement {
 public:
  explicit MessagesView(cellui::Plane & parent);

  // Draws the history if it, the size or the scroll changed; whether it drew.
  bool render(const StyleProvider & styles, bool refresh, bool focused);

  // What is shown, as text, one string per row of the buffer (for tests).
  std::vector<std::string> lines() const {
    std::vector<std::string> out;
    for (const Row & row : rows_) out.push_back(row.stamp + row.line.plain());
    return out;
  }
  // The first row shown.
  int firstRow() const { return first_; }

  bool keyDown(const cellui::KeyDown & e);
  bool wheel(const cellui::Wheel & e);

  // Scrolls by `rows` (negative is up), keeping the view within the buffer.
  void scrollBy(int rows);
  void scrollToStart() { scrollTo(0); }
  void scrollToEnd() { scrollTo(maxFirst()); }
  // Rows a page moves, with two left over as in Emacs.
  int pageRows() const;

  // Called when the buffer is left; a view that is shown again starts at the end.
  void reset() { follow_ = true; drawn_ = false; }

 private:
  std::vector<cellui::Connection> connections_;
  void rebuild(const MessageLog & log, int cols);
  void scrollTo(int row);
  int maxFirst() const;

  // A row of the buffer: the time on a message's first row (blanks on those that follow), then its text, each part in its own look.
  struct Row {
    std::string stamp;
    cellui::StyledLine line;
  };
  std::vector<Row> rows_;
  size_t built_total_ = 0;
  int built_cols_ = -1;
  int first_ = 0;
  bool follow_ = true;
  bool drawn_ = false;
  int drawn_first_ = -1;
  bool drawn_focus_ = false;
};

#endif
