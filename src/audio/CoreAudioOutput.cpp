#include "CoreAudioOutput.h"

#include <AudioToolbox/AudioToolbox.h>

using namespace std;

namespace coreaudio {

struct Output::Impl {
  AudioComponentInstance instance = nullptr;
  bool initialized = false, started = false;
  RenderFn render = nullptr;
  void * self = nullptr;
  ~Impl() {
    if (!instance) return;
    if (started) AudioOutputUnitStop(instance);
    if (initialized) AudioUnitUninitialize(instance);
    AudioComponentInstanceDispose(instance);
  }
};

namespace {

OSStatus
callback(void * ref, AudioUnitRenderActionFlags *, const AudioTimeStamp *, UInt32, UInt32 frames, AudioBufferList * io) {
  auto * impl = static_cast<Output::Impl *>(ref);
  // One interleaved buffer: the format asked for in open().
  impl->render(impl->self, static_cast<float *>(io->mBuffers[0].mData), frames);
  return noErr;
}

string
failure(const char * what, OSStatus s) {
  return string(what) + " (" + to_string(static_cast<int>(s)) + ")";
}

} // namespace

Output::Output() : impl_(make_unique<Impl>()) { }

Output::~Output() = default;

unique_ptr<Output>
Output::open(int channels, int wanted, int & rate, RenderFn render, void * self, string & error) {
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
  impl.render = render;
  impl.self = self;
  OSStatus s = AudioComponentInstanceNew(component, &impl.instance);
  if (s != noErr) {
    impl.instance = nullptr;
    error = failure("opening the output unit", s);
    return nullptr;
  }

  // The unit's output side is the hardware: its rate is the device's.
  rate = wanted;
  AudioStreamBasicDescription device = {};
  UInt32 size = sizeof(device);
  if (AudioUnitGetProperty(impl.instance, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Output, 0, &device, &size) == noErr &&
      device.mSampleRate >= 8000) {
    rate = static_cast<int>(device.mSampleRate);
  }

  AudioStreamBasicDescription format = {};
  format.mSampleRate = rate;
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

  AURenderCallbackStruct input = {};
  input.inputProc = [](void * ref, AudioUnitRenderActionFlags * flags, const AudioTimeStamp * time, UInt32 bus, UInt32 frames, AudioBufferList * io) {
    return callback(ref, flags, time, bus, frames, io);
  };
  input.inputProcRefCon = output->impl_.get();
  s = AudioUnitSetProperty(impl.instance, kAudioUnitProperty_SetRenderCallback, kAudioUnitScope_Input, 0, &input, sizeof(input));
  if (s != noErr) {
    error = failure("setting the render callback", s);
    return nullptr;
  }
  s = AudioUnitInitialize(impl.instance);
  if (s != noErr) {
    error = failure("initializing the output unit", s);
    return nullptr;
  }
  impl.initialized = true;
  s = AudioOutputUnitStart(impl.instance);
  if (s != noErr) {
    error = failure("starting the output", s);
    return nullptr;
  }
  impl.started = true;
  return output;
}

double
Output::latencySeconds() const {
  Float64 seconds = 0;
  UInt32 size = sizeof(seconds);
  if (AudioUnitGetProperty(impl_->instance, kAudioUnitProperty_Latency, kAudioUnitScope_Global, 0, &seconds, &size) != noErr) return 0;
  return seconds;
}

} // namespace coreaudio
