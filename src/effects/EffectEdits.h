#ifndef _EFFECTEDITS_H_
#define _EFFECTEDITS_H_

#include "EffectParameters.h"

#include <string>
#include <utility>
#include <vector>

class Song;

// Where an effect is: one of the two slots of the send bus, or the track tree.
struct EffectPlace {
  int bus_slot = -1; // 0 is A, 1 is B
  int track_id = 0;  // else: the effect's internal id

  static EffectPlace bus(int slot) { return {slot, 0}; }
  static EffectPlace track(int id) { return {-1, id}; }
  bool isBus() const { return bus_slot >= 0; }
  bool operator==(const EffectPlace &) const = default;
};

// An effect with its settings, taken out of a song or on its way into one.
struct EffectCopy {
  std::string element; // empty: no effect
  EffectValues values;
};

// The edits an effect editor makes, the same for both places. Each is one
// undo step (a drag's many are one inside a Controller::beginEffectGesture()),
// and each does nothing where the effect is gone.
namespace effectedit {

// The element of the effect at a place, "" for an empty slot or none.
std::string element(const Song & song, const EffectPlace & place);
std::string name(const Song & song, const EffectPlace & place);
bool isEnabled(const Song & song, const EffectPlace & place);
EffectValues values(const Song & song, const EffectPlace & place);

// `run`: one of a run of steps, which undo together (Song::breakTypingRun() ends it).
void setValues(Song & song, const EffectPlace & place, const std::vector<std::pair<std::string, std::string> > & values, bool run = false);
void choosePreset(Song & song, const EffectPlace & place, const std::string & preset);
void setEnabled(Song & song, const EffectPlace & place, bool enabled);

// The kinds there are for a place: what to call each, and an effect of it.
std::vector<std::pair<std::string, EffectCopy> > available(bool bus);

// Puts another effect in the place of this one, on or off as that was. An empty
// bus slot is filled. Returns the place of the new one.
EffectPlace replace(Song & song, const EffectPlace & place, const EffectCopy & effect);
// Puts an effect around a track, or around everything where it is the
// master. Returns its place, one with no effect if it could not.
EffectPlace add(Song & song, int track_id, const EffectCopy & effect);
// Puts an effect in an effect or a group, around all that comes together there.
EffectPlace addInside(Song & song, int track_id, const EffectCopy & effect);
bool remove(Song & song, const EffectPlace & place);
EffectCopy copy(const Song & song, const EffectPlace & place);
// Trades places with the next one inward (or slot A) or outward (slot B).
bool canMove(const Song & song, const EffectPlace & place, bool outward);
bool move(Song & song, const EffectPlace & place, bool outward);

// The effects a track goes through, in the order it does. For the master,
// those around everything.
std::vector<int> chainOf(const Song & song, int track_id);
// The playable tracks inside an effect.
std::vector<int> tracksIn(const Song & song, int effect_id);

} // namespace effectedit

#endif
