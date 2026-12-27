#include "TestFramework.h"

#include "../src/audio/InputRing.h"
#include "../src/dsp/StreamResampler.h"

#include <atomic>
#include <cmath>
#include <thread>
#include <vector>

using namespace std;

namespace {

constexpr double kTwoPi = 6.283185307179586;

vector<float> sine(double hz, int rate, size_t frames) {
  vector<float> v(frames);
  for (size_t i = 0; i < frames; i++) v[i] = static_cast<float>(sin(kTwoPi * hz * static_cast<double>(i) / rate));
  return v;
}

// All of `in` through a resampler, cut into the given block sizes in turn.
vector<float> convert(const vector<float> & in, int in_rate, int out_rate, const vector<size_t> & blocks) {
  dsp::StreamResampler resampler(in_rate, out_rate, 4096);
  vector<float> result, out(4096 * 4);
  size_t at = 0, b = 0;
  while (at < in.size()) {
    const size_t n = min(blocks[b++ % blocks.size()], in.size() - at);
    const size_t made = resampler.process(in.data() + at, n, out.data());
    CHECK(made <= resampler.maxOutputFor(n));
    result.insert(result.end(), out.begin(), out.begin() + static_cast<long>(made));
    at += n;
  }
  return result;
}

double rms(const vector<float> & v, size_t from, size_t to) {
  double sum = 0;
  for (size_t i = from; i < to; i++) sum += static_cast<double>(v[i]) * v[i];
  return sqrt(sum / static_cast<double>(to - from));
}

} // namespace

TEST(stream_resampler_keeps_a_tone_at_its_pitch_and_level_when_the_rate_changes) {
  struct Case { int in, out; };
  for (Case c : {Case{44100, 48000}, Case{48000, 44100}, Case{16000, 48000}, Case{48000, 16000}, Case{24000, 48000}}) {
    auto in = sine(1000, c.in, 20000);
    auto out = convert(in, c.in, c.out, {256});
    // Output m is the signal at m / out_rate, so it is the same tone sampled again.
    double worst = 0;
    for (size_t m = 100; m + 100 < out.size(); m++) {
      const double ideal = sin(kTwoPi * 1000.0 * static_cast<double>(m) / c.out);
      worst = max(worst, fabs(static_cast<double>(out[m]) - ideal));
    }
    CHECK(worst < 0.01);
    // The last few input frames are still inside the filter.
    const double expected = 20000.0 * c.out / c.in;
    CHECK(static_cast<double>(out.size()) < expected + 3 && static_cast<double>(out.size()) > expected - 20.0 * c.out / c.in - 3);
  }
}

TEST(stream_resampler_does_not_depend_on_how_the_input_is_cut) {
  auto in = sine(700, 44100, 30000);
  auto whole = convert(in, 44100, 48000, {4096});
  auto odd = convert(in, 44100, 48000, {1, 7, 100, 513, 64, 3});
  const size_t n = min(whole.size(), odd.size());
  CHECK(n > 25000);
  CHECK(whole.size() == odd.size());
  for (size_t i = 0; i < n; i++) CHECK(whole[i] == odd[i]);
}

TEST(stream_resampler_keeps_what_is_above_the_new_nyquist_rate_out) {
  // 12 kHz at 48 kHz brought to 16 kHz would fold to 4 kHz without a filter.
  auto out = convert(sine(12000, 48000, 20000), 48000, 16000, {256});
  CHECK(rms(out, 100, out.size() - 100) < 0.01); // under -40 dB of the tone's 0.707
  auto kept = convert(sine(3000, 48000, 20000), 48000, 16000, {256});
  CHECK(rms(kept, 100, kept.size() - 100) > 0.69);
}

