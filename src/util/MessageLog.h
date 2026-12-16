#ifndef _MESSAGELOG_H_
#define _MESSAGELOG_H_

#include <cellui/StyledText.h>

#include <chrono>
#include <cstddef>
#include <deque>
#include <string>
#include <utility>

// The history of the messages shown on the status line, oldest first, kept
// to a fixed number of entries (the *Messages* buffer shows it). UI thread only.
class MessageLog {
 public:
  struct Entry {
    std::chrono::system_clock::time_point time;
    // The message as it was said, with the look of its parts.
    cellui::StyledLine line;
    std::string text() const { return line.plain(); }
  };

  static constexpr size_t kMaxEntries = 1000;

  // Adds a message; an empty one is no message, and a multi-line one is
  // one entry. Returns whether it was added.
  bool add(cellui::StyledLine line, std::chrono::system_clock::time_point time = std::chrono::system_clock::now()) {
    if (line.plain().empty()) return false;
    entries_.push_back({time, std::move(line)});
    if (entries_.size() > kMaxEntries) entries_.pop_front();
    total_++;
    return true;
  }

  const std::deque<Entry> & entries() const { return entries_; }
  // Messages ever added, so a view can tell that something is new even
  // when the oldest ones are dropped.
  size_t total() const { return total_; }
  void clear() { entries_.clear(); total_++; }

 private:
  std::deque<Entry> entries_;
  size_t total_ = 0;
};

#endif
