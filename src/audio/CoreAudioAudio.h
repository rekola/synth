#ifndef _COREAUDIOAUDIO_H_
#define _COREAUDIOAUDIO_H_

#include "AudioAPI.h"
#include "CoreAudioOutput.h"
#include "DeviceSettings.h"

#include <atomic>
#include <memory>
#include <string>
#include <vector>

// macOS audio output through Core Audio's default output unit, 32-bit float.
// The system calls back on its own thread for whatever block size it likes;
// a ring of whole frames joins that to the pull model of wait()/play(). The
// output runs at the default device's rate (adopted, as the ALSA backend
// adopts its negotiated rate); the unit converts the channel count. Only the
// default device is used and there is no capture yet (hasCaptureDevice() is
// false).
class CoreAudioAudio : public AudioAPI {
 public:
  CoreAudioAudio(int _freq, short _channels, BufferRequest request = BufferRequest());
  ~CoreAudioAudio() override;

  void initialize(Logger & logger, const DeviceSettings & devices = DeviceSettings());

  WaitResult wait(Notifier & wake, bool want_capture, int timeout_ms) override;
  void play(const AudioBuffer & data, Logger & logger) override;
  AudioBuffer record(Logger & logger) override;
  size_t getFrameCount() const override { return block_frames_; }
  size_t getBufferFrames() const override { return capacity_; }
  uint64_t xrunCount() const override { return xruns_.load(std::memory_order_relaxed); }
  void startRecording() override { }
  void stopRecording() override { }

  int getPlaybackDelayFrames() const override;
  int getCaptureDelayFrames() const override { return 0; }

  bool hasCaptureDevice() const override { return false; }
  std::string getCaptureDeviceName() const override { return std::string(); }
  std::string getPlaybackDeviceName() const override { return playback_name_; }

  bool setCaptureDevice(const std::string & name, Logger & logger) override;
  bool setPlaybackDevice(const std::string & name, Logger & logger) override;

 private:
  // Runs on Core Audio's thread: fills `frames` frames of interleaved output.
  void render(float * out, size_t frames);
  static void renderTrampoline(void * self, float * out, size_t frames) { static_cast<CoreAudioAudio *>(self)->render(out, frames); }
  size_t queued() const;
  size_t room() const { return capacity_ - queued(); }

  std::unique_ptr<coreaudio::Output> unit_;
  BufferRequest request_;
  size_t block_frames_ = 0;
  size_t capacity_ = 0; // frames the ring holds
  std::vector<float> ring_; // capacity_ frames, interleaved
  // Frames written and read since the start; only their difference is used.
  std::atomic<uint64_t> written_{0}, read_{0};
  std::atomic<uint64_t> xruns_{0};
  std::atomic<bool> written_once_{false};
  bool failed_ = false, failure_logged_ = false;
  std::string playback_name_;
};

#endif
