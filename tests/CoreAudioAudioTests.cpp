// CoreAudioAudio against a stand-in for the system's output unit: the real one
// (CoreAudioOutput.cpp) needs a Mac. What is checked is this program's side of
// the device: the ring's size, the order things are closed in, the counts, and
// switching. Only built where Core Audio is not.
#ifndef SYNTH_HAVE_COREAUDIO

#include "TestFramework.h"

#include "../src/audio/AudioBuffer.h"
#include "../src/audio/CoreAudioAudio.h"
#include "../src/audio/CoreAudioInput.h"
#include "../src/util/Logger.h"

#include <atomic>
#include <cmath>
#include <chrono>
#include <set>
#include <thread>

using namespace std;

namespace coreaudio {

namespace {

struct Control {
  size_t buffer_frames = 256;
  int rate = 48000;
  size_t latency = 100;
  set<string> devices = {"usb", "built-in"};
  bool fail_open = false, fail_start = false;
  // Run the callback on a thread of its own, as the system does.
  bool threaded = false;
  size_t thread_frames = 256;
  atomic<int> live{0};
  atomic<uint64_t> thread_callbacks{0};
  // The newest unit's hook, and whether a device that is not the default was lost.
  atomic<bool> lost{false};
  void (*hook)(void *) = nullptr;
  void * hook_context = nullptr;
  vector<string> opened;
  vector<bool> adopted;
  // The input side.
  set<string> input_devices = {"mic", "usb"};
  bool fail_input_open = false, fail_input_start = false, threaded_input = false;
  int input_rate = 48000;
  size_t input_buffer = 256, input_latency = 50;
  atomic<int> live_inputs{0};
  atomic<uint64_t> input_thread_feeds{0};
  atomic<bool> input_lost{false};
  void (*input_hook)(void *) = nullptr;
  void * input_hook_context = nullptr;
  vector<string> inputs_opened;
  atomic<bool> input_started{false};
  CaptureFn capture_fn = nullptr;
  void * capture_self = nullptr;
  // The newest unit's callback, for a test to call on its own thread.
  RenderFn fn = nullptr;
  void * ring = nullptr;
  int channels = 2;
};

Control & control() {
  static Control c;
  return c;
}

} // namespace

struct Output::Impl {
  thread worker;
  atomic<bool> stop{false};
  Impl() { control().live++; }
  ~Impl() {
    stop = true;
    if (worker.joinable()) worker.join();
    control().live--;
  }
};

Output::Output() : impl_(make_unique<Impl>()) { }
Output::~Output() = default;

vector<Device> outputDevices() { return {}; }
bool outputDeviceExists(const string & uid) { return control().devices.count(uid) != 0; }

unique_ptr<Output>
Output::open(const string & uid, int channels, int rate, bool adopt_rate, size_t, Config & config, string & error) {
  auto & c = control();
  if (c.fail_open || (!uid.empty() && !c.devices.count(uid))) {
    error = "refused";
    return nullptr;
  }
  c.opened.push_back(uid);
  c.lost = false;
  c.adopted.push_back(adopt_rate);
  c.channels = channels;
  config.rate = adopt_rate ? c.rate : rate;
  config.buffer_frames = c.buffer_frames;
  config.max_frames = c.buffer_frames;
  return unique_ptr<Output>(new Output());
}

bool
Output::start(RenderFn render, void * self, string & error) {
  auto & c = control();
  if (c.fail_start) {
    error = "would not start";
    return false;
  }
  c.fn = render;
  c.ring = self;
  if (c.threaded) {
    const size_t channels = static_cast<size_t>(c.channels);
    impl_->worker = thread([render, self, channels, impl = impl_.get()] {
      vector<float> out(control().thread_frames * channels);
      while (!impl->stop) {
        render(self, out.data(), control().thread_frames);
        control().thread_callbacks++;
      }
    });
  }
  return true;
}

void
Output::setLostHook(void (*hook)(void *), void * context) {
  control().hook = hook;
  control().hook_context = context;
}

bool
Output::lost() const {
  return control().lost;
}

size_t
Output::latencyFrames() const {
  return control().latency;
}


struct Input::Impl {
  thread worker;
  atomic<bool> stop{false};
  Impl() { control().live_inputs++; }
  ~Impl() {
    stop = true;
    if (worker.joinable()) worker.join();
    control().live_inputs--;
  }
};

Input::Input() : impl_(make_unique<Impl>()) { }
Input::~Input() = default;

vector<Device> inputDevices() { return {}; }
bool inputDeviceExists(const string & uid) { return control().input_devices.count(uid) != 0; }

unique_ptr<Input>
Input::open(const string & uid, size_t, InputConfig & config, string & error) {
  auto & c = control();
  if (c.fail_input_open || (!uid.empty() && !c.input_devices.count(uid))) {
    error = "refused";
    return nullptr;
  }
  c.inputs_opened.push_back(uid);
  c.input_lost = false;
  config.device_rate = c.input_rate;
  config.buffer_frames = c.input_buffer;
  config.max_frames = c.input_buffer * 2;
  return unique_ptr<Input>(new Input());
}

void
Input::setLostHook(void (*hook)(void *), void * context) {
  control().input_hook = hook;
  control().input_hook_context = context;
}

bool
Input::lost() const {
  return control().input_lost;
}

bool
Input::start(CaptureFn capture, void * self, string & error) {
  auto & c = control();
  if (c.fail_input_start) {
    error = "would not start";
    return false;
  }
  c.capture_fn = capture;
  c.capture_self = self;
  c.input_started = true;
  if (c.threaded_input) {
    impl_->stop = false;
    impl_->worker = thread([capture, self, impl = impl_.get()] {
      vector<float> block(control().input_buffer, 0.25f);
      while (!impl->stop) {
        capture(self, block.data(), block.size());
        control().input_thread_feeds++;
      }
    });
  }
  return true;
}

void
Input::stop() {
  control().input_started = false;
  impl_->stop = true;
  if (impl_->worker.joinable()) impl_->worker.join();
}

size_t
Input::latencyFrames() const {
  return control().input_latency;
}

} // namespace coreaudio

