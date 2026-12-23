#ifndef _EFFECTREGISTRY_H_
#define _EFFECTREGISTRY_H_

#include <memory>
#include <string>
#include <utility>
#include <vector>

class Track;

// An effect that can be put around a track, with the settings it starts with
// (attributes of its song-file element; those not listed have the class's own
// defaults). They are chosen to be heard and to be safe: several effects are
// silent or do nothing with every attribute left out.
struct EffectDescriptor {
  const char * name; // as the interface shows it
  const char * element;
  std::vector<std::pair<const char *, const char *> > parameters;
};

const std::vector<EffectDescriptor> & effectRegistry();

std::unique_ptr<Track> makeEffect(const EffectDescriptor & descriptor);

// What to call an effect track: the name it was given, else what kind it is.
std::string effectDisplayName(const Track & effect);

#endif
