#pragma once

#include "../util/constants.h"

#include <algorithm>

// The bass is always two octaves below the keyboard's octave: the chord's fundamental.
constexpr int kBassOctaveOffset = -2;

// Where a key's note goes: its track, whether it is a root (the bass of a chord stack) and the octave it is read in.
struct NoteRoute {
  int track_id = -1;
  bool root = false;
  int octave = 0;
};

// A root key is read at the keyboard's octave less two, any other at the keyboard's octave.
inline NoteRoute routeKey(int track_id, bool root_key, int octave) {
  NoteRoute route;
  route.root = root_key;
  route.track_id = track_id;
  route.octave = std::min(root_key ? octave + kBassOctaveOffset : octave, constants::MAX_OCTAVE); // below 0 the note is cut, not moved
  return route;
}