namespace {

struct Log : Logger {
  vector<string> lines;
  void log(string s) override { lines.push_back(std::move(s)); }
  bool has(const string & part) const {
    for (auto & l : lines) {
      if (l.find(part) != string::npos) return true;
    }
    return false;
  }
};

struct Rig {
  Log log;
  unique_ptr<CoreAudioAudio> audio;
  explicit Rig(int periods = 2, size_t period = 256, const string & playback = string(), const string & capture = string()) {
    auto & c = coreaudio::control();
    c.opened.clear();
    c.adopted.clear();
    c.fail_open = c.fail_start = c.threaded = false;
    c.fn = nullptr;
    c.inputs_opened.clear();
    c.input_started = false;
    c.capture_fn = nullptr;
    BufferRequest request;
    request.period_frames = period;
    request.periods = periods;
    audio = make_unique<CoreAudioAudio>(48000, 2, request);
    DeviceSettings settings;
    settings.playback = playback;
    settings.capture = capture;
    audio->initialize(log, settings);
  }
  // What the system's thread does: asks for a buffer.
  void callback(size_t frames) {
    vector<float> out(frames * 2);
    coreaudio::control().fn(coreaudio::control().ring, out.data(), frames);
  }
  // What the input device's thread does: delivers captured frames.
  void feed(const vector<float> & frames) {
    auto & c = coreaudio::control();
    if (c.input_started) c.capture_fn(c.capture_self, frames.data(), frames.size());
  }
  void feedValue(size_t frames, float value) { feed(vector<float>(frames, value)); }
  // A full output ring, so wait() reports no room and only capture or a wake ends it.
  void fillPlayback() { play(audio->getBufferFrames()); }
  void play(size_t frames) {
    AudioBuffer buffer(2, static_cast<int>(frames));
    audio->play(buffer, log);
  }
};

} // namespace

