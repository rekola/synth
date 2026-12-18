#include "AlsaAudio.h"
#include "PlaybackWriter.h"

#include <string_view>

#include <chrono>

#include "../util/Logger.h"
#include "AudioBuffer.h"
#include "AudioDevices.h"

#include <cstdio>
#include <fmt/core.h>
#include <atomic>
#include <unistd.h>
#include <utility>

using namespace std;

// Canonical ALSA XRUN/suspend recovery (the same shape as alsa-lib's own
// xrun_recovery() helper in its aplay/arecord examples), shared by playback
// and capture: -EPIPE is a plain under/overrun - snd_pcm_prepare() drops the
// stream back to PREPARED, ready to auto-start (playback) or be restarted
// (capture) on the next successful write/read. -ESTRPIPE means the device
// was suspended by the system (e.g. power management) - snd_pcm_resume()
// has to be polled until the hardware actually comes back; if it reports it
// can't resume at all, snd_pcm_prepare() is the same fallback as the EPIPE
// case. Returns 0 (or whatever non-negative snd_pcm_prepare() returned) on
// successful recovery, the negative error code otherwise - callers must not
// assume the stream is usable again without checking this.
static std::atomic<uint64_t> g_xruns{0};
static std::atomic<uint64_t> g_capture_overruns{0};

static int
recoverFromPcmError(Logger & logger, snd_pcm_t * handle, int err, const char * what) {
  if (err == -EPIPE) {
    g_xruns++;
    if (std::string_view(what) == "capture") g_capture_overruns++;
    logger.log(string("XRUN (") + what + ").");
    err = snd_pcm_prepare(handle);
    if (err < 0) logger.log(string("ERROR: Can't recover from XRUN on ") + what + ": " + snd_strerror(err));
  } else if (err == -ESTRPIPE) {
    logger.log(string("Device suspended (") + what + ").");
    // One try, never a wait: a device that has not come back yet is -EAGAIN for the caller to look at again.
    err = snd_pcm_resume(handle);
    if (err == -EAGAIN) return err;
    if (err < 0) {
      err = snd_pcm_prepare(handle);
      if (err < 0) logger.log(string("ERROR: Can't recover from suspend on ") + what + ": " + snd_strerror(err));
    }
  }
  return err;
}

// Opens `name` (a DeviceSettings audio name). A PipeWire node is targeted by
// opening the pipewire PCM plugin through a private one-PCM config naming it -
// the plugin's own capture_node/playback_node setting - so everything after
// the open (period sizes, polling, delay queries, xrun handling) is the same
// ALSA code path as for any other device. The config is scoped to this call,
// not installed globally.
static int
openPcm(snd_pcm_t ** handle, const string & name, snd_pcm_stream_t stream) {
  // Playback never blocks (a write that finds no room says so); capture is only read once it reports data.
  const int mode = stream == SND_PCM_STREAM_PLAYBACK ? SND_PCM_NONBLOCK : 0;
  if (!isPipeWireDevice(name)) {
    return snd_pcm_open(handle, isDefaultDevice(name) ? "default" : name.c_str(), stream, mode);
  }
  auto node = pipeWireNodeName(name);
  // The name goes inside a quoted config string.
  if (node.find_first_of("\"\\\n") != string::npos) return -EINVAL;
  string text = string("pcm.synth_pipewire {\n  type pipewire\n  ") +
                (stream == SND_PCM_STREAM_CAPTURE ? "capture_node" : "playback_node") + " \"" + node + "\"\n}\n";

  snd_config_t * conf = nullptr;
  int r = snd_config_top(&conf);
  if (r < 0) return r;
  snd_input_t * input = nullptr;
  r = snd_input_buffer_open(&input, text.c_str(), static_cast<ssize_t>(text.size()));
  if (r >= 0) {
    r = snd_config_load(conf, input);
    snd_input_close(input);
  }
  if (r >= 0) r = snd_pcm_open_lconf(handle, "synth_pipewire", stream, mode, conf);
  snd_config_delete(conf);
  return r;
}

