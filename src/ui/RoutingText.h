#pragma once

#include "../model/Routing.h"

#include <string>

class Song;

// What the screen says about a routing, so the rack, the outline and the tests
// say the same.
namespace routingtext {

// What it moves ("Filter cutoff"), or the file's name for a target nothing knows.
std::string targetName(const Routing & routing);
// One line: "LFO 1 → Filter cutoff, -2 octaves".
std::string describe(const Routing & routing, bool from_instrument = false);
// What keeps the routing from being heard on the track, or an empty string.
std::string obstacle(const Song & song, int track_id, const Routing & routing);

} // namespace routingtext