TEST(core_audio_adopts_the_device_rate_and_sizes_the_ring_from_its_buffer) {
  auto & c = coreaudio::control();
  c.rate = 44100;
  c.buffer_frames = 1024;
  Rig rig;
  CHECK(rig.audio->getFrequency() == 44100);
  CHECK(rig.audio->getFrameCount() == 256);
  // One callback of 1024 and a block ahead of it: five periods, not two.
  CHECK(rig.audio->getBufferFrames() == OutputRing::capacityFor(256, 2, 1024));
  CHECK(rig.audio->getBufferFrames() == 1280);
  c.rate = 48000;
  c.buffer_frames = 256;
}

TEST(core_audio_keeps_the_ring_at_the_requested_latency_when_the_device_agrees) {
  auto & c = coreaudio::control();
  c.buffer_frames = 256;
  Rig rig;
  CHECK(rig.audio->getBufferFrames() == 512);
  Rig three(3, 128);
  c.buffer_frames = 128;
  Rig small(3, 128);
  CHECK(small.audio->getBufferFrames() == 384);
  c.buffer_frames = 256;
}

TEST(core_audio_a_callback_larger_than_the_period_does_not_underrun_in_steady_state) {
  auto & c = coreaudio::control();
  c.buffer_frames = 1024;
  Rig rig;
  Notifier wake;
  for (int turn = 0; turn < 40; turn++) {
    while (rig.audio->wait(wake, false, 0).playback) rig.play(256);
    if (turn > 0) rig.callback(1024);
  }
  CHECK(rig.audio->xrunCount() == 0);
  c.buffer_frames = 256;
}

TEST(core_audio_wait_says_when_a_block_fits_and_wakes_for_the_notifier) {
  Rig rig;
  Notifier wake;
  CHECK(rig.audio->wait(wake, false, 0).playback);
  rig.play(256);
  rig.play(256);
  auto full = rig.audio->wait(wake, false, 5);
  CHECK(!full.playback && !full.woken);
  wake.signal();
  CHECK(rig.audio->wait(wake, false, 1000).woken);
  wake.clear();
  // The device takes a block: room, raised from its thread.
  rig.callback(256);
  CHECK(rig.audio->wait(wake, false, 1000).playback);
}

TEST(core_audio_xruns_count_callbacks_that_found_too_little_and_never_shrink) {
  Rig rig;
  rig.callback(256); // before the first block: the start
  CHECK(rig.audio->xrunCount() == 0);
  rig.play(256);
  rig.callback(256);
  CHECK(rig.audio->xrunCount() == 0);
  rig.callback(256);
  CHECK(rig.audio->xrunCount() == 1);
  rig.callback(100);
  CHECK(rig.audio->xrunCount() == 2);
  // A switch starts a new ring: the count goes on from where it was.
  CHECK(rig.audio->setPlaybackDevice(coreAudioSpec("usb"), rig.log));
  CHECK(rig.audio->xrunCount() == 2);
  rig.play(256);
  rig.callback(256);
  rig.callback(256);
  CHECK(rig.audio->xrunCount() == 3);
}

TEST(core_audio_delay_is_what_is_queued_plus_what_the_device_adds) {
  auto & c = coreaudio::control();
  c.latency = 77;
  Rig rig;
  CHECK(rig.audio->getPlaybackDelayFrames() == 77);
  rig.play(256);
  CHECK(rig.audio->getPlaybackDelayFrames() == 256 + 77);
  rig.callback(100);
  CHECK(rig.audio->getPlaybackDelayFrames() == 156 + 77);
  c.latency = 100;
}

TEST(core_audio_switching_keeps_the_rate_and_drops_the_old_output) {
  auto & c = coreaudio::control();
  c.rate = 44100;
  Rig rig;
  CHECK(rig.audio->getFrequency() == 44100);
  CHECK(c.live == 1);
  c.rate = 96000;
  CHECK(rig.audio->setPlaybackDevice(coreAudioSpec("usb"), rig.log));
  // The song's rate stays; the system converts.
  CHECK(rig.audio->getFrequency() == 44100);
  CHECK(c.live == 1);
  CHECK(c.opened.back() == "usb" && !c.adopted.back());
  CHECK(rig.audio->getPlaybackDeviceName() == coreAudioSpec("usb"));
  // Back to the default.
  CHECK(rig.audio->setPlaybackDevice("", rig.log));
  CHECK(c.opened.back().empty());
  CHECK(rig.audio->getPlaybackDeviceName() == "default");
  // The same again opens nothing.
  const size_t opens = c.opened.size();
  CHECK(rig.audio->setPlaybackDevice("default", rig.log));
  CHECK(c.opened.size() == opens);
  c.rate = 48000;
}

