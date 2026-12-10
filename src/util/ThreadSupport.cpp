#include "ThreadSupport.h"

#include <algorithm>
#include <cerrno>
#include <string>

#ifdef _WIN32
#include <windows.h>
#include <avrt.h>

#include <string>
#else
#include <pthread.h>
#include <sched.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>
#ifdef __linux__
#include <malloc.h>
#endif
#if defined(__SSE__)
#include <xmmintrin.h>
#endif
#endif

void
setCurrentThreadName(const char * name) {
#ifdef _WIN32
  // SetThreadDescription needs Windows 10 1607; older systems just go unnamed.
  using SetDescription = HRESULT(WINAPI *)(HANDLE, PCWSTR);
  auto set = reinterpret_cast<SetDescription>(reinterpret_cast<void (*)()>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "SetThreadDescription")));
  if (!set) return;
  std::wstring wide;
  for (const char * c = name; *c; c++) wide.push_back(static_cast<wchar_t>(static_cast<unsigned char>(*c)));
  set(GetCurrentThread(), wide.c_str());
#elif defined(__APPLE__)
  // Names the calling thread only.
  pthread_setname_np(name);
#else
  pthread_setname_np(pthread_self(), name);
#endif
}

bool
flushDenormalsToZero() {
#if defined(__SSE__)
  // FTZ (bit 15) and DAZ (bit 6) of MXCSR.
  _mm_setcsr(_mm_getcsr() | 0x8040);
#elif defined(__aarch64__)
  unsigned long fpcr;
  asm volatile("mrs %0, fpcr" : "=r"(fpcr));
  fpcr |= (1UL << 24); // FZ
  asm volatile("msr fpcr, %0" : : "r"(fpcr));
#endif
  return denormalsFlushed();
}

bool
denormalsFlushed() {
#if defined(__SSE__)
  return (_mm_getcsr() & 0x8040) == 0x8040;
#elif defined(__aarch64__)
  unsigned long fpcr;
  asm volatile("mrs %0, fpcr" : "=r"(fpcr));
  return (fpcr & (1UL << 24)) != 0;
#else
  return false;
#endif
}

#ifdef _WIN32
AudioThreadPriority::AudioThreadPriority() {
  // Multimedia Class Scheduler: the "Pro Audio" task keeps the thread ahead
  // of ordinary work for the short deadlines of an audio callback.
  DWORD task_index = 0;
  task_ = AvSetMmThreadCharacteristicsW(L"Pro Audio", &task_index);
  flushDenormalsToZero();
  description_ = std::string("audio thread: MMCSS Pro Audio ") + (task_ ? "granted" : "refused") + ", denormals " + (denormalsFlushed() ? "flushed" : "not flushed");
}

AudioThreadPriority::~AudioThreadPriority() {
  if (task_) AvRevertMmThreadCharacteristics(task_);
}

RenderWorkerPriority::RenderWorkerPriority() { description_ = "render worker: ordinary scheduling (no worker class on this platform)"; }
#else
AudioThreadPriority::AudioThreadPriority() {
  std::string how;
  // The heap must not hand memory back to the kernel and ask for it again
  // inside a callback: keep what it has and serve large blocks from the heap
  // too, instead of a fresh mmap each time.
#ifdef __GLIBC__
  mallopt(M_MMAP_THRESHOLD, 256 * 1024 * 1024);
  mallopt(M_TRIM_THRESHOLD, 1024 * 1024 * 1024);
  mallopt(M_TOP_PAD, 16 * 1024 * 1024);
#endif

  sched_param param{};
  int max_priority = sched_get_priority_max(SCHED_FIFO);
  param.sched_priority = max_priority > 0 ? std::min(max_priority, 70) : 0;
  if (param.sched_priority > 0 && pthread_setschedparam(pthread_self(), SCHED_FIFO, &param) == 0) {
    granted_ = true;
    how = "SCHED_FIFO " + std::to_string(param.sched_priority);
  } else {
    // No real-time grant: the next best is a higher priority among ordinary threads.
    errno = 0;
    if (setpriority(PRIO_PROCESS, static_cast<id_t>(syscall(SYS_gettid)), -10) == 0) {
      granted_ = true;
      how = "nice -10 (SCHED_FIFO refused)";
    } else {
      how = "ordinary scheduling (SCHED_FIFO and nice refused; raise RLIMIT_RTPRIO or run under rtkit)";
    }
  }

  // Locking every page is only safe where the limit cannot later make an
  // allocation fail.
  rlimit memlock{};
  std::string lock = "memory not locked";
  if (getrlimit(RLIMIT_MEMLOCK, &memlock) == 0 && memlock.rlim_cur == RLIM_INFINITY) {
    if (mlockall(MCL_CURRENT | MCL_FUTURE) == 0) lock = "memory locked";
    else lock = "mlockall failed";
  }

  flushDenormalsToZero();
  description_ = "audio thread: " + how + ", " + lock + ", denormals " + (denormalsFlushed() ? "flushed" : "not flushed");
}
AudioThreadPriority::~AudioThreadPriority() { }

RenderWorkerPriority::RenderWorkerPriority() {
  std::string how;
  sched_param param{};
  int max_priority = sched_get_priority_max(SCHED_FIFO);
  param.sched_priority = max_priority > 0 ? std::min(max_priority, kWorkerRealtimePriority) : 0;
  if (param.sched_priority > 0 && pthread_setschedparam(pthread_self(), SCHED_FIFO, &param) == 0) {
    granted_ = true;
    how = "SCHED_FIFO " + std::to_string(param.sched_priority);
  } else {
    errno = 0;
    if (setpriority(PRIO_PROCESS, static_cast<id_t>(syscall(SYS_gettid)), kWorkerNice) == 0) {
      granted_ = true;
      how = "nice " + std::to_string(kWorkerNice) + " (SCHED_FIFO refused)";
    } else {
      how = "ordinary scheduling (SCHED_FIFO and nice refused)";
    }
  }
  description_ = "render worker: " + how;
}
#endif
