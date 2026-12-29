#ifndef _SCALE_H_
#define _SCALE_H_

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "Gamut.h"
#include "Tuning.h"

// A song-wide scale, for the sequencer (Song::getScaleDegreesWindow()) and,
// through its gamut (scaleGamut()), the tuning of the song's notes; the
// Launchpad's keyboard ignores it. NONE is the explicit "no scale chosen"
// state, not a fifth real scale - getScaleDegreesWindow() falls back to the
// plain chromatic scale for it.
enum class Scale {
  NONE = 0,
  MAJOR,
  MINOR,
  OTONAL,
  UTONAL,
  // The 7-limit tonality diamond: 13 notes of the otonal and utonal scales together.
  DIAMOND,
  // The seven Babylonian modes of the Pythagorean gamut, each a rotation of
  // the one seven-note pattern, named after the tuning text (descending
  // reading; docs/glossary.md). The church-mode name is the rotation.
  NIS_TUHRIM, // Locrian    C D♭ E♭ F G♭ A♭ B♭
  ISARTUM,    // Ionian     C D E F G A B (the gamut's "normal" scale)
  EMBUBUM,    // Dorian     C D E♭ F G A B♭
  NID_QABLIM, // Phrygian   C D♭ E♭ F G A♭ B♭
  QABLITUM,   // Lydian     C D E F♯ G A B
  KITMUM,     // Mixolydian C D E F G A B♭
  PITUM,      // Aeolian    C D E♭ F G A♭ B♭

  // Ten notes of the Pythagorean gamut: the Greek Phrygian key as Athenaeus
  // uses it (docs/glossary.md).
  PHRYGIAN_TONOS,

  // Arabic
  RAST,
  BAYATI,
  HIJAZ,
  NAHAWAND,
  KURD,
  AJAM,
  SABA,
  SIKAH
};

// Every scale, in the order the pickers list them.
inline constexpr std::array<Scale, 22> kAllScales = {Scale::NONE, Scale::MAJOR, Scale::MINOR, Scale::OTONAL, Scale::UTONAL, Scale::DIAMOND, Scale::NIS_TUHRIM, Scale::ISARTUM, Scale::EMBUBUM, Scale::NID_QABLIM, Scale::QABLITUM, Scale::KITMUM, Scale::PITUM, Scale::PHRYGIAN_TONOS, Scale::RAST, Scale::BAYATI, Scale::HIJAZ, Scale::NAHAWAND, Scale::KURD, Scale::AJAM, Scale::SABA, Scale::SIKAH};

static inline std::string to_string(Scale scale) {
  switch (scale) {
  case Scale::NONE: return "";
  case Scale::MAJOR: return "major";
  case Scale::MINOR: return "minor";
  case Scale::OTONAL: return "otonal";
  case Scale::UTONAL:
    return "utonal";
  case Scale::DIAMOND:
    return "diamond";
  case Scale::NIS_TUHRIM:
    return "nistuhrim";
  case Scale::ISARTUM:
    return "isartum";
  case Scale::EMBUBUM:
    return "embubum";
  case Scale::NID_QABLIM:
    return "nidqablim";
  case Scale::QABLITUM:
    return "qablitum";
  case Scale::KITMUM:
    return "kitmum";
  case Scale::PITUM:
    return "pitum";
  case Scale::PHRYGIAN_TONOS:
    return "phrygian-tonos";
  case Scale::RAST:
    return "rast";
  case Scale::BAYATI:
    return "bayati";
  case Scale::HIJAZ:
    return "hijaz";
  case Scale::NAHAWAND:
    return "nahawand";
  case Scale::KURD:
    return "kurd";
  case Scale::AJAM:
    return "ajam";
  case Scale::SABA:
    return "saba";
  case Scale::SIKAH:
    return "sikah";
  }
  return "";
}

