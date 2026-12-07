// The program's global allocation functions: they count what happens inside an
// audio callback (RtAudit.h) and give the audio thread the real-time heap
// (RtHeap.h); every other thread gets malloc. Compiled into synth_engine's
// users via util/RtHeapNew.cpp, linked into each executable that plays or
// renders.
#ifndef _WIN32 // the pool and the replacement operators are for unix and Apple
#include "RtAudit.h"
#include "RtHeap.h"

#include <cstddef>
#include <cstdlib>
#include <new>

namespace {

void * allocate(size_t size, size_t alignment) {
  rt_audit::markActive();
  if (rt_audit::inCallback()) {
    auto & c = rt_audit::counters();
    c.allocations.fetch_add(1, std::memory_order_relaxed);
    c.bytes.fetch_add(size, std::memory_order_relaxed);
    if (auto hook = rt_audit::currentHook()) hook(size);
  }
  void * p = rt_heap::allocate(size, alignment);
  if (!p) throw std::bad_alloc();
  return p;
}

void release(void * p) noexcept {
  if (!p) return;
  if (rt_audit::inCallback()) rt_audit::counters().frees.fetch_add(1, std::memory_order_relaxed);
  rt_heap::deallocate(p);
}

} // namespace

void * operator new(size_t size) { return allocate(size, 0); }
void * operator new[](size_t size) { return allocate(size, 0); }
void * operator new(size_t size, std::align_val_t a) { return allocate(size, static_cast<size_t>(a)); }
void * operator new[](size_t size, std::align_val_t a) { return allocate(size, static_cast<size_t>(a)); }
void * operator new(size_t size, const std::nothrow_t &) noexcept {
  try { return allocate(size, 0); } catch (...) { return nullptr; }
}
void * operator new[](size_t size, const std::nothrow_t &) noexcept {
  try { return allocate(size, 0); } catch (...) { return nullptr; }
}
void operator delete(void * p) noexcept { release(p); }
void operator delete[](void * p) noexcept { release(p); }
void operator delete(void * p, size_t) noexcept { release(p); }
void operator delete[](void * p, size_t) noexcept { release(p); }
void operator delete(void * p, std::align_val_t) noexcept { release(p); }
void operator delete[](void * p, std::align_val_t) noexcept { release(p); }
void operator delete(void * p, size_t, std::align_val_t) noexcept { release(p); }
void operator delete[](void * p, size_t, std::align_val_t) noexcept { release(p); }

#endif
