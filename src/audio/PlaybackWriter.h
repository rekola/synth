#ifndef _PLAYBACKWRITER_H_
#define _PLAYBACKWRITER_H_

#include "AudioBuffer.h"

#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <vector>

// The errno of a suspended device (the real ESTRPIPE on Linux). Other platforms have no such errno, so it is
// a value no backend returns there.
#ifdef ESTRPIPE
inline constexpr int kDeviceSuspended = ESTRPIPE;
#else
inline constexpr int kDeviceSuspended = 0x7ff0;
#endif

// What the ALSA backend needs of a playback PCM, so the write logic below runs against a fake in tests.
class PcmSink {
 public:
  virtual ~PcmSink() = default;
  // Writes up to `frames` interleaved frames without blocking: the number the device took (possibly fewer,
  // possibly 0), or -errno (-EAGAIN: no room now, -EPIPE: underrun, -kDeviceSuspended: suspended).
  virtual long write(const float * interleaved, size_t frames) = 0;
  // Brings the stream back after -EPIPE or -kDeviceSuspended: 0 when it can be written again, -EAGAIN while a
  // suspended device has not come back (try again later, nothing waited for), another negative on failure.
  virtual int recover(int error) = 0;
};

// What one submit() or flush() found.
struct WriteReport {
  int underruns = 0;    // -EPIPE answers, each recovered
  int suspends = 0;     // -kDeviceSuspended answers
  size_t frames = 0;    // frames the device took in this call
  bool stalled = false; // the device took no more for now (no room, or still suspended): the rest stays pending
  int error = 0;        // a failure that is not recoverable: the block was dropped
};

// One block at a time to a non-blocking PCM, with what the device did not take kept for the next call.
// The caller renders the next block only once nothing is pending (ready() is true), so a partly written
// block never makes the song advance twice and no frame is written twice or lost.
class PlaybackWriter {
 public:
  // Recoveries tried in one call before it gives the rest back to the next one.
  static constexpr int kMaxRecoveries = 2;

  explicit PlaybackWriter(int channels = 2) : channels_(std::max(1, channels)) {}

  bool pending() const { return offset_ < frames_; }
  size_t pendingFrames() const { return frames_ - offset_; }

  // Takes `data` as the block in flight (what an earlier block left over must be flushed first: call only when
  // !pending()), then writes as much as the device takes. A longer block than before allocates; later ones do not.
  WriteReport submit(const AudioBuffer & data, PcmSink & sink) {
    const auto channels = static_cast<size_t>(data.numberOfChannels());
    const auto frames = static_cast<size_t>(data.size());
    channels_ = static_cast<int>(channels);
    interleaved_.resize(frames * channels);
    for (size_t j = 0; j < channels; j++) {
      const float * channel = data.getChannelData(static_cast<int>(j));
      for (size_t i = 0; i < frames; i++) interleaved_[i * channels + j] = channel[i];
    }
    offset_ = 0;
    frames_ = frames;
    return flush(sink);
  }

  // Writes what is left. Never waits: a full device or a suspended one is `stalled`, the frames stay.
  WriteReport flush(PcmSink & sink) {
    WriteReport report;
    int recoveries = 0;
    const auto channels = static_cast<size_t>(channels_);
    while (pending()) {
      long r = sink.write(interleaved_.data() + offset_ * channels, frames_ - offset_);
      if (r > 0) {
        offset_ += static_cast<size_t>(r);
        report.frames += static_cast<size_t>(r);
        continue;
      }
      if (r == 0 || r == -EAGAIN) {
        report.stalled = true;
        break;
      }
      if (r == -EPIPE || r == -kDeviceSuspended) {
        (r == -EPIPE ? report.underruns : report.suspends)++;
        if (recoveries++ >= kMaxRecoveries) {
          report.stalled = true;
          break;
        }
        int recovered = sink.recover(static_cast<int>(-r));
        if (recovered == -EAGAIN) {
          report.stalled = true;
          break;
        }
        if (recovered < 0) {
          report.error = recovered;
          drop();
          break;
        }
        continue; // the stream is primed again: the frames still pending go in
      }
      report.error = static_cast<int>(r);
      drop();
      break;
    }
    return report;
  }

  // Gives up the block (a device that is gone).
  void drop() { offset_ = frames_ = 0; }

 private:
  int channels_;
  std::vector<float> interleaved_; // kept between blocks
  size_t offset_ = 0, frames_ = 0;
};

// What a playback PCM's poll answered, read through snd_pcm_poll_descriptors_revents() (a plugin's descriptor
// is not a plain device's, so its raw revents mean nothing).
enum class PcmReadiness {
  NOT_READY, // nothing to do
  WRITABLE,  // room for a block
  BROKEN,    // an error or hang-up: the stream needs recovery (an underrun, a suspend, a device gone)
};

constexpr PcmReadiness
classifyPlaybackRevents(unsigned short revents) {
  constexpr unsigned short kOut = 0x004, kErr = 0x008, kHup = 0x010, kInvalid = 0x020; // POLLOUT, POLLERR, POLLHUP, POLLNVAL
  if (revents & (kErr | kHup | kInvalid)) return PcmReadiness::BROKEN;
  if (revents & kOut) return PcmReadiness::WRITABLE;
  return PcmReadiness::NOT_READY;
}

#endif
