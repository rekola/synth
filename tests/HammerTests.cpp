#include "TestFramework.h"

#include <cmath>

#include "../src/model/Hammer.h"
#include "../src/model/PitchGlideDuration.h"
#include "../src/model/Pattern.h"

using hammer::Move;

TEST(duration_glide_codes_are_monotonic_and_round_trip) {
  using namespace pitch_glide;
  CHECK(milliseconds(0) == 0.0);
  CHECK(encode(0.0) == 0);
  CHECK(encode(0.1) == 1);
  CHECK(milliseconds(255) > 3000.0);
  for (int code = 1; code <= 255; ++code) {
    CHECK(milliseconds(code) > milliseconds(code - 1));
    CHECK(encode(milliseconds(code)) == code);
    CHECK(parse(text(code)) == code);
  }
  for (double ms : {1.0, 10.0, 45.0, 100.0, 1200.0, 3000.0})
    CHECK(std::fabs(milliseconds(encode(ms)) / ms - 1.0) < 0.018);
}

TEST(track_duration_glide_does_not_replace_local_tuning_or_other_commands) {
  Pattern pattern;
  Note note(60, 128, 200);
  CHECK(note.setTuningCorrection(49.0));
  pattern.setNote(0, 0, note);
  pattern.setCommand(0, Command("0P80"));
  pitch_glide::writeRow(pattern, 0, 0);
  CHECK(pitch_glide::rowCode(pattern, 0) == 0);
  CHECK(to_string(pattern.getCommand(0, 0)) == to_string(Command("0P80")));
  pitch_glide::writeRow(pattern, 0, 131);
  CHECK(pitch_glide::rowCode(pattern, 0) == 131);
  CHECK(pattern.getCommandsAt(0).size() == 2);
  CHECK(pattern.getNotes(0)[0].getTuningCorrectionCents() == 49.0);
  static_assert(sizeof(Note) == 8);
}

TEST(a_hammer_moves_each_column_from_what_sounds_to_what_is_aimed_at) {
  const std::vector<std::optional<int>> sounding = {10, 20, 30, 40};
  const std::vector<std::optional<int>> target = {12, 19, std::nullopt};
  auto moves = hammer::plan(sounding, target);
  CHECK(moves.size() == 4);
  CHECK(moves[0].glides() && moves[1].glides());
  CHECK(moves[2].ends() && moves[3].ends()); // no target, also where the target is shorter
  CHECK(hammer::furthest(moves) == 2);
}

TEST(a_column_with_a_target_and_nothing_sounding_starts_a_note) {
  auto moves = hammer::plan({10, std::nullopt}, {10, 22});
  CHECK(moves[0].glides() && moves[1].starts());
  CHECK(hammer::furthest(moves) == 0);
  // Nothing glides: no command.
  CHECK(hammer::plan({std::nullopt}, {5})[0].starts());
}

TEST(every_note_moves_as_far_as_the_root_and_the_intervals_hold) {
  // A chord 0 17 31 moved up 5 steps: the new chord has 5 22 36, so all three glide by 5.
  const std::vector<std::optional<int>> sounding = {0, 17, 31};
  auto aimed = hammer::retarget(sounding, {5, 22, 36}, 5);
  CHECK(aimed == (std::vector<std::optional<int>>{5, 22, 36}));
  auto moves = hammer::plan(sounding, aimed);
  CHECK(hammer::furthest(moves) == 5);
}

TEST(a_note_the_new_chord_does_not_need_ends_and_a_missing_one_starts) {
  // Moved by 5: 0 and 17 are still wanted (5, 22), 31 is not (36 is not in the new chord), and 40 is new.
  const std::vector<std::optional<int>> sounding = {0, 17, 31, std::nullopt};
  auto aimed = hammer::retarget(sounding, {5, 22, 40, std::nullopt}, 5);
  CHECK(aimed[0] == 5 && aimed[1] == 22);
  CHECK(!aimed[2]);      // ends
  CHECK(aimed[3] == 40); // starts in the free column
  auto moves = hammer::plan(sounding, aimed);
  CHECK(moves[0].glides() && moves[1].glides() && moves[2].ends() && moves[3].starts());
}

TEST(a_new_note_with_no_free_column_takes_the_one_that_would_end) {
  auto aimed = hammer::retarget({0, 17}, {5, 30}, 5);
  CHECK(aimed[0] == 5 && aimed[1] == 30);
}

TEST(voice_leading_sends_each_note_to_the_nearest_note_of_the_new_chord) {
  // 0 4 7 to 2 5 9: each goes to the one above it, in order.
  auto aimed = hammer::voiceLead({0, 4, 7}, {2, 5, 9});
  CHECK(aimed == (std::vector<std::optional<int>>{2, 5, 9}));
  // Order in the columns does not matter: the notes are matched by pitch.
  aimed = hammer::voiceLead({7, 0, 4}, {9, 2, 5});
  CHECK(aimed == (std::vector<std::optional<int>>{9, 2, 5}));
}

