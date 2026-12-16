#ifndef _RENDERWORKERS_H_
#define _RENDERWORKERS_H_

#include "../util/Notifier.h"

#include <algorithm>
#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

// How many worker threads to start on a machine that lets the process use
// `cores` cores (cellui::availableCoreCount()): two cores stay free for the audio
// callback and the UI thread, and more than four rarely helps (a track is never
// split, so the heaviest one bounds the gain, and each thread is one more to
// keep scheduled). One core gets none: rendering ahead would only compete with
// the callback.
inline int suggestedRenderWorkers(int cores) { return cores <= 1 ? 0 : std::min(4, std::max(1, cores - 2)); }

// Threads that render tracks ahead of the playhead. Each worker has its own
// queue of jobs, filled by one thread (the audio thread) and run in order by
// the worker, so a track assigned to a worker is only ever touched by it.
// Workers are not real-time threads: they use the ordinary heap, and the audio
// thread never waits for one except in waitIdle(), which is for the rare
// moments the track tree changes.
class RenderWorkers {
 public:
  using Job = std::function<void()>;

  explicit RenderWorkers(int threads, size_t queue_capacity = 1024);
  ~RenderWorkers();

  RenderWorkers(const RenderWorkers &) = delete;
  RenderWorkers & operator=(const RenderWorkers &) = delete;

  int size() const { return static_cast<int>(workers_.size()); }

  // Producer (one thread): queues `job` for `worker`. False when the queue is
  // full (the worker is far behind): the job is dropped and counted, never waited
  // for, so the audio thread cannot be held up by a worker it is above in priority.
  // A worker that is running takes the job from its queue without being told (no
  // system call); one that sleeps is woken once, however many jobs follow, and
  // runs everything queued before it sleeps again.
  bool post(int worker, Job job);

  // Returns when every job posted so far has run (for the moments the track tree
  // changes; sleeps rather than spins, so a lower-priority worker gets the core).
  void waitIdle();

  // True once the destructor has begun: a job waiting on something should give up.
  bool stopping() const { return stop_.load(std::memory_order_acquire); }

  // True while some thread is in waitIdle(): a job waiting for the consumer (a full FIFO) should give
  // up, since that thread is the consumer and cannot make room until the job returns.
  bool idleWanted() const { return waiters_.load(std::memory_order_acquire) > 0; }

  // How the workers are scheduled, once the first one has started ("" before):
  // see RenderWorkerPriority. Any thread.
  std::string describe() const {
    std::lock_guard<std::mutex> lock(description_mutex_);
    return description_;
  }

  // Jobs dropped because the queue was full.
  size_t overflows() const { return overflows_.load(std::memory_order_relaxed); }

 private:
  struct Worker {
    explicit Worker(size_t capacity) : slots(capacity) {}
    std::vector<Job> slots;
    std::atomic<size_t> head{0}; // consumer
    std::atomic<size_t> tail{0}; // producer
    std::atomic<bool> parked{false}; // the worker is asleep or about to be: only then does post() wake it
    Notifier wake;
    std::thread thread;
  };

  void run(Worker & worker, int index);

  std::vector<std::unique_ptr<Worker> > workers_;
  std::atomic<bool> stop_{false};
  mutable std::mutex description_mutex_;
  std::string description_;
  std::atomic<size_t> overflows_{0};
  Notifier idle_; // raised when a job has finished and someone waits
  std::atomic<int> waiters_{0};
};

#endif
