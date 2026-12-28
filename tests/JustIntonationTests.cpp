#include "TestFramework.h"
#include "TuningTestSupport.h"

#include "../src/model/Gamut.h"
#include "../src/model/JustIntonation.h"
#include "../src/model/Note.h"
#include "../src/model/Scale.h"

#include <cmath>
#include <optional>
#include <set>
#include <vector>

using namespace just_intonation;

using namespace ratio_literals;

TEST(a_note_carries_a_fine_tuning_correction_in_sixteenths_of_a_cent) {
  Note note(60, 100);
  CHECK(!note.hasFx());
  CHECK(note.getFx() == "...");
  CHECK(!note.hasTuningCorrection());
  CHECK(note.getTuningCorrectionCents() == 0);

  CHECK(note.setTuningCorrection(-14));
  CHECK(note.getFx() == "-E0");
  CHECK(note.hasTuningCorrection());
  CHECK(!note.hasCoarseTuningCorrection());
  CHECK(note.getTuningCorrectionCents() == -14.0);

  // The first digit is whole cents, the second sixteenths.
  CHECK(note.setFx("+10"));
  CHECK(note.getTuningCorrectionCents() == 1.0);
  CHECK(note.setFx("+A8"));
  CHECK(note.getTuningCorrectionCents() == 10.5);
  CHECK(note.setFx("+01"));
  CHECK(note.getTuningCorrectionCents() == 0.0625);
  CHECK(note.setFx("-FF"));
  CHECK(note.getTuningCorrectionCents() == -15.9375);
  CHECK(note.setFx("+FF"));
  CHECK(note.getTuningCorrectionCents() == 15.9375);

  CHECK(note.setTuningCorrection(0));
  CHECK(note.getFx() == "+00"); // tuned, nothing to correct
  CHECK(note.hasTuningCorrection());
  CHECK(note.getTuningCorrectionCents() == 0);

  // Typed by hand, a letter is accepted as a hex digit; half a value is not a correction yet.
  CHECK(note.setFx("+1a"));
  CHECK(note.getTuningCorrectionCents() == 26.0 / 16);
  CHECK(note.setFx("+1."));
  CHECK(!note.hasTuningCorrection());
  CHECK(!note.setFx("+1G"));

  note.clearFx();
  CHECK(!note.hasFx());
  CHECK(note.getFx() == "...");
}

TEST(a_coarse_tuning_correction_counts_whole_cents) {
  Note note(60, 100);
  CHECK(note.setFx(">10"));
  CHECK(note.hasTuningCorrection());
  CHECK(note.hasCoarseTuningCorrection());
  CHECK(note.getTuningCorrectionCents() == 16.0);
  CHECK(note.setFx("<FF"));
  CHECK(note.hasCoarseTuningCorrection());
  CHECK(note.getTuningCorrectionCents() == -255.0);
  CHECK(note.setFx("<1f"));
  CHECK(note.getTuningCorrectionCents() == -31.0);
  CHECK(note.setFx(">0."));
  CHECK(!note.hasTuningCorrection());
  // '>' and '<' are accepted where the mnemonic or sign goes, and nowhere else.
  CHECK(Note::fxCharFor(0, '>') == '>' && Note::fxCharFor(0, '<') == '<');
  CHECK(Note::fxCharFor(1, '>') == 0 && Note::fxCharFor(2, '<') == 0);
}

TEST(a_correction_is_written_fine_where_it_fits_else_coarse_and_never_clamped) {
  Note note(60, 100);
  // Rounded to the nearest sixteenth of a cent.
  CHECK(note.setTuningCorrection(1.4077));
  CHECK(note.getFx() == "+17"); // 22.5 sixteenths round up to 23
  CHECK(note.setTuningCorrection(-4.759));
  CHECK(note.getFx() == "-4C");
  CHECK(note.setTuningCorrection(0.03));
  CHECK(note.getFx() == "+00"); // under half a sixteenth
  CHECK(note.setTuningCorrection(-0.03));
  CHECK(note.getFx() == "+00"); // no negative zero
  CHECK(note.setTuningCorrection(0.0625));
  CHECK(note.getFx() == "+01");
  // The fine range ends at FF; past half a sixteenth beyond it the coarse one takes over.
  CHECK(note.setTuningCorrection(15.9375));
  CHECK(note.getFx() == "+FF");
  CHECK(note.setTuningCorrection(-15.96));
  CHECK(note.getFx() == "-FF");
  CHECK(note.setTuningCorrection(15.97));
  CHECK(note.getFx() == ">10");
  CHECK(note.setTuningCorrection(-16.0));
  CHECK(note.getFx() == "<10");
  // Whole cents, to the nearest.
  CHECK(note.setTuningCorrection(-31.174));
  CHECK(note.getFx() == "<1F");
  CHECK(note.setTuningCorrection(20.5));
  CHECK(note.getFx() == ">15");
  CHECK(note.setTuningCorrection(255.4));
  CHECK(note.getFx() == ">FF");
  CHECK(note.setTuningCorrection(-255.0));
  CHECK(note.getFx() == "<FF");
  // Beyond that there is no correction: nothing is written, nothing clamped.
  CHECK(note.setFx("PFF"));
  CHECK(!note.setTuningCorrection(255.6));
  CHECK(!note.setTuningCorrection(-1000));
  CHECK(note.getFx() == "PFF");
  CHECK(!Note::tuningCorrectionFx(256.0).has_value());
  CHECK(Note::quantizeTuningCorrection(1.4077) == std::optional<double>(23.0 / 16));
  CHECK(Note::quantizeTuningCorrection(-31.174) == std::optional<double>(-31.0));
  CHECK(!Note::quantizeTuningCorrection(300.0).has_value());
}

