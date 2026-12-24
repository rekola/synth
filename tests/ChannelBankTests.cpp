#include "TestFramework.h"

#include "../src/dsp/Biquad.h"
#include "../src/dsp/ChannelBank.h"
#include "../src/dsp/MoogVCF.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <vector>

namespace {

float sampleAt(int slot, int i) {
  return 0.8f * sinf(0.05f * static_cast<float>(i) * static_cast<float>(slot + 1)) + 0.1f * static_cast<float>((i * 7 + slot * 3) % 5) - 0.2f;
}

// A second of a 110 Hz sine at 48 kHz through a sweeping MoogBank, 64 frames
// at a time; octaves(frame) is the cutoff's offset from base_hz.
std::vector<float> sweepSine(float base_hz, float res, const std::function<float(int)> & octaves) {
  std::vector<float> data(48000);
  for (size_t i = 0; i < data.size(); i++) data[i] = 0.5f * sinf(2.0f * static_cast<float>(M_PI) * 110.0f * static_cast<float>(i) / 48000.0f);
  auto cutoff = [&](int frame) { return base_hz * exp2f(octaves(frame)) / 24000.0f; };
  dsp::MoogBank bank(1);
  for (int i = 0; i < 48000; i += 64) {
    bank.plane(0) = data.data() + i;
    bank.applySweep(64, cutoff(i), cutoff(i + 64), res);
  }
  return data;
}

// The peak of the second half, past the filter's own start.
float settledPeak(const std::vector<float> & data) {
  float peak = 0.0f;
  for (size_t i = data.size() / 2; i < data.size(); i++) peak = std::max(peak, fabsf(data[i]));
  return peak;
}

// What is left above 3 kHz, where a filtered 110 Hz sine has nothing of its own.
float settledResidue(std::vector<float> data) {
  for (int pass = 0; pass < 4; pass++) Biquad<double>(FilterType::highpass, 3000.0 / 48000.0, 0.7071, 0.0).apply(data.size(), data.data());
  return settledPeak(data);
}

// A 3 Hz square of +-depth octaves whose edges take 5 ms.
float squareOctaves(int frame, float depth) {
  constexpr int kHalf = 8000, kEdge = 240;
  const float side = frame % (2 * kHalf) < kHalf ? depth : -depth;
  return side * std::min(1.0f, -1.0f + 2.0f * static_cast<float>(frame % kHalf) / kEdge);
}
}

TEST(transpose8x8_swaps_rows_and_columns) {
  dsp::v8f r[8];
  for (int i = 0; i < 8; i++)
    for (int j = 0; j < 8; j++) r[i][j] = static_cast<float>(i * 8 + j);
  dsp::transpose8x8(r);
  for (int i = 0; i < 8; i++)
    for (int j = 0; j < 8; j++) CHECK(r[i][j] == static_cast<float>(j * 8 + i));
}

TEST(transpose4x4_swaps_rows_and_columns) {
  dsp::v4d r[4];
  for (int i = 0; i < 4; i++)
    for (int j = 0; j < 4; j++) r[i][j] = static_cast<double>(i * 4 + j);
  dsp::transpose4x4(r);
  for (int i = 0; i < 4; i++)
    for (int j = 0; j < 4; j++) CHECK(r[i][j] == static_cast<double>(j * 4 + i));
}

TEST(biquad_bank_matches_one_biquad_per_channel) {
  constexpr int kSlots = 18, kFrames = 64 + 5; // a block and a scalar tail
  const auto proto = Biquad<double>(FilterType::lowpass, 0.1, 0.9, 0.0);
  const auto c = proto.coefficients();
  dsp::BiquadBank bank(kSlots, { c.a0, c.a1, c.a2, c.b1, c.b2 });

  std::vector<Biquad<double>> reference(kSlots, Biquad<double>(FilterType::lowpass, 0.1, 0.9, 0.0));
  std::vector<std::vector<float>> data(kSlots, std::vector<float>(kFrames)), expected = data;

  for (int round = 0; round < 3; round++) { // state carries across calls
    for (int s = 0; s < kSlots; s++) {
      const bool silent = (s == 4 || (s == 17 && round == 1)); // a hole, and one that opens later
      for (int i = 0; i < kFrames; i++) {
        data[static_cast<size_t>(s)][static_cast<size_t>(i)] = silent ? 0.0f : sampleAt(s + round, i);
        expected[static_cast<size_t>(s)][static_cast<size_t>(i)] = data[static_cast<size_t>(s)][static_cast<size_t>(i)];
      }
      reference[static_cast<size_t>(s)].apply(kFrames, expected[static_cast<size_t>(s)].data());
      bank.plane(s) = silent ? nullptr : data[static_cast<size_t>(s)].data();
    }
    bank.apply(kFrames);
    for (int s = 0; s < kSlots; s++) {
      const bool silent = (s == 4 || (s == 17 && round == 1));
      if (silent) continue; // nothing is written back to a slot with no signal
      for (int i = 0; i < kFrames; i++) CHECK_NEAR(data[static_cast<size_t>(s)][static_cast<size_t>(i)], expected[static_cast<size_t>(s)][static_cast<size_t>(i)], 1e-5f);
    }
  }
}

