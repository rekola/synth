#pragma once

#include "Command.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <string_view>

// YGxx is an explicit duration, never effect memory. The logarithmic
// representation gives short bends useful resolution without capping
// longer slides at approximately one second. This mapping is file format.
namespace pitch_glide {
inline double milliseconds(int code) {
  return code <= 0 ? 0.0 : 0.5 * std::exp2((std::min(code, 255) - 1) / 20.0);
}
inline int encode(double ms) {
  if (!(ms > 0.0)) return 0;
  if (ms >= milliseconds(255)) return 255;
  if (ms <= milliseconds(1)) return 1;
  return static_cast<int>(std::lround(1.0 + 20.0 * std::log2(ms / 0.5)));
}
inline int frames(int code, double sample_rate) {
  return code > 0 ? std::max(1, static_cast<int>(std::lround(milliseconds(code) * sample_rate / 1000.0))) : 0;
}
inline std::string text(int code) {
  if (code < 0 || code > 255) return {};
  constexpr char hex[] = "0123456789ABCDEF";
  return std::string{'Y', 'G', hex[code >> 4], hex[code & 15]};
}
inline int parse(std::string_view value) {
  if (value.size() != 4 || value.substr(0, 2) != "YG") return -1;
  auto hex = [](char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10 : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1; };
  int hi = hex(value[2]), lo = hex(value[3]);
  return hi < 0 || lo < 0 ? -1 : hi * 16 + lo;
}
inline int defaultCode() { return encode(45.0); }
// The last valid YG on a row wins. Both the editable PatternView and the
// immutable playback Pattern expose getCommandsAt().
template <typename PatternType>
int rowCode(const PatternType & pattern, int row) {
  int code = -1;
  for (const auto & command : pattern.getCommandsAt(row))
    if (command.isDurationPitchGlide() && command.isValid()) code = command.getDurationPitchGlideCode();
  return code;
}

// Keep all other row commands, including a manual legacy G/H command.
template <typename PatternType>
void writeRow(PatternType & pattern, int row, int code) {
  const auto commands = pattern.getCommandsAt(row);
  int column = -1;
  for (size_t i = 0; i < commands.size(); ++i)
    if (commands[i].isDurationPitchGlide()) column = static_cast<int>(i);
  Command command(text(code));
  if (column < 0) pattern.pushCommand(row, command);
  else pattern.setCommand(row, column, command);
}

// Whether every note of a row is a new strike, `struck(column)` saying so of a column's. A YG left there from what the row had
// before would glide them.
template <typename PatternType, typename Struck>
bool onlyStrikes(const PatternType & pattern, int row, Struck struck) {
  const auto notes = pattern.getNotes(row);
  for (size_t i = 0; i < notes.size(); ++i)
    if (notes[i].isNoteOn() && !struck(static_cast<int>(i))) return false;
  return true;
}

template <typename PatternType>
void eraseRow(PatternType & pattern, int row) {
  const auto commands = pattern.getCommandsAt(row);
  for (size_t i = commands.size(); i > 0; --i)
    if (commands[i - 1].isDurationPitchGlide()) pattern.deleteCommand(row, static_cast<int>(i - 1));
}

} // namespace pitch_glide
