#ifndef _LFO_H_
#define _LFO_H_

#include <algorithm>
#include <cmath>

// A low-frequency oscillator as a function of position: nothing is carried
// from one call to the next, so the same position always gives the same value.
namespace dsp {

struct LfoSettings {
  enum class Shape { SINE,
                     TRIANGLE,
                     SAW_UP,
                     SAW_DOWN,
                     SQUARE };

  // What the speed is given in: the rows of a cycle, or cycles in a second.
  enum class Rate { ROWS,
                    HERTZ };
  // What the phase counts from: row 0 of the song, or the start of each note.
  enum class Restart { SONG,
                       NOTE };

  Shape shape = Shape::SINE;
  float rows = 16.0f; // the length of a cycle
  float phase = 0.0f; // where the phase counts from, in degrees
  Rate rate = Rate::ROWS;
  float hertz = 5.0f;
  Restart restart = Restart::SONG;

  bool operator==(const LfoSettings &) const = default;
};

// A faster cycle than this is slowed to it: the value is only followed every few samples.
constexpr double kMaxLfoHertz = 30.0;
// What a jump of a square or saw wave takes.
constexpr double kLfoJumpSeconds = 0.005;

// Cycles per row, at `rows_per_second`.
inline double lfoCyclesPerRow(const LfoSettings & settings, double rows_per_second) {
  double cycles = settings.rows > 0.0f ? 1.0 / static_cast<double>(settings.rows) : 0.0;
  if (settings.rate == LfoSettings::Rate::HERTZ) cycles = rows_per_second > 0.0 ? static_cast<double>(settings.hertz) / rows_per_second : 0.0;
  return rows_per_second > 0.0 ? std::min(cycles, kMaxLfoHertz / rows_per_second) : cycles;
}

// The wave in -1..1 at `at` (0..1) of its cycle. `jump` is how much of a cycle a jump is spread over.
inline double lfoWave(LfoSettings::Shape shape, double at, double jump) {
  constexpr double two_pi = 6.283185307179586;
  const double edge = std::min(jump, 0.25);
  // From `from` at the jump to the wave itself `edge` later.
  auto eased = [edge](double since, double from, double to) { return since < edge ? from + (to - from) * since / edge : to; };
  switch (shape) {
    case LfoSettings::Shape::SINE:
      return std::sin(two_pi * at);
    case LfoSettings::Shape::TRIANGLE:
      return at < 0.25 ? 4.0 * at : at < 0.75 ? 2.0 - 4.0 * at
                                              : 4.0 * at - 4.0;
    case LfoSettings::Shape::SAW_UP:
      return at < edge ? eased(at, 1.0, 2.0 * edge - 1.0) : 2.0 * at - 1.0;
    case LfoSettings::Shape::SAW_DOWN:
      return at < edge ? eased(at, -1.0, 1.0 - 2.0 * edge) : 1.0 - 2.0 * at;
    case LfoSettings::Shape::SQUARE:
      return at < 0.5 ? eased(at, -1.0, 1.0) : eased(at - 0.5, 1.0, -1.0);
  }
  return 0.0;
}

// The value in -1..1, `rows` rows from where the phase counts from.
inline float lfoValue(const LfoSettings & settings, double rows, double rows_per_second) {
  const double per_row = lfoCyclesPerRow(settings, rows_per_second);
  double at = static_cast<double>(settings.phase) / 360.0 + rows * per_row;
  at -= std::floor(at);
  return static_cast<float>(lfoWave(settings.shape, at, kLfoJumpSeconds * per_row * rows_per_second));
}

} // namespace dsp

#endif