TEST(every_fine_and_coarse_value_reads_back_what_was_written) {
  for (int units = 0; units <= 255; units++) {
    for (int sign : {1, -1}) {
      Note fine(60, 100), coarse(60, 100);
      double fine_cents = sign * units / 16.0;
      CHECK(fine.setTuningCorrection(fine_cents));
      CHECK(fine.getTuningCorrectionCents() == fine_cents);
      CHECK(!fine.hasCoarseTuningCorrection());
      // Beyond the fine range a whole-cent value is coarse.
      if (units > 15) {
        CHECK(coarse.setTuningCorrection(sign * units));
        CHECK(coarse.getTuningCorrectionCents() == sign * units);
        CHECK(coarse.hasCoarseTuningCorrection() == (units > 15));
      }
    }
  }
}

namespace {

// Steps above C of a scale's degrees, as the tuner places them: each gamut
// note on its nearest step.
std::vector<int> degreeSteps(Tuning tuning, Scale scale) {
  int edo = edoStepsFor(tuning);
  std::vector<int> steps;
  auto just = justScale(scale);
  if (!just) return steps;
  for (auto i : scaleGamutIndices(scale)) steps.push_back(((just->gamut[i].ratio.steps(edo) % edo) + edo) % edo);
  return steps;
}

} // namespace

TEST(scale_corrections_give_each_degree_its_exact_ratio_in_every_tuning) {
  for (auto tuning : {Tuning::EDO12, Tuning::EDO19, Tuning::EDO31, Tuning::EDO53}) {
    const int edo = edoStepsFor(tuning);
    for (auto scale : {Scale::OTONAL, Scale::UTONAL}) {
      auto corrections = scaleCorrectionsFor(tuning, scale, 0);
      auto steps = degreeSteps(tuning, scale);
      auto degrees = scaleGamutIndices(scale);
      CHECK(steps.size() == 17);
      // Every degree has a step of its own, but in 12-EDO, where the closer of two takes it.
      if (edo > 12) CHECK(std::set<int>(steps.begin(), steps.end()).size() == steps.size());
      for (size_t i = 0; i < steps.size() && i < degrees.size(); i++) {
        double wanted = gamut::kExtendedDiamond[degrees[i]].ratio.correctionCents(edo);
        for (size_t other = 0; other < steps.size(); other++) {
          const double also = gamut::kExtendedDiamond[degrees[other]].ratio.correctionCents(edo);
          if (steps[other] == steps[i] && std::fabs(also) < std::fabs(wanted) - 1e-9) wanted = also;
        }
        auto cents = corrections.forNote(steps[i]);
        CHECK(cents.has_value());
        // 7/5 and 10/7 are equally far from their step in 12-EDO.
        if (cents) CHECK(std::fabs(edo > 12 ? *cents - wanted : std::fabs(*cents) - std::fabs(wanted)) < 1e-9);
      }
    }
  }
}