TEST(core_audio_a_refused_switch_keeps_the_device_that_plays) {
  auto & c = coreaudio::control();
  Rig rig;
  rig.play(256);
  CHECK(!rig.audio->setPlaybackDevice(coreAudioSpec("gone"), rig.log));
  CHECK(!rig.audio->setPlaybackDevice("not a core audio name", rig.log));
  c.fail_start = true;
  CHECK(!rig.audio->setPlaybackDevice(coreAudioSpec("usb"), rig.log));
  c.fail_start = false;
  CHECK(c.live == 1);
  CHECK(rig.audio->getPlaybackDeviceName() == "default");
  // What was queued is still there for the device that plays.
  CHECK(rig.audio->getPlaybackDelayFrames() == 256 + static_cast<int>(c.latency));
}

TEST(core_audio_starts_on_the_saved_device_or_the_default_when_it_is_gone) {
  auto & c = coreaudio::control();
  Rig named(2, 256, coreAudioSpec("usb"));
  CHECK(c.opened.back() == "usb");
  CHECK(named.audio->getPlaybackDeviceName() == coreAudioSpec("usb"));
  Rig missing(2, 256, coreAudioSpec("unplugged"));
  CHECK(c.opened.back().empty());
  CHECK(missing.log.has("not available"));
  CHECK(missing.audio->getPlaybackDeviceName() == "default");
}

TEST(core_audio_initialising_again_closes_the_first_output) {
  auto & c = coreaudio::control();
  Rig rig;
  CHECK(c.live == 1);
  rig.audio->initialize(rig.log, DeviceSettings());
  CHECK(c.live == 1);
}

TEST(core_audio_with_no_device_paces_the_caller_and_recovers_on_a_switch) {
  auto & c = coreaudio::control();
  Rig rig;
  c.fail_open = true;
  rig.audio->initialize(rig.log, DeviceSettings());
  CHECK(c.live == 0);
  Notifier wake;
  CHECK(rig.audio->wait(wake, false, 0).playback);
  const auto start = chrono::steady_clock::now();
  rig.play(480);
  CHECK(chrono::steady_clock::now() - start >= chrono::milliseconds(9));
  CHECK(rig.log.has("no audio output") || rig.log.has("There is no audio output"));
  c.fail_open = false;
  CHECK(rig.audio->setPlaybackDevice("", rig.log));
  CHECK(c.live == 1);
}

TEST(core_audio_shutdown_while_the_device_thread_is_calling_back) {
  auto & c = coreaudio::control();
  for (int round = 0; round < 10; round++) {
    Rig rig;
    c.threaded = true;
    c.thread_callbacks = 0;
    rig.audio->initialize(rig.log, DeviceSettings());
    while (c.thread_callbacks < 5) this_thread::yield();
    // A switch with the thread running, then destruction with it running.
    CHECK(rig.audio->setPlaybackDevice(coreAudioSpec("usb"), rig.log));
    while (c.thread_callbacks < 10) this_thread::yield();
    rig.audio.reset();
    CHECK(c.live == 0);
    c.threaded = false;
  }
}

namespace {
// What the system's thread does when a device goes away.
void unplug() {
  auto & c = coreaudio::control();
  c.lost = true;
  c.hook(c.hook_context);
}
} // namespace

