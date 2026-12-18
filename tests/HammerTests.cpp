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