AlsaAudio::~AlsaAudio() {
  if (pcm_handle) {
    snd_pcm_drain(pcm_handle);
    snd_pcm_close(pcm_handle);
  }
  if (capture_handle) {
    snd_pcm_close(capture_handle);
  }
}

static size_t initialize_alsa_dev(Logger & logger, snd_pcm_t * handle, int rate, short channels, unsigned int * out_negotiated_rate,
                                  const BufferRequest & request, size_t * out_buffer_frames = nullptr) {
  int r;
  
  // Allocate parameters object and fill it with default values
  snd_pcm_hw_params_t * hw_params;
  snd_pcm_hw_params_alloca(&hw_params);
  snd_pcm_hw_params_any(handle, hw_params);

  // Set parameters
  r = snd_pcm_hw_params_set_access(handle, hw_params, SND_PCM_ACCESS_RW_INTERLEAVED);
  if (r < 0) {
    logger.log(string("ERROR: Can't set interleaved mode: ") + snd_strerror(r));
    return 0;
  }

  r = snd_pcm_hw_params_set_format(handle, hw_params, SND_PCM_FORMAT_FLOAT_LE);

  if (r < 0) {
    logger.log(string("ERROR: Can't set format: ") + snd_strerror(r));
    return 0;
  }

  r = snd_pcm_hw_params_set_channels(handle, hw_params, static_cast<unsigned int>(channels));

  if (r < 0) {
    logger.log(string("ERROR: Can't set channels number: ") + snd_strerror(r));
    return 0;
  }

  auto actual_rate = static_cast<unsigned int>(rate);
  r = snd_pcm_hw_params_set_rate_near(handle, hw_params, &actual_rate, 0);
  if (r < 0) {
    logger.log(string("ERROR: Can't set rate: ") + snd_strerror(r));
    return 0;
  }

  // The period size first, then how many of them make the ring buffer:
  // that order lets a device that only offers some sizes settle on the
  // nearest and still honour the period count.
  //
  // The default is 256 frames, two periods (~5.3 ms, ~10.7 ms buffered at
  // 48 kHz): a freshly-triggered voice only starts rendering on the next
  // period boundary and then still has to drain through the frames queued
  // ahead of it, so the buffer is the dominant term in live-note latency
  // (docs/low-latency.md has the whole budget). --period-frames/--periods
  // change it.
  snd_pcm_uframes_t wanted_period = request.period_frames > 0 ? request.period_frames : 256;
  int dir = 0;
  r = snd_pcm_hw_params_set_period_size_near(handle, hw_params, &wanted_period, &dir);
  if (r < 0) {
    logger.log(string("ERROR: Failed to set period size: ") + snd_strerror(r));
    return 0;
  }

  unsigned int periods = static_cast<unsigned int>(request.periods > 1 ? request.periods : 2);
  dir = 0;
  r = snd_pcm_hw_params_set_periods_near(handle, hw_params, &periods, &dir);
  if (r < 0) {
    logger.log(string("ERROR: Failed to set periods: ") + snd_strerror(r));
    return 0;
  }

  // Write parameters
  r = snd_pcm_hw_params(handle, hw_params);
  if (r < 0) {
    logger.log(string("ERROR: Can't set hardware parameters: ") + snd_strerror(r));
    return 0;
  }

  snd_pcm_uframes_t frames_for_avail_min = 0;
  snd_pcm_hw_params_get_period_size(hw_params, &frames_for_avail_min, 0);

  // set_rate_near above negotiates rather than requiring an exact match -
  // it can silently settle on something other than what was asked for.
  // Handed back to the caller (main.cpp, before it constructs Controller/
  // Player) so the render pipeline's own ChannelConfiguration - tempo/row
  // duration, oscillator/SF2 pitch, everything keyed off the sample rate
  // - is built from what the device actually agreed to, not just what
  // was requested.
  if (out_negotiated_rate) {
    unsigned int negotiated_rate = 0;
    r = snd_pcm_hw_params_get_rate(hw_params, &negotiated_rate, 0);
    if (r < 0) {
      logger.log(string("WARNING: Can't read back negotiated rate: ") + snd_strerror(r));
    } else {
      *out_negotiated_rate = negotiated_rate;
      if (static_cast<int>(negotiated_rate) != rate) {
	logger.log("Requested " + to_string(rate) + "Hz but device negotiated " +
		   to_string(negotiated_rate) + "Hz - using the negotiated rate.");
      }
    }
  }

  // avail_min: the free-space threshold (in frames) at which poll()
  // reports this PCM's fd as writable - Player::play()'s poll loop wakes
  // up and renders/writes the next block exactly when this much space has
  // opened in the ring buffer, so it needs to track wanted_period (one
  // block) to actually deliver the latency the period-size choice above
  // is for, not whatever ALSA's own default happened to be.
  snd_pcm_sw_params_t * sw_params;
  snd_pcm_sw_params_alloca(&sw_params);
  snd_pcm_sw_params_current(handle, sw_params);
  snd_pcm_sw_params_set_avail_min(handle, sw_params, frames_for_avail_min);
  r = snd_pcm_sw_params(handle, sw_params);
  if (r < 0) {
    logger.log(string("ERROR: Failed to set software parameters: ") + snd_strerror(r));
    return 0;
  }

  snd_pcm_uframes_t frames = 0, buffer_frames = 0;
  snd_pcm_hw_params_get_period_size(hw_params, &frames, 0);
  snd_pcm_hw_params_get_buffer_size(hw_params, &buffer_frames);
  if (out_buffer_frames) *out_buffer_frames = buffer_frames;
  if (static_cast<size_t>(frames) != request.period_frames || static_cast<int>(buffer_frames / (frames ? frames : 1)) != request.periods) {
    logger.log("Audio buffer: asked for " + to_string(request.period_frames) + " x " + to_string(request.periods) + " frames, device gave " +
               to_string(frames) + " x " + to_string(frames ? buffer_frames / frames : 0));
  }

  return frames;
}

