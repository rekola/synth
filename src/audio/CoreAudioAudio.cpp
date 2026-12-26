#include "CoreAudioAudio.h"

#include "AudioBuffer.h"
#include "../util/Logger.h"

#include <poll.h>

#include <algorithm>
#include <chrono>
#include <thread>

using namespace std;

CoreAudioAudio::CoreAudioAudio(int _freq, short _channels, BufferRequest request)
  : AudioAPI(_freq, _channels), request_(request) { }

CoreAudioAudio::~CoreAudioAudio() {
  close();
}

void
CoreAudioAudio::close() {
  // The unit first: its destructor waits for a callback in progress, after
  // which nothing reads the ring or the notifier.
  unit_.reset();
  ring_.reset();
}

void
CoreAudioAudio::initialize(Logger & logger, const DeviceSettings & devices) {
  close();
  failed_ = failure_logged_ = false;
  if (!isDefaultDevice(devices.playback)) logger.log("Using the default playback device: choosing another is not supported on this system yet");
  block_frames_ = max<size_t>(request_.period_frames, 1);
  playback_name_ = "default";

  coreaudio::Config config;
  string error;
  auto unit = coreaudio::Output::open(numberOfChannels(), getFrequency(), block_frames_, config, error);
  if (!unit) {
    logger.log("ERROR: No audio output device could be opened (" + error + ")");
    failed_ = true;
    return;
  }
  if (config.rate != getFrequency()) {
    logger.log("Requested " + to_string(getFrequency()) + "Hz but the device runs at " + to_string(config.rate) + "Hz - using the device rate.");
    setFrequency(config.rate);
  }
  // A callback can ask for more than the period: the device's own buffer is
  // what it asks for.
  const size_t callback_frames = max(config.buffer_frames, block_frames_);
  if (config.buffer_frames != 0 && config.buffer_frames != block_frames_) {
    logger.log("The device's buffer is " + to_string(config.buffer_frames) + " frames, not the " + to_string(block_frames_) + " asked for.");
  }
  ring_ = make_unique<OutputRing>(static_cast<size_t>(numberOfChannels()),
                                  OutputRing::capacityFor(block_frames_, request_.periods, callback_frames));
  ring_->setRoomHook(&CoreAudioAudio::roomFreed, &room_, block_frames_);
  unit_ = std::move(unit);
  if (!unit_->start(&CoreAudioAudio::render, this, error)) {
    logger.log("ERROR: The audio output would not start (" + error + ")");
    close();
    failed_ = true;
    return;
  }
  logger.log("Playback: default at " + to_string(getFrequency()) + " Hz, " + to_string(block_frames_) + " frames per block, device buffer " +
             to_string(callback_frames) + " frames");
}

WaitResult
CoreAudioAudio::wait(Notifier & wake, bool, int timeout_ms) {
  using Clock = chrono::steady_clock;
  const auto deadline = Clock::now() + chrono::milliseconds(max(timeout_ms, 0));
  for (;;) {
    // Cleared before looking, so a block of room freed after the look is
    // still raised when the poll below starts.
    room_.clear();
    WaitResult result;
    result.woken = wake.wait(0);
    result.playback = failed_ || !ring_ || ring_->room() >= block_frames_;
    if (result.woken || result.playback) return result;
    int left = -1;
    if (timeout_ms >= 0) {
      const auto ms = chrono::duration_cast<chrono::milliseconds>(deadline - Clock::now()).count();
      if (ms <= 0) return result;
      left = static_cast<int>(min<long long>(ms, 1 << 30));
    }
    pollfd fds[2] = {{wake.fd(), POLLIN, 0}, {room_.fd(), POLLIN, 0}};
    if (poll(fds, 2, left) > 0 && (fds[0].revents & POLLIN)) {
      result.woken = true;
      return result;
    }
  }
}

void
CoreAudioAudio::play(const AudioBuffer & data, Logger & logger) {
  const auto frames = static_cast<size_t>(data.size());
  if (failed_ || !ring_) {
    // No device: pace the caller as a device would.
    if (!failure_logged_) logger.log("ERROR. There is no audio output; playing nothing.");
    failure_logged_ = true;
    this_thread::sleep_for(chrono::microseconds(static_cast<long long>(1000000.0 * static_cast<double>(frames) / getFrequency())));
    return;
  }
  vector<const float *> planes(static_cast<size_t>(numberOfChannels()), nullptr);
  for (size_t c = 0; c < planes.size() && c < static_cast<size_t>(data.numberOfChannels()); c++) planes[c] = data.getChannelData(static_cast<int>(c));
  ring_->write(planes.data(), planes.size(), frames);
}

AudioBuffer
CoreAudioAudio::record(Logger &) {
  return AudioBuffer();
}

int
CoreAudioAudio::getPlaybackDelayFrames() const {
  if (!ring_ || !unit_) return 0;
  return static_cast<int>(ring_->queued() + unit_->latencyFrames());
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
