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
  closeCapture();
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
  capture_started_ = false;
  capture_overrun_base_ = 0;
  failed_ = failure_logged_ = false;
  block_frames_ = max<size_t>(request_.period_frames, 1);
  playback_name_ = "default";
  preferred_.clear();
  frames_since_search_ = 0;
  string uid;
  if (!isDefaultDevice(devices.playback)) {
    if (!parseCoreAudioSpec(devices.playback, uid) || !coreaudio::outputDeviceExists(uid)) {
      logger.log("WARNING: Playback device '" + devices.playback + "' is not available; using the default");
      uid.clear();
      string ignored;
      if (parseCoreAudioSpec(devices.playback, ignored)) preferred_ = devices.playback;
    } else {
      playback_name_ = devices.playback;
    }
  }
  if (!open(uid, true, logger)) {
    // A named device that will not open: the default, before giving up.
    playback_name_ = "default";
    if (!uid.empty()) preferred_ = devices.playback;
    if (uid.empty() || !open(string(), true, logger)) failed_ = true;
  }

  // The input: the saved one, else the default; none is not a failure (the
  // program says recording is unavailable).
  string input_uid;
  capture_name_.clear();
  if (!isDefaultDevice(devices.capture)) {
    if (!parseCoreAudioSpec(devices.capture, input_uid) || !coreaudio::inputDeviceExists(input_uid)) {
      logger.log("WARNING: Capture device '" + devices.capture + "' is not available; using the default");
      input_uid.clear();
    }
  }
  if (!openCapture(input_uid, logger) && !input_uid.empty()) openCapture(string(), logger);
}

WaitResult
CoreAudioAudio::wait(Notifier & wake, bool want_capture, int timeout_ms) {
  using Clock = chrono::steady_clock;
  const auto deadline = Clock::now() + chrono::milliseconds(max(timeout_ms, 0));
  for (;;) {
    // Cleared before looking, so a block of room freed after the look is
    // still raised when the poll below starts.
    room_.clear();
    capture_ready_.clear();
    WaitResult result;
    result.woken = wake.wait(0);
    // A lost device is "ready": play() is where it is dealt with.
    if (want_capture && sink_) result.capture = sink_->ring().queued() >= block_frames_ || (input_ && input_->lost());
    result.playback = failed_ || !ring_ || ring_->room() >= block_frames_ || (unit_ && unit_->lost());
    if (result.woken || result.playback || result.capture) return result;
    int left = -1;
    if (timeout_ms >= 0) {
      const auto ms = chrono::duration_cast<chrono::milliseconds>(deadline - Clock::now()).count();
      if (ms <= 0) return result;
      left = static_cast<int>(min<long long>(ms, 1 << 30));
    }
    pollfd fds[3] = {{wake.fd(), POLLIN, 0}, {room_.fd(), POLLIN, 0}, {capture_ready_.fd(), POLLIN, 0}};
    if (poll(fds, want_capture && sink_ ? 3 : 2, left) > 0 && (fds[0].revents & POLLIN)) {
      result.woken = true;
      return result;
    }
  }
}

void
CoreAudioAudio::play(const AudioBuffer & data, Logger & logger) {
  const auto frames = static_cast<size_t>(data.size());
  if (unit_ && unit_->lost()) recoverFromLoss(logger);
  if (!preferred_.empty()) returnToPreferred(frames, logger);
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
  if (playback_name_ != "default") preferred_ = playback_name_;
  frames_since_search_ = 0;
  playback_name_ = "default";
  // open() puts the new output in place of the lost one only once it runs.
  if (open(string(), false, logger)) return;
  close();
  failed_ = true;
}

void
CoreAudioAudio::returnToPreferred(size_t frames, Logger & logger) {
  frames_since_search_ += frames;
  if (frames_since_search_ < static_cast<size_t>(max(getFrequency(), 1))) return;
  frames_since_search_ = 0;
  string uid;
  if (!parseCoreAudioSpec(preferred_, uid) || !coreaudio::outputDeviceExists(uid)) return;
  logger.log("Playback device " + preferred_ + " is back");
  // A failed open leaves what plays in place; the next second tries again.
  if (open(uid, false, logger)) {
    playback_name_ = preferred_;
    preferred_.clear();
  }
}