size_t
AlsaAudio::openCapture(const string & name, Logger & logger, snd_pcm_t *& handle) {
  handle = nullptr;
  int r = openPcm(&handle, name, SND_PCM_STREAM_CAPTURE);
  if (r < 0) {
    handle = nullptr;
    logger.log(string("WARNING: Can't open PCM device '") + name + "' for capture: " + snd_strerror(r));
    return 0;
  }
  // Capture always follows the now-finalized playback rate rather than
  // negotiating (and potentially adopting) a rate of its own - a second
  // adjustment here could silently pull the whole song's sample rate
  // away from what output_frames/negotiated_rate already settled.
  auto frames = initialize_alsa_dev(logger, handle, getFrequency(), 1, nullptr, request_);
  if (!frames) {
    logger.log("WARNING: Can't configure capture device '" + name + "'");
    snd_pcm_close(handle);
    handle = nullptr;
  }
  return frames;
}

void AlsaAudio::initialize(Logger & logger, const DeviceSettings & devices) {
  int r;

  // Open the PCM device in playback mode. Without this, there is nothing
  // useful this class can do, so give up entirely on failure. A chosen
  // device that has gone away falls back to the system default first.
  auto try_playback = [&](const string & name) {
    if (!isDefaultDevice(name) && !playbackDeviceExists(name)) {
      logger.log("WARNING: Playback device '" + name + "' not found");
      return false;
    }
    r = openPcm(&pcm_handle, name, SND_PCM_STREAM_PLAYBACK);
    if (r < 0) {
      pcm_handle = nullptr;
      logger.log(string("ERROR: Can't open PCM device '") + name + "' for playback: " + snd_strerror(r));
      return false;
    }
    unsigned int negotiated_rate = 0;
    output_frames = initialize_alsa_dev(logger, pcm_handle, getFrequency(), numberOfChannels(), &negotiated_rate, request_, &output_buffer_frames_);
    if (!output_frames) {
      snd_pcm_close(pcm_handle);
      pcm_handle = nullptr;
      return false;
    }
    // Adopt whatever the device actually negotiated (see
    // initialize_alsa_dev's comment) so every caller downstream of this
    // point - main.cpp builds its ChannelConfiguration from this, before
    // Controller/Player exist - sees the rate audio will really play back
    // at, not just what was requested.
    if (negotiated_rate) setFrequency(static_cast<int>(negotiated_rate));
    playback_device_name_ = isDefaultDevice(name) ? "default" : name;
    return true;
  };
  if (!try_playback(devices.playback)) {
    if (isDefaultDevice(devices.playback) || !try_playback("default")) return;
    logger.log("Using the default playback device instead");
  }

  // Capture (used for sampling/recording) is optional: a machine without a
  // capture device (or without permission to open one) should still be able
  // to play songs.
  auto try_capture = [&](const string & name) {
    if (!isDefaultDevice(name) && !captureDeviceExists(name)) {
      logger.log("WARNING: Capture device '" + name + "' not found");
      return false;
    }
    input_frames = openCapture(isDefaultDevice(name) ? "default" : name, logger, capture_handle);
    if (input_frames) capture_device_name_ = isDefaultDevice(name) ? "default" : name;
    return input_frames != 0;
  };
  if (!try_capture(devices.capture) && !isDefaultDevice(devices.capture)) {
    if (try_capture("default"))
      logger.log("Using the default capture device instead");
    else
      logger.log("WARNING: recording disabled");
  } else if (!capture_handle) {
    logger.log("WARNING: recording disabled");
  }

  auto status = string("Playback: name = ") + string(snd_pcm_name(pcm_handle)) + string(", state = ") + string(snd_pcm_state_name(snd_pcm_state(pcm_handle)));
  if (capture_handle) {
    status += string(" Capture: name = ") + string(snd_pcm_name(capture_handle)) + string(", state = ") + string(snd_pcm_state_name(snd_pcm_state(capture_handle)));
  }
  status += " Buffer: " + to_string(output_frames) + " frames x " + to_string(output_frames ? output_buffer_frames_ / output_frames : 0) + " periods at " + to_string(getFrequency()) + " Hz";
  logger.log(status);

  playback_fds_ = getPollDescriptors(pcm_handle);
  if (capture_handle) capture_fds_ = getPollDescriptors(capture_handle);
}

