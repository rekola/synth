#include "TestFramework.h"

#include "../src/model/Hammer.h"

using hammer::Move;

TEST(the_glide_code_brings_the_furthest_note_in_half_a_row) {
  // Sixteenths of a step a row: a step in half a row is two steps a row, 32 sixteenths.
  CHECK(hammer::glideCode(1) == 32);
  CHECK(hammer::glideCode(2) == 64);
  CHECK(hammer::glideCode(7) == 224);
  // Further than the command can say a rate for: its highest, never FF, which is instant.
  CHECK(hammer::glideCode(8) == hammer::kMaxGlideCode);
  CHECK(hammer::glideCode(53) == hammer::kMaxGlideCode);
  // Never zero, which would repeat the last rate.
  CHECK(hammer::glideCode(0) == 1);
  CHECK(hammer::kArrivalFraction == 0.5);
}

TEST(a_glide_too_long_for_a_row_goes_on_in_the_rows_after) {
  CHECK(hammer::landingRows(hammer::plan({10}, {17})) == 1);
  CHECK(hammer::landingRows(hammer::plan({10}, {25})) == 1); // 15 steps: the highest rate, nearly a row
  CHECK(hammer::landingRows(hammer::plan({10}, {26})) == 2);
  CHECK(hammer::landingRows(hammer::plan({10}, {110})) == 7);
  CHECK(hammer::landingRows(hammer::plan({std::nullopt}, {110})) == 1);
}

TEST(a_hammer_moves_each_column_from_what_sounds_to_what_is_aimed_at) {
  const std::vector<std::optional<int>> sounding = {10, 20, 30, 40};
  const std::vector<std::optional<int>> target = {12, 19, std::nullopt};
  auto moves = hammer::plan(sounding, target);
  CHECK(moves.size() == 4);
  CHECK(moves[0].glides() && moves[1].glides());
  CHECK(moves[2].ends() && moves[3].ends()); // no target, also where the target is shorter
  CHECK(hammer::furthest(moves) == 2);
  CHECK(hammer::rowGlideCode(moves) == hammer::glideCode(2));
}

TEST(a_column_with_a_target_and_nothing_sounding_starts_a_note) {
  auto moves = hammer::plan({10, std::nullopt}, {10, 22});
  CHECK(moves[0].glides() && moves[1].starts());
  CHECK(hammer::furthest(moves) == 0);
  // Nothing glides: no command.
  CHECK(!hammer::rowGlideCode(hammer::plan({std::nullopt}, {5})));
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
