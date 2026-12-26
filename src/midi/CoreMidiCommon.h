#ifndef _COREMIDICOMMON_H_
#define _COREMIDICOMMON_H_

#include "../util/Notifier.h"

#include <CoreMIDI/CoreMIDI.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

namespace coremidi {

// A string property of a Core MIDI object, or empty.
inline std::string
stringProperty(MIDIObjectRef object, CFStringRef property) {
  CFStringRef value = nullptr;
  if (MIDIObjectGetStringProperty(object, property, &value) != noErr || !value) return std::string();
  char buffer[256] = {};
  const bool ok = CFStringGetCString(value, buffer, sizeof(buffer), kCFStringEncodingUTF8);
  CFRelease(value);
  return ok ? std::string(buffer) : std::string();
}

// Core MIDI's change notices need a run loop on the thread that made the
// client, which this program does not have, so the lists are looked at: from a
// thread of its own, twice a second, raising the notifier when what
// `signature` returns differs, for the owner to read again on its thread.
class Watcher {
 public:
  Watcher(Notifier & notifier, std::function<std::string()> signature) : notifier_(notifier), signature_(std::move(signature)) {
    thread_ = std::thread([this] { run(); });
  }

  ~Watcher() {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      stopping_ = true;
    }
    wake_.notify_all();
    thread_.join();
  }

  // Whether the lists changed since the last call.
  bool takeChanged() { return changed_.exchange(false); }

 private:
  void run() {
    std::string last = signature_();
    std::unique_lock<std::mutex> lock(mutex_);
    while (!stopping_) {
      wake_.wait_for(lock, std::chrono::milliseconds(500), [this] { return stopping_; });
      if (stopping_) break;
      lock.unlock();
      auto now = signature_();
      lock.lock();
      if (now != last) {
        last = std::move(now);
        changed_ = true;
        notifier_.signal();
      }
    }
  }

  Notifier & notifier_;
  std::function<std::string()> signature_;
  std::atomic<bool> changed_{false};
  std::mutex mutex_;
  std::condition_variable wake_;
  bool stopping_ = false;
  // Last: it starts after the rest is made and stops before it goes.
  std::thread thread_;
};

// How many 32-bit words the universal MIDI packet starting with `first` takes.
inline unsigned
packetWords(uint32_t first) {
  switch (first >> 28) {
    case 0x3:
    case 0x4:
    case 0x8:
    case 0x9:
    case 0xA:
      return 2;
    case 0xB:
    case 0xC:
      return 3;
    case 0x5:
    case 0xD:
    case 0xE:
    case 0xF:
      return 4;
    default:
      return 1;
  }
}

} // namespace coremidi

#endif