bool AlsaAudio::setPlaybackDevice(const string & requested, Logger & logger) {
  string name = isDefaultDevice(requested) ? "default" : requested;
  if (name == playback_device_name_) return true;
  if (!pcm_handle) {
    logger.log("ERROR: No playback device is open, can't switch");
    return false;
  }
  if (!playbackDeviceExists(name)) {
    logger.log("WARNING: Playback device '" + name + "' not found");
    return false;
  }
  snd_pcm_t * handle = nullptr;
  int r = openPcm(&handle, name, SND_PCM_STREAM_PLAYBACK);
  if (r < 0) {
    logger.log(string("WARNING: Can't open PCM device '") + name + "' for playback: " + snd_strerror(r));
    return false;
  }
  unsigned int negotiated_rate = 0;
  size_t buffer_frames = 0;
  auto frames = initialize_alsa_dev(logger, handle, getFrequency(), numberOfChannels(), &negotiated_rate, request_, &buffer_frames);
  // The song, the visualization thread and every tempo-derived figure were
  // built for this rate and block size; a device that can't match both can't
  // be switched to while running.
  if (!frames || frames != output_frames || (negotiated_rate && static_cast<int>(negotiated_rate) != getFrequency())) {
    if (frames) logger.log("WARNING: Playback device '" + name + "' can't run at the current rate and block size; restart to use it");
    snd_pcm_close(handle);
    return false;
  }
  auto old = pcm_handle;
  pcm_handle = handle;
  output_buffer_frames_ = buffer_frames;
  playback_device_name_ = name;
  last_play_error_ = 0;
  playback_fds_ = getPollDescriptors(pcm_handle);
  // Dropped, not drained: draining would stall the audio thread for the
  // length of the old queue.
  snd_pcm_drop(old);
  snd_pcm_close(old);
  return true;
}

