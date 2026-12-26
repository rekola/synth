#ifndef _ROUTINGTARGETS_H_
#define _ROUTINGTARGETS_H_

#include "Routing.h"

#include <vector>

class InstrumentPool;
class Track;
struct CompiledTracks;

// A parameter a track's routings can move.
struct RoutingTarget {
  const ParameterDescriptor * parameter;
  bool around_track;
  // The nodes that have it, all moved together.
  std::vector<const Track *> nodes;
};

// What the track `track_id` under `master` has to move: what is in its instrument,
// outermost first, then the filters around it that wrap this track alone.
std::vector<RoutingTarget> routingTargets(const Track & master, int track_id, const InstrumentPool & pool);
// The one `routing` is aimed at, or null if there is none such.
const RoutingTarget * findTarget(const std::vector<RoutingTarget> & targets, const Routing & routing);

// The instrument track a resonant filter around it takes its routings from:
// the only track under `effect`, or null.
const Track * soleTrackUnder(const Track & effect);

// Turns the sources and routings of `tracks` into the curves playback follows.
void compileCurves(CompiledTracks & tracks);

#endif
