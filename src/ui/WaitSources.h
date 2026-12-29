#ifndef _WAITSOURCES_H_
#define _WAITSOURCES_H_

#include "../util/WaitSet.h"

#include <cellui/EventLoop.h>

#include <algorithm>
#include <memory>
#include <optional>
#include <span>
#include <utility>
#include <vector>

// A WaitSet group as a source of an EventLoop: descriptors on POSIX, handles on
// Windows. The handler runs in a turn when any of them is ready, and must read
// what made it ready. Re-entrant: a dialog the handler opens still gets the
// group's input.
class WaitGroupSource final : public cellui::EventSource {
 public:
  WaitGroupSource(const WaitSet & waits, WaitSet::Group group, cellui::EventLoop::Handler handler) : handler_(std::move(handler)) {
#ifdef _WIN32
    for (auto handle : waits.handles(group)) waits_.push_back({ handle });
#else
    for (auto fd : waits.fds(group)) waits_.push_back({ fd });
#endif
  }

  std::optional<TimePoint> prepare(std::vector<cellui::Wait> & out) override {
    out = waits_;
    return std::nullopt;
  }
  bool check(std::span<const cellui::Wait> checked) override {
    return std::any_of(checked.begin(), checked.end(), [](const cellui::Wait & wait) { return cellui::any(wait.ready); });
  }
  void dispatch() override { handler_(); }
  bool reentrant() const override { return true; }

 private:
  std::vector<cellui::Wait> waits_;
  cellui::EventLoop::Handler handler_;
};

// The group is served while the returned connection lives.
[[nodiscard]] inline cellui::Connection
addWaitGroup(cellui::EventLoop & loop, const WaitSet & waits, WaitSet::Group group, cellui::EventLoop::Handler handler) {
  return loop.add(std::make_shared<WaitGroupSource>(waits, group, std::move(handler)));
}

#endif
