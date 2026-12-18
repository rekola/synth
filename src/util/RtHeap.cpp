#include "RtHeap.h"

#include "RtAudit.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <new>
#include <thread>

#if defined(__unix__) || defined(__APPLE__)
#define RT_HEAP_POOL 1
#include <sys/mman.h>
#include <unistd.h>
#endif

namespace rt_heap {

namespace {

constexpr size_t kSlabBytes = 1024 * 1024;
constexpr size_t kMaxClassBytes = 512 * 1024;
constexpr size_t kReserveBytes = size_t(4) << 30; // address space, committed a slab at a time
constexpr size_t kMaxSlabs = 1024;                // 1 GiB of pool at most
constexpr size_t kMaxClasses = 64;
constexpr uint8_t kNoClass = 0xff;

thread_local bool t_rt = false;

struct Link {
  Link * next;
};

struct alignas(64) ClassState {
  size_t size = 0;
  // The audio thread's own list.
  Link * local = nullptr;
  int64_t local_count = 0;
  // What other threads (and the janitor) hand it.
  std::atomic<Link *> remote{nullptr};
  std::atomic<int64_t> remote_count{0};
  std::atomic<bool> low{false};
  int64_t low_mark = 0;
};

struct State {
  ClassState classes[kMaxClasses];
  size_t class_count = 0;
  uint8_t slab_class[kMaxSlabs];
  char * base = nullptr;
  std::atomic<size_t> slabs{0}; // committed, janitor only writes
  std::atomic<bool> ready{false};
  std::atomic<bool> stop{false};
  std::atomic<Link *> graveyard{nullptr};
  std::atomic<uint64_t> pool_allocations{0}, pool_frees{0}, misses{0}, foreign_frees{0}, refills{0};
  std::thread janitor;
  std::atomic<bool> started{false};
};

// Never destroyed: the janitor and late frees may outlive static destruction.
State & state() {
  alignas(State) static char storage[sizeof(State)];
  static State * s = new (storage) State;
  return *s;
}

#ifdef RT_HEAP_POOL
size_t classFor(const State & s, size_t size) {
  size_t lo = 0, hi = s.class_count;
  while (lo < hi) {
    size_t mid = (lo + hi) / 2;
    if (s.classes[mid].size >= size) hi = mid;
    else lo = mid + 1;
  }
  return lo;
}

bool inPool(const State & s, const void * p) {
  // Any thread frees through here, possibly while the audio thread is still starting the pool
  // (enter() does it when nobody has): `base` is only read once the pool says it is ready.
  if (!s.ready.load(std::memory_order_acquire)) return false;
  auto offset = static_cast<size_t>(static_cast<const char *>(p) - s.base);
  return s.base && static_cast<const char *>(p) >= s.base && offset < kReserveBytes;
}

void pushRemote(ClassState & c, Link * first, Link * last, int64_t count) {
  Link * head = c.remote.load(std::memory_order_relaxed);
  do {
    last->next = head;
  } while (!c.remote.compare_exchange_weak(head, first, std::memory_order_release, std::memory_order_relaxed));
  c.remote_count.fetch_add(count, std::memory_order_relaxed);
}

// Janitor: gives class `index` another slab of blocks, chained and handed over
// in one push. The memory is touched here so the audio thread never faults.
bool carve(State & s, size_t index) {
  size_t slab = s.slabs.load(std::memory_order_relaxed);
  if (slab >= kMaxSlabs) return false;
  char * start = s.base + slab * kSlabBytes;
  if (mprotect(start, kSlabBytes, PROT_READ | PROT_WRITE) != 0) return false;
  // Touch every page now, then link the blocks.
  long page = sysconf(_SC_PAGESIZE);
  for (size_t off = 0; off < kSlabBytes; off += static_cast<size_t>(page)) start[off] = 0;
  s.slab_class[slab] = static_cast<uint8_t>(index);
  s.slabs.store(slab + 1, std::memory_order_release);

  auto & c = s.classes[index];
  size_t n = kSlabBytes / c.size;
  Link * first = nullptr;
  Link * last = nullptr;
  for (size_t i = 0; i < n; i++) {
    auto * link = reinterpret_cast<Link *>(start + i * c.size);
    link->next = nullptr;
    if (last) last->next = link;
    else first = link;
    last = link;
  }
  pushRemote(c, first, last, static_cast<int64_t>(n));
  s.refills.fetch_add(n, std::memory_order_relaxed);
  return true;
}

void janitorLoop() {
  auto & s = state();
  while (!s.stop.load(std::memory_order_relaxed)) {
    // Real frees for what the audio thread was done with but did not make.
    Link * dead = s.graveyard.exchange(nullptr, std::memory_order_acquire);
    while (dead) {
      Link * next = dead->next;
      std::free(dead);
      dead = next;
    }
    for (size_t i = 0; i < s.class_count; i++) {
      auto & c = s.classes[i];
      // An empty list means nothing is on its way, whatever the count says: the
      // audio thread resets the count after taking the list, so a push between
      // the two leaves a stale count behind.
      if (c.low.exchange(false, std::memory_order_relaxed) && (!c.remote.load(std::memory_order_acquire) || c.remote_count.load(std::memory_order_relaxed) < c.low_mark)) carve(s, i);
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
}
#endif

} // namespace

void
initialize() {
#ifdef RT_HEAP_POOL
  auto & s = state();
  bool expected = false;
  if (!s.started.compare_exchange_strong(expected, true)) {
    while (!s.ready.load(std::memory_order_acquire)) std::this_thread::yield();
    return;
  }
  // Classes: 16..48 by 16, 64..256 by 64, then four a octave up to the top.
  size_t n = 0;
  for (size_t size : {size_t(16), size_t(32), size_t(48)}) s.classes[n++].size = size;
  for (size_t size = 64; size <= 256; size += 64) s.classes[n++].size = size;
  for (size_t octave = 256; octave < kMaxClassBytes; octave *= 2) {
    for (size_t step = 1; step <= 4; step++) {
      size_t size = octave + octave / 4 * step;
      if (size <= kMaxClassBytes) s.classes[n++].size = size;
    }
  }
  s.class_count = n;
  for (auto & id : s.slab_class) id = kNoClass;
  for (size_t i = 0; i < n; i++) {
    auto & c = s.classes[i];
    c.low_mark = static_cast<int64_t>(std::max<size_t>(2, kSlabBytes / c.size / 8));
  }

  void * region = mmap(nullptr, kReserveBytes + kSlabBytes, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS
#ifdef MAP_NORESERVE
                                                                                                   | MAP_NORESERVE
#endif
                       ,
                       -1, 0);
  if (region == MAP_FAILED) {
    s.ready.store(true, std::memory_order_release); // no pool: everything falls back to malloc
    return;
  }
  // Slabs sit on 1 MiB boundaries so a block's slab is its address's slab.
  auto aligned = (reinterpret_cast<uintptr_t>(region) + kSlabBytes - 1) & ~(uintptr_t(kSlabBytes) - 1);
  s.base = reinterpret_cast<char *>(aligned);

  // A first slab for every class, so the first note of a session finds
  // memory ready whatever it needs.
  for (size_t i = 0; i < n; i++) carve(s, i);
  s.ready.store(true, std::memory_order_release);
  s.janitor = std::thread(janitorLoop);
#else
  state().ready.store(true);
#endif
}

void
shutdown() {
  auto & s = state();
  s.stop.store(true);
  if (s.janitor.joinable()) s.janitor.join();
}

void enter() {
  initialize();
  t_rt = true;
}
void leave() { t_rt = false; }
bool onRtThread() { return t_rt; }

void *
allocate(size_t size, size_t alignment) {
  auto & s = state();
#ifdef RT_HEAP_POOL
  if (t_rt && s.ready.load(std::memory_order_acquire) && s.base) {
    if (alignment <= 64 && size <= kMaxClassBytes) {
      size_t want = alignment > 16 && size < 64 ? 64 : (size ? size : 1);
      size_t index = classFor(s, want);
      auto & c = s.classes[index];
      Link * block = c.local;
      if (!block) {
        block = c.remote.exchange(nullptr, std::memory_order_acquire);
        if (block) {
          int64_t count = c.remote_count.exchange(0, std::memory_order_relaxed);
          c.local_count = count > 0 ? count : 1;
        }
      }
      if (block) {
        c.local = block->next;
        c.local_count--;
        // Running low with nothing on its way: ask for more.
        if (c.local_count < c.low_mark && c.remote_count.load(std::memory_order_relaxed) < c.low_mark && !c.low.load(std::memory_order_relaxed)) c.low.store(true, std::memory_order_relaxed);
        s.pool_allocations.fetch_add(1, std::memory_order_relaxed);
        return block;
      }
      c.low.store(true, std::memory_order_relaxed);
    }
    s.misses.fetch_add(1, std::memory_order_relaxed);
    rt_audit::noteMiss(size);
  }
#endif
  // Never smaller than a Link: a block freed on a real-time thread is chained
  // through its own first bytes.
  if (size < sizeof(Link)) size = sizeof(Link);
  if (alignment <= alignof(std::max_align_t)) return std::malloc(size);
#ifdef _WIN32
  return nullptr; // RtHeapNew.cpp is empty there: nothing asks for an aligned block
#else
  size_t rounded = (size + alignment - 1) / alignment * alignment;
  return ::aligned_alloc(alignment, rounded ? rounded : alignment);
#endif
}

void
deallocate(void * p) noexcept {
  if (!p) return;
  auto & s = state();
#ifdef RT_HEAP_POOL
  if (inPool(s, p)) {
    size_t slab = static_cast<size_t>(static_cast<char *>(p) - s.base) / kSlabBytes;
    auto & c = s.classes[s.slab_class[slab]];
    auto * link = static_cast<Link *>(p);
    if (t_rt) {
      link->next = c.local;
      c.local = link;
      c.local_count++;
      s.pool_frees.fetch_add(1, std::memory_order_relaxed);
    } else {
      pushRemote(c, link, link, 1);
    }
    return;
  }
  if (t_rt) {
    // Not ours to free from here: the janitor does it.
    auto * link = static_cast<Link *>(p);
    Link * head = s.graveyard.load(std::memory_order_relaxed);
    do {
      link->next = head;
    } while (!s.graveyard.compare_exchange_weak(head, link, std::memory_order_release, std::memory_order_relaxed));
    s.foreign_frees.fetch_add(1, std::memory_order_relaxed);
    return;
  }
#endif
  std::free(p);
}

Stats
stats() {
  auto & s = state();
  Stats r;
  r.pool_allocations = s.pool_allocations.load(std::memory_order_relaxed);
  r.pool_frees = s.pool_frees.load(std::memory_order_relaxed);
  r.misses = s.misses.load(std::memory_order_relaxed);
  r.foreign_frees = s.foreign_frees.load(std::memory_order_relaxed);
  r.refills = s.refills.load(std::memory_order_relaxed);
  r.reserved_bytes = s.slabs.load(std::memory_order_relaxed) * kSlabBytes;
  return r;
}

void
resetStats() {
  auto & s = state();
  s.pool_allocations = 0;
  s.pool_frees = 0;
  s.misses = 0;
  s.foreign_frees = 0;
}

size_t
freeBlocks() {
  auto & s = state();
  size_t n = 0;
  for (size_t i = 0; i < s.class_count; i++) n += static_cast<size_t>(std::max<int64_t>(0, s.classes[i].local_count)) + static_cast<size_t>(std::max<int64_t>(0, s.classes[i].remote_count.load()));
  return n;
}

} // namespace rt_heap
