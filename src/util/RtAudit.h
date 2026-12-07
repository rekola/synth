#ifndef _RTAUDIT_H_
#define _RTAUDIT_H_

#include <atomic>
#include <cstdint>

// Counts what the audio thread asks of the heap while it is inside a
// callback. The counting itself is done by replacement `operator new`/
// `delete` (util/RtAuditNew.cpp), linked only into targets that want it
// (tests, and `synth` when configured with SYNTH_RT_AUDIT); without them the
// counters just stay at zero. A callback that touches the heap is not
// real-time safe: malloc can take a lock, call into the kernel or fault in
// pages, none of which has a bound.
namespace rt_audit {

struct Counters {
  std::atomic<uint64_t> allocations{0};
  std::atomic<uint64_t> frees{0};
  std::atomic<uint64_t> bytes{0};
  // Allocations inside a callback that the real-time heap could not serve
  // and malloc did (util/RtHeap.h) - the ones that can actually stall.
  std::atomic<uint64_t> misses{0};
};

Counters & counters();

// Whether the counting operators are linked in (otherwise every count is 0).
bool active();

// The calling thread is inside an audio callback while a Scope is alive.
// Scopes nest.
bool inCallback();
void enterCallback();
void leaveCallback();

// With a hook set, each allocation made inside a callback calls it (with the
// size) before it proceeds, e.g. to record a backtrace; used by tools, never
// in production. The hook must not allocate.
using Hook = void (*)(size_t bytes);
void setHook(Hook hook);
Hook currentHook();
// Called by the counting operators when they are first used.
void markActive();
// The real-time heap fell back to malloc for `bytes` inside a callback.
void noteMiss(size_t bytes);

class Scope {
 public:
  Scope() { enterCallback(); }
  ~Scope() { leaveCallback(); }
  Scope(const Scope &) = delete;
  Scope & operator=(const Scope &) = delete;
};

} // namespace rt_audit

#endif
