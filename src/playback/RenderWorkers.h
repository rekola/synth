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

  // Producer (one thread): queues `job` for `worker`. A full queue means the
  // worker is far behind; the call then waits for room, which is counted.
  void post(int worker, Job job);

  // Returns when every job posted so far has run.
  void waitIdle();

  // True once the destructor has begun: a job waiting on something should give up.
  bool stopping() const { return stop_.load(std::memory_order_acquire); }

  // How the workers are scheduled, once the first one has started ("" before):
  // see RenderWorkerPriority. Any thread.
  std::string describe() const {
    std::lock_guard<std::mutex> lock(description_mutex_);
    return description_;
  }

  // Jobs the producer found the queue full for.
  size_t overflows() const { return overflows_.load(std::memory_order_relaxed); }

 private:
  struct Worker {
    explicit Worker(size_t capacity) : slots(capacity) {}
    std::vector<Job> slots;
    std::atomic<size_t> head{0}; // consumer
    std::atomic<size_t> tail{0}; // producer
    Notifier wake;
    std::thread thread;
  };

  void run(Worker & worker, int index);

  std::vector<std::unique_ptr<Worker> > workers_;
  std::atomic<bool> stop_{false};
  mutable std::mutex description_mutex_;
  std::string description_;
  std::atomic<size_t> overflows_{0};
};

#endif
