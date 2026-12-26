#ifndef _LIVEEFFECTSTATE_H_
#define _LIVEEFFECTSTATE_H_

#include "../state/ParameterSource.h"
#include "../util/FloatText.h"
#include "../util/RenderProfile.h"
#include "Effect.h"
#include "EffectTrackState.h"

#include <algorithm>
#include <cassert>
#include <map>
#include <optional>
#include <string>
#include <utility>

// What an effect would write to a song file: two of them are equal when the effect sounds the same.
class EffectSettings : public ParameterSource {
 public:
  explicit EffectSettings(const Effect & effect) { effect.storeParameters(*this); }

  using ParameterSource::set;
  void set(const std::string & name, int value) override { values_[name] = std::to_string(value); }
  void set(const std::string & name, float value) override { values_[name] = float_text::format(value); }
  void set(const std::string & name, const std::string & value) override { values_[name] = value; }
  bool has(const std::string & name) const override { return values_.count(name) > 0; }

  bool operator==(const EffectSettings & other) const { return values_ == other.values_; }

 protected:
  int getIntImpl(const std::string & name, int default_value) const override {
    auto it = values_.find(name);
    return it == values_.end() ? default_value : static_cast<int>(float_text::parse(it->second));
  }
  float getFloatImpl(const std::string & name, float default_value) const override {
    auto it = values_.find(name);
    return it == values_.end() ? default_value : float_text::parse(it->second);
  }
  std::string getTextImpl(const std::string & name, const std::string & default_value) const override {
    auto it = values_.find(name);
    return it == values_.end() ? default_value : it->second;
  }

 private:
  std::map<std::string, std::string> values_;
};

// The track-tree state of an effect: it follows edits and the power switch
// while it plays. A change makes the DSP anew from the edited effect, gives it
// the running state of the old one (filter history, delay lines, LFO phases)
// and crossfades from the old to the new; an edit during a fade waits for the
// fade to end, and only the latest is taken. A DSP with no history, of an effect
// just added or turned on, first runs unheard until its delay lines have filled.
//
// `Dsp` is what an effect gives:
//   Dsp(const ChannelConfiguration &, const Model &)
//   AudioBuffer run(AudioBuffer)       what the children made in, the effect's output (in the parent's shape) out
//   AudioBuffer bypass(AudioBuffer)    the same with the effect off
//   TrackInfo info() const             of the last run
//   void carryFrom(const Dsp &)        the running state of the one it replaces
//   void restartFrom(const Dsp &)      optional: the same when the effect comes back on, with no history
//   bool isActive() const              optional: replaces the rule that the children decide
template <class Model, class Dsp>
class LiveEffectState : public EffectTrackState {
 public:
  LiveEffectState(const ChannelConfiguration & config, const Model & model) : LiveEffectState(config, model, Dsp(config, model)) {}
  LiveEffectState(const ChannelConfiguration & config, const Model & model, Dsp dsp)
      : EffectTrackState(config, model.getInternalId()), child_config_(model.getChildChannelConfiguration(config)), settings_(model), current_{std::move(dsp), model.isEnabled()} {}

