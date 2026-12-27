#ifndef _COREAUDIOINPUT_H_
#define _COREAUDIOINPUT_H_

#include "CoreAudioOutput.h"

#include <cstddef>
#include <memory>
#include <string>
#include <vector>

// A Core Audio input unit, behind a header that names no Apple type (see
// CoreAudioOutput.h).
namespace coreaudio {

// Called on Core Audio's thread with `frames` captured frames of one channel
// (the device's first), at the device's own rate.
using CaptureFn = void (*)(void * self, const float * mono, size_t frames);

struct InputConfig {
  int device_rate = 0;
  // Frames the device delivers in one callback; 0 if it did not say.
  size_t buffer_frames = 0;
  // The most frames one callback may hold.
  size_t max_frames = 0;
};

// Every device with an input stream, in the system's order.
std::vector<Device> inputDevices();
bool inputDeviceExists(const std::string & uid);

class Input {
 public:
  struct Impl;
  struct Shared;
  // Stops the unit and waits for a callback in progress.
  ~Input();

  // Opens the input device with this uid, or the system's default input at
  // this moment for "". Where the device allows, its buffer is
  // `wanted_buffer_frames`. Opened but not running, so nothing is captured
  // (and no permission is asked) until start(). Null with `error` set if it
  // cannot.
  static std::unique_ptr<Input> open(const std::string & device_uid, size_t wanted_buffer_frames, InputConfig & config, std::string & error);

  // Like Output::setLostHook(): the device was unplugged.
  void setLostHook(void (*hook)(void *), void * context);
  bool lost() const;

  // Starts calling `capture`, which must stay valid until this is destroyed.
  bool start(CaptureFn capture, void * self, std::string & error);
  // After this returns no callback is running. Safe to call when stopped.
  void stop();

  // Frames between a sound reaching the device and the callback that carries
  // it, in the device's own rate.
  size_t latencyFrames() const;

 private:
  Input();
  std::unique_ptr<Impl> impl_;
};

} // namespace coreaudio

#endif
