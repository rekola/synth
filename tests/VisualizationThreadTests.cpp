#include "TestFramework.h"

#include "../src/playback/VisualizationThread.h"
#include "../src/playback/AudioBlockEvent.h"
#include "RecordingSinks.h"
#include "../src/Controller.h"
#include "../src/dsp/DiracAnalyzer.h"

#include <cmath>

TEST(visualization_thread_audio_block_event_produces_fft_result) {
  Controller controller{ChannelConfiguration()};
  VisualizationThread thread(&controller);
  auto sinks = std::make_shared<RecordingSinks>();
  thread.setMeterSink(sinks);
  thread.setSpectrumSink(sinks);
  thread.setDiracSink(sinks);

  // sample_rate/10 = 300, so configure()'s "largest whole multiple of
  // frame_count that fits in 100ms" loop lands on exactly one multiple
  // (256) - a single AudioBlockEvent of that many frames already satisfies
  // SpectrumAnalyzer::addData()'s fill threshold, so the result is ready
  // after just one handleAudioBlockEvent() call.
  int sample_rate = 3000, frame_count = 256;
  thread.configure(sample_rate, frame_count);

  // The FFT is computed from a fresh decode of raw_bus now (the active
  // buffer's own solo signal - see AudioBlockEvent.h/VisualizationThread.cpp),
  // not master directly any more - master is only the empty-buffer
  // shutdown sentinel at this point, so it just has to be non-empty; its
  // content is irrelevant. ChannelConfiguration()'s default ambisonic
  // order is 0 (mono, W-only), so a single-channel raw_bus is the right
  // shape for decode_mixer_ to decode here.
  AudioBuffer raw_bus(1, frame_count);
  for (int i = 0; i < frame_count; i++) {
    raw_bus.getChannelData(0)[i] = sinf(static_cast<float>(i) * 0.2f);
  }
  AudioBuffer master(2, frame_count);
  master.zero();

  AudioBlockEvent ev(std::move(master), std::move(raw_bus), AudioBuffer(), AudioBuffer());
  thread.handleAudioBlockEvent(ev);

  CHECK(!sinks->last_fft.empty());
}

TEST(visualization_thread_dirac_grid_delivered_after_throttle_threshold) {
  Controller controller{ChannelConfiguration()};
  VisualizationThread thread(&controller);
  auto sinks = std::make_shared<RecordingSinks>();
  thread.setMeterSink(sinks);
  thread.setSpectrumSink(sinks);
  thread.setDiracSink(sinks);
  thread.configure(44100, 256); // FFT size ~4352 - far bigger than this test's own master, so it never fires here

  // DiracAnalyzer::kFFTSize (1024) + 2*kHopSize (512) = 2048 samples is the
  // minimum that advances its internal analysis-frame counter by 3 in one
  // process() call - exactly VisualizationThread's own render-throttle
  // (SS1) - so a single handleAudioBlockEvent() call is enough to trigger
  // delivery.
  int dirac_frames = DiracAnalyzer::kFFTSize + 2 * DiracAnalyzer::kHopSize;
  AudioBuffer master(2, 10); // small and unrelated to the FFT path (see configure() above)
  AudioBuffer raw_bus(1, dirac_frames); // W-only is enough to exercise the throttle itself
  for (int i = 0; i < dirac_frames; i++) {
    raw_bus.getChannelData(0)[i] = sinf(static_cast<float>(i) * 0.05f);
  }

  AudioBlockEvent ev(std::move(master), std::move(raw_bus), AudioBuffer(), AudioBuffer());
  thread.handleAudioBlockEvent(ev);

  CHECK(!sinks->last_grid.empty());
}

TEST(visualization_thread_computes_channel_loudness_and_meter_label) {
  // Order 1 (4 regular channels), matching raw_bus below - decode_mixer_
  // (VisualizationThread.cpp's own FFT-decode path, driven by this exact
  // ChannelConfiguration) has to be built for the same channel count as
  // whatever AudioBlockEvent actually carries, or accumulate() hits a
  // regular-channel-count mismatch (AudioBuffer::mixNamed()'s own assert).
  Controller controller{ChannelConfiguration(44100, 1)};
  VisualizationThread thread(&controller);
  auto sinks = std::make_shared<RecordingSinks>();
  thread.setMeterSink(sinks);
  thread.setSpectrumSink(sinks);
  thread.setDiracSink(sinks);
  // A tiny block (well under both the FFT window and DiracAnalyzer's own
  // 1024-sample accumulation threshold) isolates the loudness path from
  // the FFT/DirAC ones - this event carries no FFT/DirAC payload at all.
  thread.configure(3000, 256);

  int frames = 4;
  AudioBuffer master(2, frames);
  master.zero();

  AudioBuffer raw_bus(4, frames); // order-1 ambisonic - 4 regular channels (already even)
  for (int c = 0; c < 4; c++) {
    auto data = raw_bus.getChannelData(c);
    for (int i = 0; i < frames; i++) data[i] = static_cast<float>(c + 1) * 0.5f; // distinct constant per channel
  }
  AudioBuffer aux_a(1, frames);
  for (int i = 0; i < frames; i++) aux_a.getChannelData(0)[i] = 0.25f;
  AudioBuffer aux_b(1, frames);
  for (int i = 0; i < frames; i++) aux_b.getChannelData(0)[i] = 0.75f;

  AudioBlockEvent ev(std::move(master), std::move(raw_bus), std::move(aux_a), std::move(aux_b));
  thread.handleAudioBlockEvent(ev);

  CHECK(sinks->level_calls == 1);

  // AudioBuffer::calculateLoudness() is an RMS - a constant channel of
  // value c reads c at any block size.
  auto & levels = sinks->last_levels;
  CHECK(levels.size() == 6); // 4 regular (no padding needed) + auxA + auxB
  for (int c = 0; c < 4; c++) {
    float expected = static_cast<float>(c + 1) * 0.5f;
    CHECK_NEAR(levels[static_cast<size_t>(c)], expected, 0.001f);
  }
  CHECK_NEAR(levels[4], 0.25f, 0.001f);
  CHECK_NEAR(levels[5], 0.75f, 0.001f);

  CHECK(sinks->label == "M4A");
}

