#ifndef _ROUTING_H_
#define _ROUTING_H_

#include "ParameterDescriptor.h"

#include <string>
#include <string_view>

class ParameterSource;

// What takes a source to a parameter.
struct Routing {
  // As they are written: a source or a target that is not there stays, and does nothing.
  std::string source;
  std::string target;
  // Moves the resonant filter around the track rather than the one in each voice.
  bool around_track = false;
  float depth = 0.0f;     // signed, in the target's offset unit
  bool two_sided = false; // swings both ways around the base, else from it

  bool operator==(const Routing &) const = default;

  void loadParameters(const ParameterSource & input);
  void storeParameters(ParameterSource & output) const;
};

// The descriptor of the parameter a song file calls `name`, or null.
const ParameterDescriptor * findRoutingTarget(std::string_view name);

#endif
