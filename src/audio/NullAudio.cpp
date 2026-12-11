#include "NullAudio.h"
#include "AudioBuffer.h"

#include <algorithm>

using namespace std::chrono;

WaitResult
NullAudio::wait(Notifier & wake, bool, int timeout_ms) {
  if (!started_) {
    started_ = true;
    next_block_ = Clock::now();
  }

  WaitResult result;
  auto now = Clock::now();
  auto until_block = std::max<long long>(0, duration_cast<milliseconds>(next_block_ - now).count());
  // Round up so waking early never reports a block that is not yet due.
  if (next_block_ > now && duration_cast<milliseconds>(next_block_ - now).count() == 0) until_block = 1;
  auto sleep_ms = static_cast<int>(timeout_ms < 0 ? until_block : std::min<long long>(timeout_ms, until_block));

  result.woken = wake.wait(sleep_ms);
  result.playback = Clock::now() >= next_block_;
  return result;
}

void NullAudio::play(const AudioBuffer & data, Logger &) {
  bool sounding = false;
  for (int c = 0; c < data.numberOfChannels() && !sounding; c++) {
    const float * samples = data.getChannelData(c);
    for (int i = 0; i < data.numberOfFrames(); i++) {
      if (samples[i] != 0.0f) {
        sounding = true;
        break;
      }
    }
  }
  blocks_played_.fetch_add(1, std::memory_order_relaxed);
  if (sounding) sound_blocks_.fetch_add(1, std::memory_order_relaxed);
  // The device plays one block per period and holds `periods_` of them: this
  // block was due to be written when the queue still held one, so by the time
  // `next_block_` (when the queued ones run out) has passed, it ran dry.
  auto period = duration_cast<Clock::duration>(duration<double>(static_cast<double>(block_frames_) / getFrequency()));
  if (Clock::now() > next_block_ + period * (periods_ - 1)) xruns_++;
  next_block_ += duration_cast<Clock::duration>(duration<double>(static_cast<double>(block_frames_) / getFrequency()));
  // After a stall, resume at the clock instead of catching up in a burst.
  auto now = Clock::now();
  if (next_block_ + seconds(1) < now) next_block_ = now;
}

AudioBuffer
NullAudio::record(Logger &) {
  return AudioBuffer();
}
