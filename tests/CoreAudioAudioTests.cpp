// CoreAudioAudio against a stand-in for the system's output unit: the real one
// (CoreAudioOutput.cpp) needs a Mac. What is checked is this program's side of
// the device: the ring's size, the order things are closed in, the counts, and
// switching. Only built where Core Audio is not.
#ifndef SYNTH_HAVE_COREAUDIO

#include "TestFramework.h"

#include "../src/audio/AudioBuffer.h"
#include "../src/audio/CoreAudioAudio.h"
#include "../src/util/Logger.h"

#include <atomic>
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
  explicit Rig(int periods = 2, size_t period = 256, const string & playback = string()) {
    auto & c = coreaudio::control();
    c.opened.clear();
    c.adopted.clear();
    c.fail_open = c.fail_start = c.threaded = false;
    c.fn = nullptr;
    BufferRequest request;
    request.period_frames = period;
    request.periods = periods;
    audio = make_unique<CoreAudioAudio>(48000, 2, request);
    DeviceSettings settings;
    settings.playback = playback;
    audio->initialize(log, settings);
  }
  // What the system's thread does: asks for a buffer.
  void callback(size_t frames) {
    vector<float> out(frames * 2);
    coreaudio::control().fn(coreaudio::control().ring, out.data(), frames);
  }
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

#endif
