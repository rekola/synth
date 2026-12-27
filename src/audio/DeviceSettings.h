#ifndef _DEVICESETTINGS_H_
#define _DEVICESETTINGS_H_

#include <charconv>
#include <string>

// The audio/MIDI endpoints the player has chosen. Machine properties rather
// than song properties, so they live in a per-user file, not in any song.
//
// An audio name is "" or "default" (the system default), "pw:<node name>" (a
// PipeWire node, matched by its stable node.name rather than its numeric id,
// which changes every session) or anything else, taken as a raw ALSA PCM name
// (e.g. "hw:1,0"). On Windows, "wasapi:<endpoint id>" names an audio endpoint
// by its stable id. On macOS, "coremidi:<unique id>" names a MIDI source the same way. A MIDI input is "<client name>:<port name>", or "" for none
// (connections made outside the program still work).
struct DeviceSettings {
  std::string capture;
  std::string playback;
  std::string midi_input;

  bool operator==(const DeviceSettings & o) const {
    return capture == o.capture && playback == o.playback && midi_input == o.midi_input;
  }
};

constexpr const char * kPipeWirePrefix = "pw:";

inline bool isPipeWireDevice(const std::string & name) {
  return name.compare(0, 3, kPipeWirePrefix) == 0 && name.size() > 3;
}

inline std::string pipeWireNodeName(const std::string & name) {
  return isPipeWireDevice(name) ? name.substr(3) : std::string();
}

constexpr const char * kWasapiPrefix = "wasapi:";

inline bool isWasapiDevice(const std::string & name) {
  return name.compare(0, 7, kWasapiPrefix) == 0 && name.size() > 7;
}

inline std::string wasapiEndpointId(const std::string & name) {
  return isWasapiDevice(name) ? name.substr(7) : std::string();
}

// A Core MIDI source is named by "coremidi:<unique id>": the id the system
// keeps for it when it is unplugged and plugged in again, which a name, shared
// by two devices of one model, is not.
constexpr const char * kCoreMidiPrefix = "coremidi:";

inline std::string coreMidiSpec(long long unique_id) {
  return std::string(kCoreMidiPrefix) + std::to_string(unique_id);
}

// Whether `name` is such a spec and, if so, its id.
inline bool parseCoreMidiSpec(const std::string & name, long long & unique_id) {
  const std::string prefix = kCoreMidiPrefix;
  if (name.compare(0, prefix.size(), prefix) != 0 || name.size() == prefix.size()) return false;
  const char * first = name.data() + prefix.size();
  const char * last = name.data() + name.size();
  auto result = std::from_chars(first, last, unique_id);
  return result.ec == std::errc() && result.ptr == last;
}

// A Core Audio device is named by "coreaudio:<uid>": the UID string the system
// keeps for it (stable across sessions and ports, unlike its numeric id).
constexpr const char * kCoreAudioPrefix = "coreaudio:";

inline std::string coreAudioSpec(const std::string & uid) {
  return std::string(kCoreAudioPrefix) + uid;
}

// Whether `name` is such a spec and, if so, its uid.
inline bool parseCoreAudioSpec(const std::string & name, std::string & uid) {
  const std::string prefix = kCoreAudioPrefix;
  if (name.compare(0, prefix.size(), prefix) != 0 || name.size() == prefix.size()) return false;
  uid = name.substr(prefix.size());
  return true;
}

inline bool isDefaultDevice(const std::string & name) {
  return name.empty() || name == "default";
}

// One `key = value` per line; blank lines and lines starting with '#' are
// ignored, as are unknown keys. Values are taken verbatim (they may contain
// spaces) apart from surrounding whitespace.
DeviceSettings parseDeviceSettings(const std::string & text);
std::string serializeDeviceSettings(const DeviceSettings & settings);

// devices.conf in paths::configDir() ($XDG_CONFIG_HOME/synth, else
// ~/.config/synth, on Linux); empty if there is no such directory.
std::string defaultDeviceSettingsPath();

// A missing or unreadable file is just empty settings.
DeviceSettings loadDeviceSettings(const std::string & path);
// Creates the directory if needed; false on failure.
bool saveDeviceSettings(const std::string & path, const DeviceSettings & settings);

#endif