  AudioBuffer render(int frames, const InstrumentPool & instruments, RenderContext & context) override {
    followSettings(context);
    auto input = renderChildren(frames, instruments, context, child_config_);
    render_profile::Scope timed(true);
    beginFade();
    if constexpr (requires(Dsp & d) { d.setModulation(nullptr); }) {
      const float * offsets = modulation(frames, context);
      current_.dsp.setModulation(offsets);
      if (outgoing_) outgoing_->dsp.setModulation(offsets);
    }
    const int regular = getChannelConfiguration().numberOfChannels();
    if (!outgoing_) return process(current_, std::move(input), true);

    auto before = process(*outgoing_, AudioBuffer(input), false);
    auto after = process(current_, std::move(input), true);
    const int length = fadeFrames();
    for (auto * side : {&before, &after}) {
      const bool rising = side == &after;
      for (int c = 0; c < side->numberOfChannels(); c++) {
        auto data = side->getChannelData(c);
        for (int i = 0; i < side->numberOfFrames(); i++) {
          const float at = std::clamp(static_cast<float>(faded_ + i) / static_cast<float>(length), 0.0f, 1.0f);
          const float level = at * at * (3.0f - 2.0f * at);
          data[i] *= rising ? level : 1.0f - level;
        }
      }
    }
    faded_ += frames;
    if (faded_ >= length) outgoing_.reset();

    AudioBuffer mixed(before.hasChannel(Channel::Main) || after.hasChannel(Channel::Main) ? regular : 0,
                      before.hasChannel(Channel::AuxA) || after.hasChannel(Channel::AuxA), before.hasChannel(Channel::AuxB) || after.hasChannel(Channel::AuxB), frames);
    mixed.zero();
    mixed.mixNamed(before);
    mixed.mixNamed(after);
    return mixed;
  }

  bool isActive() const override {
    if constexpr (requires(const Dsp & d) { d.isActive(); }) {
      if (current_.enabled) return current_.dsp.isActive();
    }
    return EffectTrackState::isActive();
  }

  void enterPlaying() override {
    if (!current_.enabled) return;
    outgoing_.emplace(current_);
    outgoing_->enabled = false;
    faded_ = -warmFrames();
  }

 protected:
  // For a DSP that takes a modulator (setModulation()): its offsets for this block, or null.
  virtual const float * modulation(int, const RenderContext &) { return nullptr; }

  void settingsChanged(const Track & effect) override {
    auto model = dynamic_cast<const Model *>(&effect);
    if (!model) return;
    EffectSettings settings(*model);
    if (settings == settings_) {
      wanted_.reset();
    } else if (!wanted_ || !(settings == wanted_settings_)) {
      wanted_.emplace(Side{Dsp(getChannelConfiguration(), *model), model->isEnabled()});
      wanted_settings_ = std::move(settings);
    }
  }

 private:
  struct Side {
    Dsp dsp;
    bool enabled;
  };

  static constexpr float kFadeSeconds = 0.01f;
  int fadeFrames() const { return std::max(1, static_cast<int>(kFadeSeconds * static_cast<float>(getChannelConfiguration().getAudioOutSampleRate()))); }

  // Longer than the delays of the effects that have one.
  static constexpr float kWarmSeconds = 0.06f;
  int warmFrames() const { return static_cast<int>(kWarmSeconds * static_cast<float>(getChannelConfiguration().getAudioOutSampleRate())); }

  void beginFade() {
    if (outgoing_ || !wanted_) return;
    const bool cold = !current_.enabled && wanted_->enabled;
    if (current_.enabled) {
      wanted_->dsp.carryFrom(current_.dsp);
    } else if constexpr (requires(Dsp & d) { d.restartFrom(d); }) {
      wanted_->dsp.restartFrom(current_.dsp);
    }
    outgoing_.emplace(std::move(current_));
    current_ = std::move(*wanted_);
    settings_ = std::move(wanted_settings_);
    wanted_.reset();
    faded_ = cold ? -warmFrames() : 0;
  }

  AudioBuffer process(Side & side, AudioBuffer input, bool report) {
    if (side.enabled) {
      auto out = side.dsp.run(std::move(input));
      if (report) {
        setEffectActive(out.numberOfChannels() > 0);
        setTrackInfo(side.dsp.info());
      }
      return out;
    }
    if (report) {
      setEffectActive(false);
      setTrackInfo(TrackInfo(input.numberOfChannels() > 0, input.isClipping()));
    }
    return side.dsp.bypass(std::move(input));
  }

  ChannelConfiguration child_config_;
  EffectSettings settings_;
  Side current_;
  std::optional<Side> outgoing_; // fading out
  int faded_ = 0;                // of the fade; negative while the new one runs unheard
  std::optional<Side> wanted_; // the latest edit not yet taken
  EffectSettings wanted_settings_ = settings_;
};

#endif
