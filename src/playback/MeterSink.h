#pragma once

#include <string>
#include <vector>

// Where the visualization thread may hand the channel meter's levels to a drawer of its own, so a display that
// shows pictures gets the meter drawn and shown without a trip through the UI thread. Called on the
// visualization thread for every audio block, with the raw per-channel loudness (what the result event carries).
class MeterSink {
 public:
  virtual ~MeterSink() = default;

  // Whether the sink takes the meter on from the UI thread's result events (then those leave the meter alone).
  virtual bool takesMeter() const = 0;
  virtual void levels(const std::vector<float> & rms, const std::string & label) = 0;
};
