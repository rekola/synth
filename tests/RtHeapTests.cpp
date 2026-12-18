#include "TestFramework.h"

#ifndef _WIN32 // the real-time heap is for unix and Apple

#include "../src/audio/AudioBuffer.h"
#include "../src/util/RtAudit.h"
#include "../src/util/RtHeap.h"

#include <chrono>
#include <cstdint>
#include <cstdint>
#include <functional>
#include <memory>
#include <thread>
#include <vector>

namespace {

// Runs `fn` on a thread registered as the audio thread, as audio_thread_func() does.
void onRtThread(const std::function<void()> & fn) {
  std::thread([&] {
    rt_heap::enter();
    fn();
    rt_heap::leave();
  }).join();
}

} // namespace

TEST(rt_heap_serves_the_audio_thread_from_its_pool) {
  rt_heap::initialize();
  rt_heap::resetStats();
  onRtThread([] {
    std::vector<std::unique_ptr<char[]>> blocks;
    for (size_t size : {size_t(1), size_t(8), size_t(24), size_t(100), size_t(700), size_t(4096), size_t(70000), size_t(300000)}) {
      // A class of large blocks holds few of them; a handful is what a callback needs.
      for (int i = 0; i < (size >= 70000 ? 2 : 20); i++) blocks.push_back(std::make_unique<char[]>(size));
    }
    CHECK(blocks.size() == 124);
  });
  auto stats = rt_heap::stats();
  CHECK(stats.misses == 0);
  CHECK(stats.pool_allocations >= 124);
}

TEST(rt_heap_blocks_are_aligned_as_asked) {
  rt_heap::initialize();
  onRtThread([] {
    for (size_t alignment : {size_t(16), size_t(32), size_t(64)}) {
      for (size_t size : {size_t(1), size_t(17), size_t(48), size_t(63), size_t(64), size_t(200)}) {
        void * p = ::operator new(size, std::align_val_t(alignment));
        CHECK(reinterpret_cast<uintptr_t>(p) % alignment == 0);
        ::operator delete(p, std::align_val_t(alignment));
      }
    }
    AudioBuffer buffer(4, 128);
    CHECK(reinterpret_cast<uintptr_t>(buffer.getChannelData(0)) % 32 == 0);
  });
}

TEST(rt_heap_a_freed_block_comes_back_to_the_audio_thread) {
  rt_heap::initialize();
  rt_heap::resetStats();
  onRtThread([] {
    // The address is kept as a number: a pointer is not to be used once freed, and a newer compiler
    // treats the comparison as it likes.
    void * first = ::operator new(200);
    const auto first_address = reinterpret_cast<uintptr_t>(first);
    ::operator delete(first);
    void * second = ::operator new(200);
    CHECK(first_address == reinterpret_cast<uintptr_t>(second)); // last in, first out on the thread's own list
    ::operator delete(second);
  });
  CHECK(rt_heap::stats().misses == 0);
}

TEST(rt_heap_blocks_freed_by_another_thread_return_to_the_pool) {
  rt_heap::initialize();
  rt_heap::resetStats();
  std::vector<void *> handed_over;
  onRtThread([&] {
    for (int i = 0; i < 1000; i++) handed_over.push_back(::operator new(96));
  });
  // The UI thread (or the visualization thread) lets go of audio blocks.
  for (auto * p : handed_over) ::operator delete(p);
  onRtThread([&] {
    // All come back: asking for as many again needs no refill.
    std::vector<void *> again;
    for (int i = 0; i < 1000; i++) again.push_back(::operator new(96));
    for (auto * p : again) ::operator delete(p);
  });
  CHECK(rt_heap::stats().misses == 0);
}

TEST(rt_heap_the_audio_thread_never_frees_what_malloc_made) {
  rt_heap::initialize();
  rt_heap::resetStats();
  // Built here, on a thread that is not the audio thread.
  auto * foreign = new int[100];
  onRtThread([&] { delete[] foreign; });
  CHECK(rt_heap::stats().foreign_frees == 1);
  // The janitor does the real free; give it a moment so a leak checker is content.
  std::this_thread::sleep_for(std::chrono::milliseconds(20));
}

TEST(rt_heap_counts_what_it_could_not_serve) {
  rt_heap::initialize();
  rt_heap::resetStats();
  auto before = rt_audit::counters().misses.load();
  onRtThread([] {
    // Bigger than the biggest class: malloc has to do it.
    rt_audit::Scope in_callback;
    volatile char * huge = new char[4 * 1024 * 1024];
    huge[0] = 1; // the compiler may not drop a new it can see is unused
    delete[] const_cast<char *>(huge);
  });
  CHECK(rt_heap::stats().misses == 1);
  CHECK(rt_audit::counters().misses.load() == before + 1);
}

TEST(rt_heap_is_refilled_after_a_burst_that_empties_a_class) {
  rt_heap::initialize();
  // More 16-byte blocks than one slab holds: the overflow is malloc's (and
  // counted), and the janitor stocks the class for the next time. The pool
  // converges on what the thread needs at its peak.
  // Burst again until one has no misses; the deadline is only for a hung janitor.
  uint64_t last_misses = 1;
  auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
  while (last_misses > 0 && std::chrono::steady_clock::now() < deadline) {
    rt_heap::resetStats();
    std::vector<void *> blocks(150000); // made here: the bookkeeping is not what is under test
    onRtThread([&] {
      for (auto & p : blocks) p = ::operator new(16);
      for (auto * p : blocks) ::operator delete(p);
    });
    last_misses = rt_heap::stats().misses;
    if (last_misses > 0) std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  CHECK(last_misses == 0);
}

TEST(audio_buffers_come_from_the_real_time_heap) {
  rt_heap::initialize();
  rt_heap::resetStats();
  onRtThread([] {
    for (int i = 0; i < 100; i++) {
      AudioBuffer buffer(16, 128);
      buffer.zero();
      AudioBuffer copy(buffer);
      CHECK(copy.numberOfChannels() == 16);
    }
  });
  CHECK(rt_heap::stats().misses == 0);
  CHECK(rt_heap::stats().pool_allocations >= 200);
}

#endif
