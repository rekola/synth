#include "instruments/Noise.h"
#include "TestFramework.h"

#include "../src/model/Song.h"
#include "../src/model/PitchGlideDuration.h"
#include "../src/model/InstrumentTrack.h"
#include "../src/state/SongState.h"
#include "../src/instruments/Additive.h"
#include "../src/effects/EnvelopeFilter.h"
#include "../src/instruments/Oscillator.h"
#include "../src/instruments/WaveformType.h"
#include "../src/ambisonic/MixerFactory.h"
#include "../src/ambisonic/Mixer.h"

#include <cmath>
#include <memory>
#include <vector>

// What a note moved to another pitch without a new strike must do, in the rendered sound.

namespace {
constexpr int kRate = 44100;
constexpr int kNote = 240; // A6 in 31-EDO, 1760 Hz

double hzOf(int note) { return 1760.0 * std::exp2((note - kNote) / 31.0); }

// Power of the left channel at `hz` over [from, to) (Goertzel).
double powerAt(const AudioBuffer & out, int from, int to, double hz) {
  const float * left = out.getChannelData(0);
  const double c = 2.0 * std::cos(2.0 * M_PI * hz / kRate);
  double s1 = 0.0, s2 = 0.0;
  for (int i = from; i < to; i++) {
    const double s = static_cast<double>(left[i]) + c * s1 - s2;
    s2 = s1;
    s1 = s;
  }
  return s1 * s1 + s2 * s2 - c * s1 * s2;
}

struct Rendered {
  AudioBuffer out;
  int row = 0; // samples
  double power(double from_row, double to_row, int note) const {
    return powerAt(out, static_cast<int>(from_row * row), static_cast<int>(to_row * row), hzOf(note));
  }
};

// Four rows of one track, in one block: row 0 has kNote in column 0, the rest is from `setup`.
template <typename Instrument, typename F>
Rendered render(std::unique_ptr<Instrument> instrument, F setup) {
  Song song(Tuning::EDO31);
  song.addInstrument(std::move(instrument));
  auto & track = song.addTrack(std::make_unique<InstrumentTrack>(0));
  auto arrangement = song.getArrangement();
  const int id = track.getInternalId();
  arrangement.setNote(0, id, 0, Note(kNote, 100));
  setup(arrangement, id);
  ChannelConfiguration config(kRate, 1);
  auto mixer = createMixer(config, MixerType::AMBISONIC_STEREO);
  SongState state(config);
  state.initialize(song);
  state.setIsPlaying(true);
  const int row = config.getSampleInterval(song.getTempo());
  state.renderBlock(4 * row - 1, song, *mixer);
  return {mixer->encode(), row};
}
std::unique_ptr<Oscillator> sine() { return std::make_unique<Oscillator>(WaveformType::SINE); }
Note withFx(int note, const char * fx) {
  Note out(note, 100);
  CHECK(out.setFx(fx));
  return out;
}
} // namespace

// A voice that has glided away from a note is no longer that note: striking it elsewhere on the track leaves the voice alone.
TEST(a_note_struck_where_a_glided_voice_began_does_not_cut_it) {
  const int target = kNote + 13;
  auto alone = render(sine(), [&](auto & a, int id) { a.setNote(1, id, 0, withFx(target, "GFF")); });
  auto both = render(sine(), [&](auto & a, int id) {
    a.setNote(1, id, 0, withFx(target, "GFF"));
    a.setNote(2, id, 1, Note(kNote, 100));
  });
  CHECK(both.power(3.1, 3.9, kNote) > 0.5 * alone.power(0.1, 0.9, kNote)); // the new one sounds
  CHECK(both.power(3.1, 3.9, target) > 0.5 * alone.power(3.1, 3.9, target));
}

// A glide is at its rate to the sample it lands on, however long the block it lands in.
TEST(a_glide_lands_when_its_rate_says_inside_a_longer_block) {
  // Four steps at sixteen a row: a quarter of the row.
  auto r = render(sine(), [&](auto & a, int id) { a.setNote(1, id, 0, withFx(kNote + 4, "GFE")); });
  const double landed = r.power(1.4, 1.9, kNote + 4), held = r.power(3.1, 3.6, kNote + 4);
  CHECK(landed > 0.9 * held);
}

// An instrument that cannot bend strikes the target rather than hold the old pitch.
TEST(a_glide_on_an_instrument_that_cannot_bend_strikes_the_note) {
  const int target = kNote + 13;
  auto r = render(std::make_unique<Additive>(), [&](auto & a, int id) { a.setNote(1, id, 0, withFx(target, "GFF")); });
  CHECK(r.power(1.1, 1.9, target) > r.power(1.1, 1.9, kNote));
}

// A layer with no pitch leaves the glide to the pitched one: the voice goes on, at the level its envelope has reached.
TEST(a_noise_layer_does_not_keep_an_instrument_from_gliding) {
  const int target = kNote + 13;
  auto decaying = [](bool pitched, bool noise) {
    auto envelope = std::make_unique<EnvelopeFilter>();
    MemoryParameterSource params;
    params.set("attack", 0.0f);
    params.set("hold", 0.0f);
    params.set("decay", 0.4f);
    params.set("sustain", 0.05f);
    params.set("release", 0.1f);
    envelope->loadParameters(params);
    if (pitched) envelope->addChild(sine());
    if (noise) envelope->addChild(std::make_unique<Noise>());
    return envelope;
  };
  auto glide = [&](auto & a, int id) { a.setNote(3, id, 0, withFx(target, "GFF")); };
  auto strike = [&](auto & a, int id) { a.setNote(3, id, 0, Note(target, 100)); };
  const double glided = render(decaying(true, true), glide).power(3.1, 3.9, target);
  const double struck = render(decaying(true, true), strike).power(3.1, 3.9, target);
  CHECK(glided < 0.2 * struck);
  CHECK(glided > 0.5 * render(decaying(true, false), glide).power(3.1, 3.9, target));
  // Noise alone has nothing to bend: the note is struck.
  auto level = [](const Rendered & r) {
    const float * left = r.out.getChannelData(0);
    double sum = 0.0;
    for (int i = static_cast<int>(3.1 * r.row); i < static_cast<int>(3.9 * r.row); i++) sum += static_cast<double>(left[i]) * static_cast<double>(left[i]);
    return sum;
  };
  CHECK(level(render(decaying(false, true), glide)) > 0.5 * level(render(decaying(false, true), strike)));
}

