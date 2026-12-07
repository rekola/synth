#ifndef _RTHEAP_H_
#define _RTHEAP_H_

#include <cstddef>
#include <cstdint>

// The heap the audio thread allocates from.
//
// The audio callback builds voices, buffers and small containers all the time
// (a note-on constructs a whole voice tree), and ordinary malloc gives no
// bound on that: it can take an arena lock another thread holds, ask the
// kernel for memory (brk/mmap) or touch a page that has to be faulted in. So
// while a thread is registered with enter(), `operator new`/`delete`
// (util/RtHeapNew.cpp, linked into every program that renders) serve it from
// size-class free lists over memory that is already mapped and touched:
//
//  - allocate: pop from the thread's own list - O(1), no lock, no syscall;
//    when it is empty, take the whole chain other threads returned to the
//    class, one atomic exchange;
//  - free by the audio thread: push on its own list;
//  - free by another thread of an audio block: push on the class's return
//    stack (lock-free);
//  - free by the audio thread of a block malloc made (the UI thread built an
//    event, say): handed to the janitor thread, which does the real free().
//
// A janitor thread (not real-time) keeps the lists stocked: when a class runs
// low the audio thread sets a flag (a store, no wake-up) and the janitor
// carves new blocks and hands them over through the same return stacks. If a
// burst outruns it, or a request is larger than the biggest class, the call
// falls back to malloc and is counted as a miss; steady-state playback has
// none, and the tests assert that.
//
// Blocks never go back to the system, so a program's footprint is its
// high-water mark of what the audio thread held at once.
namespace rt_heap {

struct Stats {
  uint64_t pool_allocations = 0;  // served from a free list
  uint64_t pool_frees = 0;        // audio thread frees of pool blocks
  uint64_t misses = 0;            // audio thread allocations malloc had to serve
  uint64_t foreign_frees = 0;     // audio thread frees of malloc'd blocks (handed to the janitor)
  uint64_t refills = 0;           // blocks the janitor added
  uint64_t reserved_bytes = 0;    // memory mapped for the pool
};

// Maps the pool, touches it and starts the janitor. Idempotent; the first
// call does the work, so call it before the audio thread starts (enter()
// does if nobody has).
void initialize();
// Stops the janitor (end of the program; tests that want a clean slate).
void shutdown();

// Registers the calling thread as the one real-time thread: its allocations
// come from the pool from now on. One thread at a time.
void enter();
void leave();
bool onRtThread();

Stats stats();
void resetStats();

// For tests: blocks that sit in the free lists, and a way to make the pool
// look empty so a miss can be provoked.
size_t freeBlocks();

// operator new/delete call these.
void * allocate(size_t size, size_t alignment);
void deallocate(void * p) noexcept;

} // namespace rt_heap

#endif