TEST(core_audio_a_lost_device_wakes_a_wait_with_no_timeout_and_play_moves_to_the_default) {
  auto & c = coreaudio::control();
  Rig rig(2, 256, coreAudioSpec("usb"));
  Notifier wake;
  rig.play(256);
  rig.play(256);
  CHECK(!rig.audio->wait(wake, false, 0).playback); // full
  thread device([] {
    this_thread::sleep_for(chrono::milliseconds(20));
    unplug();
  });
  const auto start = chrono::steady_clock::now();
  auto result = rig.audio->wait(wake, false, 10000);
  device.join();
  CHECK(result.playback);
  CHECK(chrono::steady_clock::now() - start < chrono::seconds(5));

  rig.play(256);
  CHECK(c.opened.back().empty()); // the default
  CHECK(c.live == 1);
  CHECK(rig.audio->getPlaybackDeviceName() == "default");
  CHECK(rig.log.has("is gone"));
  // The block went to the output that plays now.
  CHECK(rig.audio->getPlaybackDelayFrames() == 256 + static_cast<int>(c.latency));
  CHECK(!rig.audio->wait(wake, false, 0).woken);
}

TEST(core_audio_returns_to_the_chosen_device_once_it_reappears) {
  auto & c = coreaudio::control();
  Rig rig(2, 256, coreAudioSpec("usb"));
  unplug();
  c.devices.erase("usb");
  for (int i = 0; i < 400; i++) rig.play(256);
  CHECK(rig.audio->getPlaybackDeviceName() == "default");
  CHECK(c.live == 1);
  c.devices.insert("usb");
  for (int i = 0; i < 400; i++) rig.play(256);
  CHECK(rig.audio->getPlaybackDeviceName() == coreAudioSpec("usb"));
  CHECK(c.opened.back() == "usb");
  CHECK(c.live == 1);
  CHECK(rig.log.has("is back"));
  // Back on it: no more searching.
  const size_t opens = c.opened.size();
  for (int i = 0; i < 400; i++) rig.play(256);
  CHECK(c.opened.size() == opens);
}

TEST(core_audio_returns_to_a_saved_device_that_was_missing_at_start) {
  auto & c = coreaudio::control();
  Rig rig(2, 256, coreAudioSpec("late"));
  CHECK(rig.audio->getPlaybackDeviceName() == "default");
  c.devices.insert("late");
  for (int i = 0; i < 400; i++) rig.play(256);
  CHECK(rig.audio->getPlaybackDeviceName() == coreAudioSpec("late"));
  c.devices.erase("late");
}

TEST(core_audio_a_device_picked_after_a_loss_ends_the_search_for_the_old_one) {
  auto & c = coreaudio::control();
  Rig rig(2, 256, coreAudioSpec("usb"));
  unplug();
  c.devices.erase("usb");
  rig.play(256);
  CHECK(rig.audio->setPlaybackDevice(coreAudioSpec("built-in"), rig.log));
  c.devices.insert("usb");
  for (int i = 0; i < 400; i++) rig.play(256);
  CHECK(rig.audio->getPlaybackDeviceName() == coreAudioSpec("built-in"));
}

TEST(core_audio_choosing_the_default_after_a_loss_does_not_bring_the_old_device_back) {
  auto & c = coreaudio::control();
  Rig rig(2, 256, coreAudioSpec("usb"));
  unplug();
  c.devices.erase("usb");
  rig.play(256);
  CHECK(rig.audio->setPlaybackDevice("", rig.log));
  c.devices.insert("usb");
  for (int i = 0; i < 400; i++) rig.play(256);
  CHECK(rig.audio->getPlaybackDeviceName() == "default");
}

TEST(core_audio_a_lost_device_with_no_default_to_fall_back_on_leaves_the_caller_paced) {
  auto & c = coreaudio::control();
  Rig rig(2, 256, coreAudioSpec("usb"));
  unplug();
  c.fail_open = true;
  const auto start = chrono::steady_clock::now();
  rig.play(480);
  CHECK(chrono::steady_clock::now() - start >= chrono::milliseconds(9));
  CHECK(c.live == 0);
  Notifier wake;
  CHECK(rig.audio->wait(wake, false, 0).playback);
  c.fail_open = false;
  CHECK(rig.audio->setPlaybackDevice(coreAudioSpec("built-in"), rig.log));
  CHECK(c.live == 1);
}