// The name shown in menus and dialogs.
static inline std::string scaleLabel(Scale scale) {
  switch (scale) {
    case Scale::NONE:
      return "None (chromatic)";
    case Scale::MAJOR:
      return "Major";
    case Scale::MINOR:
      return "Minor";
    case Scale::OTONAL:
      return "Otonal";
    case Scale::UTONAL:
      return "Utonal";
    case Scale::DIAMOND:
      return "Diamond";
    case Scale::NIS_TUHRIM:
      return "Nīš tuḫrim";
    case Scale::ISARTUM:
      return "Išartum";
    case Scale::EMBUBUM:
      return "Embūbum";
    case Scale::NID_QABLIM:
      return "Nīd qablim";
    case Scale::QABLITUM:
      return "Qablītum";
    case Scale::KITMUM:
      return "Kitmum";
    case Scale::PITUM:
      return "Pītum";
    case Scale::PHRYGIAN_TONOS:
      return "Phrygian tonos";
    case Scale::RAST:
      return "Rāst";
    case Scale::BAYATI:
      return "Bayātī";
    case Scale::HIJAZ:
      return "Ḥijāz";
    case Scale::NAHAWAND:
      return "Nahāwand";
    case Scale::KURD:
      return "Kurd";
    case Scale::AJAM:
      return "ʿAjam";
    case Scale::SABA:
      return "Ṣabā";
    case Scale::SIKAH:
      return "Sīkāh";
  }
  return "";
}

static inline Scale scaleFromString(const std::string & text) {
  if (text == "major") return Scale::MAJOR;
  if (text == "minor") return Scale::MINOR;
  if (text == "otonal") return Scale::OTONAL;
  if (text == "utonal") return Scale::UTONAL;
  if (text == "diamond") return Scale::DIAMOND;
  if (text == "nistuhrim") return Scale::NIS_TUHRIM;
  if (text == "isartum") return Scale::ISARTUM;
  if (text == "embubum") return Scale::EMBUBUM;
  if (text == "nidqablim") return Scale::NID_QABLIM;
  if (text == "qablitum") return Scale::QABLITUM;
  if (text == "kitmum") return Scale::KITMUM;
  if (text == "pitum") return Scale::PITUM;
  if (text == "phrygian-tonos") return Scale::PHRYGIAN_TONOS;
  if (text == "rast") return Scale::RAST;
  if (text == "bayati") return Scale::BAYATI;
  if (text == "hijaz") return Scale::HIJAZ;
  if (text == "nahawand") return Scale::NAHAWAND;
  if (text == "kurd") return Scale::KURD;
  if (text == "ajam") return Scale::AJAM;
  if (text == "saba") return Scale::SABA;
  if (text == "sikah") return Scale::SIKAH;
  return Scale::NONE;
}

// Every scale names its gamut, and selecting the scale selects the gamut: major
// and minor the duodene, otonal and utonal the extended diamond, the seven
// Babylonian modes the Pythagorean gamut. The maqamat and NONE have none: they
// are tempered and get no tuning corrections. The scale itself is a selection
// from its gamut. Otonal is the seventeen melodic degrees on the extended diamond's otonal side
// (JustScale::contains()), which has seventeen supporting notes more (JustScale::isNative()):
// 1/1 15/14 9/8 7/6 49/40 5/4 21/16 4/3 27/20 7/5 35/24 3/2 49/30 5/3 7/4 9/5 15/8
// (C D♭↓ D D♯ D𝄪 E F↓ F F↑ F♯↑ F𝄪 G G𝄪 A A♯↑ B♭ B); utonal is its mirror image,
// 1/1 16/15 10/9 8/7 6/5 60/49 4/3 48/35 10/7 40/27 3/2 32/21 8/5 80/49 12/7 16/9 28/15
// (C D♭↓ D↓ E𝄫 E♭ F𝄫 F G𝄫 G♭↓ G↓ G A𝄫 A♭ A♭↑ B𝄫 B♭↓ B).
// The terms are Partch's, though his otonalities
// are chords, not these scales. Each Babylonian mode is seven notes of the
// Pythagorean gamut, 3-limit and meant for 53-EDO only (scaleSupportsTuning());
// išartum is the gamut's default. Major and minor are seven of the duodene's
// twelve.

