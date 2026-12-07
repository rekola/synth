#pragma once

#include <string>
#include <vector>

#include "../model/Scale.h"
#include "../model/Tuning.h"

class Song;

// The song-wide settings the settings dialog shows on one page, as text, so the dialog and its tests need no widget:
// what each field offers, a check of them together, and applying them to the song.
namespace songsettings {

// The fields, in the order of the form.
enum Field : size_t { KEY, SCALE, TUNING, TIME_SIGNATURE, LAUNCH_QUANTIZATION, TEMPO, kFieldCount };

struct FieldSpec {
  std::string label;
  std::string initial;
  std::vector<std::string> options; // a choice when not empty, else text
  std::string hint;
};

std::string tuningLabel(Tuning tuning);
// The fields as the song has them now.
std::vector<FieldSpec> fieldsFor(const Song & song);
// What is wrong with the fields together, or an empty string: a key the tuning has no name for, a scale out of tune in it.
// A field wrong on its own (a number out of range, a time signature that is none) is told too.
std::string check(const std::vector<std::string> & values);
// A line under the fields about what they mean together.
std::string summary(const std::vector<std::string> & values);
// Applies what differs from the song, in one edit, and returns what was done ("Tuning 31-EDO, 12 notes converted; Tempo 90"), or
// "Song settings unchanged". Values that check() refuses change nothing.
std::string apply(Song & song, const std::vector<std::string> & values);

} // namespace songsettings
