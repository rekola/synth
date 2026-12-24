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

class Output {
 public:
  struct Impl;
  ~Output();
  // Opens and starts the default output at the device's own rate, which is
  // returned in `rate` (`wanted` is only what was asked for). Null with
  // `error` set if it cannot.
  static std::unique_ptr<Output> open(int channels, int wanted, int & rate, RenderFn render, void * self, std::string & error);
  // The unit's own latency.
  double latencySeconds() const;

 private:
  Output();
  std::unique_ptr<Impl> impl_;
};

} // namespace coreaudio

#endif