// The Babylonian modes, by ascending ratio.
// C D♭ E♭ F G♭ A♭ B♭
inline constexpr std::array<Ratio, 7> kNisTuhrimRatios = {Ratio{1, 1}, Ratio{256, 243}, Ratio{32, 27}, Ratio{4, 3}, Ratio{1024, 729}, Ratio{128, 81}, Ratio{16, 9}};
// C D E F G A B
inline constexpr std::array<Ratio, 7> kIsartumRatios = {Ratio{1, 1}, Ratio{9, 8}, Ratio{81, 64}, Ratio{4, 3}, Ratio{3, 2}, Ratio{27, 16}, Ratio{243, 128}};
// C D E♭ F G A B♭
inline constexpr std::array<Ratio, 7> kEmbubumRatios = {Ratio{1, 1}, Ratio{9, 8}, Ratio{32, 27}, Ratio{4, 3}, Ratio{3, 2}, Ratio{27, 16}, Ratio{16, 9}};
// C D♭ E♭ F G A♭ B♭
inline constexpr std::array<Ratio, 7> kNidQablimRatios = {Ratio{1, 1}, Ratio{256, 243}, Ratio{32, 27}, Ratio{4, 3}, Ratio{3, 2}, Ratio{128, 81}, Ratio{16, 9}};
// C D E F♯ G A B
inline constexpr std::array<Ratio, 7> kQablitumRatios = {Ratio{1, 1}, Ratio{9, 8}, Ratio{81, 64}, Ratio{729, 512}, Ratio{3, 2}, Ratio{27, 16}, Ratio{243, 128}};
// C D E F G A B♭
inline constexpr std::array<Ratio, 7> kKitmumRatios = {Ratio{1, 1}, Ratio{9, 8}, Ratio{81, 64}, Ratio{4, 3}, Ratio{3, 2}, Ratio{27, 16}, Ratio{16, 9}};
// C D E♭ F G A♭ B♭
inline constexpr std::array<Ratio, 7> kPitumRatios = {Ratio{1, 1}, Ratio{9, 8}, Ratio{32, 27}, Ratio{4, 3}, Ratio{3, 2}, Ratio{128, 81}, Ratio{16, 9}};
// The Greek Phrygian key as Athenaeus uses it, diatonic and chromatic mixed: ten
// degrees of one chain of fifths, with West's names (Ancient Greek Music, 1992,
// no. 12 and Fig. 10.1; his root is a, here C) and the Greek degrees:
//  1/1       C   a       mese
//  256/243   C♯↑ b-flat  trite synemmenon
//  9/8       D   b       paramese; chromatic paranete synemmenon
//  32/27     E♭↓ c, c'   parhypate hypaton; trite diezeugmenon
//  4/3       F   d'      nete synemmenon; paranete diezeugmenon
//  1024/729  F♯↑ e-flat' not in Fig. 10.1; a limma above d'
//  3/2       G   e, e'   hypate meson; nete diezeugmenon
//  128/81    A♭↓ f, f'   parhypate meson; trite hyperbolaion
//  27/16     A↑  g-flat' chromatic paranete hyperbolaion
//  243/128   B↑  g-sharp outside the tetrachords; a limma below mese
// Chromatic tetrachords are tuned limma, apotome, minor third (256/243, 2187/2048,
// 32/27), so the chromatic third note is a 9/8 tone above the tetrachord's base
// and coincides with the paramese. Archytas' septimal chromatic (28/27) is not this.
inline constexpr std::array<Ratio, 10> kPhrygianTonosRatios = {Ratio{1, 1}, Ratio{256, 243}, Ratio{9, 8}, Ratio{32, 27}, Ratio{4, 3}, Ratio{1024, 729}, Ratio{3, 2}, Ratio{128, 81}, Ratio{27, 16}, Ratio{243, 128}};
// C D E F G A B
inline constexpr std::array<Ratio, 7> kMajorRatios = {Ratio{1, 1}, Ratio{9, 8}, Ratio{5, 4}, Ratio{4, 3}, Ratio{3, 2}, Ratio{5, 3}, Ratio{15, 8}};
// C D E♭ F G A♭ B♭
inline constexpr std::array<Ratio, 7> kMinorRatios = {Ratio{1, 1}, Ratio{9, 8}, Ratio{6, 5}, Ratio{4, 3}, Ratio{3, 2}, Ratio{8, 5}, Ratio{9, 5}};

