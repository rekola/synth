#include "TestFramework.h"

#include "../src/model/Hammer.h"

using hammer::Move;

TEST(the_glide_code_brings_the_furthest_note_in_a_quarter_of_a_row) {
  // Sixteenths of a step a row: a step in a quarter of a row is four steps a row, 64 sixteenths.
  CHECK(hammer::glideCode(1) == 64);
  CHECK(hammer::glideCode(2) == 128);
  CHECK(hammer::glideCode(3) == 192);
  // A note nearly four steps away needs more than the command can say: instant.
  CHECK(hammer::glideCode(4) == 255);
  CHECK(hammer::glideCode(53) == 255);
  // Never zero, which would repeat the last rate.
  CHECK(hammer::glideCode(0) == 1);
  CHECK(hammer::kArrivalFraction == 0.25);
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
