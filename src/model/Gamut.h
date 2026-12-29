#ifndef _GAMUT_H_
#define _GAMUT_H_

#include "Ratio.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <numeric>
#include <span>
#include <string_view>

// A gamut is a set of just ratios above the tonic that scales (Scale.h) are
// selections from, and that the tuner (JustIntonation.h) tunes from whatever
// scale a song is in. There are three: the extended diamond below (kExtendedDiamond),
// which the otonal and utonal scales select from, Ellis's duodene (kDuodene),
// and the Pythagorean gamut (kPythagorean), a chain of fifths.
//
// The extended diamond is the third-order diamond: every quotient of two odd
// identities, the products of at most three of the primes 3, 5 and 7
// (gamut::kIdentities), octave-reduced: 147 ratios on all 53 keys of 53-EDO. A quotient
// of the greater by the smaller is otonal, its reciprocal utonal, so the gamut has
// two harmonic sides of 75, each the mirror r -> 2/r of the other; the tonic, the
// fourth and the fifth are in both. The second-order diamond inside it, of products of
// at most two of the primes, is the melodic reference: the roots, sixteen on each side,
// are chosen from it alone. The other notes are supporting notes, which chords are made
// with. docs/extended-diamond.md has the construction.
enum class GamutSide {
  BOTH,   // on both sides
  OTONAL, // on the otonal side only
  UTONAL, // on the utonal side only
};

constexpr bool onSide(GamutSide note, GamutSide side) { return note == GamutSide::BOTH || note == side; }

struct GamutNote {
  Ratio ratio;
  GamutSide side;
  // In Note::stringToKey()'s syntax, resolved by the song's tuning. The arrow
  // is one 53-EDO step and ignored elsewhere.
  std::string_view spelling;
  // Index of the mirror note in the same table (itself for 1/1), or
  // gamut::kNoMirror when the table is not closed under mirroring.
  std::size_t mirror;
  // A degree of the melodic scale of its side. False for a supporting note.
  bool degree = true;
  // In the second-order diamond. False in a table that is no diamond.
  bool reference = false;
};

