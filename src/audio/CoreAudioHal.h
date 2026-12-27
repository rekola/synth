#ifndef _COREAUDIOHAL_H_
#define _COREAUDIOHAL_H_

// What the two Core Audio units (output and input) share: reading the
// system's properties of a device. Apple headers, so it is included only by
// the files that include none of ours (their `AudioBuffer` is another thing).

#include "CoreAudioOutput.h"

#include <AudioToolbox/AudioToolbox.h>
#include <CoreAudio/CoreAudio.h>

#include <string>
#include <vector>

namespace coreaudio::hal {

inline std::string
failure(const char * what, OSStatus s) {
  return std::string(what) + " (" + std::to_string(static_cast<int>(s)) + ")";
}

inline AudioObjectPropertyAddress
address(AudioObjectPropertySelector selector, AudioObjectPropertyScope scope = kAudioObjectPropertyScopeGlobal) {
  return {selector, scope, kAudioObjectPropertyElementMain};
}

inline UInt32
u32Property(AudioObjectID object, AudioObjectPropertySelector selector, AudioObjectPropertyScope scope = kAudioObjectPropertyScopeGlobal) {
  UInt32 value = 0, size = sizeof(value);
  auto a = address(selector, scope);
  if (!object || AudioObjectGetPropertyData(object, &a, 0, nullptr, &size, &value) != noErr) return 0;
  return value;
}

inline std::string
stringOf(CFStringRef value) {
  if (!value) return std::string();
  char buffer[512] = {};
  return CFStringGetCString(value, buffer, sizeof(buffer), kCFStringEncodingUTF8) ? std::string(buffer) : std::string();
}

inline std::string
deviceString(AudioObjectID device, AudioObjectPropertySelector selector) {
  CFStringRef value = nullptr;
  UInt32 size = sizeof(value);
  auto a = address(selector);
  std::string result;
  if (AudioObjectGetPropertyData(device, &a, 0, nullptr, &size, &value) == noErr && value) {
    result = stringOf(value);
    CFRelease(value);
  }
  return result;
}

// Whether the device has a stream in that direction (kAudioObjectPropertyScopeOutput or Input).
inline bool
hasStream(AudioObjectID device, AudioObjectPropertyScope scope) {
  UInt32 size = 0;
  auto a = address(kAudioDevicePropertyStreams, scope);
  return AudioObjectGetPropertyDataSize(device, &a, 0, nullptr, &size) == noErr && size > 0;
}

// The device with this uid if it has a stream in that direction, else 0.
inline AudioDeviceID
deviceForUid(const std::string & uid, AudioObjectPropertyScope scope) {
  CFStringRef key = CFStringCreateWithCString(nullptr, uid.c_str(), kCFStringEncodingUTF8);
  if (!key) return 0;
  AudioDeviceID id = 0;
  UInt32 size = sizeof(id);
  auto a = address(kAudioHardwarePropertyTranslateUIDToDevice);
  const OSStatus s = AudioObjectGetPropertyData(kAudioObjectSystemObject, &a, sizeof(key), &key, &size, &id);
  CFRelease(key);
  return s == noErr && id != kAudioObjectUnknown && hasStream(id, scope) ? id : 0;
}

// Every device with a stream in that direction, in the system's order.
inline std::vector<Device>
devices(AudioObjectPropertyScope scope) {
  std::vector<Device> result;
  UInt32 size = 0;
  auto a = address(kAudioHardwarePropertyDevices);
  if (AudioObjectGetPropertyDataSize(kAudioObjectSystemObject, &a, 0, nullptr, &size) != noErr) return result;
  std::vector<AudioDeviceID> ids(size / sizeof(AudioDeviceID));
  size = static_cast<UInt32>(ids.size() * sizeof(AudioDeviceID));
  if (AudioObjectGetPropertyData(kAudioObjectSystemObject, &a, 0, nullptr, &size, ids.data()) != noErr) return result;
  for (AudioDeviceID id : ids) {
    if (!hasStream(id, scope)) continue;
    Device device;
    device.uid = deviceString(id, kAudioDevicePropertyDeviceUID);
    device.name = deviceString(id, kAudioObjectPropertyName);
    if (device.uid.empty()) continue;
    if (device.name.empty()) device.name = device.uid;
    result.push_back(std::move(device));
  }
  return result;
}

} // namespace coreaudio::hal

#endif
