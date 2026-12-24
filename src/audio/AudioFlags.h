#ifndef _AUDIOFLAGS_H_
#define _AUDIOFLAGS_H_

#include <cstdint>

// Buffer metadata shares one word, but the channel layout and solo state
// belong to the buffer, while diagnostic conditions follow its contents.
enum class AudioFlag : uint32_t {
  // A note sounded from a sample outside its instrument's key or velocity range.
  OutOfRange = 1u << 0,
  Solo = 1u << 1,
  HasAuxA = 1u << 2,
  HasAuxB = 1u << 3,
};

class AudioFlags {
 public:
  constexpr AudioFlags() = default;
  constexpr AudioFlags(AudioFlag flag) : bits_(static_cast<uint32_t>(flag)) { }
  constexpr bool has(AudioFlag flag) const { return (bits_ & static_cast<uint32_t>(flag)) != 0; }
  constexpr bool any() const { return bits_ != 0; }
  constexpr uint32_t bits() const { return bits_; }
  static constexpr AudioFlags fromBits(uint32_t bits) { AudioFlags f; f.bits_ = bits; return f; }
  constexpr AudioFlags operator|(AudioFlags other) const { return fromBits(bits_ | other.bits_); }
  constexpr AudioFlags & operator|=(AudioFlags other) { bits_ |= other.bits_; return *this; }
  constexpr bool operator==(const AudioFlags &) const = default;

  constexpr void set(AudioFlag flag, bool enabled) {
    const auto bit = static_cast<uint32_t>(flag);
    if (enabled) bits_ |= bit;
    else bits_ &= ~bit;
  }

  static constexpr AudioFlags forBuffer(bool aux_a, bool aux_b, bool solo = false) {
    AudioFlags flags;
    flags.set(AudioFlag::HasAuxA, aux_a);
    flags.set(AudioFlag::HasAuxB, aux_b);
    flags.set(AudioFlag::Solo, solo);
    return flags;
  }

  constexpr AudioFlags structural() const { return fromBits(bits_ & kStructuralBits); }
  // New diagnostic bits automatically propagate; only structural bits are excluded.
  constexpr AudioFlags diagnostics() const { return fromBits(bits_ & ~kStructuralBits); }

 private:
  static constexpr uint32_t kStructuralBits = static_cast<uint32_t>(AudioFlag::Solo)
    | static_cast<uint32_t>(AudioFlag::HasAuxA) | static_cast<uint32_t>(AudioFlag::HasAuxB);
  uint32_t bits_ = 0;
};

#endif
