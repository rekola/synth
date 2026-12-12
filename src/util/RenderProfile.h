#ifndef _RENDERPROFILE_H_
#define _RENDERPROFILE_H_

#include <chrono>
#include <cstdint>

// Where a top-level track's render time goes, for the benchmark (tools/rtbench):
// a thread that sets `sink` has the time of each track's voices and of its
// effects (the wrapper tracks above it) added to it, by the top-level track
// being rendered (`current`, set by SongState). With no sink, which is every
// program but the benchmark, each call site is one thread-local load and a branch.
namespace render_profile {

struct Sink {
  virtual ~Sink() = default;
  virtual void add(int top_level_track, bool effects, int64_t ns) = 0;
};

inline thread_local Sink * sink = nullptr;
inline thread_local int current = -1;

class Scope {
 public:
  explicit Scope(bool effects) : sink_(sink), effects_(effects) {
    if (sink_) start_ = std::chrono::steady_clock::now();
  }
  ~Scope() {
    if (sink_) sink_->add(current, effects_, std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - start_).count());
  }
  Scope(const Scope &) = delete;
  Scope & operator=(const Scope &) = delete;

 private:
  Sink * sink_;
  bool effects_;
  std::chrono::steady_clock::time_point start_;
};

} // namespace render_profile

#endif