// The 7-limit tonality diamond: every ratio between two of 1, 3, 5 and 7, by
// ascending ratio. The two seven-note cores (gamut::core()) and the two tritones.
inline constexpr auto kDiamondRatios = [] {
  constexpr std::array<int, 4> harmonics = {1, 3, 5, 7};
  std::array<Ratio, 13> out{};
  std::size_t i = 1; // 1/1 once; twelve distinct ordered pairs
  for (int a : harmonics) for (int b : harmonics) {
    if (a != b) out[i++] = Ratio{a, b}.reduced();
  }
  std::sort(out.begin(), out.end());
  return out;
}();

// Every ratio of `only` must be a note of the gamut it selects from: a typo
// would otherwise just drop that note from the scale.
constexpr bool allInGamut(std::span<const Ratio> only, std::span<const GamutNote> table) {
  for (auto & ratio : only) {
    bool found = false;
    for (auto & note : table) found = found || note.ratio == ratio;
    if (!found) return false;
  }
  return true;
}
static_assert(allInGamut(kNisTuhrimRatios, gamut::kPythagorean));
static_assert(allInGamut(kIsartumRatios, gamut::kPythagorean));
static_assert(allInGamut(kEmbubumRatios, gamut::kPythagorean));
static_assert(allInGamut(kDiamondRatios, gamut::kExtendedDiamond));
static_assert(allInGamut(kNidQablimRatios, gamut::kPythagorean));
static_assert(allInGamut(kQablitumRatios, gamut::kPythagorean));
static_assert(allInGamut(kKitmumRatios, gamut::kPythagorean));
static_assert(allInGamut(kPitumRatios, gamut::kPythagorean));
static_assert(allInGamut(kPhrygianTonosRatios, gamut::kPythagorean));
static_assert(allInGamut(kMajorRatios, gamut::kDuodene));
static_assert(allInGamut(kMinorRatios, gamut::kDuodene));

struct JustScale {
  std::span<const GamutNote> gamut;
  std::optional<GamutSide> side; // the scale is the degrees of this side; nullopt: of the gamut
  // When not empty, exactly these ratios are the scale (side unused);
  // allInGamut() checks them against the gamut.
  std::span<const Ratio> only = {};

  // Membership is an exact ratio, independent of spelling, step or a
  // caller's GamutSide annotation. Look up the canonical note first.
  constexpr bool contains(Ratio ratio) const {
    for (const auto & note : gamut) {
      if (note.ratio != ratio) continue;
      if (!only.empty()) return std::find(only.begin(), only.end(), ratio) != only.end();
      return note.degree && (!side || onSide(note.side, *side));
    }
    return false;
  }
  constexpr bool contains(const GamutNote & note) const { return contains(note.ratio); }
  // Whether a note of the gamut is on the scale's harmonic side, a degree or a supporting note. A scale that has no side has
  // its own notes only.
  constexpr bool isNative(const GamutNote & note) const { return side ? onSide(note.side, *side) : contains(note); }
  // Which of the gamut's notes on one key a note there is by default, the lowest first: a degree of the scale, one of another
  // scale, a supporting note of the scale's side, any other. Of two alike the one nearer to the key.
  constexpr int keyPriority(const GamutNote & note) const {
    return contains(note) ? 0 : note.degree          ? 1
                            : side && isNative(note) ? 2
                                                     : 3;
  }
};

