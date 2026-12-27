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

bool
CoreAudioAudio::open(const string & uid, bool adopt_rate, Logger & logger) {
  coreaudio::Config config;
  string error;
  auto unit = coreaudio::Output::open(uid, numberOfChannels(), getFrequency(), adopt_rate, block_frames_, config, error);
  if (!unit) {
    logger.log((adopt_rate ? "ERROR: No audio output device could be opened (" : "WARNING: The audio output could not be opened (") + error + ")");
    return false;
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
  auto ring = make_unique<OutputRing>(static_cast<size_t>(numberOfChannels()), OutputRing::capacityFor(block_frames_, request_.periods, callback_frames));
  ring->setRoomHook(&CoreAudioAudio::roomFreed, &room_, block_frames_);
  // A lost device wakes wait() the way a freed block does.
  unit->setLostHook(&CoreAudioAudio::roomFreed, &room_);
  if (!unit->start(&CoreAudioAudio::render, ring.get(), error)) {
    logger.log("ERROR: The audio output would not start (" + error + ")");
    return false;
  }
  // The new one runs; the old goes: its unit first, which waits for its
  // callback, then the ring that callback read.
  const uint64_t old_underruns = ring_ ? ring_->underruns() : 0;
  unit_.reset();
  ring_.reset();
  xrun_base_ += old_underruns;
  ring_ = std::move(ring);
  unit_ = std::move(unit);
  failed_ = failure_logged_ = false;
  logger.log("Playback: " + (uid.empty() ? string("default") : uid) + " at " + to_string(getFrequency()) + " Hz, " + to_string(block_frames_) +
             " frames per block, device buffer " + to_string(callback_frames) + " frames");
  return true;
}

void
CoreAudioAudio::initialize(Logger & logger, const DeviceSettings & devices) {
  close();
  xrun_base_ = 0;
  failed_ = failure_logged_ = false;
  block_frames_ = max<size_t>(request_.period_frames, 1);
  playback_name_ = "default";
  string uid;
  if (!isDefaultDevice(devices.playback)) {
    if (!parseCoreAudioSpec(devices.playback, uid) || !coreaudio::outputDeviceExists(uid)) {
      logger.log("WARNING: Playback device '" + devices.playback + "' is not available; using the default");
      uid.clear();
    } else {
      playback_name_ = devices.playback;
    }
  }
  if (open(uid, true, logger)) return;
  // A named device that will not open: the default, before giving up.
  if (!uid.empty()) {
    playback_name_ = "default";
    if (open(string(), true, logger)) return;
  }
  failed_ = true;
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
    // A lost device is "ready": play() is where it is dealt with.
    result.playback = failed_ || !ring_ || ring_->room() >= block_frames_ || (unit_ && unit_->lost());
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
  if (unit_ && unit_->lost()) recoverFromLoss(logger);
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

void
CoreAudioAudio::recoverFromLoss(Logger & logger) {
  logger.log("WARNING: Playback device " + playback_name_ + " is gone; using the default");
  playback_name_ = "default";
  // open() puts the new output in place of the lost one only once it runs.
  if (open(string(), false, logger)) return;
  close();
  failed_ = true;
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
  string uid;
  const bool is_default = isDefaultDevice(name);
  if (!is_default && !parseCoreAudioSpec(name, uid)) {
    logger.log("WARNING: '" + name + "' is not a Core Audio device");
    return false;
  }
  const string wanted = is_default ? "default" : name;
  if (wanted == playback_name_ && ring_) return true;
  // The rate is the song's; the system converts to the device's.
  if (!open(uid, false, logger)) return false;
  playback_name_ = wanted;
  return true;
}

bool
CoreAudioAudio::setCaptureDevice(const string &, Logger & logger) {
  logger.log("WARNING: Recording is not supported on this system yet");
  return false;
}