bool AlsaAudio::setCaptureDevice(const string & requested, Logger & logger) {
  string name = isDefaultDevice(requested) ? "default" : requested;
  if (capture_handle && name == capture_device_name_) return true;
  if (!captureDeviceExists(name)) {
    logger.log("WARNING: Capture device '" + name + "' not found");
    return false;
  }
  snd_pcm_t * handle = nullptr;
  auto frames = openCapture(name, logger, handle);
  if (!frames) return false;
  if (capture_handle) {
    if (recording_started) snd_pcm_drop(capture_handle);
    snd_pcm_close(capture_handle);
  }
  capture_handle = handle;
  input_frames = frames;
  capture_device_name_ = name;
  // The new stream is prepared but not started, the state startRecording()
  // expects.
  recording_started = false;
  capture_fds_ = getPollDescriptors(capture_handle);
  return true;
}

namespace {
// The playback PCM as the writer sees it.
class AlsaSink : public PcmSink {
 public:
  AlsaSink(snd_pcm_t * handle, Logger & logger) : handle_(handle), logger_(logger) {}
  long write(const float * interleaved, size_t frames) override {
    snd_pcm_sframes_t r = snd_pcm_writei(handle_, interleaved, static_cast<snd_pcm_uframes_t>(frames));
    return static_cast<long>(r);
  }
  int recover(int error) override { return recoverFromPcmError(logger_, handle_, -error, "playback"); }

 private:
  snd_pcm_t * handle_;
  Logger & logger_;
};
} // namespace

// Accounts for what a write did: counts and says each underrun, notes a device that is gone.
void AlsaAudio::noteWrite(const WriteReport & report, Logger & logger) {
  g_xruns += static_cast<uint64_t>(report.underruns);
  for (int i = 0; i < report.underruns; i++) logger.log("XRUN (playback).");
  suspended_ = report.stalled && report.suspends > 0 && report.error == 0;
  if (report.error != 0) {
    // A device that has gone away fails every block: log it once per distinct error (and again every few
    // seconds), not once per block.
    auto now = chrono::steady_clock::now();
    if (report.error != last_play_error_ || now - last_play_error_log_ > chrono::seconds(5)) {
      logger.log(string("ERROR. Can't write to PCM device. ") + snd_strerror(report.error));
      last_play_error_ = report.error;
      last_play_error_log_ = now;
    }
  } else if (report.frames > 0 && last_play_error_ != 0) {
    logger.log("PCM device is writable again.");
    last_play_error_ = 0;
  }
}

