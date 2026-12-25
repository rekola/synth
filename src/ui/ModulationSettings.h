#pragma once

#include "SongSettings.h"

#include <string>
#include <vector>

// The form of a track's LFO as text, like the song's settings (songsettings::),
// so the form and its tests need no widget.
namespace modulationsettings {

// The fields, in the order of the form.
enum Field : size_t { PARAMETER,
                      SHAPE,
                      RATE,
                      DEPTH,
                      SIDES,
                      PHASE,
                      kFieldCount };

using songsettings::FieldSpec;

// The fields of the LFO the track has, or of a new one. Empty when the track has
// nothing to move and no LFO.
std::vector<FieldSpec> fieldsFor(const Song & song, int track_id);
// What is wrong with the fields, or an empty string.
std::string check(const std::vector<std::string> & values);
// A line under the fields: the cycle in bars, or what keeps the LFO from being heard.
std::string summary(const Song & song, int track_id, const std::vector<std::string> & values);
// Gives the track the LFO the fields describe, as one edit, and returns what was done.
std::string apply(Song & song, int track_id, const std::vector<std::string> & values);
// One line about the track's LFO, or an empty string when it has none.
std::string describe(const Song & song, int track_id);

} // namespace modulationsettings