TEST(core_audio_the_xrun_count_goes_on_across_a_lost_device) {
  Rig rig(2, 256, coreAudioSpec("usb"));
  rig.play(256);
  rig.callback(256);
  rig.callback(256);
  CHECK(rig.audio->xrunCount() == 1);
  unplug();
  rig.play(256);
  CHECK(rig.audio->xrunCount() == 1);
}

namespace {
void resetInput() {
  auto & c = coreaudio::control();
  c.fail_input_open = c.fail_input_start = c.threaded_input = false;
  c.input_rate = 48000;
  c.input_buffer = 256;
  c.input_latency = 50;
}
void unplugInput() {
  auto & c = coreaudio::control();
  c.input_lost = true;
  c.input_hook(c.input_hook_context);
}
} // namespace

TEST(core_audio_opens_the_input_but_captures_nothing_until_a_take_starts) {
  resetInput();
  auto & c = coreaudio::control();
  Rig rig;
  CHECK(rig.audio->hasCaptureDevice());
  CHECK(rig.audio->getCaptureDeviceName() == "default");
  CHECK(c.live_inputs == 1);
  CHECK(!c.input_started);
  rig.audio->startRecording();
  CHECK(c.input_started);
  rig.audio->stopRecording();
  CHECK(!c.input_started);
}

TEST(core_audio_without_an_input_device_has_no_capture_and_does_not_stall) {
  resetInput();
  auto & c = coreaudio::control();
  c.fail_input_open = true;
  Rig rig;
  c.fail_input_open = false;
  CHECK(!rig.audio->hasCaptureDevice());
  CHECK(rig.audio->getCaptureDeviceName().empty());
  Notifier wake;
  CHECK(!rig.audio->wait(wake, true, 5).capture);
  rig.audio->startRecording();
  CHECK(rig.audio->record(rig.log).numberOfFrames() == 0);
  CHECK(rig.audio->getCaptureDelayFrames() == 0);
}

TEST(core_audio_capture_is_ready_once_a_block_is_queued_and_record_returns_it_in_order) {
  resetInput();
  Rig rig;
  Notifier wake;
  rig.fillPlayback();
  rig.audio->startRecording();
  vector<float> first(128), second(128);
  for (size_t i = 0; i < 128; i++) {
    first[i] = static_cast<float>(i);
    second[i] = static_cast<float>(128 + i);
  }
  rig.feed(first);
  CHECK(!rig.audio->wait(wake, true, 0).capture);
  rig.feed(second);
  CHECK(rig.audio->wait(wake, true, 0).capture);
  // Capture is not reported when it is not asked for.
  CHECK(!rig.audio->wait(wake, false, 0).capture);
  auto data = rig.audio->record(rig.log);
  CHECK(data.numberOfChannels() == 1 && data.numberOfFrames() == 256);
  for (int i = 0; i < 256; i++) CHECK(data.getChannelData(0)[i] == static_cast<float>(i));
  CHECK(rig.audio->record(rig.log).numberOfFrames() == 0);
  CHECK(!rig.audio->wait(wake, true, 0).capture);
}

TEST(core_audio_a_wait_with_no_timeout_wakes_when_the_input_delivers_a_block) {
  resetInput();
  Rig rig;
  Notifier wake;
  rig.fillPlayback();
  rig.audio->startRecording();
  thread device([&rig] {
    this_thread::sleep_for(chrono::milliseconds(20));
    rig.feedValue(256, 0.5f);
  });
  auto result = rig.audio->wait(wake, true, 10000);
  device.join();
  CHECK(result.capture);
  CHECK(rig.audio->record(rig.log).numberOfFrames() == 256);
}