WaitResult
AlsaAudio::wait(Notifier & wake, bool want_capture, int timeout_ms) {
  // Rebuilt each call from the current streams, so a device switch needs no
  // bookkeeping. Capture stays in the set with its events cleared while not
  // wanted: an open but never started capture stream (see startRecording())
  // has a frozen position and would report ready forever.
  wait_fds_.clear();
  wait_fds_.push_back(pollfd { wake.fd(), POLLIN, 0 });
  wait_fds_.insert(wait_fds_.end(), playback_fds_.begin(), playback_fds_.end());
  for (auto d : capture_fds_) {
    if (!want_capture) d.events = 0;
    wait_fds_.push_back(d);
  }

  // A suspended device cannot say when it is back, and its descriptor reports an error at once: look again
  // soon, on the wake-up alone, rather than spin on it.
  if (suspended_ && play_logger_) {
    if (poll(wait_fds_.data(), 1, std::min(timeout_ms, kSuspendedRecheckMs)) > 0 && wait_fds_[0].revents != 0) {
      WaitResult woken;
      woken.woken = true;
      return woken;
    }
    AlsaSink sink(pcm_handle, *play_logger_);
    noteWrite(writer_.flush(sink), *play_logger_);
    if (writer_.pending() || suspended_) return {};
    // Back: the stream was primed by the recovery, so a block is wanted.
    WaitResult back;
    back.playback = true;
    return back;
  }

  WaitResult result;
  if (poll(wait_fds_.data(), wait_fds_.size(), timeout_ms) <= 0) return result;
  result.woken = wait_fds_[0].revents != 0;

  // What the PCM says, as its own library reads its descriptors (a plugin's are not plain devices').
  PcmReadiness playback = PcmReadiness::NOT_READY;
  if (!playback_fds_.empty() && pcm_handle) {
    unsigned short revents = 0;
    if (snd_pcm_poll_descriptors_revents(pcm_handle, &wait_fds_[1], static_cast<unsigned int>(playback_fds_.size()), &revents) < 0) revents = POLLERR;
    playback = classifyPlaybackRevents(revents);
  }
  if (playback == PcmReadiness::WRITABLE) {
    // Spurious or early readiness (a plugin may report before a whole period is free): only a period's room is a ready.
    auto avail = snd_pcm_avail_update(pcm_handle);
    if (avail < 0)
      playback = PcmReadiness::BROKEN;
    else if (static_cast<size_t>(avail) < output_frames)
      playback = PcmReadiness::NOT_READY;
  }
  if (writer_.pending() && playback != PcmReadiness::NOT_READY && play_logger_) {
    // The rest of a block the device did not take: finished before another is wanted.
    AlsaSink sink(pcm_handle, *play_logger_);
    noteWrite(writer_.flush(sink), *play_logger_);
    if (writer_.pending())
      playback = PcmReadiness::NOT_READY;
    else if (playback == PcmReadiness::BROKEN)
      playback = PcmReadiness::NOT_READY; // just recovered by the flush
    else if (snd_pcm_avail_update(pcm_handle) < static_cast<snd_pcm_sframes_t>(output_frames))
      playback = PcmReadiness::NOT_READY;
  }
  result.playback = playback != PcmReadiness::NOT_READY && !writer_.pending();
  for (size_t i = 0; i < capture_fds_.size(); i++) {
    if (!want_capture || !capture_handle) continue;
    unsigned short revents = 0;
    if (snd_pcm_poll_descriptors_revents(capture_handle, &wait_fds_[1 + playback_fds_.size()], static_cast<unsigned int>(capture_fds_.size()), &revents) < 0) revents = POLLERR;
    result.capture = (revents & (POLLIN | POLLERR | POLLHUP | POLLNVAL)) != 0;
    break;
  }
  return result;
}

std::vector<pollfd>
AlsaAudio::getPollDescriptors(snd_pcm_t * handle) {
  auto nfds = static_cast<size_t>(snd_pcm_poll_descriptors_count(handle));
  struct pollfd * pfds = (struct pollfd *)alloca(sizeof(struct pollfd) * (nfds + 1));
    
  if (snd_pcm_poll_descriptors(handle, pfds, nfds) < 0) {
    fmt::print(stderr, "Error getting descriptor\n");
    exit(1);
  }

  vector<pollfd> r;
  for (size_t i = 0; i < nfds; i++) {
    r.push_back(pfds[i]);
  }
  return r;
}

void
AlsaAudio::play(const AudioBuffer & data, Logger & logger) {
  play_logger_ = &logger;
  // The player renders a block only once nothing is pending; if one is, it is a block the song has
  // already moved past that the device never took, which cannot be made up now.
  if (writer_.pending()) {
    dropped_frames_ += writer_.pendingFrames();
    writer_.drop();
  }
  AlsaSink sink(pcm_handle, logger);
  auto report = writer_.submit(data, sink);
  noteWrite(report, logger);
  if (report.error != 0) {
    // Pace the caller so its poll loop doesn't spin on a dead fd.
    usleep(static_cast<useconds_t>(1000000.0 * static_cast<double>(data.size()) / getFrequency()));
  }
}