static inline bool isBabylonianMode(Scale scale) {
  switch (scale) {
    case Scale::NIS_TUHRIM:
    case Scale::ISARTUM:
    case Scale::EMBUBUM:
    case Scale::NID_QABLIM:
    case Scale::QABLITUM:
    case Scale::KITMUM:
    case Scale::PITUM:
    case Scale::PHRYGIAN_TONOS:
      return true;
    default:
      return false;
  }
}

constexpr std::optional<JustScale> justScale(Scale scale) {
  switch (scale) {
    case Scale::MAJOR:
      return JustScale{gamut::kDuodene, std::nullopt, kMajorRatios};
    case Scale::MINOR:
      return JustScale{gamut::kDuodene, std::nullopt, kMinorRatios};
    case Scale::OTONAL:
      return JustScale{gamut::kExtendedDiamond, GamutSide::OTONAL};
    case Scale::UTONAL:
      return JustScale{gamut::kExtendedDiamond, GamutSide::UTONAL};
    case Scale::DIAMOND:
      return JustScale{gamut::kExtendedDiamond, std::nullopt, kDiamondRatios};
    case Scale::NIS_TUHRIM:
      return JustScale{gamut::kPythagorean, std::nullopt, kNisTuhrimRatios};
    case Scale::ISARTUM:
      return JustScale{gamut::kPythagorean, std::nullopt, kIsartumRatios};
    case Scale::EMBUBUM:
      return JustScale{gamut::kPythagorean, std::nullopt, kEmbubumRatios};
    case Scale::NID_QABLIM:
      return JustScale{gamut::kPythagorean, std::nullopt, kNidQablimRatios};
    case Scale::QABLITUM:
      return JustScale{gamut::kPythagorean, std::nullopt, kQablitumRatios};
    case Scale::KITMUM:
      return JustScale{gamut::kPythagorean, std::nullopt, kKitmumRatios};
    case Scale::PITUM:
      return JustScale{gamut::kPythagorean, std::nullopt, kPitumRatios};
    case Scale::PHRYGIAN_TONOS:
      return JustScale{gamut::kPythagorean, std::nullopt, kPhrygianTonosRatios};
    default:
      break;
  }
  return std::nullopt;
}

// Of the gamut's notes on one key, the one a written correction means: the nearest. A correction too large to be stored in
// fractions of a cent is a whole number of them, which two ratios 2401/2400 (0.7 cents) apart can share: then the one a note
// on the key is by default (JustScale::keyPriority()).
class CorrectedNote {
 public:
  explicit CorrectedNote(double cents) : cents_(cents), whole_(cents == std::round(cents)) {}
  // Whether this note is a better answer than those offered before it.
  bool offer(double correction_cents, int priority) {
    // Finer than a comma, wider than a correction written in whole cents.
    constexpr double kTolerance = 1.0;
    const double off = std::fabs(correction_cents - cents_);
    if (off > kTolerance) return false;
    const Rank rank{whole_ && off <= 0.5 ? priority : kFar, off};
    if (best_ && !(rank < *best_)) return false;
    best_ = rank;
    return true;
  }

 private:
  using Rank = std::pair<int, double>;
  static constexpr int kFar = 4; // after every priority
  double cents_;
  bool whole_;
  std::optional<Rank> best_;
};

// Exact scale identities must occupy distinct pitch-class keys for a tuning
// to represent the complete scale with one fixed ratio on each key.
inline bool hasDistinctScaleSteps(const JustScale & scale, int edo) {
  if (edo <= 0) return false;
  std::vector<bool> used(static_cast<std::size_t>(edo), false);
  for (const auto & note : scale.gamut) {
    if (!scale.contains(note)) continue;
    const auto step = static_cast<std::size_t>(note.ratio.steps(edo) % edo);
    if (used[step]) return false;
    used[step] = true;
  }
  return true;
}

