#ifndef _WAITSOURCES_H_
#define _WAITSOURCES_H_

#include "../util/WaitSet.h"

#include <cellui/EventLoop.h>

#include <span>
#include <utility>
#include <vector>

// Makes a WaitSet group a source of `loop`: descriptors on POSIX, handles on
// Windows. `handler` runs in a turn when any of them is ready, and must read
// what made it ready. The group is watched for as long as the connection lives.
[[nodiscard]] inline cellui::Connection
addWaitGroup(cellui::EventLoop & loop, const WaitSet & waits, WaitSet::Group group, cellui::EventLoop::Handler handler) {
  std::vector<cellui::Wait> entries;
#ifdef _WIN32
  for (void * handle : waits.handles(group)) entries.push_back({ handle });
#else
  for (int fd : waits.fds(group)) entries.push_back({ fd });
#endif
  return loop.addSource(std::move(entries), [fn = std::move(handler)](std::span<const cellui::Wait>) { fn(); });
}

#endif
