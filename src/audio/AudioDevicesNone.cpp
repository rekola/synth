#include "AudioDevices.h"

#include "DeviceLabels.h"

using namespace std;

// Builds with no sound system to list (no ALSA, no WASAPI): only the system
// default is offered, and it opens nothing (see main.cpp: --null-audio).

bool
pipeWireAvailable() {
  return false;
}

vector<AudioDeviceInfo>
listCaptureDevices() {
  return {{"", "System default", ""}};
}

vector<AudioDeviceInfo>
listPlaybackDevices() {
  return {{"", "System default", ""}};
}

bool
captureDeviceExists(const string &) {
  return true;
}

bool
playbackDeviceExists(const string &) {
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