bool
CoreAudioAudio::openCapture(const string & uid, Logger & logger) {
  coreaudio::InputConfig config;
  string error;
  auto input = coreaudio::Input::open(uid, block_frames_, config, error);
  if (!input) {
    logger.log("No audio input could be opened (" + error + ")");
    return false;
  }
  // The most one callback brings, and a ring that holds many blocks: it
  // lengthens nothing (record() takes what is there), it only rides out a
  // render that runs long.
  const size_t callback_frames = max(config.buffer_frames, block_frames_);
  const double ratio = static_cast<double>(getFrequency()) / static_cast<double>(config.device_rate);
  const auto callback_song_frames = static_cast<size_t>(static_cast<double>(callback_frames) * ratio) + 1;
  auto sink = make_unique<CaptureSink>(config.device_rate, getFrequency(), max(config.max_frames, callback_frames), max(16 * block_frames_, 4 * callback_song_frames));
  sink->ring().setDataHook(&CoreAudioAudio::notify, &capture_ready_, block_frames_);
  input->setLostHook(&CoreAudioAudio::notify, &capture_ready_);
  if (capture_started_) {
    // A take is running: the new input carries it on.
    if (!input->start(&CaptureSink::feed, sink.get(), error)) {
      logger.log("WARNING: The audio input would not start (" + error + ")");
      return false;
    }
  }
  const uint64_t old_overruns = sink_ ? sink_->ring().overruns() : 0;
  closeCapture();
  capture_overrun_base_ += old_overruns;
  sink_ = std::move(sink);
  input_ = std::move(input);
  capture_name_ = uid.empty() ? "default" : coreAudioSpec(uid);
  logger.log("Capture: " + (uid.empty() ? string("default") : uid) + " at " + to_string(config.device_rate) + " Hz" +
             (config.device_rate != getFrequency() ? ", converted to " + to_string(getFrequency()) + " Hz" : string()));
  return true;
}

void
CoreAudioAudio::closeCapture() {
  // The unit first, which waits for its callback; then what it fed.
  input_.reset();
  sink_.reset();
}

void
CoreAudioAudio::recoverCaptureFromLoss(Logger & logger) {
  logger.log("WARNING: Capture device " + capture_name_ + " is gone; using the default");
  if (openCapture(string(), logger)) return;
  capture_overrun_base_ += sink_ ? sink_->ring().overruns() : 0;
  closeCapture();
  capture_name_.clear();
  capture_started_ = false;
}

void
CoreAudioAudio::startRecording() {
  if (!input_ || capture_started_) return;
  sink_->ring().discard();
  capture_ready_.clear();
  string error;
  capture_started_ = input_->start(&CaptureSink::feed, sink_.get(), error);
}

void
CoreAudioAudio::stopRecording() {
  if (!input_ || !capture_started_) return;
  // Once stopped nothing feeds the ring; what was queued is not the next take's.
  input_->stop();
  sink_->ring().discard();
  capture_started_ = false;
}

AudioBuffer
CoreAudioAudio::record(Logger & logger) {
  if (input_ && input_->lost()) recoverCaptureFromLoss(logger);
  if (!input_) return AudioBuffer();
  startRecording();
  const size_t frames = sink_->ring().queued();
  AudioBuffer data(1, static_cast<int>(frames));
  if (frames > 0) sink_->ring().read(data.getChannelData(0), frames);
  return data;
}

uint64_t
CoreAudioAudio::captureOverrunCount() const {
  return capture_overrun_base_ + (sink_ ? sink_->ring().overruns() : 0);
}

int
CoreAudioAudio::getCaptureDelayFrames() const {
  if (!input_ || !capture_started_) return 0;
  // The device's own delay is in its frames; the filter adds its reach.
  const double ratio = static_cast<double>(getFrequency()) / static_cast<double>(sink_->deviceRate());
  const double device = static_cast<double>(input_->latencyFrames() + (sink_->converts() ? dsp::StreamResampler::kHalfTaps : 0));
  return static_cast<int>(static_cast<double>(sink_->ring().queued()) + device * ratio);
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
  if (wanted == playback_name_ && ring_) {
    preferred_.clear();
    return true;
  }
  // The rate is the song's; the system converts to the device's.
  if (!open(uid, false, logger)) return false;
  playback_name_ = wanted;
  preferred_.clear();
  return true;
}

bool
CoreAudioAudio::setCaptureDevice(const string & name, Logger & logger) {
  string uid;
  const bool is_default = isDefaultDevice(name);
  if (!is_default && !parseCoreAudioSpec(name, uid)) {
    logger.log("WARNING: '" + name + "' is not a Core Audio device");
    return false;
  }
  const string wanted = is_default ? "default" : name;
  if (wanted == capture_name_ && input_) return true;
  return openCapture(uid, logger);
}
