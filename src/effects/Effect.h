#ifndef _EFFECT_H_
#define _EFFECT_H_

#include "../model/Track.h"

class Effect : public Track {
 public:
  Effect() : Track(TrackType::EFFECT) { }

  // Off, it passes what is in it through; one that places its sound itself still does that.
  bool isEnabled() const { return enabled_; }
  void setEnabled(bool enabled) { enabled_ = enabled; }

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
