#ifndef _AUDIOFLAGS_H_
#define _AUDIOFLAGS_H_

#include <cstdint>

// Conditions the audio carries along with its samples, as a bitmask: a voice
// raises one, every stage that combines or re-makes buffers passes it on
// (mix(), assign(), the copy and move operations, TrackFifo::read(), the
// effects that build a new buffer), and the master ends up with the union of
// everything that sounded in the block. A flag describes the content, so
// zero() and clear() drop it.
enum class AudioFlag : uint8_t {
  // A note sounded from a sample outside the key or velocity range its
  // instrument has samples for (the nearest sample was used instead).
  OutOfRange = 1 << 0,
};

class AudioFlags {
 public:
  constexpr AudioFlags() = default;
  constexpr AudioFlags(AudioFlag flag) : bits_(static_cast<uint8_t>(flag)) { }
  constexpr bool has(AudioFlag flag) const { return (bits_ & static_cast<uint8_t>(flag)) != 0; }
  constexpr bool any() const { return bits_ != 0; }
  constexpr uint8_t bits() const { return bits_; }
  static constexpr AudioFlags fromBits(uint8_t bits) { AudioFlags f; f.bits_ = bits; return f; }
  constexpr AudioFlags operator|(AudioFlags other) const { return fromBits(static_cast<uint8_t>(bits_ | other.bits_)); }
  constexpr AudioFlags & operator|=(AudioFlags other) { bits_ = static_cast<uint8_t>(bits_ | other.bits_); return *this; }
  constexpr bool operator==(const AudioFlags &) const = default;

 private:
  uint8_t bits_ = 0;
};

#endif
