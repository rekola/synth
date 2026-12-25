#include "CoreAudioAudio.h"

#include "AudioBuffer.h"
#include "../util/Logger.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <thread>

using namespace std;

CoreAudioAudio::CoreAudioAudio(int _freq, short _channels, BufferRequest request)
  : AudioAPI(_freq, _channels), request_(request) { }

CoreAudioAudio::~CoreAudioAudio() = default;

void
CoreAudioAudio::render(float * out, size_t frames) {
  const auto channels = static_cast<size_t>(numberOfChannels());
  const uint64_t w = written_.load(memory_order_acquire), r = read_.load(memory_order_relaxed);
  const auto have = static_cast<size_t>(w - r);
  const auto count = min(frames, have);
  // Wraps at most once: the ring is never read past what was written.
  const size_t at = static_cast<size_t>(r % capacity_);
  const auto first = min(count, capacity_ - at);
  memcpy(out, ring_.data() + at * channels, first * channels * sizeof(float));
  memcpy(out + first * channels, ring_.data(), (count - first) * channels * sizeof(float));
  read_.store(r + count, memory_order_release);
  if (count < frames) {
    memset(out + count * channels, 0, (frames - count) * channels * sizeof(float));
    // Silence before the first block is the start, not an underrun.
    if (written_once_.load(memory_order_relaxed)) xruns_.fetch_add(1, memory_order_relaxed);
  }
}

size_t
CoreAudioAudio::queued() const {
  return static_cast<size_t>(written_.load(memory_order_acquire) - read_.load(memory_order_acquire));
}

void
CoreAudioAudio::initialize(Logger & logger, const DeviceSettings & devices) {
  if (!isDefaultDevice(devices.playback)) logger.log("Using the default playback device: choosing another is not supported on this system yet");
  block_frames_ = request_.period_frames;
  const auto channels = static_cast<size_t>(numberOfChannels());
  capacity_ = block_frames_ * static_cast<size_t>(max(request_.periods, 2));
  ring_.assign(capacity_ * channels, 0.0f);
  playback_name_ = "default";

  int rate = getFrequency();
  string error;
  unit_ = coreaudio::Output::open(static_cast<int>(channels), getFrequency(), rate, &CoreAudioAudio::renderTrampoline, this, error);
  if (!unit_) {
    logger.log("ERROR: No audio output device could be opened (" + error + ")");
    failed_ = true;
    return;
  }
  if (rate != getFrequency()) {
    logger.log("Requested " + to_string(getFrequency()) + "Hz but the device runs at " + to_string(rate) + "Hz - using the device rate.");
    setFrequency(rate);
  }
  logger.log("Playback: default at " + to_string(getFrequency()) + " Hz, " + to_string(block_frames_) + " frames per block");
}

WaitResult
CoreAudioAudio::wait(Notifier & wake, bool, int timeout_ms) {
  using Clock = chrono::steady_clock;
  const auto deadline = Clock::now() + chrono::milliseconds(max(timeout_ms, 0));
  for (;;) {
    WaitResult result;
    result.woken = wake.wait(0);
    result.playback = failed_ || room() >= block_frames_;
    if (result.woken || result.playback) return result;
    // The callback cannot signal a Notifier, so look again soon: a block is
    // a few milliseconds and 1 ms is a small share of it.
    int slice = 1;
    if (timeout_ms >= 0) {
      auto left = chrono::duration_cast<chrono::milliseconds>(deadline - Clock::now()).count();
      if (left <= 0) return result;
      slice = static_cast<int>(min<long long>(slice, left));
    }
    result.woken = wake.wait(slice);
    if (result.woken) return result;
  }
}

void
CoreAudioAudio::play(const AudioBuffer & data, Logger & logger) {
  const auto frames = static_cast<size_t>(data.size());
  if (failed_ || !unit_) {
    // No device: pace the caller as a device would.
    if (!failure_logged_) logger.log("ERROR. There is no audio output; playing nothing.");
    failure_logged_ = true;
    this_thread::sleep_for(chrono::microseconds(static_cast<long long>(1000000.0 * static_cast<double>(frames) / getFrequency())));
    return;
  }
  const auto count = min(frames, room());
  if (count == 0) return;
  const auto channels = static_cast<size_t>(numberOfChannels());
  const auto data_channels = static_cast<size_t>(data.numberOfChannels());
  const uint64_t w = written_.load(memory_order_relaxed);
  for (size_t c = 0; c < channels; c++) {
    const float * channel = c < data_channels ? data.getChannelData(static_cast<int>(c)) : nullptr;
    for (size_t i = 0; i < count; i++) ring_[((w + i) % capacity_) * channels + c] = channel ? channel[i] : 0.0f;
  }
  written_once_.store(true, memory_order_relaxed);
  written_.store(w + count, memory_order_release);
}

AudioBuffer
CoreAudioAudio::record(Logger &) {
  return AudioBuffer();
}

int
CoreAudioAudio::getPlaybackDelayFrames() const {
  if (!unit_) return 0;
  return static_cast<int>(static_cast<double>(queued()) + unit_->latencySeconds() * getFrequency());
}

bool
CoreAudioAudio::setPlaybackDevice(const string & name, Logger & logger) {
  if (isDefaultDevice(name)) return true;
  logger.log("WARNING: Only the default playback device is supported on this system yet");
  return false;
}

bool
CoreAudioAudio::setCaptureDevice(const string &, Logger & logger) {
  logger.log("WARNING: Recording is not supported on this system yet");
  return false;
}