TEST(stream_resampler_reset_starts_the_signal_again) {
  dsp::StreamResampler resampler(44100, 48000, 1024);
  auto in = sine(500, 44100, 800);
  vector<float> a(2048), b(2048);
  const size_t na = resampler.process(in.data(), in.size(), a.data());
  resampler.reset();
  const size_t nb = resampler.process(in.data(), in.size(), b.data());
  CHECK(na == nb);
  for (size_t i = 0; i < na; i++) CHECK(a[i] == b[i]);
}

TEST(input_ring_reads_what_was_written_across_wraparound_in_order) {
  InputRing ring(100);
  uint64_t next = 0, expected = 0;
  vector<float> in, out(100);
  for (int round = 0; round < 200; round++) {
    const size_t w = static_cast<size_t>(round * 7 % 53 + 1);
    in.resize(w);
    for (auto & v : in) v = static_cast<float>(next++);
    CHECK(ring.write(in.data(), w) == w);
    const size_t take = ring.read(out.data(), static_cast<size_t>(round * 5 % 61 + 1));
    for (size_t i = 0; i < take; i++) CHECK(out[i] == static_cast<float>(expected++));
    // Keep it from filling.
    while (ring.queued() > 40) {
      const size_t n = ring.read(out.data(), 30);
      for (size_t i = 0; i < n; i++) CHECK(out[i] == static_cast<float>(expected++));
    }
  }
  CHECK(ring.overruns() == 0);
}

TEST(input_ring_drops_what_does_not_fit_and_counts_it) {
  InputRing ring(10);
  vector<float> in(15, 1.0f), out(20);
  CHECK(ring.write(in.data(), 15) == 10);
  CHECK(ring.overruns() == 1 && ring.droppedFrames() == 5);
  CHECK(ring.write(in.data(), 1) == 0);
  CHECK(ring.droppedFrames() == 6);
  CHECK(ring.read(out.data(), 20) == 10);
  CHECK(ring.write(in.data(), 4) == 4);
  CHECK(ring.overruns() == 2);
}

namespace {
struct Count {
  atomic<int> calls{0};
  static void hook(void * self) { static_cast<Count *>(self)->calls++; }
};
} // namespace

TEST(input_ring_wakes_the_reader_once_a_block_is_queued_and_discard_empties_it) {
  InputRing ring(512);
  Count count;
  ring.setDataHook(&Count::hook, &count, 256);
  vector<float> in(128, 0.5f), out(512);
  ring.write(in.data(), 128);
  CHECK(count.calls == 0);
  ring.write(in.data(), 128);
  CHECK(count.calls == 1);
  ring.discard();
  CHECK(ring.queued() == 0);
  CHECK(ring.read(out.data(), 512) == 0);
  ring.write(in.data(), 64);
  CHECK(ring.queued() == 64);
}

TEST(input_ring_a_writer_thread_and_a_reader_see_every_frame_once_in_order) {
  InputRing ring(1024);
  constexpr uint64_t kTotal = 200000;
  atomic<bool> done{false};
  thread device([&] {
    vector<float> chunk(100);
    uint64_t next = 0;
    while (next < kTotal) {
      const size_t n = static_cast<size_t>(min<uint64_t>(100, kTotal - next));
      for (size_t i = 0; i < n; i++) chunk[i] = static_cast<float>(next + i);
      // A full ring is the reader's lateness, not a fault here: try again.
      size_t kept = ring.write(chunk.data(), n);
      while (kept < n) {
        this_thread::yield();
        kept += ring.write(chunk.data() + kept, n - kept);
      }
      next += n;
    }
    done = true;
  });
  vector<float> out(300);
  uint64_t expected = 0;
  while (!done || ring.queued() > 0) {
    const size_t n = ring.read(out.data(), out.size());
    for (size_t i = 0; i < n; i++) {
      if (out[i] != static_cast<float>(expected)) {
        CHECK(false);
        expected = kTotal;
        break;
      }
      expected++;
    }
    if (n == 0) this_thread::yield();
  }
  device.join();
  CHECK(expected == kTotal);
}
