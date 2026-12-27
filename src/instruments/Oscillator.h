#ifndef _OSCILLATOR_H_
#define _OSCILLATOR_H_

#include "Instrument.h"
#include "OscillatorArray.h"
#include "WaveformType.h"
#include "../ambisonic/SphericalPosition.h"
#include "../model/SendLevels.h"
#include "../model/NoteCoordinate.h"

class Oscillator : public Instrument {
 public:
  explicit Oscillator(WaveformType type) : type_(type) { }

  const char * getElementName() const override { return "oscillator"; }
  std::span<const ParameterDescriptor> getModulatableParameters() const override { return {&kNotePitch, 1}; }
  void loadParameters(const ParameterSource & input) override;
  void storeParameters(ParameterSource & output) const override;
  std::unique_ptr<VoiceState> playNote(const ChannelConfiguration & config, const SphericalPosition & position, SpatialMode spatial_mode, Tuning tuning, float detune, float velocity, int note_value, const SendLevels & sends, const NoteCoordinate & note_coord) const override;

 private:
  WaveformType type_;
  float level_ = 1.0f, pulse_width_ = 0.5f;
  // Array members of the one voice - see OscillatorArray.
  OscillatorArray array_;
  // Frequency ratio harmonic/subharmonic relative to the played note.
  int harmonic_ = 1, subharmonic_ = 1;
};

#endif
