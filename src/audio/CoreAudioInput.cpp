#include "CoreAudioInput.h"

#include "CoreAudioHal.h"
#include "../util/CallbackGate.h"

#include <Block.h>
#include <dispatch/dispatch.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <memory>

using namespace std;
using namespace coreaudio::hal;

namespace coreaudio {

// What a listener of the system's reaches (see Output::Shared).
struct Input::Shared {
  CallbackGate gate;
  std::atomic<bool> lost{false};
  void (*hook)(void *) = nullptr;
  void * context = nullptr;
};

struct Input::Impl {
  AudioComponentInstance instance = nullptr;
  bool initialized = false, started = false;
  CaptureFn capture = nullptr;
  void * self = nullptr;
  size_t channels = 1;
  // Made once, so the callback allocates nothing.
  vector<float> interleaved, mono;
  size_t max_frames = 0;
  AudioBufferList list = {};
  CallbackGate gate;
  std::shared_ptr<Shared> shared = std::make_shared<Shared>();
  AudioObjectID device = 0;
  AudioObjectPropertyListenerBlock listener = nullptr;
  AudioObjectPropertyAddress watched_address = {};

  ~Impl() {
    if (started) AudioOutputUnitStop(instance);
    gate.close();
    if (listener) {
      AudioObjectRemovePropertyListenerBlock(device, &watched_address, dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), listener);
      Block_release(listener);
    }
    shared->gate.close();
    if (!instance) return;
    if (initialized) AudioUnitUninitialize(instance);
    AudioComponentInstanceDispose(instance);
  }
};

namespace {

OSStatus
inputCallback(void * ref, AudioUnitRenderActionFlags * flags, const AudioTimeStamp * time, UInt32 bus, UInt32 frames, AudioBufferList *) {
  auto * impl = static_cast<Input::Impl *>(ref);
  CallbackGate::Entry entry(impl->gate);
  if (!entry || !impl->capture || frames == 0 || frames > impl->max_frames) return noErr;
  impl->list.mNumberBuffers = 1;
  impl->list.mBuffers[0].mNumberChannels = static_cast<UInt32>(impl->channels);
  impl->list.mBuffers[0].mDataByteSize = static_cast<UInt32>(frames * impl->channels * sizeof(float));
  impl->list.mBuffers[0].mData = impl->interleaved.data();
  const OSStatus s = AudioUnitRender(impl->instance, flags, time, bus, frames, &impl->list);
  if (s != noErr) return s;
  // The device's first channel.
  const float * in = impl->interleaved.data();
  for (size_t i = 0; i < frames; i++) impl->mono[i] = in[i * impl->channels];
  impl->capture(impl->self, impl->mono.data(), frames);
  return noErr;
}

} // namespace

vector<Device>
inputDevices() {
  return hal::devices(kAudioObjectPropertyScopeInput);
}

bool
inputDeviceExists(const string & uid) {
  return hal::deviceForUid(uid, kAudioObjectPropertyScopeInput) != 0;
}

Input::Input() : impl_(make_unique<Impl>()) { }

Input::~Input() = default;