// The historic modes specifically require 53-EDO's Pythagorean notation.
// Other rational scales require distinct keys; the gamut itself may collide.
// Otonal and utonal are the exception: two of their degrees share a key in every
// tuning but 53-EDO, and are entered with a correction each.
static inline bool scaleSupportsTuning(Scale scale, Tuning tuning) {
  if (isBabylonianMode(scale) && tuning != Tuning::EDO53) return false;
  if (scale == Scale::OTONAL || scale == Scale::UTONAL) return tuning == Tuning::EDO19 || tuning == Tuning::EDO31 || tuning == Tuning::EDO53;
  if (auto just = justScale(scale)) return hasDistinctScaleSteps(*just, edoStepsFor(tuning));
  return true;
}

// The scale's gamut; empty when it has none (the song is tempered).
constexpr std::span<const GamutNote> scaleGamut(Scale scale) {
  auto just = justScale(scale);
  return just ? just->gamut : std::span<const GamutNote>{};
}

// Indices into scaleGamut(scale) of the scale's notes, by ascending ratio.
// Empty for a scale with no gamut.
static inline std::vector<std::size_t> scaleGamutIndices(Scale scale) {
  std::vector<std::size_t> out;
  auto just = justScale(scale);
  if (!just) return out;
  for (std::size_t i = 0; i < just->gamut.size(); i++) {
    if (just->contains(just->gamut[i])) out.push_back(i);
  }
  std::sort(out.begin(), out.end(), [&](std::size_t a, std::size_t b) { return just->gamut[a].ratio < just->gamut[b].ratio; });
  return out;
}

// Each scale's own degrees, relative to C, in Note::stringToKey()'s own
// note-name syntax. Empty for Scale::NONE. Song::getScaleDegreesWindow()
// resolves a maqām's names in the song's tuning; a scale with a gamut it takes
// from the ratios instead, since a name read in a tuning that ignores the arrow
// can land on another step (the
// Babylonian modes' E, A and B♭ carry arrows). The names are what note entry
// and the docs spell those degrees with.
static inline std::vector<std::string_view> scaleDegreeNames(Scale scale) {
  switch (scale) {
  case Scale::MAJOR: return { "C", "D", "E", "F", "G", "A", "B" };
  case Scale::MINOR: return { "C", "D", "E♭", "F", "G", "A♭", "B♭" };
  case Scale::OTONAL:
  case Scale::UTONAL:
  case Scale::DIAMOND:
  case Scale::NIS_TUHRIM:
  case Scale::ISARTUM:
  case Scale::EMBUBUM:
  case Scale::NID_QABLIM:
  case Scale::QABLITUM:
  case Scale::KITMUM:
  case Scale::PITUM:
  case Scale::PHRYGIAN_TONOS: {
    std::vector<std::string_view> names;
    auto just = justScale(scale);
    if (!just) return names;
    for (auto i : scaleGamutIndices(scale)) names.push_back(just->gamut[i].spelling);
    return names;
  }
  case Scale::RAST:
    return {"C", "D", "E𝄳", "F", "G", "A", "B𝄳"};
  case Scale::BAYATI:
    return {"C", "D𝄳", "E♭", "F", "G", "A♭", "B♭"};
  case Scale::HIJAZ:
    return {"C", "D♭", "E", "F", "G", "A♭", "B♭"};
  case Scale::NAHAWAND:
    return {"C", "D", "E♭", "F", "G", "A♭", "B♭"};
  case Scale::KURD:
    return {"C", "D♭", "E♭", "F", "G", "A♭", "B♭"};
  case Scale::AJAM:
    return {"C", "D", "E", "F", "G", "A", "B"};
  case Scale::SABA:
    return {"C", "D𝄳", "E♭", "F♭", "G", "A♭", "B♭"};
  case Scale::SIKAH:
    return {"C", "D𝄳", "E𝄳", "F𝄲", "G", "A𝄳", "B𝄳"};
  case Scale::NONE: return {};
  }
  return {};
}

#endif
