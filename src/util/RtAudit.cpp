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
void markActive() { g_active.store(true, std::memory_order_relaxed); }

bool inCallback() { return g_depth > 0; }
void enterCallback() { g_depth++; }
void leaveCallback() { g_depth--; }

void setHook(Hook hook) { g_hook.store(hook, std::memory_order_relaxed); }
Hook currentHook() { return g_hook.load(std::memory_order_relaxed); }

} // namespace rt_audit
