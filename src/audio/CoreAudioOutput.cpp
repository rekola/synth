#include "CoreAudioOutput.h"

#include "../util/CallbackGate.h"

#include <AudioToolbox/AudioToolbox.h>
#include <CoreAudio/CoreAudio.h>

#include <algorithm>
#include <cstring>

using namespace std;

namespace coreaudio {

struct Output::Impl {
  AudioComponentInstance instance = nullptr;
  bool initialized = false, started = false;
  RenderFn render = nullptr;
  void * self = nullptr;
  int channels = 0;
  CallbackGate gate;

  ~Impl() {
    // First: a callback in progress finishes and no other starts to use what
    // `render` points at; later ones only write silence.
    gate.close();
    if (!instance) return;
    if (started) AudioOutputUnitStop(instance);
    if (initialized) AudioUnitUninitialize(instance);
    AudioComponentInstanceDispose(instance);
  }

  AudioDeviceID device() const {
    AudioDeviceID id = 0;
    UInt32 size = sizeof(id);
    if (!instance || AudioUnitGetProperty(instance, kAudioOutputUnitProperty_CurrentDevice, kAudioUnitScope_Global, 0, &id, &size) != noErr) return 0;
    return id;
  }
};

namespace {

OSStatus
callback(void * ref, AudioUnitRenderActionFlags *, const AudioTimeStamp *, UInt32, UInt32 frames, AudioBufferList * io) {
  auto * impl = static_cast<Output::Impl *>(ref);
  // One interleaved buffer: the format asked for in open().
  auto * out = static_cast<float *>(io->mBuffers[0].mData);
  CallbackGate::Entry entry(impl->gate);
  if (entry) impl->render(impl->self, out, frames);
  else memset(out, 0, static_cast<size_t>(frames) * static_cast<size_t>(impl->channels) * sizeof(float));
  return noErr;
}

string
failure(const char * what, OSStatus s) {
  return string(what) + " (" + to_string(static_cast<int>(s)) + ")";
}

AudioObjectPropertyAddress
address(AudioObjectPropertySelector selector, AudioObjectPropertyScope scope = kAudioObjectPropertyScopeGlobal) {
  return {selector, scope, kAudioObjectPropertyElementMain};
}

UInt32
u32Property(AudioObjectID object, AudioObjectPropertySelector selector, AudioObjectPropertyScope scope = kAudioObjectPropertyScopeGlobal) {
  UInt32 value = 0, size = sizeof(value);
  auto a = address(selector, scope);
  if (!object || AudioObjectGetPropertyData(object, &a, 0, nullptr, &size, &value) != noErr) return 0;
  return value;
}

} // namespace

Output::Output() : impl_(make_unique<Impl>()) { }

Output::~Output() = default;

unique_ptr<Output>
Output::open(int channels, int wanted_rate, size_t wanted_buffer_frames, Config & config, string & error) {
  AudioComponentDescription description = {};
  description.componentType = kAudioUnitType_Output;
  description.componentSubType = kAudioUnitSubType_DefaultOutput;
  description.componentManufacturer = kAudioUnitManufacturer_Apple;
  AudioComponent component = AudioComponentFindNext(nullptr, &description);
  if (!component) {
    error = "no output unit";
    return nullptr;
  }
  unique_ptr<Output> output(new Output());
  Impl & impl = *output->impl_;
  impl.channels = channels;
  OSStatus s = AudioComponentInstanceNew(component, &impl.instance);
  if (s != noErr) {
    impl.instance = nullptr;
    error = failure("opening the output unit", s);
    return nullptr;
  }

  // The unit's output side is the hardware: its rate is the device's.
  config.rate = wanted_rate;
  AudioStreamBasicDescription device = {};
  UInt32 size = sizeof(device);
  if (AudioUnitGetProperty(impl.instance, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Output, 0, &device, &size) == noErr &&
      device.mSampleRate >= 8000) {
    config.rate = static_cast<int>(device.mSampleRate);
  }

  AudioStreamBasicDescription format = {};
  format.mSampleRate = config.rate;
  format.mFormatID = kAudioFormatLinearPCM;
  format.mFormatFlags = kAudioFormatFlagIsFloat | kAudioFormatFlagIsPacked;
  format.mChannelsPerFrame = static_cast<UInt32>(channels);
  format.mBitsPerChannel = 32;
  format.mBytesPerFrame = static_cast<UInt32>(channels) * sizeof(float);
  format.mFramesPerPacket = 1;
  format.mBytesPerPacket = format.mBytesPerFrame;
  s = AudioUnitSetProperty(impl.instance, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Input, 0, &format, sizeof(format));
  if (s != noErr) {
    error = failure("setting the stream format", s);
    return nullptr;
  }

  // The device's buffer is what each callback asks for: take the size the
  // period asks for, as near as the device goes, and read back what it gave.
  config.buffer_frames = 0;
  if (const AudioDeviceID id = impl.device()) {
    AudioValueRange range = {};
    UInt32 range_size = sizeof(range);
    auto range_address = address(kAudioDevicePropertyBufferFrameSizeRange);
    UInt32 frames = static_cast<UInt32>(wanted_buffer_frames);
    if (wanted_buffer_frames > 0 && AudioObjectGetPropertyData(id, &range_address, 0, nullptr, &range_size, &range) == noErr) {
      frames = static_cast<UInt32>(min(max(static_cast<double>(frames), range.mMinimum), range.mMaximum));
      auto size_address = address(kAudioDevicePropertyBufferFrameSize);
      AudioObjectSetPropertyData(id, &size_address, 0, nullptr, sizeof(frames), &frames);
    }
    config.buffer_frames = u32Property(id, kAudioDevicePropertyBufferFrameSize);
  }

  // The unit must be allowed to ask for as much as the device does.
  UInt32 slice = 0;
  size = sizeof(slice);
  AudioUnitGetProperty(impl.instance, kAudioUnitProperty_MaximumFramesPerSlice, kAudioUnitScope_Global, 0, &slice, &size);
  if (slice < config.buffer_frames) {
    slice = static_cast<UInt32>(config.buffer_frames);
    AudioUnitSetProperty(impl.instance, kAudioUnitProperty_MaximumFramesPerSlice, kAudioUnitScope_Global, 0, &slice, sizeof(slice));
  }
  config.max_frames = slice;
  return output;
}

bool
Output::start(RenderFn render, void * self, string & error) {
  Impl & impl = *impl_;
  impl.render = render;
  impl.self = self;
  AURenderCallbackStruct input = {};
  input.inputProc = [](void * ref, AudioUnitRenderActionFlags * flags, const AudioTimeStamp * time, UInt32 bus, UInt32 frames, AudioBufferList * io) {
    return callback(ref, flags, time, bus, frames, io);
  };
  input.inputProcRefCon = &impl;
  OSStatus s = AudioUnitSetProperty(impl.instance, kAudioUnitProperty_SetRenderCallback, kAudioUnitScope_Input, 0, &input, sizeof(input));
  if (s != noErr) {
    error = failure("setting the render callback", s);
    return false;
  }
  s = AudioUnitInitialize(impl.instance);
  if (s != noErr) {
    error = failure("initializing the output unit", s);
    return false;
  }
  impl.initialized = true;
  s = AudioOutputUnitStart(impl.instance);
  if (s != noErr) {
    error = failure("starting the output", s);
    return false;
  }
  impl.started = true;
  return true;
}

size_t
Output::latencyFrames() const {
  size_t frames = 0;
  if (const AudioDeviceID id = impl_->device()) {
    const auto output = kAudioObjectPropertyScopeOutput;
    frames += u32Property(id, kAudioDevicePropertyLatency, output);
    frames += u32Property(id, kAudioDevicePropertySafetyOffset, output);
    frames += u32Property(id, kAudioDevicePropertyBufferFrameSize);
    // The first stream's own latency.
    AudioObjectID stream = 0;
    UInt32 size = sizeof(stream);
    auto streams = address(kAudioDevicePropertyStreams, output);
    if (AudioObjectGetPropertyData(id, &streams, 0, nullptr, &size, &stream) == noErr) frames += u32Property(stream, kAudioStreamPropertyLatency);
  }
  Float64 seconds = 0;
  UInt32 size = sizeof(seconds);
  if (AudioUnitGetProperty(impl_->instance, kAudioUnitProperty_Latency, kAudioUnitScope_Global, 0, &seconds, &size) == noErr) {
    AudioStreamBasicDescription format = {};
    UInt32 format_size = sizeof(format);
    if (AudioUnitGetProperty(impl_->instance, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Input, 0, &format, &format_size) == noErr) {
      frames += static_cast<size_t>(seconds * format.mSampleRate);
    }
  }
  return frames;
}

} // namespace coreaudio
