#ifndef _STATEPREPARER_H_
#define _STATEPREPARER_H_

#include "../state/SongState.h"
#include "../util/Notifier.h"
#include "../util/Retire.h"
#include "../util/ThreadSupport.h"

#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_set>
#include <cstdint>
#include <vector>

// Builds a buffer's SongState (its tracks' states, the send bus, the render workers) on a thread of its own, so
// the audio thread, which has a block to deliver every few milliseconds, never does it. The audio thread asks
// with request() and collects with take(); `wake` is raised when something is ready, so a loop that waits on it
// looks again.
//
// The locks are held for a queue operation only, never while something is built.
class StatePreparer {
 public:
  using Build = std::function<std::unique_ptr<SongState>()>;

  explicit StatePreparer(Notifier & wake) : wake_(wake), thread_([this] { run(); }) {}
  ~StatePreparer() {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      stop_ = true;
    }
    changed_.notify_all();
    thread_.join();
  }
  StatePreparer(const StatePreparer &) = delete;
  StatePreparer & operator=(const StatePreparer &) = delete;

  // Asks for a state; the ticket (the caller's own number) names it from here on.
  void request(uint64_t ticket, Build build) {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      requests_.push_back({ ticket, std::move(build) });
    }
    changed_.notify_one();
  }

  // The state built for `ticket`, or null while it is not ready.
  std::unique_ptr<SongState> take(uint64_t ticket) {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto it = done_.begin(); it != done_.end(); ++it) {
      if (it->first != ticket) continue;
      auto state = std::move(it->second);
      done_.erase(it);
      return state;
    }
    return nullptr;
  }

  // Nobody wants it now (its buffer is gone): destroyed elsewhere once built.
  void forget(uint64_t ticket) {
    std::unique_ptr<SongState> state;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      for (auto it = done_.begin(); it != done_.end(); ++it) {
        if (it->first != ticket) continue;
        state = std::move(it->second);
        done_.erase(it);
        break;
      }
      if (!state) forgotten_.insert(ticket);
    }
    if (state) retire::later(std::move(state));
  }

 private:
  void run() {
    setCurrentThreadName("state-prep");
    for (;;) {
      Request request;
      {
        std::unique_lock<std::mutex> lock(mutex_);
        changed_.wait(lock, [this] { return stop_ || !requests_.empty(); });
        if (stop_) return;
        request = std::move(requests_.front());
        requests_.pop_front();
      }
      auto state = request.build();
      {
        std::lock_guard<std::mutex> lock(mutex_);
        if (forgotten_.erase(request.ticket)) {
          retire::later(std::move(state));
          continue;
        }
        done_.emplace_back(request.ticket, std::move(state));
      }
      wake_.signal();
    }
  }

  struct Request {
    uint64_t ticket = 0;
    Build build;
  };
  Notifier & wake_;
  std::mutex mutex_;
  std::condition_variable changed_;
  std::deque<Request> requests_;
  std::vector<std::pair<uint64_t, std::unique_ptr<SongState>>> done_;
  std::unordered_set<uint64_t> forgotten_; // asked for and since given up, not built yet
  bool stop_ = false;
  std::thread thread_; // last: started once the rest exists
};

#endif