TEST(otonal_and_utonal_are_tuned_together) {
  // The keys of the whole gamut are tuned in either scale: 25 in 53-EDO, 21 in 31.
  for (auto [tuning, expected] : {std::pair{Tuning::EDO31, 21}, std::pair{Tuning::EDO53, 25}}) {
    for (auto scale : {Scale::OTONAL, Scale::UTONAL}) {
      auto corrections = scaleCorrectionsFor(tuning, scale, 0);
      int present = 0;
      for (int step = 0; step < corrections.edo; step++) present += corrections.forNote(step) ? 1 : 0;
      CHECK(present == expected);
    }
  }
  // An otonal song's utonal notes carry the utonal ratios.
  auto otonal = scaleCorrectionsFor(Tuning::EDO31, Scale::OTONAL, 0);
  CHECK(wholeCents(otonal.forNote(6)) == std::optional<int>(-1)); // 8/7
  CHECK(wholeCents(otonal.forNote(8)) == std::optional<int>(6));  // 6/5
  CHECK(wholeCents(otonal.forNote(21)) == std::optional<int>(1)); // 8/5
  CHECK(wholeCents(otonal.forNote(24)) == std::optional<int>(4)); // 12/7
}

namespace {

int stepOf(Tuning tuning, std::string_view spelling) {
  int edo = edoStepsFor(tuning);
  return (((Note::stringToKey(tuning, spelling) - Note::stringToKey(tuning, "C")) % edo) + edo) % edo;
}

int keyOf(Ratio ratio, int edo) { return ((ratio.steps(edo) % edo) + edo) % edo; }

std::optional<GamutNote> noteOf(std::span<const GamutNote> table, Ratio ratio) {
  for (auto & note : table)
    if (note.ratio == ratio) return note;
  return std::nullopt;
}

} // namespace

TEST(the_duodene_has_one_note_per_12_edo_key_and_none_share_a_key_elsewhere) {
  CHECK(gamut::kDuodene.size() == 12);
  for (auto tuning : {Tuning::EDO12, Tuning::EDO19, Tuning::EDO31, Tuning::EDO53}) {
    int edo = edoStepsFor(tuning);
    std::set<int> keys, spelled;
    for (auto & note : gamut::kDuodene) {
      keys.insert(keyOf(note.ratio, edo));
      spelled.insert(stepOf(tuning, note.spelling));
    }
    CHECK(keys.size() == 12);
    CHECK(spelled.size() == 12);
  }
  // The spellings mean the ratios in 31 and 53-EDO.
  for (auto tuning : {Tuning::EDO31, Tuning::EDO53}) {
    for (auto & note : gamut::kDuodene) CHECK(stepOf(tuning, note.spelling) == keyOf(note.ratio, edoStepsFor(tuning)));
  }
}

TEST(major_and_minor_are_selections_from_the_duodene) {
  CHECK(scaleGamut(Scale::MAJOR).data() == gamut::kDuodene.data());
  CHECK(scaleGamut(Scale::MINOR).data() == gamut::kDuodene.data());
  CHECK(scaleGamutIndices(Scale::MAJOR).size() == 7);
  CHECK(scaleGamutIndices(Scale::MINOR).size() == 7);
  for (auto scale : {Scale::MAJOR, Scale::MINOR}) {
    for (auto i : scaleGamutIndices(scale)) CHECK(i < gamut::kDuodene.size());
  }
  // Their degree names are the duodene's spellings.
  for (auto scale : {Scale::MAJOR, Scale::MINOR}) {
    for (auto name : scaleDegreeNames(scale)) {
      bool found = false;
      for (auto & note : gamut::kDuodene) found = found || note.spelling == name;
      CHECK(found);
    }
  }
}

TEST(the_gamut_of_each_scale) {
  CHECK(scaleGamut(Scale::OTONAL).data() == gamut::kExtendedDiamond.data());
  CHECK(scaleGamut(Scale::UTONAL).data() == gamut::kExtendedDiamond.data());
  CHECK(scaleGamut(Scale::KITMUM).data() == gamut::kPythagorean.data());
  for (auto scale : {Scale::NONE, Scale::RAST, Scale::BAYATI, Scale::HIJAZ, Scale::NAHAWAND, Scale::KURD, Scale::AJAM, Scale::SABA, Scale::SIKAH}) {
    CHECK(scaleGamut(scale).empty());
  }
}

TEST(b_d_flat_d_and_b_flat_are_15_8_16_15_9_8_and_9_5_in_all_four_tunings) {
  for (auto tuning : {Tuning::EDO12, Tuning::EDO19, Tuning::EDO31, Tuning::EDO53}) {
    int edo = edoStepsFor(tuning);
    for (auto scale : {Scale::MAJOR, Scale::MINOR}) {
      auto corrections = scaleCorrectionsFor(tuning, scale, 0);
      for (auto ratio : {15 / 8_r, 16 / 15_r, 9 / 8_r, 9 / 5_r}) {
        auto cents = corrections.forNote(keyOf(ratio, edo));
        CHECK(cents && std::fabs(*cents - (ratio.cents() - keyOf(ratio, edo) * 1200.0 / edo)) < 1e-9);
      }
    }
  }
}

