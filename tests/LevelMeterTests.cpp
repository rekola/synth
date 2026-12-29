#include "TestFramework.h"

#include "../src/ui/LevelMeter.h"

TEST(level_meter_clip_hold_keeps_the_lamp_lit_for_a_while_after_the_last_clip) {
  level_meter::ClipHold hold;
  CHECK(!hold.update(false, 0.1f) && !hold.lit());
  CHECK(hold.update(true, 0.02f) && hold.lit());
  // Lit through the hold, dark after it.
  CHECK(hold.update(false, level_meter::ClipHold::kHoldSeconds * 0.5f));
  CHECK(hold.update(false, level_meter::ClipHold::kHoldSeconds * 0.4f));
  CHECK(!hold.update(false, level_meter::ClipHold::kHoldSeconds * 0.2f));
  // Another clip while lit starts the hold again.
  CHECK(hold.update(true, 0.02f));
  CHECK(hold.update(false, level_meter::ClipHold::kHoldSeconds * 0.9f));
  CHECK(hold.update(true, 0.02f));
  CHECK(hold.update(false, level_meter::ClipHold::kHoldSeconds * 0.9f));
}

TEST(level_meter_fraction_maps_minus_60_to_0_db_onto_0_to_1) {
  CHECK(level_meter::fraction(-1.0f) == 0.0f); // TrackInfo's "no reading yet"
  CHECK(level_meter::fraction(0.0f) == 0.0f);
  CHECK(level_meter::fraction(0.001f) == 0.0f);                 // -60dB
  CHECK_NEAR(level_meter::fraction(0.01f), 1.0f / 3.0f, 1e-5f); // -40dB
  CHECK_NEAR(level_meter::fraction(0.1f), 2.0f / 3.0f, 1e-5f);  // -20dB
  CHECK_NEAR(level_meter::fraction(1.0f), 1.0f, 1e-5f);
  CHECK(level_meter::fraction(2.0f) == 1.0f); // clipped to full scale
}

TEST(level_meter_ballistics_smooths_a_low_note_block_ripple) {
  // A 40 Hz tone read in 10 ms blocks swings between 0.05 and 0.7 RMS;
  // the shown level must stay steady after settling.
  level_meter::Ballistics ballistics;
  float low = 1.0f, high = 0.0f;
  for (int i = 0; i < 200; i++) {
    float rms = (i % 2 == 0) ? 0.05f : 0.7f;
    float shown = ballistics.update(rms, 0.01f);
    if (i > 100) { low = std::min(low, shown); high = std::max(high, shown); }
  }
  CHECK(high - low < 0.035f);
  CHECK(low > 0.3f);
}

TEST(level_meter_ballistics_falls_no_faster_than_the_release_rate) {
  level_meter::Ballistics ballistics;
  for (int i = 0; i < 100; i++) ballistics.update(0.5f, 0.01f);
  float before = ballistics.update(0.5f, 0.01f);
  float after = 0.0f;
  for (int i = 0; i < 10; i++) after = ballistics.update(0.0f, 0.01f); // 0.1 s of silence
  float max_drop_db = level_meter::Ballistics::kReleaseDbPerSecond * 0.1f;
  CHECK(after >= before * std::pow(10.0f, -max_drop_db / 20.0f) - 1e-4f);
  CHECK(after < before);
}

TEST(level_meter_ballistics_treats_no_reading_as_silence) {
  level_meter::Ballistics ballistics;
  CHECK(ballistics.update(-1.0f, 0.02f) == 0.0f);
}

TEST(level_meter_peak_hold_rises_at_once_holds_then_falls_faster_and_faster) {
  level_meter::PeakHold peak;
  CHECK(peak.update(0.8f, 0.02f) == 0.8f);
  CHECK(peak.update(0.2f, 0.2f) == 0.8f); // holding
  CHECK_NEAR(peak.update(0.2f, 0.1f), 0.8f, 1e-5f); // hold runs out
  float first = peak.update(0.2f, 0.1f);
  float second = peak.update(0.2f, 0.1f);
  float third = peak.update(0.2f, 0.1f);
  CHECK(first < 0.8f);
  CHECK(0.8f - first < first - second); // each step drops further than the last
  CHECK(first - second < second - third);
  float falling = third;
  for (int i = 0; i < 20; i++) falling = peak.update(0.2f, 0.5f);
  CHECK_NEAR(falling, 0.2f, 1e-5f);
  CHECK(peak.update(0.9f, 0.01f) == 0.9f);
}

TEST(level_meter_peak_stays_above_the_bar_during_a_silent_release) {
  // Exercise both the track and the faster channel-meter bar, at different cadences.
  for (float release : {level_meter::Ballistics::kReleaseDbPerSecond, 140.0f}) {
    for (int rate : {30, 60, 120, 200}) {
      level_meter::Ballistics bar(release);
      level_meter::PeakHold peak;
      const float dt = 1.0f / rate;
      for (int i = 0; i < 2 * rate; ++i) peak.update(level_meter::fraction(bar.update(1.0f, dt)), dt);
      for (int i = 0; i < 3 * rate; ++i) {
        float level = level_meter::fraction(bar.update(0.0f, dt));
        float cap = peak.update(level, dt);
        CHECK(cap >= level);
        if (i >= rate / 3 && level > 0.0f) CHECK(cap - level > 0.05f);
      }
      CHECK(peak.update(0.0f, dt) == 0.0f);
    }
  }
}

TEST(level_meter_peak_release_is_independent_of_update_partition) {
  // Cross both the hold expiry and the point where acceleration ends.
  level_meter::PeakHold coarse, fine;
  coarse.update(1.0f, 0.0f);
  fine.update(1.0f, 0.0f);
  float small = 1.0f;
  for (int i = 1; i <= 8; ++i) {
    for (int j = 0; j < 20; ++j) small = fine.update(0.0f, 0.005f);
    CHECK_NEAR(coarse.update(0.0f, 0.1f), small, 1e-5f);
  }
  CHECK(small > 0.0f);
}

TEST(level_meter_peak_resets_falling_speed_on_capture_and_contact) {
  level_meter::PeakHold peak;
  peak.update(1.0f, 0.0f);
  peak.update(0.0f, 0.8f);
  CHECK(peak.update(0.95f, 0.01f) == 0.95f); // new peak
  CHECK(peak.update(0.0f, 0.2f) == 0.95f);
  peak.update(0.0f, 0.4f);
  CHECK(peak.update(0.7f, 0.5f) == 0.7f); // fall lands on bar
  // It can start falling again, but must start from rest.
  CHECK(peak.update(0.0f, 0.05f) > 0.69f);
}