TEST(voice_leading_ends_the_note_with_no_partner_and_starts_the_extra_one) {
  // Three notes to two: the one furthest from the new notes ends.
  auto aimed = hammer::voiceLead({0, 4, 20}, {1, 5});
  CHECK(aimed[0] == 1 && aimed[1] == 5 && !aimed[2]);
  // Two to three: the extra new note starts in the free column.
  aimed = hammer::voiceLead({0, 4, std::nullopt}, {1, 5, 9});
  CHECK(aimed[0] == 1 && aimed[1] == 5 && aimed[2] == 9);
}


TEST(automatic_articulation_duration_and_speed_are_distinct) {
  const auto trombone = PitchArticulation::generalMidi(0, 57);
  const auto ah = PitchArticulation::generalMidi(0, 52);
  const auto ooh = PitchArticulation::generalMidi(0, 53);
  const auto synth_voice = PitchArticulation::generalMidi(0, 54);
  for (auto profile : {trombone, ah, ooh, synth_voice}) {
    CHECK(hammer::articulationCode(profile, 100.0) == pitch_glide::defaultCode());
    CHECK(hammer::articulationCode(profile, 1200.0) == pitch_glide::defaultCode());
  }
  const auto guitar = PitchArticulation::generalMidi(0, 25);
  CHECK_NEAR(pitch_glide::milliseconds(hammer::articulationCode(guitar, 100.0)), 10.0, 0.18);
  CHECK_NEAR(pitch_glide::milliseconds(hammer::articulationCode(guitar, 700.0)), 70.0, 1.26);
  CHECK(hammer::articulationCode(guitar, 0.0) == 0);
  CHECK(hammer::articulationCode(guitar, 0.1) == 1); // nonzero movement stays nonzero
  CHECK(hammer::articulationCode(PitchArticulation::generalMidi(0, 0), 100.0) == -1);
  CHECK(hammer::articulationCode(PitchArticulation::generalMidi(1, 0), 100.0) == pitch_glide::defaultCode());
}

TEST(interrupted_speed_articulation_estimates_the_dispatched_pitch_not_the_old_target) {
  const auto guitar = PitchArticulation::generalMidi(0, 25);
  const auto start = hammer::PitchMotion::Time{};
  const int code = hammer::articulationCode(guitar, 1000.0);
  const hammer::PitchMotion motion{0.0, 1000.0, start, code};
  const auto when = start + std::chrono::milliseconds(20);
  CHECK_NEAR(motion.at(when), 200.0, 4.0);
  const double back = motion.at(when);
  CHECK_NEAR(pitch_glide::milliseconds(hammer::articulationCode(guitar, back)), 20.0, 0.75);
  CHECK(motion.at(start - std::chrono::milliseconds(1)) == 0.0);
  CHECK(motion.at(start + std::chrono::seconds(1)) == 1000.0);
  const hammer::PitchMotion immediate{0.0, 1000.0, start, 0};
  CHECK(immediate.at(start) == 1000.0);
}

TEST(automatic_articulation_presets_distinguish_brass_reeds_and_strings) {
  using A = PitchArticulation;
  // Representative zero-based GM programs. The instrument identities choose
  // a profile, not a particular tracker command or voice capability.
  const std::pair<int, A> presets[] = {
    {19, A::strike()}, {25, A::frettedHammer()}, {32, A::fretlessSlide()},
    {33, A::frettedHammer()}, {35, A::fretlessSlide()}, {36, A::strike()},
    {40, A::bowedSlide()}, {45, A::strike()}, {46, A::strike()},
    {48, A::coordinatedGlide()}, {56, A::brassSlur()},
    {57, A::coordinatedGlide()}, {58, A::brassSlur()}, {59, A::brassSlur()},
    {60, A::brassSlur()}, {61, A::coordinatedGlide()},
    {65, A::brassSlur()}, {71, A::keyedSlur()}, {73, A::keyedSlur()},
    {110, A::bowedSlide()}, {114, A::strike()}
  };
  for (const auto & [program, expected] : presets) {
    const auto actual = A::generalMidi(0, program);
    CHECK(actual.mode == expected.mode);
    CHECK(actual.value == expected.value);
  }
  CHECK(A::keyedSlur().value < A::brassSlur().value);
  CHECK(A::brassSlur().value < A::coordinatedGlide().value);
  CHECK(A::generalMidi(128, 57).mode == A::Mode::STRIKE);
  CHECK(A::generalMidi(1, 25).mode == A::Mode::DURATION);
}