TEST(core_audio_capture_is_brought_to_the_songs_rate) {
  resetInput();
  auto & c = coreaudio::control();
  c.input_rate = 44100;
  c.input_buffer = 441;
  Rig rig;
  CHECK(rig.audio->getFrequency() == 48000);
  rig.audio->startRecording();
  vector<float> all;
  for (int block = 0; block < 100; block++) {
    vector<float> in(441);
    for (size_t i = 0; i < in.size(); i++) in[i] = static_cast<float>(sin(6.283185307179586 * 1000.0 * static_cast<double>(block * 441 + static_cast<int>(i)) / 44100.0));
    rig.feed(in);
    auto data = rig.audio->record(rig.log);
    for (int i = 0; i < data.numberOfFrames(); i++) all.push_back(data.getChannelData(0)[i]);
  }
  // One second of input is a second of output, less what is inside the filter.
  CHECK(all.size() > 48000 - 40 && all.size() < 48000 + 5);
  double worst = 0;
  for (size_t m = 200; m + 200 < all.size(); m++) worst = max(worst, fabs(static_cast<double>(all[m]) - sin(6.283185307179586 * 1000.0 * static_cast<double>(m) / 48000.0)));
  CHECK(worst < 0.01);
  c.input_rate = 48000;
  c.input_buffer = 256;
}

TEST(core_audio_stopping_a_take_drops_what_was_queued_and_the_next_starts_clean) {
  resetInput();
  Rig rig;
  rig.audio->startRecording();
  rig.feedValue(300, 1.0f);
  rig.audio->stopRecording();
  rig.audio->startRecording();
  CHECK(rig.audio->record(rig.log).numberOfFrames() == 0);
  rig.feedValue(256, 2.0f);
  auto data = rig.audio->record(rig.log);
  CHECK(data.numberOfFrames() == 256 && data.getChannelData(0)[0] == 2.0f);
}

TEST(core_audio_input_that_is_not_read_in_time_is_lost_and_counted) {
  resetInput();
  Rig rig;
  rig.audio->startRecording();
  CHECK(rig.audio->captureOverrunCount() == 0);
  // The ring holds many blocks; far more than that unread overruns.
  for (int i = 0; i < 200; i++) rig.feedValue(256, 0.1f);
  CHECK(rig.audio->captureOverrunCount() > 0);
  CHECK(rig.audio->xrunCount() == 0); // playback's own count is its own
  CHECK(rig.audio->record(rig.log).numberOfFrames() > 0);
}

TEST(core_audio_capture_delay_is_what_is_queued_plus_the_devices_scaled_to_the_songs_rate) {
  resetInput();
  auto & c = coreaudio::control();
  c.input_latency = 96;
  Rig rig;
  CHECK(rig.audio->getCaptureDelayFrames() == 0); // not recording
  rig.audio->startRecording();
  CHECK(rig.audio->getCaptureDelayFrames() == 96);
  rig.feedValue(100, 0.0f);
  CHECK(rig.audio->getCaptureDelayFrames() == 196);
  c.input_rate = 24000;
  Rig half;
  half.audio->startRecording();
  // The device's 96 frames are twice as many of the song's, plus the filter's reach.
  CHECK(half.audio->getCaptureDelayFrames() == (96 + dsp::StreamResampler::kHalfTaps) * 2);
  c.input_rate = 48000;
  c.input_latency = 50;
}

TEST(core_audio_switching_the_input_during_a_take_carries_it_on) {
  resetInput();
  auto & c = coreaudio::control();
  Rig rig;
  rig.audio->startRecording();
  rig.feedValue(256, 1.0f);
  CHECK(rig.audio->setCaptureDevice(coreAudioSpec("usb"), rig.log));
  CHECK(c.live_inputs == 1);
  CHECK(c.inputs_opened.back() == "usb");
  CHECK(rig.audio->getCaptureDeviceName() == coreAudioSpec("usb"));
  CHECK(c.input_started);
  rig.feedValue(256, 2.0f);
  auto data = rig.audio->record(rig.log);
  CHECK(data.numberOfFrames() == 256 && data.getChannelData(0)[0] == 2.0f);
  // Same again: nothing opened.
  const size_t opens = c.inputs_opened.size();
  CHECK(rig.audio->setCaptureDevice(coreAudioSpec("usb"), rig.log));
  CHECK(c.inputs_opened.size() == opens);
  CHECK(rig.audio->setCaptureDevice("", rig.log));
  CHECK(rig.audio->getCaptureDeviceName() == "default");
}