namespace gamut {
inline constexpr std::size_t kNoMirror = static_cast<std::size_t>(-1);

// The seven-note core of each scale: the octave divided at the fourth (its
// harmonic mean) and the fifth (its arithmetic mean), then the fourth and the
// fifth above the tonic and the ones below its octave each divided once more, by
// the arithmetic mean for otonal and by the harmonic mean for utonal. Ascending.
constexpr std::array<Ratio, 7> core(GamutSide side) {
  constexpr Ratio tonic{1, 1}, octave{2, 1};
  constexpr Ratio fourth = harmonicMean(tonic, octave), fifth = arithmeticMean(tonic, octave);
  auto divide = [&](Ratio low, Ratio high) { return side == GamutSide::UTONAL ? harmonicMean(low, high) : arithmeticMean(low, high); };
  return {tonic, divide(tonic, fourth), divide(tonic, fifth), fourth, fifth, divide(fourth, octave), divide(fifth, octave)};
}

// The odd primes the identities of the diamonds are made of.
inline constexpr std::array<int, 3> kOddPrimes = {3, 5, 7};
// The orders of the melodic reference and of the whole gamut.
inline constexpr int kReferenceOrder = 2, kGamutOrder = 3;

// The products of at most `Order` of the primes, one that is taken twice counted twice. Ascending.
template <int Order>
constexpr auto identities() {
  std::array<int, static_cast<std::size_t>((Order + 1) * (Order + 2) * (Order + 3) / 6)> out{};
  std::size_t size = 0;
  auto power = [](int prime, int exponent) {
    int product = 1;
    while (exponent-- > 0) product *= prime;
    return product;
  };
  for (int a = 0; a <= Order; a++) {
    for (int b = 0; a + b <= Order; b++) {
      for (int c = 0; a + b + c <= Order; c++) out[size++] = power(kOddPrimes[0], a) * power(kOddPrimes[1], b) * power(kOddPrimes[2], c);
    }
  }
  std::sort(out.begin(), out.end());
  return out;
}
inline constexpr auto kReferenceIdentities = identities<kReferenceOrder>();
inline constexpr auto kIdentities = identities<kGamutOrder>();

// How many of the primes the odd part of a number is a product of.
constexpr int primeCount(int n) {
  int count = 0;
  for (int prime : kOddPrimes) {
    for (; n % prime == 0; n /= prime) count++;
  }
  return count;
}
// Whether no odd part of the ratio is above 49, the greatest identity of the reference diamond.
constexpr bool isSimple(Ratio ratio) {
  auto odd = [](int n) {
    while (n % 2 == 0) n /= 2;
    return n;
  };
  return std::max(odd(ratio.num), odd(ratio.den)) <= kReferenceIdentities.back();
}
// Whether a ratio of the gamut is in the reference diamond. A divisor of an identity is one too, so the lowest terms tell.
constexpr bool inReference(Ratio ratio) { return primeCount(ratio.num) <= kReferenceOrder && primeCount(ratio.den) <= kReferenceOrder; }

namespace detail {
struct SidedRatio {
  Ratio ratio;
  bool otonal = false, utonal = false;
};

// Every pair of identities with no common factor is one ratio of its own, and the others repeat these.
constexpr std::size_t countQuotients() {
  std::size_t count = 0;
  for (int a : kIdentities) {
    for (int b : kIdentities) count += std::gcd(a, b) == 1;
  }
  return count;
}

// The quotients with the sides they are on, ascending.
constexpr auto quotients() {
  std::array<SidedRatio, countQuotients()> out{};
  std::size_t size = 0;
  for (int a : kIdentities) {
    for (int b : kIdentities) {
      if (std::gcd(a, b) != 1) continue;
      const Ratio ratio = Ratio{a, b}.reduced();
      // The fourth and the fifth are in both cores, so on both sides.
      const bool both = ratio == Ratio{4, 3} || ratio == Ratio{3, 2};
      out[size++] = {ratio, a >= b || both, a <= b || both};
    }
  }
  std::sort(out.begin(), out.end(), [](const SidedRatio & a, const SidedRatio & b) { return a.ratio < b.ratio; });
  return out;
}

// Every pitch the melodic degrees are chosen from, by the reference diamond: the notes of the two cores together, and the two means of each pair of them
// within one octave, both ends included. Made once: a compiler's limit on constant evaluation leaves no room to make them for each
// ratio of the gamut.
constexpr auto coreMeans() {
  std::array<Ratio, 15> cores{};
  std::size_t size = 0;
  for (auto side : {GamutSide::OTONAL, GamutSide::UTONAL}) {
    for (auto note : core(side)) cores[size++] = note;
  }
  cores[size++] = Ratio{2, 1};
  std::array<Ratio, cores.size() * cores.size()> out{}; // the unused ones are 1/1, the tonic
  std::size_t count = 0;
  for (auto low : cores) {
    out[count++] = low.reduced();
    for (auto high : cores) {
      if (!(low < high)) continue;
      out[count++] = arithmeticMean(low, high).reduced();
      out[count++] = harmonicMean(low, high).reduced();
    }
  }
  return out;
}
inline constexpr auto kCoreMeans = coreMeans();

// The nearest 53-EDO key of a ratio within the octave. The steps of its primes do not always add up to it: 50/49 is on key 2.
constexpr int stepIn53(Ratio ratio) {
  const double kStep = 1.0131641430249, kHalfStep = 1.0065605510133; // 2^(1/53), 2^(1/106)
  const double value = static_cast<double>(ratio.num) / static_cast<double>(ratio.den);
  int step = 0;
  for (double bound = kHalfStep; value > bound; bound *= kStep) step++;
  return step;
}

// The name of a 53-EDO key in the extended diamond: without an arrow wherever one of the usual accidentals reaches the key.
// Where a sharp and a flat both do, an otonal note has the sharp.
constexpr std::string_view spelling(int step, bool otonal) {
  constexpr std::array<std::string_view, 53> kNames = {
      "C", "C↑", "D𝄫", "C♯", "C♯↑", "D♭↓", "D♭", "C𝄪", "D↓", "D", "E𝄫", "D♯↓", "D♯", "E♭↓",
      "E♭", "F𝄫", "D𝄪", "E", "E↑", "F♭", "E♯", "F↓", "F", "F↑", "G𝄫", "F♯", "F♯↑",
      "G♭↓", "G♭", "F𝄪", "G↓", "G", "A𝄫", "G♯↓", "G♯", "A♭↓", "A♭", "A♭↑", "G𝄪", "A",
      "A↑", "B𝄫", "A♯", "A♯↑", "B♭↓", "B♭", "C𝄫", "B↓", "B", "B↑", "C♭", "B♯", "C↓"};
  if (otonal && step == 24) return "E𝄪";
  if (otonal && step == 46) return "A𝄪";
  return kNames[static_cast<std::size_t>(step)];
}

constexpr auto extendedDiamond() {
  constexpr auto made = quotients();
  std::array<GamutNote, made.size()> out{};
  for (std::size_t i = 0; i < out.size(); i++) {
    const auto & note = made[i];
    out[i].ratio = note.ratio;
    out[i].side = !note.utonal ? GamutSide::OTONAL : !note.otonal ? GamutSide::UTONAL
                                                                  : GamutSide::BOTH;
    out[i].spelling = spelling(stepIn53(note.ratio), note.otonal);
    out[i].reference = inReference(note.ratio);
    out[i].degree = out[i].reference && std::find(kCoreMeans.begin(), kCoreMeans.end(), note.ratio) != kCoreMeans.end();
    out[i].mirror = (out.size() - i) % out.size(); // ascending and closed; mirrorsAreConsistent() checks it
  }
  return out;
}
} // namespace detail

// By ascending ratio, so the mirror of index i is size() - i (1/1 is its own).
inline constexpr auto kExtendedDiamond = detail::extendedDiamond();

constexpr std::size_t countIn(std::span<const GamutNote> table, GamutSide side, bool degrees_only) {
  std::size_t count = 0;
  for (const auto & note : table) count += onSide(note.side, side) && (note.degree || !degrees_only);
  return count;
}

// The Pythagorean gamut: thirteen notes of the chain of fifths, six below the
// tonic and six above, octave-reduced and in the order of the chain. All are 3-limit. For 53-EDO only:
// 31-EDO cannot tune it under any spelling (81/64 lies between its steps 10
// and 11). The spellings are 53-EDO's names for each note's step, where the
// natural notes are the just major scale, so they are not always the
// chain-of-fifths names (given in the comments): the Pythagorean E, A and B♭
// are an arrow away from the natural ones, and the notes six fifths out are
// named for the nearer step.
inline constexpr std::array<GamutNote, 13> kPythagorean = {{
    {Ratio{1024, 729}, GamutSide::BOTH, "F♯↑", 12}, // chain: G♭, 6 fifths down
    {Ratio{256, 243}, GamutSide::BOTH, "C♯↑", 11},  // chain: D♭
    {Ratio{128, 81}, GamutSide::BOTH, "A♭↓", 10},   // chain: A♭
    {Ratio{32, 27}, GamutSide::BOTH, "E♭↓", 9},     // chain: E♭
    {Ratio{16, 9}, GamutSide::BOTH, "B♭↓", 8},      // chain: B♭
    {Ratio{4, 3}, GamutSide::BOTH, "F", 7},         // chain: F
    {Ratio{1, 1}, GamutSide::BOTH, "C", 6},
    {Ratio{3, 2}, GamutSide::BOTH, "G", 5},       // chain: G
    {Ratio{9, 8}, GamutSide::BOTH, "D", 4},       // chain: D
    {Ratio{27, 16}, GamutSide::BOTH, "A↑", 3},    // chain: A
    {Ratio{81, 64}, GamutSide::BOTH, "E↑", 2},    // chain: E
    {Ratio{243, 128}, GamutSide::BOTH, "B↑", 1},  // chain: B
    {Ratio{729, 512}, GamutSide::BOTH, "G♭↓", 0}, // chain: F♯, 6 fifths up
}};

// Ellis's duodene: twelve 5-limit notes, one per key of 12-EDO. B♭ is 9/5, not
// 16/9, so that in minor the v and ♭III triads are pure; F-B♭ is then 27/20,
// the comma any fixed twelve-note just scale leaves somewhere. By ascending
// ratio. The spellings mean these ratios in 31 and 53-EDO; the notes are not
// closed under mirroring (the mirror of 9/5 is 10/9).
inline constexpr std::array<GamutNote, 12> kDuodene = {{
    {Ratio{1, 1}, GamutSide::BOTH, "C", kNoMirror},
    {Ratio{16, 15}, GamutSide::BOTH, "D♭↓", kNoMirror},
    {Ratio{9, 8}, GamutSide::BOTH, "D", kNoMirror},
    {Ratio{6, 5}, GamutSide::BOTH, "E♭", kNoMirror},
    {Ratio{5, 4}, GamutSide::BOTH, "E", kNoMirror},
    {Ratio{4, 3}, GamutSide::BOTH, "F", kNoMirror},
    {Ratio{45, 32}, GamutSide::BOTH, "F♯↑", kNoMirror},
    {Ratio{3, 2}, GamutSide::BOTH, "G", kNoMirror},
    {Ratio{8, 5}, GamutSide::BOTH, "A♭", kNoMirror},
    {Ratio{5, 3}, GamutSide::BOTH, "A", kNoMirror},
    {Ratio{9, 5}, GamutSide::BOTH, "B♭", kNoMirror},
    {Ratio{15, 8}, GamutSide::BOTH, "B", kNoMirror},
}};

constexpr bool mirrorsAreConsistent(std::span<const GamutNote> table) {
  for (std::size_t i = 0; i < table.size(); i++) {
    const auto & note = table[i];
    if (note.mirror == kNoMirror) continue;
    if (note.mirror >= table.size() || table[note.mirror].mirror != i) return false;
    if (table[note.mirror].ratio != note.ratio.mirror()) return false;
  }
  return true;
}
constexpr bool hasDistinctNormalizedRatios(std::span<const GamutNote> table) {
  for (std::size_t i = 0; i < table.size(); ++i) {
    if (table[i].ratio != table[i].ratio.reduced()) return false;
    for (std::size_t j = 0; j < i; ++j) if (table[i].ratio == table[j].ratio) return false;
  }
  return true;
}
static_assert(kReferenceIdentities.size() == 10 && kIdentities.size() == 20);
static_assert(kExtendedDiamond.size() == 147);
static_assert(countIn(kExtendedDiamond, GamutSide::OTONAL, false) == 75 && countIn(kExtendedDiamond, GamutSide::UTONAL, false) == 75);
static_assert(countIn(kExtendedDiamond, GamutSide::OTONAL, true) == 16 && countIn(kExtendedDiamond, GamutSide::UTONAL, true) == 16);
static_assert(hasDistinctNormalizedRatios(kExtendedDiamond));
static_assert(hasDistinctNormalizedRatios(kPythagorean));
static_assert(hasDistinctNormalizedRatios(kDuodene));
static_assert(mirrorsAreConsistent(kExtendedDiamond));
static_assert(mirrorsAreConsistent(kPythagorean));
static_assert(core(GamutSide::OTONAL) == std::array<Ratio, 7>{Ratio{1, 1}, Ratio{7, 6}, Ratio{5, 4}, Ratio{4, 3}, Ratio{3, 2}, Ratio{5, 3}, Ratio{7, 4}});
static_assert(core(GamutSide::UTONAL) == std::array<Ratio, 7>{Ratio{1, 1}, Ratio{8, 7}, Ratio{6, 5}, Ratio{4, 3}, Ratio{3, 2}, Ratio{8, 5}, Ratio{12, 7}});

} // namespace gamut

#endif
