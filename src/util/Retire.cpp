#include "Retire.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <vector>

namespace retire {
namespace {

struct Node {
  std::shared_ptr<void> object;
  std::function<bool()> ready;
  Node * next = nullptr;
};

struct Retirer {
  std::atomic<Node *> head{nullptr};
  std::atomic<size_t> count{0};
  std::mutex mutex;
  std::condition_variable changed;
  std::thread thread;
  std::atomic<bool> stop{false};
  std::once_flag started;

  void run() {
    std::vector<Node *> held;
    for (;;) {
      Node * list = head.exchange(nullptr, std::memory_order_acquire);
      for (; list; list = list->next) held.push_back(list);
      bool waiting = false;
      for (size_t i = 0; i < held.size();) {
        Node * node = held[i];
        if (!node->ready || node->ready() || stop.load(std::memory_order_acquire)) {
          delete node; // destroys the object here
          count.fetch_sub(1, std::memory_order_release);
          held[i] = held.back();
          held.pop_back();
        } else {
          waiting = true;
          i++;
        }
      }
      {
        std::unique_lock<std::mutex> lock(mutex);
        changed.notify_all();
        if (stop.load(std::memory_order_acquire) && held.empty() && !head.load(std::memory_order_acquire)) return;
        // Nothing wakes this thread for a new object: it looks again soon, and rarely when idle.
        changed.wait_for(lock, waiting ? std::chrono::milliseconds(2) : std::chrono::milliseconds(20));
      }
    }
  }
  ~Retirer() {
    stop.store(true, std::memory_order_release);
    if (thread.joinable()) thread.join();
  }
};

Retirer & retirer() {
  static Retirer r;
  std::call_once(r.started, [] { r.thread = std::thread([] { retirer().run(); }); });
  return r;
}

} // namespace

void later(std::shared_ptr<void> object, std::function<bool()> ready) {
  auto & r = retirer();
  auto * node = new Node{std::move(object), std::move(ready), nullptr};
  r.count.fetch_add(1, std::memory_order_acq_rel);
  node->next = r.head.load(std::memory_order_relaxed);
  while (!r.head.compare_exchange_weak(node->next, node, std::memory_order_release, std::memory_order_relaxed)) {
  }
}

void elsewhere(std::function<void()> work) {
  later(std::shared_ptr<void>(), [work = std::move(work)] {
    work();
    return true;
  });
}

size_t pending() { return retirer().count.load(std::memory_order_acquire); }

void drain() {
  auto & r = retirer();
  while (r.count.load(std::memory_order_acquire) > 0) std::this_thread::sleep_for(std::chrono::milliseconds(1));
}

} // namespace retire
