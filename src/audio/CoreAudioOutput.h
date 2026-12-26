#ifndef _COREAUDIOOUTPUT_H_
#define _COREAUDIOOUTPUT_H_

#include <cstddef>
#include <memory>
#include <string>

// The Core Audio default output unit, behind a header that names no Apple
// type: Core Audio's own `AudioBuffer` is a different thing from ours, so the
// two never share a translation unit.
namespace coreaudio {

// Called on Core Audio's thread for `frames` interleaved frames to fill.
using RenderFn = void (*)(void * self, float * out, size_t frames);

// What the device agreed to.
struct Config {
  int rate = 0;
  // Frames the device asks for in one callback; 0 if it did not say.
  size_t buffer_frames = 0;
  // The most frames the unit may ask for in one callback.
  size_t max_frames = 0;
};

class Output {
 public:
  struct Impl;
  // Stops the unit and waits for a callback in progress before anything the
  // callback used can go.
  ~Output();

  // Opens the default output at the device's own rate and, where the device
  // allows, with a buffer of `wanted_buffer_frames` (its nearest size
  // otherwise), so the latency asked for is the latency had. Not running yet.
  // Null with `error` set if it cannot.
  static std::unique_ptr<Output> open(int channels, int wanted_rate, size_t wanted_buffer_frames, Config & config, std::string & error);

  // Starts calling `render`, which must stay valid until this is destroyed.
  bool start(RenderFn render, void * self, std::string & error);

  // Frames between handing the device a frame and it sounding, beyond what is
  // queued here: the device's, its stream's, its safety offset and buffer, and
  // the unit's own. Read from the system each time, since the default device
  // can change.
  size_t latencyFrames() const;

 private:
  Output();
  std::unique_ptr<Impl> impl_;
};

} // namespace coreaudio

#endif
