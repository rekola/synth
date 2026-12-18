#ifndef _THREADSUPPORT_H_
#define _THREADSUPPORT_H_

#include <string>

// Names the calling thread for debuggers and process listings (top -H, ps -L
// show 15 characters at most).
void setCurrentThreadName(const char * name);

// Flushes denormal floats to zero on the calling thread (FTZ/DAZ on x86, FZ
// on arm64): a decaying filter or reverb tail otherwise takes the slow
// microcode path for a few hundred cycles per operation. Returns whether the
// mode is on afterwards. Affects this thread only; a thread inherits it from
// the one that created it, which is why -ffast-math builds already have it.
bool flushDenormalsToZero();
// Whether the calling thread flushes denormals right now.
bool denormalsFlushed();

// Asks the system to schedule the calling thread for audio work for as long
// as the object lives. Where the system has no such facility, or refuses, it
// does nothing: the thread runs as it would have.
//
// On Linux that is SCHED_FIFO (needs RLIMIT_RTPRIO or CAP_SYS_NICE; the
// program does not talk to rtkit, so a desktop session that only offers
// rtkit's grant gets a raised nice level at best), plus flushing denormals
// and, where the memory-lock limit is unlimited, mlockall() so no page of
// the process is ever faulted in from disk during a callback. describe()
// says what was and was not obtained.
// What a thread's scheduling is: ordinary, a raised nice level, or SCHED_FIFO at a priority.
struct SchedulingGrant {
  enum class Kind { ORDINARY,
                    NICE,
                    FIFO };
  Kind kind = Kind::ORDINARY;
  int value = 0; // the nice level, or the FIFO priority
  bool operator==(const SchedulingGrant &) const = default;
};
std::string describeGrant(const SchedulingGrant & grant);
// What the audio thread holds now (ordinary until an AudioThreadPriority has been granted, and again after it ends).
SchedulingGrant audioThreadGrant();
// What a render worker may take so as to stay below `audio`: never above or level with it, and nothing where
// the audio thread has nothing. A SCHED_FIFO grant gets a lower FIFO priority (at most kWorkerRealtimePriority),
// a raised nice level a less raised one, and the lowest FIFO priority a raised nice level.
SchedulingGrant workerGrantBelow(const SchedulingGrant & audio);

class AudioThreadPriority {
 public:
  AudioThreadPriority();
  ~AudioThreadPriority();

  AudioThreadPriority(const AudioThreadPriority &) = delete;
  AudioThreadPriority & operator=(const AudioThreadPriority &) = delete;

  // Whether the system granted it.
  bool granted() const { return granted_ || task_ != nullptr; }
  // One line: scheduling class (as the system reports it, not as asked for), memory lock, denormal mode.
  const std::string & describe() const { return description_; }
  // What the thread holds.
  const SchedulingGrant & grant() const { return grant_; }

 private:
  void * task_ = nullptr;
  bool granted_ = false;
  SchedulingGrant grant_;
  std::string description_;
};

// The same for a thread that renders ahead of the audio callback (the render
// workers): below the callback, so it never delays it on a core they share, and
// above ordinary threads, so a busy desktop does not starve it. On Linux that is
// SCHED_FIFO below the audio thread's own priority (at most kWorkerRealtimePriority), else a
// raised nice level below its; what the audio thread was actually granted decides (see
// workerGrantBelow()), so a worker never outranks a callback that was refused a grant. Where there is no such
// facility it does nothing. Locks no memory: that is the process's, and the
// audio thread's own object sets it where permitted.
class RenderWorkerPriority {
 public:
  static constexpr int kWorkerRealtimePriority = 60;
  static constexpr int kWorkerNice = -5;
  RenderWorkerPriority();

  bool granted() const { return granted_; }
  const SchedulingGrant & grant() const { return grant_; }
  const std::string & describe() const { return description_; }

 private:
  bool granted_ = false;
  SchedulingGrant grant_;
  std::string description_;
};

// Asks for 1 ms timer resolution while it lives, so a short timed wait is not
// rounded to the system tick (about 15 ms on Windows). Does nothing elsewhere.
class TimerResolution {
 public:
  TimerResolution();
  ~TimerResolution();
  TimerResolution(const TimerResolution &) = delete;
  TimerResolution & operator=(const TimerResolution &) = delete;

 private:
  bool raised_ = false;
};

#endif
