#ifndef _EFFECT_H_
#define _EFFECT_H_

#include "../model/Track.h"

class Effect : public Track {
 public:
  Effect() : Track(TrackType::EFFECT) { }

  // Off, it passes what is in it through; one that places its sound itself still does that.
  bool isEnabled() const { return enabled_; }
  void setEnabled(bool enabled) { enabled_ = enabled; }

  // In an instrument an effect that is off is not there: what is in it plays as it would alone.
  // An override starts with the same test.
  std::unique_ptr<VoiceState> playNote(const ChannelConfiguration & config, const SphericalPosition & position, SpatialMode spatial_mode, Tuning tuning, float detune, float velocity, int note_value, const SendLevels & sends, const NoteCoordinate & note_coord) const override {
    if (enabled_) return Track::playNote(config, position, spatial_mode, tuning, detune, velocity, note_value, sends, note_coord);
    auto group = std::make_unique<VoiceState>(config);
    for (auto & child : getChildren()) {
      if (auto voice = child->playNote(config, position, spatial_mode, tuning, detune, velocity, note_value, sends, note_coord)) group->addChild(child->getInternalId(), std::move(voice));
    }
    return group;
  }

  void loadParameters(const ParameterSource & input) override {
    Track::loadParameters(input);
    enabled_ = input.get<bool>("enabled", true);
  }
  void storeParameters(ParameterSource & output) const override {
    Track::storeParameters(output);
    output.set("enabled", enabled_, true);
  }

 protected:
  void setVendorName(std::string vendor_name) { vendor_name_ = std::move(vendor_name); }
  
 private:
  std::string vendor_name_;
  bool enabled_ = true;
};

#endif
