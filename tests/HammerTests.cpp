#include "TestFramework.h"

#include "../src/model/Hammer.h"

using hammer::Move;

TEST(a_hammer_glides_at_one_rate_whatever_the_distance) {
  CHECK(hammer::rowGlideCode(hammer::plan({10}, {11})) == hammer::kGlideCode);
  CHECK(hammer::rowGlideCode(hammer::plan({10}, {40})) == hammer::kGlideCode);
}

TEST(a_hammer_moves_each_column_from_what_sounds_to_what_is_aimed_at) {
  const std::vector<std::optional<int>> sounding = {10, 20, 30, 40};
  const std::vector<std::optional<int>> target = {12, 19, std::nullopt};
  auto moves = hammer::plan(sounding, target);
  CHECK(moves.size() == 4);
  CHECK(moves[0].glides() && moves[1].glides());
  CHECK(moves[2].ends() && moves[3].ends()); // no target, also where the target is shorter
  CHECK(hammer::rowGlideCode(moves) == hammer::kGlideCode);
}

TEST(a_column_with_a_target_and_nothing_sounding_starts_a_note) {
  auto moves = hammer::plan({10, std::nullopt}, {10, 22});
  CHECK(moves[0].glides() && moves[1].starts());
  // Nothing glides: no command.
  CHECK(!hammer::rowGlideCode(hammer::plan({std::nullopt}, {5})));
}
