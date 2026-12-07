#ifndef _UIFORWARDER_H_
#define _UIFORWARDER_H_

#include "MessageQueue.h"

#include <atomic>
#include <functional>
#include <memory>
#include <thread>
#include <utility>

// Runs tasks on a thread of its own, in the order they were posted. The audio
// thread posts its events for the UI through this instead of calling the UI's
// inbox itself, which takes a lock another thread may be holding: a post here
// is a lock-free push.
class UIForwarder {
 public:
  using Task = std::function<void()>;

  UIForwarder() : thread_([this] { run(); }) {}
  ~UIForwarder() {
    stop_.store(true);
    queue_.push(std::make_unique<Task>([] {}));
    thread_.join();
  }

  UIForwarder(const UIForwarder &) = delete;
  UIForwarder & operator=(const UIForwarder &) = delete;

  void post(Task task) { queue_.push(std::make_unique<Task>(std::move(task))); }

 private:
  void run() {
    while (!stop_.load()) {
      while (auto task = queue_.tryPop()) (*task)();
      queue_.wait(1000);
    }
  }

  MessageQueue<Task> queue_;
  std::atomic<bool> stop_{false};
  std::thread thread_;
};

#endif
