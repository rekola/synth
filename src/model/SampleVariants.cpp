#include "SampleVariants.h"

#include "SampleTrack.h"
#include "../util/ThreadSupport.h"

#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <set>
#include <thread>
#include <tuple>

namespace sample_variants {
namespace {

struct Job {
  SampleContent content; // a copy: shares the audio and the cache
  std::shared_ptr<SampleContent::StretchCache> cache;
  int output_rate;
  int song_tempo;
  double shift_cents;
};

using Key = std::tuple<const void *, int, int, double>;

struct Builder {
  std::mutex mutex;
  std::condition_variable changed;
  std::deque<Job> queue;
  std::set<Key> wanted; // queued or being built
  bool stop = false;
  std::thread thread;

  Builder() : thread([this] { run(); }) {}
  ~Builder() {
    {
      std::lock_guard<std::mutex> lock(mutex);
      stop = true;
    }
    changed.notify_all();
    thread.join();
  }

  void run() {
    setCurrentThreadName("sample-variants");
    for (;;) {
      Job job;
      {
        std::unique_lock<std::mutex> lock(mutex);
        changed.wait(lock, [this] { return stop || !queue.empty(); });
        if (stop) return;
        job = std::move(queue.front());
        queue.pop_front();
      }
      auto variant = buildSampleVariant(job.content, job.output_rate, job.song_tempo, job.shift_cents);
      if (variant) SampleContent::storeStretched(*job.cache, std::move(variant), job.song_tempo, job.shift_cents);
      std::lock_guard<std::mutex> lock(mutex);
      wanted.erase({ job.cache.get(), job.output_rate, job.song_tempo, job.shift_cents });
    }
  }
};

Builder & builder() {
  static Builder b;
  return b;
}

} // namespace

Request request(const SampleContent & content, int output_rate, int song_tempo, double shift_cents) {
  auto & b = builder();
  std::unique_lock<std::mutex> lock(b.mutex, std::try_to_lock);
  if (!lock.owns_lock()) return Request::BUSY;
  auto cache = content.stretchCache();
  if (!b.wanted.insert({ cache.get(), output_rate, song_tempo, shift_cents }).second) return Request::QUEUED;
  b.queue.push_back(Job { content, std::move(cache), output_rate, song_tempo, shift_cents });
  lock.unlock();
  b.changed.notify_one();
  return Request::QUEUED;
}

size_t pending() {
  auto & b = builder();
  std::lock_guard<std::mutex> lock(b.mutex);
  return b.wanted.size();
}

void drain() {
  while (pending() > 0) std::this_thread::sleep_for(std::chrono::milliseconds(1));
}

} // namespace sample_variants
