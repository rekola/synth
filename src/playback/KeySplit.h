#pragma once

#include "../util/constants.h"

#include <algorithm>

// How a keyboard or a pad shared by two selected tracks is split: the root keys play the track of the
// lower ordinal (the root track), the chord keys the other. One decision for every source and for what is
// written later, so what is heard is what is written.
struct KeySplit {
  int root_track = -1;  // -1 with no split
  int chord_track = -1;
  bool active() const { return root_track >= 0 && chord_track >= 0; }
  bool has(int track_id) const { return active() && (track_id == root_track || track_id == chord_track); }
};

// The root octave offset the root keys have from the keyboard's octave unless it is changed.
constexpr int kDefaultRootOctaveOffset = -2;
constexpr int kMaxRootOctaveOffset = 4;

// Where a note goes: its track, whether it is a root (never completed to a chord) and the octave its key is read in.
struct NoteRoute {
  int track_id = -1;
  bool root = false;
  int octave = 0;
};

// A root key: the root track in a split (the cursor's track otherwise), at the keyboard's octave plus the
// root offset. Any other key: the chord track in a split, else the cursor's track, at the keyboard's octave.
inline NoteRoute routeKey(const KeySplit & split, int cursor_track, bool root_key, int octave, int root_offset) {
  NoteRoute route;
  route.root = root_key;
  route.track_id = split.active() ? (root_key ? split.root_track : split.chord_track) : cursor_track;
  route.octave = std::clamp(root_key ? octave + root_offset : octave, constants::MIN_OCTAVE, constants::MAX_OCTAVE);
  return route;
}

// A pad of a Launchpad: the device's role decides it as a key's does, and its own octave already holds the offset.
inline NoteRoute routePad(const KeySplit & split, int cursor_track, bool root_device) {
  NoteRoute route;
  route.root = root_device;
  route.track_id = split.active() ? (root_device ? split.root_track : split.chord_track) : cursor_track;
  return route;
}
