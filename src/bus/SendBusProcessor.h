#ifndef _SENDBUSPROCESSOR_H_
#define _SENDBUSPROCESSOR_H_

#include "../audio/AudioBuffer.h"
#include "../ambisonic/ChannelConfiguration.h"
#include "../ambisonic/AmbisonicEncoding.h"
#include "BusEffect.h"

#include <array>
#include <memory>
#include <vector>

// Owned by SongState (one per playback session, persisting across every
// block - see SongState.h): a generic 2-slot effect chain, fed by the
// cross-track AuxA (slot A's input) and AuxB (slot B's input) sums.
// Which concrete BusEffect occupies each slot is the song's (SongState::
// updateBus()); another one is swapped in while playing with a short fade.
//
// This class's own output is *always* ambisonic-shaped (config.
// numberOfChannels() - 4 at order 1, 9 at order 2 for every real top-level
// song config, since ChannelConfiguration::STEREO doesn't exist at all -
// see ambisonic_channels_), never a plain stereo signal. SongState
// accumulates it directly into the top-level mixer, which is guaranteed to
// be ambisonic-shaped too - this class itself has no notion of "stereo
// bus" at all.
//
// Slot B is processed first each block, then its pre-encode tap sum
// (BusEffect::getChainSendSum()), scaled by its own chain-send ratio
// (BusEffect::getChainSendLevel()), is added into slot A's input before
// slot A processes - a same-block (not one-block-delayed) chain send.
// Slot A is always the chain's terminal: its own chain-send ratio exists
// (every BusEffect has one, uniformly) but is never read by anything,
// since nothing sits after it. Every slot's taps are then encoded into
// the ambisonic bus uniformly via each effect's own getTapDirection()/
// getWetLevel()/getTapEncoder() - there is no special-cased "slot A's
// directions are fixed, computed once" fast path any more (see
// FDNReverb::getTapDirection(), which now owns what this class used to
// hardcode for whichever effect happened to be in slot A).
// Peak level (per sample, any ambisonic channel) below which the bus's
// output counts as silent: -100 dBFS, inaudible next to any program
// material, so a decayed tail stops reaching the mix (and the scopes) as
// structural silence instead of half a minute more of it. Far above
// kDenormalGuard (BusEffect.h), the only thing left flowing through an idle
// effect. Judged per block, so a tail that merely dips between swells is
// not mistaken for silence.
inline constexpr float kBusAudibleFloor = 1e-5f;

// How long the output keeps counting as audible after its peak last
// reached kBusAudibleFloor, so a decaying tail is never cut mid-fade.
inline constexpr float kBusAudibleHoldSeconds = 0.1f;

// How long an effect takes to give way to the next one in its slot.
inline constexpr float kBusSwapSeconds = 0.01f;

class SendBusProcessor {
 public:
  explicit SendBusProcessor(const ChannelConfiguration & config);

  static constexpr int kSlotA = 0;
  static constexpr int kSlotB = 1;

  // Installs an effect that is ready to run, at once: before playing.
  void setSlotEffect(int slot, std::unique_ptr<BusEffect> effect);
  // The same while sounding: the old effect fades out over kBusSwapSeconds, the
  // new one's input fades in. What it replaces is destroyed on another thread.
  void replaceSlotEffect(int slot, std::unique_ptr<BusEffect> effect);

  BusEffect & getSlotEffect(int slot) { return *slots_[static_cast<size_t>(slot)]; }
  const BusEffect & getSlotEffect(int slot) const { return *slots_[static_cast<size_t>(slot)]; }

  // aux_a_mono/aux_b_mono: single-channel (mono) cross-track sums for
  // this block, feeding slot A/B's input respectively (before any chain
  // send - see the class comment above). Processes silent input too, so
  // every slot's internal tail/feedback/pattern state stays continuous
  // across blocks, until input and output have both stayed under
  // kBusAudibleFloor for longer than either effect keeps a sample
  // (BusEffect::idleAfterSeconds()): nothing audible is left inside then,
  // so the effects are not run again until input returns. return_a/return_b scale
  // each slot's output into the bus (the master track's Send A/B) - not
  // what slot B's chain send feeds slot A, which stays pre-return.
  void process(const AudioBuffer & aux_a_mono, const AudioBuffer & aux_b_mono, int frames, float return_a = 1.0f, float return_b = 1.0f);

  const AudioBuffer & getBusAmbisonic() const { return bus_ambisonic_; }

  // Whether the last process() produced anything worth mixing in: its peak
  // reached kBusAudibleFloor within the last kBusAudibleHoldSeconds. When
  // false the caller leaves getBusAmbisonic() out of the mix.
  bool isAudible() const { return hold_remaining_ > 0; }

 private:
  // Both default-constructed to NullBusEffect (BusEffectRegistry.h) in
  // this class's own constructor, so process() is always safe to call
  // even before SongState::initialize() ever calls setSlotEffect() (e.g.
  // a test constructing this class directly) - never a raw nullptr.
  std::array<std::unique_ptr<BusEffect>, 2> slots_;
  struct Leaving {
    std::unique_ptr<BusEffect> effect;
    int left = 0; // frames until it is silent
  };
  std::array<Leaving, 2> leaving_;
  std::array<int, 2> entering_{};        // frames until a new effect gets its whole input
  std::array<float, 2> returns_{-1, -1}; // the last block's, for the ramp of an encodeDirect() output
  float chain_level_ = -1.0f;
  int swap_frames_;
  std::vector<float> faded_input_;

  const float * fadedInput(int slot, const float * input, int frames);
  void encodeTaps(BusEffect & effect, int frames, float gain);
  void encodeDirect(BusEffect & effect, int frames, float from, float to, int fadeLeft = -1);
  void clearDirectScratch(int frames);
  float leavingGain(int left, int frame) const { return fadeAt(std::max(0, left - frame)); }
  float fadeAt(int left) const { return static_cast<float>(left) / static_cast<float>(swap_frames_); }

  // Scratch buffers reused across process() calls - resize() only grows
  // the underlying allocation the first time a given (or larger) block
  // size is seen, so this doesn't allocate on the audio thread once
  // warmed up.
  std::vector<float> chain_scratch_;     // slot B's getChainSendSum() output
  std::vector<float> combined_a_input_;  // aux_a_mono + chain_scratch_ * chain level

  // config.numberOfChannels() - 4 or 9 for every real top-level AMBISONIC
  // config. The only other value ever seen here is 1, for the synthetic
  // top-level MONO config one regression test constructs directly -
  // SongState only ever calls process()/getBusAmbisonic() when its own
  // config is AMBISONIC, so that case never actually reaches this class's
  // process() method in practice. Fixed for this instance's lifetime.
  int ambisonic_channels_;

  int hold_frames_;        // kBusAudibleHoldSeconds in frames
  int hold_remaining_ = 0; // frames of audibility left, see isAudible()
  int sample_rate_;
  int64_t quiet_frames_ = 0; // input and output under kBusAudibleFloor this long, see process()
  bool idle_ = false;     // the effects were not run; bus_ambisonic_ holds zeros

  AudioBuffer bus_ambisonic_;    // always ambisonic_channels_ channels
  AudioBuffer direct_scratch_;   // one slot's encodeDirect() output, when it is scaled
};

#endif
