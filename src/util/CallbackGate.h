#ifndef _CALLBACKGATE_H_
#define _CALLBACKGATE_H_

#include <atomic>
#include <thread>

// Lets a thread the system owns call into an object that another thread is
// about to destroy. The callback enters before it touches the object and
// leaves after; close() stops new entries and returns only once none is
// inside, so what the callback used may be freed after it. Entering takes no
// lock and never waits.
class CallbackGate {
 public:
  class Entry {
   public:
    explicit Entry(CallbackGate & gate) : gate_(gate), entered_(gate.enter()) { }
    ~Entry() {
      if (entered_) gate_.leave();
    }
    Entry(const Entry &) = delete;
    Entry & operator=(const Entry &) = delete;
    explicit operator bool() const { return entered_; }

   private:
    CallbackGate & gate_;
    bool entered_;
  };

  // After this returns no callback is inside and none will get in.
  void close() {
    closed_.store(true);
    while (inside_.load() != 0) std::this_thread::yield();
  }

 private:
  bool enter() {
    inside_.fetch_add(1);
    if (!closed_.load()) return true;
    inside_.fetch_sub(1);
    return false;
  }
  void leave() { inside_.fetch_sub(1); }

  std::atomic<bool> closed_{false};
  std::atomic<int> inside_{0};
};

#endif
