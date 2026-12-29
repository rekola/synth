#pragma once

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
} // namespace pitch_glide