AudioBuffer
AlsaAudio::record(Logger & logger) {
  if (!capture_handle) return AudioBuffer();

  startRecording();

  auto avail = snd_pcm_avail_update(capture_handle);
  if (avail < 0) {
    // A negative return here is an error code (e.g. -EPIPE on an XRUN), not
    // a frame count - passing it straight through as the AudioBuffer's own
    // frame count and then on to snd_pcm_readi() below (cast to the
    // unsigned snd_pcm_uframes_t it takes) turned a small negative int into
    // a huge read request against a buffer that was never actually
    // allocated for it, tripping ALSA's own `size == 0 || buffer` assertion.
    int r = recoverFromPcmError(logger, capture_handle, static_cast<int>(avail), "capture");
    if (r >= 0) {
      // Unlike playback, capture never auto-starts just by accumulating
      // reads - it needs an explicit snd_pcm_start(), same as the very
      // first call (see startRecording()). recording_started latches
      // that to a one-shot, so without clearing it here the stream would
      // sit at PREPARED forever after recovering from an XRUN: never
      // running, never producing frames again.
      recording_started = false;
      startRecording();
    } else {
      logger.log(string("ERROR. Can't read PCM device. ") + snd_strerror(static_cast<int>(avail)));
    }
    return AudioBuffer();
  }

  auto frames = static_cast<int>(avail);
  AudioBuffer data(1, frames);

  if (frames > 0) {
    int r = snd_pcm_readi(capture_handle, data.getChannelData(0), static_cast<snd_pcm_uframes_t>(frames));
    if (r < 0) {
      r = recoverFromPcmError(logger, capture_handle, r, "capture");
      if (r >= 0) {
        recording_started = false;
        startRecording();
      } else {
        logger.log(string("ERROR. Can't read PCM device. ") + snd_strerror(r));
      }
    }
  }

  return data;
}

void
AlsaAudio::startRecording() {
  if (!capture_handle) return;

  if (!recording_started) {
    int r;
    r = snd_pcm_start(capture_handle);
    if (r < 0) {
      exit(1);
    }
    recording_started = true;
  }
}

void
AlsaAudio::stopRecording() {
  if (!capture_handle || !recording_started) return;

  // Actually halts the stream and discards whatever's sitting in its own
  // buffer, unread - without this, the stream kept running the entire
  // time capture wasn't needed (Player.cpp only ever stops *reading* from
  // it, never stops it at the ALSA level), silently accumulating however
  // much audio arrived during that whole gap. The next arm's own first
  // record() call would otherwise read all of that backlog at once,
  // indistinguishable from genuine signal - stale audio (an earlier,
  // unrelated arm/disarm cycle's own leftover capture) landing at the
  // front of a brand new take instead of silence.
  snd_pcm_drop(capture_handle);
  // Back to PREPARED - snd_pcm_start() (startRecording()) requires it,
  // the same state initialize_alsa_dev() already left this stream in
  // before its very first start.
  snd_pcm_prepare(capture_handle);
  recording_started = false;
}

// snd_pcm_delay() is the standard ALSA call for exactly this - how many
// frames are sitting in this stream's own ring buffer right now, ahead of
// wherever the hardware pointer actually is. Its accuracy/availability can
// vary by driver (this project's own "default" PCM in practice is
// PipeWire's ALSA compat layer - initialize_alsa_dev()'s own period-size
// comment already notes this), so a negative delay (can happen transiently
// around an XRUN) or a failed call both fail open to 0 - AudioAPI's own
// doc comment on why that's the right default, not an error.
int
AlsaAudio::getPlaybackDelayFrames() const {
  if (!pcm_handle) return 0;
  snd_pcm_sframes_t delay = 0;
  if (snd_pcm_delay(pcm_handle, &delay) < 0 || delay < 0) return 0;
  return static_cast<int>(delay);
}

int
AlsaAudio::getCaptureDelayFrames() const {
  if (!capture_handle) return 0;
  snd_pcm_sframes_t delay = 0;
  if (snd_pcm_delay(capture_handle, &delay) < 0 || delay < 0) return 0;
  return static_cast<int>(delay);
}

uint64_t AlsaAudio::xrunCount() const { return g_xruns; }
uint64_t AlsaAudio::captureOverrunCount() const { return g_capture_overruns; }
