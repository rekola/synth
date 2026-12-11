#include "RenderWorkers.h"

#include "../util/ThreadSupport.h"

#include <algorithm>
#include <memory>
#include <string>

RenderWorkers::RenderWorkers(int threads, size_t queue_capacity) {
  for (int i = 0; i < std::max(1, threads); i++) workers_.push_back(std::make_unique<Worker>(queue_capacity));
  for (int i = 0; i < size(); i++) {
    auto & worker = *workers_[static_cast<size_t>(i)];
    worker.thread = std::thread([this, &worker, i] { run(worker, i); });
  }
}

RenderWorkers::~RenderWorkers() {
  stop_.store(true, std::memory_order_release);
  for (auto & worker : workers_) worker->wake.signal();
  for (auto & worker : workers_) worker->thread.join();
}

bool RenderWorkers::post(int index, Job job) {
  auto & worker = *workers_[static_cast<size_t>(index) % workers_.size()];
  auto tail = worker.tail.load(std::memory_order_relaxed);
  if (tail - worker.head.load(std::memory_order_acquire) >= worker.slots.size()) {
    overflows_.fetch_add(1, std::memory_order_relaxed);
    return false;
  }
  worker.slots[tail % worker.slots.size()] = std::move(job);
  // Sequentially consistent, as is the worker's park below: either the worker sees this job before it
  // sleeps or this sees it parked (a busy worker costs no system call at all).
  worker.tail.store(tail + 1, std::memory_order_seq_cst);
  if (worker.parked.load(std::memory_order_seq_cst)) worker.wake.signal();
  return true;
}

void RenderWorkers::waitIdle() {
  waiters_.fetch_add(1, std::memory_order_acq_rel);
  for (auto & worker : workers_) {
    auto tail = worker->tail.load(std::memory_order_acquire);
    while (worker->head.load(std::memory_order_acquire) < tail) {
      idle_.clear();
      if (worker->head.load(std::memory_order_acquire) >= tail) break;
      idle_.wait(2);
    }
  }
  waiters_.fetch_sub(1, std::memory_order_acq_rel);
}

void RenderWorkers::run(Worker & worker, int index) {
  setCurrentThreadName(("render-" + std::to_string(index)).c_str());
  flushDenormalsToZero();
  RenderWorkerPriority priority; // below the audio callback, above ordinary threads
  {
    std::lock_guard<std::mutex> lock(description_mutex_);
    if (description_.empty()) description_ = priority.describe();
  }
  for (;;) {
    auto head = worker.head.load(std::memory_order_relaxed);
    auto tail = worker.tail.load(std::memory_order_acquire);
    if (head == tail) {
      if (stop_.load(std::memory_order_acquire)) return;
      // Park: say so, then look once more, so a job posted in between is not slept through.
      worker.parked.store(true, std::memory_order_seq_cst);
      if (worker.tail.load(std::memory_order_seq_cst) == head && !stop_.load(std::memory_order_seq_cst)) {
        worker.wake.wait(-1);
        worker.wake.clear();
      }
      worker.parked.store(false, std::memory_order_seq_cst);
      continue;
    }
    for (; head < tail; head++) {
      auto & slot = worker.slots[head % worker.slots.size()];
      slot();
      slot = nullptr;
      worker.head.store(head + 1, std::memory_order_release);
      if (waiters_.load(std::memory_order_acquire) > 0) idle_.signal();
    }
  }
}