TEST(scale_corrections_follow_the_key_and_ignore_octaves) {
  int key = 31 * 4 + 13; // F
  auto corrections = scaleCorrectionsFor(Tuning::EDO31, Scale::OTONAL, key);
  CHECK(wholeCents(corrections.forNote(key + 25)) == std::optional<int>(1)); // 7/4 above F
  CHECK(wholeCents(corrections.forNote(key + 25 - 31 * 2)) == std::optional<int>(1));
  CHECK(!corrections.forNote(key + 1)); // no gamut note has this key
  // No key reads as C.
  CHECK(scaleCorrectionsFor(Tuning::EDO31, Scale::OTONAL, -1) == scaleCorrectionsFor(Tuning::EDO31, Scale::OTONAL, 0));
}

TEST(a_scale_without_a_gamut_applies_no_correction) {
  for (auto scale : {Scale::NONE, Scale::RAST, Scale::HIJAZ, Scale::SIKAH}) {
    for (auto tuning : {Tuning::EDO12, Tuning::EDO24, Tuning::EDO31, Tuning::EDO53}) {
      auto corrections = scaleCorrectionsFor(tuning, scale, 0);
      CHECK(corrections.empty());
      for (int note = 0; note < 60; note++) CHECK(!corrections.forNote(note));
    }
  }
  CHECK(scaleCorrectionsFor(Tuning::PERCUSSION, Scale::MAJOR, 0).empty());
}

TEST(a_shared_key_goes_to_the_scales_note_else_the_closer) {
  // 31-EDO key 3: 16/15 (utonal) and 15/14 (otonal).
  CHECK(wholeCents(scaleCorrectionsFor(Tuning::EDO31, Scale::OTONAL, 0).forNote(3)) == std::optional<int>(3));
  CHECK(wholeCents(scaleCorrectionsFor(Tuning::EDO31, Scale::UTONAL, 0).forNote(3)) == std::optional<int>(-4));
  // 12-EDO key 3: 7/6 (otonal) and 6/5 (utonal).
  CHECK(wholeCents(scaleCorrectionsFor(Tuning::EDO12, Scale::OTONAL, 0).forNote(3)) == std::optional<int>(-33));
  CHECK(wholeCents(scaleCorrectionsFor(Tuning::EDO12, Scale::UTONAL, 0).forNote(3)) == std::optional<int>(16));
  // A key of neither scale's note in a major song: the closer. 12-EDO key 1
  // holds 16/15 (+12) and 15/14 (+19); major has 16/15.
  CHECK(wholeCents(scaleCorrectionsFor(Tuning::EDO12, Scale::MAJOR, 0).forNote(1)) == std::optional<int>(12));
  CHECK(wholeCents(scaleCorrectionsFor(Tuning::EDO12, Scale::MAJOR, 0).forNote(2)) == std::optional<int>(4));
}

TEST(every_correction_is_a_gamut_ratios_cents_minus_its_steps) {
  for (auto scale : {Scale::MAJOR, Scale::MINOR, Scale::OTONAL, Scale::UTONAL}) {
    for (auto tuning : {Tuning::EDO12, Tuning::EDO19, Tuning::EDO31, Tuning::EDO53}) {
      int edo = edoStepsFor(tuning);
      auto corrections = scaleCorrectionsFor(tuning, scale, 0);
      for (int step = 0; step < edo; step++) {
        auto cents = corrections.forNote(step);
        if (!cents) continue;
        const double value = *cents;
        bool matches = false;
        for (auto & note : scaleGamut(scale)) {
          matches = matches || (keyOf(note.ratio, edo) == step && std::fabs(value - (note.ratio.cents() - step * 1200.0 / edo)) < 1e-9);
        }
        CHECK(matches);
      }
    }
  }
}

TEST(the_duodenes_fixed_comma_is_where_the_docs_say) {
  // C major's D-A is 40/27 and F-B♭ in minor 27/20, both a comma from pure.
  CHECK(std::fabs((5 / 3_r).cents() - (9 / 8_r).cents() - (40 / 27_r).cents()) < 1e-9);
  CHECK(std::fabs((9 / 5_r).cents() - (4 / 3_r).cents() - (27 / 20_r).cents()) < 1e-9);
  CHECK(noteOf(gamut::kDuodene, 9 / 5_r).has_value());
  CHECK(!noteOf(gamut::kDuodene, 16 / 9_r).has_value());
}