TEST(visualization_thread_channel_loudness_pads_odd_regular_count_before_aux) {
  // Order 2 (9 regular channels), matching raw_bus below - see the
  // identical fix's own comment above for why this has to agree with it.
  Controller controller{ChannelConfiguration(44100, 2)};
  VisualizationThread thread(&controller);
  auto sinks = std::make_shared<RecordingSinks>();
  thread.setMeterSink(sinks);
  thread.setSpectrumSink(sinks);
  thread.setDiracSink(sinks);
  thread.configure(3000, 256);

  int frames = 2;
  AudioBuffer master(2, frames);
  master.zero();

  AudioBuffer raw_bus(9, frames); // order-2 ambisonic - 9 regular channels (odd)
  for (int c = 0; c < 9; c++) {
    auto data = raw_bus.getChannelData(c);
    for (int i = 0; i < frames; i++) data[i] = 1.0f;
  }
  AudioBuffer aux_a(1, frames);
  aux_a.zero();
  AudioBuffer aux_b(1, frames);
  aux_b.zero();

  AudioBlockEvent ev(std::move(master), std::move(raw_bus), std::move(aux_a), std::move(aux_b));
  thread.handleAudioBlockEvent(ev);

  CHECK(sinks->level_calls == 1);

  // 9 regular channels, padded to 10 with a trailing silent slot (the
  // chart layout packs 2 bars/column, so AuxA/AuxB must start at an
  // even index), then auxA and auxB.
  auto & levels = sinks->last_levels;
  CHECK(levels.size() == 12);
  CHECK_NEAR(levels[9], 0.0f, 0.0001f); // the padding slot
  CHECK(sinks->label == "M1-9 A");
}

TEST(visualization_thread_terminate_sentinel_produces_no_result) {
  // An empty AudioBuffer (the sentinel AudioBlockEvent::run() watches for,
  // see AudioBlockEvent.h) must not be treated as real audio data - the
  // sinks should hear nothing of it.
  Controller controller{ChannelConfiguration()};
  VisualizationThread thread(&controller);
  auto sinks = std::make_shared<RecordingSinks>();
  thread.setMeterSink(sinks);
  thread.setSpectrumSink(sinks);
  thread.setDiracSink(sinks);
  thread.configure(3000, 256);

  AudioBlockEvent terminate_ev{AudioBuffer(), AudioBuffer(), AudioBuffer(), AudioBuffer()};
  thread.handleAudioBlockEvent(terminate_ev);

  CHECK(sinks->level_calls == 0 && sinks->fft_calls == 0 && sinks->grid_calls == 0);
}

// The waveform gets the bus's omnidirectional channel, and zeros for a block with nothing on the bus.
TEST(visualization_thread_hands_on_the_signal_block_by_block) {
  Controller controller{ChannelConfiguration(44100, 1)};
  VisualizationThread thread(&controller);
  auto sinks = std::make_shared<RecordingSinks>();
  thread.setWaveformSink(sinks);
  thread.configure(44100, 256);
  AudioBuffer raw_bus(4, 3);
  raw_bus.zero();
  for (int i = 0; i < 3; i++) raw_bus.getChannelData(0)[i] = 0.25f * static_cast<float>(i + 1);
  raw_bus.getChannelData(1)[0] = 0.9f;
  AudioBuffer master(2, 3);
  master.zero();
  AudioBlockEvent sound(master, std::move(raw_bus), AudioBuffer(), AudioBuffer());
  thread.handleAudioBlockEvent(sound);
  CHECK((sinks->last_samples == std::vector<float>{0.25f, 0.5f, 0.75f}));
  AudioBlockEvent silence(master, AudioBuffer(0, false, false, 3), AudioBuffer(), AudioBuffer());
  thread.handleAudioBlockEvent(silence);
  CHECK((sinks->last_samples == std::vector<float>(3, 0.0f)));
}
