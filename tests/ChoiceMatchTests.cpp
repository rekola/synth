#include "TestFramework.h"

#include "../src/ui/ChoiceMatch.h"

TEST(choice_match_takes_the_label_itself_ahead_of_a_longer_one_it_starts) {
  std::vector<std::string> sizes = {"1", "2", "12"};
  CHECK(matchChoice(sizes, "1").index == 0);
  CHECK(matchChoice(sizes, "12").index == 2);
  CHECK(matchChoice(sizes, "3").index == -1);
  CHECK(matchChoice(sizes, "3").candidates.empty());
}

TEST(choice_match_takes_a_unique_prefix_and_lists_the_ambiguous_ones) {
  std::vector<std::string> tunings = {"12-EDO", "19-EDO", "24-EDO", "31-EDO", "53-EDO"};
  CHECK(matchChoice(tunings, "19").index == 1);
  auto several = matchChoice(tunings, "");
  CHECK(several.index == -1);
  CHECK(several.candidates.size() == 5);
}

TEST(choice_match_ignores_case_and_surrounding_blanks) {
  std::vector<std::string> themes = {"dark", "light", "original"};
  CHECK(matchChoice(themes, "  LIGHT ").index == 1);
  CHECK(matchChoice(themes, "or").index == 2);
}
