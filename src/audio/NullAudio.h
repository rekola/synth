#ifndef _NULLAUDIO_H_
#define _NULLAUDIO_H_

#include "AudioAPI.h"

#include <atomic>
#include <chrono>

// An output with no device: blocks are discarded, paced by the clock at the
// rate a real device would take them. Lets the real Player loop run where
// there is no sound hardware (CI, tests).
class NullAudio : public AudioAPI {
 public:
  NullAudio(int sample_rate, short channel_count, size_t block_frames = 1024, int periods = 2) : AudioAPI(sample_rate, channel_count), block_frames_(block_frames), periods_(periods > 1 ? periods : 2) { }

  WaitResult wait(Notifier & wake, bool want_capture, int timeout_ms) override;
  void play(const AudioBuffer & data, Logger & logger) override;
  AudioBuffer record(Logger &) override;
  size_t getFrameCount() const override { return block_frames_; }
  size_t getBufferFrames() const override { return block_frames_ * static_cast<size_t>(periods_); }
  // A real device's underrun, as the clock models it: a block handed over
  // after the queue of earlier ones has played out (see play()).
  uint64_t xrunCount() const override { return xruns_; }
  void startRecording() override { }
  void stopRecording() override { }

  int getPlaybackDelayFrames() const override { return 0; }
  int getCaptureDelayFrames() const override { return 0; }

  bool hasCaptureDevice() const override { return false; }
  std::string getCaptureDeviceName() const override { return ""; }
  std::string getPlaybackDeviceName() const override { return "null"; }

  bool setCaptureDevice(const std::string &, Logger &) override { return false; }
  bool setPlaybackDevice(const std::string &, Logger &) override { return false; }

  // Blocks handed to play() so far.
  size_t blocksPlayed() const { return blocks_played_.load(std::memory_order_relaxed); }
  // Of those, the ones that carried any sound.
  size_t soundBlocks() const { return sound_blocks_.load(std::memory_order_relaxed); }

 private:
  using Clock = std::chrono::steady_clock;

  size_t block_frames_;
  int periods_;
  std::atomic<size_t> blocks_played_{0}; // read by the thread that watches it
  std::atomic<size_t> sound_blocks_{0};
  uint64_t xruns_ = 0;
  // When the next block is due; starts at the first wait().
  Clock::time_point next_block_;
  bool started_ = false;
};

#endif
