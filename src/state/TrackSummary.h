#ifndef _TRACKSUMMARY_H_
#define _TRACKSUMMARY_H_

#include "ActiveVoiceInfo.h"
#include "TrackInfo.h"

#include <atomic>
#include <cstdint>
#include <memory>
#include <unordered_map>
#include <vector>
#include <version>

// What a snapshot needs to know about one top-level track and everything
// under it, copied out of the track's state by whoever renders it, so the
// thread that takes snapshots never reads state another thread is rendering.
struct TrackSummary {
  bool active = false;
  int voices = 0;
  int allocated_voices = 0;
  std::unordered_map<int, TrackInfo> infos; // by track id, nested tracks included
  std::unordered_map<int, std::vector<ActiveVoiceInfo> > active_voices;
};

// A published TrackSummary: the renderer replaces it, the snapshot thread reads
// the latest. A reader that holds one keeps it alive, so neither side waits.
// Clipping is reported once per read: the renderer keeps a track's clipping
// flag set until a read has happened (`take()` is that read).
class TrackSummaryBoard {
 public:
  // Renderer: publishes `summary`, whose infos say whether any block clipped
  // since the last publish; the board holds those flags until a read.
  void publish(TrackSummary summary) {
    auto taken = taken_.load(std::memory_order_acquire);
    if (taken != seen_taken_) {
      seen_taken_ = taken;
      sticky_clipping_.clear();
      sticky_flags_.clear();
    }
    for (auto & [id, info] : summary.infos) {
      if (info.isClipping()) sticky_clipping_[id] = true;
      auto it = sticky_clipping_.find(id);
      if (it != sticky_clipping_.end()) info = info.withClipping(true);
      auto & flags = sticky_flags_[id];
      flags |= info.getFlags();
      info = info.withFlags(flags);
    }
    auto next = std::make_shared<const TrackSummary>(std::move(summary));
#ifdef __cpp_lib_atomic_shared_ptr
    latest_.store(std::move(next), std::memory_order_release);
#else
    std::atomic_store_explicit(&latest_, std::move(next), std::memory_order_release);
#endif
  }

  // Reader: the latest summary (null before the first), and a note that the
  // clipping it reports has been seen.
  std::shared_ptr<const TrackSummary> take() {
#ifdef __cpp_lib_atomic_shared_ptr
    auto summary = latest_.load(std::memory_order_acquire);
#else
    auto summary = std::atomic_load_explicit(&latest_, std::memory_order_acquire);
#endif
    taken_.fetch_add(1, std::memory_order_acq_rel);
    return summary;
  }

 private:
#ifdef __cpp_lib_atomic_shared_ptr
  std::atomic<std::shared_ptr<const TrackSummary> > latest_;
#else
  // Apple's libc++ has no std::atomic<std::shared_ptr>.
  std::shared_ptr<const TrackSummary> latest_;
#endif
  std::atomic<uint64_t> taken_{0};
  uint64_t seen_taken_ = 0;                       // renderer only
  std::unordered_map<int, bool> sticky_clipping_; // renderer only
  std::unordered_map<int, AudioFlags> sticky_flags_; // renderer only
};

#endif
