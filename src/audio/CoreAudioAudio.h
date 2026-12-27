#ifndef _COREAUDIOAUDIO_H_
#define _COREAUDIOAUDIO_H_

#include "AudioAPI.h"
#include "CaptureSink.h"
#include "CoreAudioInput.h"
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
// "coreaudio:<uid>" and, if it is unplugged, play() moves to the default. Capture is one channel (the
// device's first) of an input unit that is opened at start but runs only while
// recording; it is brought to the song's rate if the device's differs and
// queued for record(). A chosen input that is unplugged is replaced by the
// default input at the next record().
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
  void startRecording() override;
  void stopRecording() override;
  uint64_t captureOverrunCount() const override;

  int getPlaybackDelayFrames() const override;
  int getCaptureDelayFrames() const override;

  bool hasCaptureDevice() const override { return static_cast<bool>(input_); }
  std::string getCaptureDeviceName() const override { return capture_name_; }
  std::string getPlaybackDeviceName() const override { return playback_name_; }

  bool setCaptureDevice(const std::string & name, Logger & logger) override;
  bool setPlaybackDevice(const std::string & name, Logger & logger) override;

 private:
  // The callback is given its ring, not this object, so a switch of device
  // never has a callback reading a member that is being replaced.
  static void render(void * ring, float * out, size_t frames) { static_cast<OutputRing *>(ring)->render(out, frames); }
  static void notify(void * notifier) { static_cast<Notifier *>(notifier)->signal(); }
  static void roomFreed(void * notifier) { static_cast<Notifier *>(notifier)->signal(); }
  void close();
  // A chosen device that was unplugged: the default takes over (the choice is
  // kept saved, so it is only this run that moves).
  void recoverFromLoss(Logger & logger);
  void returnToPreferred(size_t frames, Logger & logger);
  // Opens the input `uid` ("" the default) and, once it is ready (and running,
  // if a take is), replaces what was open.
  bool openCapture(const std::string & uid, Logger & logger);
  void closeCapture();
  void recoverCaptureFromLoss(Logger & logger);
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
  // Raised from the input's thread when a block of capture is queued.
  Notifier capture_ready_;
  // Destroyed in this order's reverse: the input unit goes before the sink its
  // callback feeds.
  std::unique_ptr<CaptureSink> sink_;
  std::unique_ptr<coreaudio::Input> input_;
  std::string capture_name_;
  bool capture_started_ = false;
  uint64_t capture_overrun_base_ = 0;
  // Underruns of the rings that were replaced, so the count only grows.
  uint64_t xrun_base_ = 0;
  bool failed_ = false, failure_logged_ = false;
  std::string playback_name_;
  // The device the user chose when it is not the one playing (it was unplugged
  // or missing at start): looked for again about once a second of playback.
  std::string preferred_;
  size_t frames_since_search_ = 0;
};

#endif