// Once a note is let go a later glide has nothing held to move: it strikes its note, at its own level, over the tail.
TEST(a_glide_after_the_note_was_let_go_strikes_the_note) {
  const int target = kNote + 13;
  auto released = [] {
    auto envelope = std::make_unique<EnvelopeFilter>();
    MemoryParameterSource params;
    params.set("attack", 0.0f);
    params.set("hold", 0.0f);
    params.set("decay", 0.0f);
    params.set("sustain", 1.0f);
    params.set("release", 1.0f);
    envelope->loadParameters(params);
    envelope->addChild(sine());
    return envelope;
  };
  auto struck = render(released(), [&](auto & a, int id) {
    a.setNote(1, id, 0, Note::off());
    a.setNote(2, id, 0, Note(target, 100));
  });
  auto glided = render(released(), [&](auto & a, int id) {
    a.setNote(1, id, 0, Note::off());
    a.setNote(2, id, 0, withFx(target, "GFF"));
  });
  CHECK(struck.power(2.1, 2.9, target) > 0.0);
  CHECK(glided.power(2.1, 2.9, target) > 0.9 * struck.power(2.1, 2.9, target));
}


// A duration crosses the row boundary without a continuation command, and
// neither the old rate command nor the new note velocity changes it.
TEST(a_duration_glide_crosses_rows_and_lands_on_the_corrected_pitch) {
  const int target = kNote + 13;
  for (int velocity : {40, 200}) {
    auto r = render(sine(), [&](auto & a, int id) {
      Note note(target, velocity, 230);
      note.setTuningCorrection(30.0);
      a.setCommand(1, id, Command(pitch_glide::text(pitch_glide::encode(160))));
      a.setNote(1, id, 0, note);
      a.setCommand(2, id, Command("0G00"));
    });
    const double corrected = hzOf(target) * std::exp2(30.0 / 1200.0);
    const double power = powerAt(r.out, static_cast<int>(3.4 * r.row), static_cast<int>(3.9 * r.row), corrected);
    CHECK(power > 10 * r.power(3.4, 3.9, kNote));
    CHECK(power > 10 * r.power(3.4, 3.9, target));
  }
}

TEST(a_zero_duration_glide_lands_on_a_same_step_ratio_change) {
  auto r = render(sine(), [&](auto & a, int id) {
    Note note(kNote + 5, 100);
    a.setCommand(1, id, Command(pitch_glide::text(pitch_glide::encode(160))));
    a.setNote(1, id, 0, note);
    Note target(kNote + 5, 100);
    target.setTuningCorrection(-49.0);
    a.setCommand(2, id, Command("YG00"));
    a.setNote(2, id, 0, target);
  });
  const double corrected = hzOf(kNote + 5) * std::exp2(-49.0 / 1200.0);
  const double landed = powerAt(r.out, static_cast<int>(2.05 * r.row), static_cast<int>(2.55 * r.row), corrected);
  CHECK(landed > 10 * r.power(2.05, 2.55, kNote + 5));
}


// YG applies to the held voice and strikes a target in a previously empty
// column. A note-less YG has no destination; other held columns stay put.
TEST(track_duration_glide_retargets_held_voices_and_strikes_new_columns) {
  const int bent = kNote + 13, struck = kNote - 9;
  auto r = render(sine(), [&](auto & a, int id) {
    a.setCommand(1, id, Command("YG83"));
    a.setNote(1, id, 0, Note(bent, 100));
    a.setNote(1, id, 1, Note(struck, 100));
    a.setCommand(2, id, Command("YG00"));
  });
  CHECK(r.power(1.05, 1.25, struck) > 0.1 * r.power(3.1, 3.3, struck));
  CHECK(r.power(1.6, 1.9, bent) > 0.8 * r.power(3.1, 3.4, bent));
  CHECK(r.power(3.1, 3.9, bent) > 10 * r.power(3.1, 3.9, kNote));
}

// A section's held voices travel very different distances, but their
// targets must both be in tune at the declared duration's landing.
TEST(a_track_duration_glide_coordinates_unequal_chord_intervals) {
  const int near_target = kNote + 5, far_target = kNote + 19;
  auto r = render(sine(), [&](auto & a, int id) {
    a.setNote(0, id, 1, Note(kNote - 13, 100));
    a.setCommand(1, id, Command(pitch_glide::text(pitch_glide::encode(60))));
    a.setNote(1, id, 0, Note(near_target, 100));
    a.setNote(1, id, 1, Note(far_target, 100));
  });
  for (int target : {near_target, far_target}) {
    const double held = r.power(3.1, 3.35, target);
    CHECK(held > 0.0);
    CHECK(r.power(1.60, 1.85, target) > 0.8 * held);
    CHECK(r.power(1.05, 1.30, target) < 0.35 * held);
  }
}
