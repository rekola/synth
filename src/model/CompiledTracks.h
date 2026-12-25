#ifndef _COMPILEDTRACKS_H_
#define _COMPILEDTRACKS_H_

#include "CurveSpec.h"
#include "InstrumentPool.h"
#include "Track.h"
#include "../bus/BusEffectRegistry.h"

#include <memory>
#include <unordered_map>
#include <vector>

// The track tree, instrument pool and send bus as playback and the UI read
// them: immutable objects built from the document's nodes (TrackCompiler).
// An edit makes a new one that shares every object whose nodes did not
// change, so a pointer to an untouched track stays good across edits.
struct CompiledTracks {
  // Counts compiles, so a reader can tell a newer result from the one it
  // last looked at without comparing addresses.
  uint64_t generation = 0;
  std::shared_ptr<const Track> master;
  std::shared_ptr<const InstrumentPool> pool;
  struct BusSlot {
    BusEffectKind kind = BusEffectKind::None;
    // Which effect this is and which settings of it: another node is another
    // effect, a newer revision of the same node the same one changed.
    uint64_t node = 0;
    uint64_t revision = 0;
    // Only holds and (de)serializes the slot's parameters; never process()'d.
    std::shared_ptr<const BusEffect> effect;
  };
  BusSlot bus[2];
  // The song's list of sources, and what the routings make of them: by the
  // internal id of a track, and of an effect around one.
  std::vector<SongSource> sources;
  std::unordered_map<int, TrackCurves> curves;
  std::unordered_map<int, AroundCurve> around;
};

#endif
