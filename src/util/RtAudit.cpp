#include "RtAudit.h"

namespace rt_audit {

namespace {
thread_local int g_depth = 0;
std::atomic<Hook> g_hook{nullptr};
std::atomic<bool> g_active{false};
} // namespace

Counters &
counters() {
  static Counters c;
  return c;
}

bool active() { return g_active.load(std::memory_order_relaxed); }
void markActive() {
  if (!g_active.load(std::memory_order_relaxed)) g_active.store(true, std::memory_order_relaxed);
}

bool inCallback() { return g_depth > 0; }
void enterCallback() { g_depth++; }
void leaveCallback() { g_depth--; }

void noteMiss(size_t bytes) {
  counters().misses.fetch_add(1, std::memory_order_relaxed);
  if (auto hook = currentHook()) hook(bytes);
}

void setHook(Hook hook) { g_hook.store(hook, std::memory_order_relaxed); }
Hook currentHook() { return g_hook.load(std::memory_order_relaxed); }

} // namespace rt_audit
