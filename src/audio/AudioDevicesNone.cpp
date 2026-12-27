#include "AudioDevices.h"

#include "DeviceLabels.h"
#include "DeviceSettings.h"
#ifdef SYNTH_HAVE_COREAUDIO
#include "CoreAudioInput.h"
#include "CoreAudioOutput.h"
#endif

using namespace std;

// Builds with no ALSA or WASAPI: with Core Audio its output devices are listed,
// otherwise only the system default is offered, and it opens nothing (see
// main.cpp: --null-audio).

bool
pipeWireAvailable() {
  return false;
}

vector<AudioDeviceInfo>
listCaptureDevices() {
  vector<AudioDeviceInfo> result = {{"", "System default", ""}};
#ifdef SYNTH_HAVE_COREAUDIO
  for (auto & device : coreaudio::inputDevices()) result.push_back({coreAudioSpec(device.uid), device.name, ""});
  uniquifyLabels(result);
#endif
  return result;
}

vector<AudioDeviceInfo>
listPlaybackDevices() {
  vector<AudioDeviceInfo> result = {{"", "System default", ""}};
#ifdef SYNTH_HAVE_COREAUDIO
  for (auto & device : coreaudio::outputDevices()) result.push_back({coreAudioSpec(device.uid), device.name, ""});
  uniquifyLabels(result);
#endif
  return result;
}

bool
captureDeviceExists(const string & name) {
#ifdef SYNTH_HAVE_COREAUDIO
  string uid;
  if (parseCoreAudioSpec(name, uid)) return coreaudio::inputDeviceExists(uid);
#else
  (void)name;
#endif
  return true;
}

bool
playbackDeviceExists(const string & name) {
#ifdef SYNTH_HAVE_COREAUDIO
  string uid;
  // Anything that is not a Core Audio name is not asked about here.
  if (parseCoreAudioSpec(name, uid)) return coreaudio::outputDeviceExists(uid);
#else
  (void)name;
#endif
  return true;
}

void
uniquifyLabels(vector<AudioDeviceInfo> & devices) {
  vector<string> labels, details;
  for (auto & device : devices) {
    labels.push_back(device.label);
    details.push_back(device.detail);
  }
  disambiguateLabels(labels, details);
  for (size_t i = 0; i < devices.size(); i++) devices[i].label = labels[i];
}
