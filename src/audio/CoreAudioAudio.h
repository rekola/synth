#ifndef _COREAUDIOAUDIO_H_
#define _COREAUDIOAUDIO_H_

#include "AudioAPI.h"
#include "CoreAudioOutput.h"
#include "OutputRing.h"
#include "../util/Notifier.h"
#include "DeviceSettings.h"

#include <atomic>
#include <memory>
#include <string>
#include <vector>

// macOS audio output through Core Audio's default output unit, 32-bit float.
// The device asks for a buffer of its own size on its own thread; an
// OutputRing joins that to the pull model of wait()/play(). The device's
// buffer is set to the period asked for (as near as it goes) and the ring is
// sized from what it really asks for, so a low-latency request stays one.
// The output starts at its device's rate (adopted, as the ALSA backend adopts
// its negotiated rate); a device chosen later keeps that rate and the system
// converts. The default device is followed when it changes; another is named
// "coreaudio:<uid>" and, if it is unplugged, play() moves to the default. There is no capture yet (hasCaptureDevice() is false).
class CoreAudioAudio : public AudioAPI {
 public:
  CoreAudioAudio(int _freq, short _channels, BufferRequest request = BufferRequest());
  ~CoreAudioAudio() override;

  // Opens the device; may be called again, which closes the old one first.
  void initialize(Logger & logger, const DeviceSettings & devices = DeviceSettings());

  WaitResult wait(Notifier & wake, bool want_capture, int timeout_ms) override;
  void play(const AudioBuffer & data, Logger & logger) override;
  AudioBuffer record(Logger & logger) override;
  size_t getFrameCount() const override { return block_frames_; }
  size_t getBufferFrames() const override { return ring_ ? ring_->capacity() : 0; }
  uint64_t xrunCount() const override { return xrun_base_ + (ring_ ? ring_->underruns() : 0); }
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
  // The callback is given its ring, not this object, so a switch of device
  // never has a callback reading a member that is being replaced.
  static void render(void * ring, float * out, size_t frames) { static_cast<OutputRing *>(ring)->render(out, frames); }
  static void roomFreed(void * notifier) { static_cast<Notifier *>(notifier)->signal(); }
  void close();
  // A chosen device that was unplugged: the default takes over (the choice is
  // kept saved, so it is only this run that moves).
  void recoverFromLoss(Logger & logger);
  // Opens `uid` ("" the default) and, once it runs, replaces what was open.
  bool open(const std::string & uid, bool adopt_rate, Logger & logger);

  BufferRequest request_;
  size_t block_frames_ = 0;
  // Raised from the device's thread when a block of room has come free.
  Notifier room_;
  // The unit is closed before the ring and the notifier it calls into go, so
  // it comes last.
  std::unique_ptr<OutputRing> ring_;
  std::unique_ptr<coreaudio::Output> unit_;
  // Underruns of the rings that were replaced, so the count only grows.
  uint64_t xrun_base_ = 0;
  bool failed_ = false, failure_logged_ = false;
  std::string playback_name_;
};

#endif