unique_ptr<Input>
Input::open(const string & device_uid, size_t wanted_buffer_frames, InputConfig & config, string & error) {
  AudioDeviceID chosen = 0;
  if (device_uid.empty()) {
    chosen = u32Property(kAudioObjectSystemObject, kAudioHardwarePropertyDefaultInputDevice);
    if (!chosen) {
      error = "no input device";
      return nullptr;
    }
  } else {
    chosen = deviceForUid(device_uid, kAudioObjectPropertyScopeInput);
    if (!chosen) {
      error = "no input device " + device_uid;
      return nullptr;
    }
  }
  AudioComponentDescription description = {};
  description.componentType = kAudioUnitType_Output;
  description.componentSubType = kAudioUnitSubType_HALOutput;
  description.componentManufacturer = kAudioUnitManufacturer_Apple;
  AudioComponent component = AudioComponentFindNext(nullptr, &description);
  if (!component) {
    error = "no input unit";
    return nullptr;
  }
  unique_ptr<Input> input(new Input());
  Impl & impl = *input->impl_;
  OSStatus s = AudioComponentInstanceNew(component, &impl.instance);
  if (s != noErr) {
    impl.instance = nullptr;
    error = failure("opening the input unit", s);
    return nullptr;
  }

  // Input on, output off, before the device is chosen.
  UInt32 on = 1, off = 0;
  s = AudioUnitSetProperty(impl.instance, kAudioOutputUnitProperty_EnableIO, kAudioUnitScope_Input, 1, &on, sizeof(on));
  if (s == noErr) s = AudioUnitSetProperty(impl.instance, kAudioOutputUnitProperty_EnableIO, kAudioUnitScope_Output, 0, &off, sizeof(off));
  if (s != noErr) {
    error = failure("enabling input", s);
    return nullptr;
  }
  s = AudioUnitSetProperty(impl.instance, kAudioOutputUnitProperty_CurrentDevice, kAudioUnitScope_Global, 0, &chosen, sizeof(chosen));
  if (s != noErr) {
    error = failure("choosing the input device", s);
    return nullptr;
  }
  impl.device = chosen;

  // What the hardware gives: its rate and channel count. The unit converts the
  // sample format, not the rate (see CoreAudioAudio, which does).
  AudioStreamBasicDescription hardware = {};
  UInt32 size = sizeof(hardware);
  s = AudioUnitGetProperty(impl.instance, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Input, 1, &hardware, &size);
  if (s != noErr || hardware.mSampleRate < 8000 || hardware.mChannelsPerFrame == 0) {
    error = failure("reading the input format", s);
    return nullptr;
  }
  config.device_rate = static_cast<int>(hardware.mSampleRate);
  impl.channels = hardware.mChannelsPerFrame;
  AudioStreamBasicDescription format = {};
  format.mSampleRate = hardware.mSampleRate;
  format.mFormatID = kAudioFormatLinearPCM;
  format.mFormatFlags = kAudioFormatFlagIsFloat | kAudioFormatFlagIsPacked;
  format.mChannelsPerFrame = hardware.mChannelsPerFrame;
  format.mBitsPerChannel = 32;
  format.mBytesPerFrame = hardware.mChannelsPerFrame * sizeof(float);
  format.mFramesPerPacket = 1;
  format.mBytesPerPacket = format.mBytesPerFrame;
  s = AudioUnitSetProperty(impl.instance, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Output, 1, &format, sizeof(format));
  if (s != noErr) {
    error = failure("setting the input format", s);
    return nullptr;
  }

  // The device's buffer is what each callback holds: as near the period as it goes.
  AudioValueRange range = {};
  UInt32 range_size = sizeof(range);
  auto range_address = address(kAudioDevicePropertyBufferFrameSizeRange);
  UInt32 frames = static_cast<UInt32>(wanted_buffer_frames);
  if (wanted_buffer_frames > 0 && AudioObjectGetPropertyData(chosen, &range_address, 0, nullptr, &range_size, &range) == noErr) {
    frames = static_cast<UInt32>(min(max(static_cast<double>(frames), range.mMinimum), range.mMaximum));
    auto size_address = address(kAudioDevicePropertyBufferFrameSize);
    AudioObjectSetPropertyData(chosen, &size_address, 0, nullptr, sizeof(frames), &frames);
  }
  config.buffer_frames = u32Property(chosen, kAudioDevicePropertyBufferFrameSize);
  UInt32 slice = 0;
  size = sizeof(slice);
  AudioUnitGetProperty(impl.instance, kAudioUnitProperty_MaximumFramesPerSlice, kAudioUnitScope_Global, 0, &slice, &size);
  if (slice < config.buffer_frames) {
    slice = static_cast<UInt32>(config.buffer_frames);
    AudioUnitSetProperty(impl.instance, kAudioUnitProperty_MaximumFramesPerSlice, kAudioUnitScope_Global, 0, &slice, sizeof(slice));
  }
  config.max_frames = slice;
  impl.max_frames = slice;
  impl.interleaved.assign(slice * impl.channels, 0.0f);
  impl.mono.assign(slice, 0.0f);

  AURenderCallbackStruct callback = {};
  callback.inputProc = [](void * ref, AudioUnitRenderActionFlags * flags, const AudioTimeStamp * time, UInt32 bus, UInt32 count, AudioBufferList * list) {
    return inputCallback(ref, flags, time, bus, count, list);
  };
  callback.inputProcRefCon = &impl;
  s = AudioUnitSetProperty(impl.instance, kAudioOutputUnitProperty_SetInputCallback, kAudioUnitScope_Global, 0, &callback, sizeof(callback));
  if (s != noErr) {
    error = failure("setting the input callback", s);
    return nullptr;
  }

  // Unplugging stops the callbacks without any error to see: ask to be told.
  impl.watched_address = address(kAudioDevicePropertyDeviceIsAlive);
  auto shared = impl.shared;
  impl.listener = Block_copy(^(UInt32, const AudioObjectPropertyAddress *) {
    CallbackGate::Entry entry(shared->gate);
    if (!entry) return;
    if (u32Property(chosen, kAudioDevicePropertyDeviceIsAlive) != 0) return;
    shared->lost.store(true);
    if (shared->hook) shared->hook(shared->context);
  });
  AudioObjectAddPropertyListenerBlock(chosen, &impl.watched_address, dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), impl.listener);

  s = AudioUnitInitialize(impl.instance);
  if (s != noErr) {
    error = failure("initializing the input unit", s);
    return nullptr;
  }
  impl.initialized = true;
  return input;
}

void
Input::setLostHook(void (*hook)(void *), void * context) {
  impl_->shared->hook = hook;
  impl_->shared->context = context;
}

bool
Input::lost() const {
  return impl_->shared->lost.load();
}

bool
Input::start(CaptureFn capture, void * self, string & error) {
  Impl & impl = *impl_;
  if (impl.started) return true;
  // Set before the unit runs, which orders them for its thread.
  impl.capture = capture;
  impl.self = self;
  const OSStatus s = AudioOutputUnitStart(impl.instance);
  if (s != noErr) {
    error = failure("starting the input", s);
    return false;
  }
  impl.started = true;
  return true;
}

void
Input::stop() {
  Impl & impl = *impl_;
  if (!impl.started) return;
  AudioOutputUnitStop(impl.instance);
  impl.started = false;
}

size_t
Input::latencyFrames() const {
  size_t frames = 0;
  const AudioDeviceID id = impl_->device;
  const auto input = kAudioObjectPropertyScopeInput;
  frames += u32Property(id, kAudioDevicePropertyLatency, input);
  frames += u32Property(id, kAudioDevicePropertySafetyOffset, input);
  frames += u32Property(id, kAudioDevicePropertyBufferFrameSize);
  AudioObjectID stream = 0;
  UInt32 size = sizeof(stream);
  auto streams = address(kAudioDevicePropertyStreams, input);
  if (AudioObjectGetPropertyData(id, &streams, 0, nullptr, &size, &stream) == noErr) frames += u32Property(stream, kAudioStreamPropertyLatency);
  return frames;
}

} // namespace coreaudio