TEST(moog_bank_matches_one_filter_per_channel) {
  constexpr int kSlots = 11, kFrames = 64 + 3;
  dsp::MoogBank bank(kSlots);
  std::vector<MoogVCF<float>> reference(kSlots);
  std::vector<std::vector<float>> data(kSlots, std::vector<float>(kFrames)), expected = data;

  for (int round = 0; round < 3; round++) {
    for (int s = 0; s < kSlots; s++) {
      const bool silent = (s == 2 || (s == 10 && round == 2));
      for (int i = 0; i < kFrames; i++) {
        data[static_cast<size_t>(s)][static_cast<size_t>(i)] = silent ? 0.0f : sampleAt(s + round, i);
        expected[static_cast<size_t>(s)][static_cast<size_t>(i)] = data[static_cast<size_t>(s)][static_cast<size_t>(i)];
      }
      if (silent) reference[static_cast<size_t>(s)].apply(kFrames, 0.3f, 1.0f);
      else reference[static_cast<size_t>(s)].apply(kFrames, expected[static_cast<size_t>(s)].data(), 0.3f, 1.0f);
      bank.plane(s) = silent ? nullptr : data[static_cast<size_t>(s)].data();
    }
    bank.apply(kFrames, 0.3f, 1.0f);
    for (int s = 0; s < kSlots; s++) {
      if (s == 2 || (s == 10 && round == 2)) continue;
      for (int i = 0; i < kFrames; i++) CHECK_NEAR(data[static_cast<size_t>(s)][static_cast<size_t>(i)], expected[static_cast<size_t>(s)][static_cast<size_t>(i)], 1e-4f);
    }
  }
}

TEST(moog_bank_sweep_has_no_bursts_when_the_cutoff_falls) {
  for (float base : {1100.0f, 2200.0f, 5000.0f}) {
    for (float res : {0.5f, 2.0f, 3.5f}) {
      for (float depth : {1.0f, 2.0f}) {
        // A resonant filter passing over the tone rightly makes it louder, so
        // the measure is the loudest still filter anywhere on the way.
        float still = 0.0f;
        for (float at = -depth; at <= depth; at += 0.25f) still = std::max(still, settledPeak(sweepSine(base, res, [&](int) { return at; })));
        const auto moving = sweepSine(base, res, [&](int frame) { return squareOctaves(frame, depth); });
        CHECK(settledPeak(moving) < still * 1.26f); // 2 dB
        CHECK(settledResidue(moving) < settledPeak(moving) * (depth > 1.0f ? 0.04f : 0.001f));
      }
    }
  }
}

TEST(moog_bank_sweep_does_not_step) {
  for (float res : {0.5f, 2.0f, 3.5f}) {
    const auto moving = sweepSine(2200.0f, res, [](int frame) { return sinf(2.0f * static_cast<float>(M_PI) * 30.0f * static_cast<float>(frame) / 48000.0f); });
    CHECK(settledResidue(moving) < settledPeak(moving) * 0.001f); // -60 dB
  }
}

TEST(moog_bank_sweep_that_stands_still_is_the_plain_filter) {
  std::vector<float> plain(640), swept;
  for (int i = 0; i < 640; i++) plain[static_cast<size_t>(i)] = sampleAt(1, i);
  swept = plain;
  dsp::MoogBank a(1), b(1);
  for (size_t i = 0; i < 640; i += 64) {
    a.plane(0) = plain.data() + i;
    b.plane(0) = swept.data() + i;
    a.apply(64, 0.3f, 1.0f);
    if (i == 0)
      b.apply(64, 0.3f, 1.0f);
    else
      b.applySweep(64, 0.3f, 0.3f, 1.0f);
  }
  CHECK(plain == swept);
}

TEST(moog_bank_sweep_and_plain_filter_share_their_state) {
  // Either call goes on where the other left off, at the same cutoff.
  std::vector<float> plain(640), mixed;
  for (int i = 0; i < 640; i++) plain[static_cast<size_t>(i)] = sampleAt(1, i);
  mixed = plain;
  dsp::MoogBank a(1), b(1);
  for (size_t i = 0; i < 640; i += 64) {
    a.plane(0) = plain.data() + i;
    b.plane(0) = mixed.data() + i;
    a.apply(64, 0.3f, 1.0f);
    if (i % 128 == 0)
      b.apply(64, 0.3f, 1.0f);
    else
      b.applySweep(64, 0.3f, 0.300001f, 1.0f); // moves, but not to hear
  }
  for (size_t i = 0; i < 640; i++) CHECK_NEAR(plain[i], mixed[i], 1e-3f);
}

TEST(moog_bank_sweep_opens_from_a_closed_filter) {
  std::vector<float> data(128);
  for (int i = 0; i < 128; i++) data[static_cast<size_t>(i)] = sampleAt(0, i);
  dsp::MoogBank bank(1);
  bank.plane(0) = data.data();
  bank.apply(64, 0.0f, 1.0f);
  bank.plane(0) = data.data() + 64;
  bank.applySweep(64, 0.0f, 0.3f, 1.0f);
  for (float v : data) CHECK(std::isfinite(v) && fabsf(v) < 2.0f);
}