TEST(core_audio_a_refused_input_switch_keeps_the_one_that_captures) {
  resetInput();
  auto & c = coreaudio::control();
  Rig rig;
  CHECK(!rig.audio->setCaptureDevice(coreAudioSpec("gone"), rig.log));
  CHECK(!rig.audio->setCaptureDevice("pw:node", rig.log));
  c.fail_input_start = true;
  rig.audio->startRecording(); // refused: not capturing
  c.fail_input_start = false;
  CHECK(c.live_inputs == 1);
  CHECK(rig.audio->getCaptureDeviceName() == "default");
  CHECK(rig.audio->hasCaptureDevice());
}

TEST(core_audio_starts_on_the_saved_input_or_the_default_when_it_is_gone) {
  resetInput();
  auto & c = coreaudio::control();
  Rig named(2, 256, string(), coreAudioSpec("usb"));
  CHECK(c.inputs_opened.back() == "usb");
  Rig missing(2, 256, string(), coreAudioSpec("unplugged"));
  CHECK(c.inputs_opened.back().empty());
  CHECK(missing.log.has("not available"));
  CHECK(missing.audio->getCaptureDeviceName() == "default");
}

TEST(core_audio_a_lost_input_wakes_a_wait_and_record_moves_to_the_default_mid_take) {
  resetInput();
  auto & c = coreaudio::control();
  Rig rig(2, 256, string(), coreAudioSpec("usb"));
  Notifier wake;
  rig.fillPlayback();
  rig.audio->startRecording();
  thread device([] {
    this_thread::sleep_for(chrono::milliseconds(20));
    unplugInput();
  });
  auto result = rig.audio->wait(wake, true, 10000);
  device.join();
  CHECK(result.capture);
  rig.audio->record(rig.log);
  CHECK(rig.log.has("Capture device") && rig.log.has("is gone"));
  CHECK(c.inputs_opened.back().empty());
  CHECK(c.live_inputs == 1);
  CHECK(rig.audio->getCaptureDeviceName() == "default");
  CHECK(c.input_started); // the take goes on
  rig.feedValue(256, 3.0f);
  CHECK(rig.audio->record(rig.log).getChannelData(0)[0] == 3.0f);
}

TEST(core_audio_a_lost_input_with_no_default_leaves_recording_unavailable) {
  resetInput();
  auto & c = coreaudio::control();
  Rig rig;
  rig.audio->startRecording();
  unplugInput();
  c.fail_input_open = true;
  auto data = rig.audio->record(rig.log);
  c.fail_input_open = false;
  CHECK(data.numberOfFrames() == 0);
  CHECK(!rig.audio->hasCaptureDevice());
  CHECK(c.live_inputs == 0);
  CHECK(rig.audio->getCaptureDelayFrames() == 0);
  // A device chosen later brings it back.
  CHECK(rig.audio->setCaptureDevice(coreAudioSpec("mic"), rig.log));
  CHECK(rig.audio->hasCaptureDevice());
}

TEST(core_audio_initialising_again_closes_the_first_input) {
  resetInput();
  auto & c = coreaudio::control();
  Rig rig;
  CHECK(c.live_inputs == 1);
  rig.audio->initialize(rig.log, DeviceSettings());
  CHECK(c.live_inputs == 1);
}

TEST(core_audio_shutdown_and_a_switch_while_the_input_thread_is_feeding) {
  resetInput();
  auto & c = coreaudio::control();
  for (int round = 0; round < 10; round++) {
    Rig rig;
    c.threaded_input = true;
    c.input_thread_feeds = 0;
    rig.audio->startRecording();
    while (c.input_thread_feeds < 5) this_thread::yield();
    CHECK(rig.audio->setCaptureDevice(coreAudioSpec("usb"), rig.log));
    while (c.input_thread_feeds < 10) this_thread::yield();
    vector<float> sink;
    rig.audio->record(rig.log);
    rig.audio->stopRecording();
    rig.audio.reset();
    CHECK(c.live_inputs == 0);
    c.threaded_input = false;
  }
}

#endif
