#include "ThreadSupport.h"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <string>

#ifdef _WIN32
#include <windows.h>
#include <avrt.h>
#include <mmsystem.h>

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

namespace {
std::atomic<int> g_audio_kind{static_cast<int>(SchedulingGrant::Kind::ORDINARY)};
std::atomic<int> g_audio_value{0};
void publishAudioGrant(const SchedulingGrant & grant) {
  g_audio_value.store(grant.value, std::memory_order_relaxed);
  g_audio_kind.store(static_cast<int>(grant.kind), std::memory_order_release);
}
} // namespace

SchedulingGrant
audioThreadGrant() {
  SchedulingGrant grant;
  grant.kind = static_cast<SchedulingGrant::Kind>(g_audio_kind.load(std::memory_order_acquire));
  grant.value = g_audio_value.load(std::memory_order_relaxed);
  return grant;
}

std::string
describeGrant(const SchedulingGrant & grant) {
  switch (grant.kind) {
    case SchedulingGrant::Kind::FIFO:
      return "SCHED_FIFO " + std::to_string(grant.value);
    case SchedulingGrant::Kind::NICE:
      return "nice " + std::to_string(grant.value);
    default:
      return "ordinary scheduling";
  }
}

SchedulingGrant
workerGrantBelow(const SchedulingGrant & audio) {
  using Kind = SchedulingGrant::Kind;
  switch (audio.kind) {
    case Kind::FIFO:
      if (audio.value >= 2) return {Kind::FIFO, std::min(audio.value - 1, RenderWorkerPriority::kWorkerRealtimePriority)};
      return {Kind::NICE, RenderWorkerPriority::kWorkerNice}; // nothing below FIFO 1 but ordinary threads
    case Kind::NICE:
      if (audio.value + 5 < 0) return {Kind::NICE, std::max(audio.value + 5, RenderWorkerPriority::kWorkerNice)};
      return {};
    default:
      return {};
  }
}

#ifdef _WIN32
TimerResolution::TimerResolution() : raised_(timeBeginPeriod(1) == TIMERR_NOERROR) { }

TimerResolution::~TimerResolution() {
  if (raised_) timeEndPeriod(1);
}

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
TimerResolution::TimerResolution() = default;
TimerResolution::~TimerResolution() = default;

namespace {
// What the system says this thread has now.
SchedulingGrant
currentGrant() {
  int policy = 0;
  sched_param param{};
  if (pthread_getschedparam(pthread_self(), &policy, &param) == 0 && policy == SCHED_FIFO) return {SchedulingGrant::Kind::FIFO, param.sched_priority};
  errno = 0;
  int nice = getpriority(PRIO_PROCESS, static_cast<id_t>(syscall(SYS_gettid)));
  if (errno == 0 && nice < 0) return {SchedulingGrant::Kind::NICE, nice};
  return {};
}

// Asks for `wanted` (a FIFO request falls back to a raised nice level, as a nice one asks for none above
// the ordinary) and returns what the system reports back, which is what `how` says.
SchedulingGrant
takeGrant(SchedulingGrant wanted, const char * refused_note, std::string & how) {
  using Kind = SchedulingGrant::Kind;
  if (wanted.kind == Kind::FIFO) {
    sched_param param{};
    int max_priority = sched_get_priority_max(SCHED_FIFO);
    param.sched_priority = max_priority > 0 ? std::min(max_priority, wanted.value) : 0;
    if (param.sched_priority > 0 && pthread_setschedparam(pthread_self(), SCHED_FIFO, &param) == 0) {
      how = describeGrant(currentGrant());
      return currentGrant();
    }
    // No real-time grant: the next best is a higher priority among ordinary threads.
    wanted = {Kind::NICE, wanted.value >= 70 ? -10 : RenderWorkerPriority::kWorkerNice};
    errno = 0;
    if (setpriority(PRIO_PROCESS, static_cast<id_t>(syscall(SYS_gettid)), wanted.value) == 0) {
      how = describeGrant(currentGrant()) + refused_note;
      return currentGrant();
    }
    how = "ordinary scheduling (SCHED_FIFO and nice refused)";
    return {};
  }
  if (wanted.kind == Kind::NICE) {
    errno = 0;
    if (setpriority(PRIO_PROCESS, static_cast<id_t>(syscall(SYS_gettid)), wanted.value) == 0) {
      how = describeGrant(currentGrant());
      return currentGrant();
    }
    how = "ordinary scheduling (nice refused)";
    return {};
  }
  how = "ordinary scheduling";
  return {};
}
} // namespace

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

  grant_ = takeGrant({SchedulingGrant::Kind::FIFO, 70}, " (SCHED_FIFO refused)", how);
  granted_ = grant_.kind != SchedulingGrant::Kind::ORDINARY;
  if (!granted_) how += "; raise RLIMIT_RTPRIO or run under rtkit";
  publishAudioGrant(grant_);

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
AudioThreadPriority::~AudioThreadPriority() {
  if (granted_) publishAudioGrant({});
}

RenderWorkerPriority::RenderWorkerPriority() {
  // Below what the audio thread actually holds: a refused callback leaves the workers ordinary too.
  const auto audio = audioThreadGrant();
  std::string how;
  grant_ = takeGrant(workerGrantBelow(audio), "", how);
  granted_ = grant_.kind != SchedulingGrant::Kind::ORDINARY;
  description_ = "render worker: " + how + " (audio thread: " + describeGrant(audio) + ")";
}
#endif
