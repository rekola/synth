#ifndef _TRACKDRAG_H_
#define _TRACKDRAG_H_

// What is dragged when a track is picked up by its header (the clip grid), its
// name (the arrangement grid) or its row (the outline): payload kind "track",
// dropped on another track to take its place.
struct TrackDrag {
  int track_id = 0;
};

// A pool instrument picked up by its outline row: payload kind "instrument".
struct PoolInstrumentDrag {
  int index = 0;
};

#endif
