#include "RackPanel.h"

#include "../bus/Haze.h"
#include "../bus/MultiTapDelay.h"
#include "../effects/Compressor.h"
#include "../effects/Distortion.h"
#include "../effects/Equalizer.h"
#include "../model/SongSource.h"

#include <cellui/CurveView.h>
#include <cellui/Fader.h>
#include <cellui/LevelBar.h>
#include <cellui/PolarPad.h>
#include <cellui/RangeBar.h>
#include <cellui/Stepper.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <optional>
#include <type_traits>

using cellui::CurveHandle;
using cellui::CurveView;
using cellui::Fader;
using cellui::Knob;
using cellui::PolarMark;
using cellui::PolarPad;
using cellui::RangeBar;
using cellui::Stepper;
using cellui::ValueScale;
using Cap = cellui::ControlSkin::Cap;
using Size = cellui::Knob::Size;

namespace {

FilterType filterTypeOf(const std::string & text) {
  for (auto type : {FilterType::lowpass, FilterType::highpass, FilterType::bandpass, FilterType::notch, FilterType::peak, FilterType::lowshelf, FilterType::highshelf})
    if (to_string(type) == text) return type;
  return FilterType::lowpass;
}

const std::vector<std::pair<float, std::string>> kFrequencyMarks = {{30.0f, "30"}, {100.0f, "100"}, {300.0f, "300"}, {1000.0f, "1k"}, {3000.0f, "3k"}, {10000.0f, "10k"}};

// An effect nobody has designed a panel for: a knob for each setting.
class GeneratedPanel : public RackPanel {
 public:
  GeneratedPanel(cellui::ChildOf parent, const std::string & element, const cellui::Charts & charts, float rate) : RackPanel(parent, element, charts, rate), half_(!sourceParameters(element).empty()) {
    for (auto & parameter : unitParameters(element)) {
      if (parameter.more || std::string_view(parameter.name) == "preset") continue;
      if (parameter.kind == ParameterDescriptor::Kind::CHOICE)
        append(bands_, {{optionsItem(parameter.name)}});
      else if (parameter.kind == ParameterDescriptor::Kind::SWITCH)
        append(bands_, {{item(latch(parameter.name), 1, 12)}});
      else
        append(bands_, {{knobItem(parameter.name)}});
    }
    if (auto more = moreItem(); more.widget) append(bands_, {{more}});
  }
  Format format() const override { return {half_ ? kHalf : kFull, wholeUnits(bandRows() + 1) / kUnitRows}; }

 private:
  bool half_; // sources are side by side
};

class ReverbPanel : public RackPanel {
 public:
  using RackPanel::RackPanel;
  Format format() const override { return {kBus, 2}; }
  void compose() {
    auto time = ValueScale::seconds(0.0f, 20.0f, ValueScale::Taper::SQUARE);
    tail_ = &add<CurveView>("Decay", charts(), time, ValueScale::decibels(-72.0f, 0.0f));
    tail_->setMarks({{0.1f, "100 ms"}, {1.0f, "1 s"}, {5.0f, "5 s"}, {12.0f, "12 s"}});
    keep(tail_->moved.connect([this](int handle, float x, float) { edit(handle == 0 ? "preDelay" : "decay", handle == 0 ? std::min(x, 0.2f) : std::max(x, 0.1f)); }));
    watchTurns(*tail_);
    Line knobs = {knobItem("size", Size::MEDIUM), knobItem("decay", Size::MEDIUM), knobItem("damping", Size::MEDIUM), knobItem("preDelay", Size::MEDIUM), knobItem("wet", Size::MEDIUM)};
    if (chains()) knobs.push_back(knobItem("chainSend", Size::MEDIUM));
    band({{{item(*tail_, 7, 29, true)}}, {std::move(knobs)}});
  }

 protected:
  void refresh(const EffectValues &) override {
    const float pre = number("preDelay"), decay = std::max(0.01f, number("decay")), damping = number("damping");
    // The highs go sooner: what is left bends the line down.
    tail_->setCurve([=](float x) {
      if (x < pre) return -72.0f;
      const float t = (x - pre) / decay;
      return std::max(-72.0f, -60.0f * t * (1.0f + 0.35f * damping * std::min(1.0f, t)));
    });
    tail_->setHandles({{"", "Pre-delay", "", pre, 0.0f}, {"", "Decay", "", decay, -60.0f, false, pre}});
  }

 private:
  CurveView * tail_ = nullptr;
};

class DelayPanel : public RackPanel {
 public:
  using RackPanel::RackPanel;
  Format format() const override { return {kBus, 2}; }
  void compose() {
    echoes_ = &add<PolarPad>("Echoes");
    Line feedback = {knobItem("feedback", Size::LARGE), knobItem("damping", Size::LARGE)};
    auto & time = control<Stepper>("baseRows");
    auto & pattern = options("pattern");
    speed_ = &knob("patternSpeed");
    Group knobs = {{item(*speed_, Knob::rowsOf(Size::SMALL), Knob::colsOf(Size::SMALL)), knobItem("wet")}};
    if (chains()) knobs.push_back({knobItem("chainSend")});
    band({{{item(*echoes_, 7, 20)}}, {std::move(feedback)}, {{item(time, 2, 20)}, {item(pattern, 1, 20)}}, std::move(knobs)});
  }

 protected:
  PanelLook look() const override { return PanelLook::DELAY; }
  Cap cap() const override { return Cap::SKIRT; }
  void refresh(const EffectValues &) override {
    const auto pattern = text("pattern");
    speed_->setEnabled(pattern == "orbit" || pattern == "recede");
    constexpr int kTaps = MultiTapDelay::kNumTaps;
    static const std::array<float, kTaps> azimuths = [] {
      MultiTapDelay delay(44100);
      std::array<float, kTaps> out{};
      for (int i = 0; i < kTaps; i++) out[static_cast<size_t>(i)] = delay.getTapDirection(i).azimuth;
      return out;
    }();
    // Where each echo is heard, the later the farther: a doubling of the time is the same step anywhere, from a sixteenth
    // of a row to 16 rows. Each pass brings all four again, weaker by the feedback and duller by the damping.
    auto distance = [](float rows) { return std::clamp(0.25f + 0.75f * std::log2(rows * 16.0f) / 8.0f, 0.25f, 1.0f); };
    const float rows = number("baseRows"), kept = number("feedback") * (1.0f - 0.5f * number("damping")), speed = number("patternSpeed");
    std::vector<PolarMark> echoes, repeats;
    float strength = 1.0f, moving = azimuths[kTaps - 1], receding = 1.0f;
    for (int pass = 0; pass < 6 && strength > 0.05f; pass++) {
      for (int i = 0; i < kTaps; i++) {
        const bool last = i == kTaps - 1;
        const float gain = MultiTapDelay::tapGain(i), late = static_cast<float>((1 << i) + pass * (1 << (kTaps - 1)));
        PolarMark mark{last ? moving : azimuths[static_cast<size_t>(i)], distance(rows * late), 0.6f + 0.4f * gain, gain * strength * (last ? receding : 1.0f), ""};
        if (pass == 0) mark.label = std::to_string(1 << i);
        else mark.size *= 0.5f;
        (pass == 0 ? echoes : repeats).push_back(std::move(mark));
      }
      if (pattern == "pingpong") moving = -moving;
      if (pattern == "orbit") moving += speed;
      if (pattern == "recede") receding = std::max(receding * (1.0f - speed / 100.0f), MultiTapDelay::kRecedeFloor);
      strength *= kept;
    }
    // The first four are drawn over the repeats.
    std::vector<PolarMark> marks = std::move(repeats);
    marks.insert(marks.end(), echoes.begin(), echoes.end());
    echoes_->setMarks(std::move(marks));
  }

 private:
  PolarPad * echoes_ = nullptr;
  Knob * speed_ = nullptr;
};

class GranularPanel : public RackPanel {
 public:
  using RackPanel::RackPanel;
  Format format() const override { return {kBus, 2}; }
  void compose() {
    scan_ = &add<RangeBar>("Scan", charts(), ValueScale::seconds(0.0f, 5.0f, ValueScale::Taper::LINEAR), "From", "To");
    // The two ends are the position with the jitter either side of it.
    keep(scan_->changed.connect([this](float low, float high) {
      edit({{"scanPosition", effectNumberText((low + high) / 2.0f)}, {"scanJitter", effectNumberText((high - low) / 2.0f)}});
    }));
    watchTurns(*scan_);
    direction_ = &add<PolarPad>("Direction");
    direction_->setHandle("Azimuth", "Spread", scaleOf(parameterOf("directionScatter")), true);
    keep(direction_->changed.connect([this](float angle, float spread) {
      edit({{"azimuth", effectNumberText(angle)}, {"directionScatter", effectNumberText(spread)}});
    }));
    watchTurns(*direction_);
    auto & freeze = latch("freeze");
    Line rest = {knobItem("elevation"), knobItem("wet")};
    if (chains()) rest.push_back(knobItem("chainSend"));
    band({{{item(*direction_, 7, 20)}},
          {{item(*scan_, 3, 22, true)}, {item(freeze, 1, 22, true)}},
          {{knobItem("grainSize"), knobItem("density"), knobItem("pitchScatter"), knobItem("amplitudeJitter")}, std::move(rest)}});
  }

 protected:
  PanelLook look() const override { return PanelLook::GRANULAR; }
  Cap cap() const override { return Cap::DOT; }
  void refresh(const EffectValues &) override {
    const float position = number("scanPosition"), jitter = number("scanJitter");
    scan_->setRange(std::max(0.0f, position - jitter), std::min(5.0f, position + jitter));
    direction_->setValues(number("azimuth"), number("directionScatter"));
  }

 private:
  RangeBar * scan_ = nullptr;
  PolarPad * direction_ = nullptr;
};

class HazePanel : public RackPanel {
 public:
  using RackPanel::RackPanel;
  Format format() const override { return {kBus, 2}; }
  void compose() {
    curve_ = &add<CurveView>("Curve", charts(), ValueScale::number(-1.0f, 1.0f), ValueScale::number(-1.1f, 1.1f));
    band_ = &add<RangeBar>("Band", charts(), ValueScale::hertz(20.0f, 16000.0f), "Low cut", "High cut");
    keep(band_->changed.connect([this](float low, float high) {
      Change change;
      if (low != number("hpf")) change.push_back({"hpf", effectNumberText(low)});
      if (high != number("lpf")) change.push_back({"lpf", effectNumberText(high)});
      if (!change.empty()) edit(std::move(change));
    }));
    watchTurns(*band_);
    Item curve = item(*curve_, 7, 19, true), drive = knobItem("drive", Size::LARGE);
    Line ways = {optionsItem("shape"), optionsItem("predelay")};
    Line knobs = {knobItem("bias"), knobItem("tilt"), knobItem("trim"), knobItem("diffusion"), knobItem("wet")};
    if (chains()) knobs.push_back(knobItem("chainSend"));
    band({{{curve}}, {{drive}}, {std::move(ways), std::move(knobs), {item(*band_, 2, 36, true)}}});
  }

 protected:
  PanelLook look() const override { return PanelLook::HAZE; }
  Cap cap() const override { return Cap::POINTER; }
  void refresh(const EffectValues &) override {
    const float drive = std::pow(10.0f, number("drive") / 20.0f), bias = number("bias");
    const auto shape = parseSaturatorShape(text("shape"));
    curve_->setCurve([=](float x) { return Haze::transfer(x * drive, shape, bias); });
    band_->setRange(number("hpf"), number("lpf"));
  }

 private:
  CurveView * curve_ = nullptr;
  RangeBar * band_ = nullptr;
};

class AmplifierPanel : public RackPanel {
 public:
  using RackPanel::RackPanel;
  Format format() const override { return {kFull, 1}; }
  void compose() { band({{{item(control<Fader>("gain", Fader::Way::LYING), 2, 40, true)}}}); }
};

class BiquadPanel : public RackPanel {
 public:
  using RackPanel::RackPanel;
  Format format() const override { return {kFull, 2}; }
  void compose() {
    curve_ = &add<CurveView>("Response", charts(), scaleOf(parameterOf("fc")), ValueScale::decibels(-24.0f, 24.0f));
    curve_->setMarks(kFrequencyMarks);
    keep(curve_->moved.connect([this](int, float x, float y) {
      Change change = {{"fc", effectNumberText(x)}};
      if (hasGain()) change.push_back({"peakGainDB", effectNumberText(y)});
      edit(std::move(change));
    }));
    keep(curve_->wheeled.connect([this](int, int direction, bool fine) { edit("Q", scaleOf(parameterOf("Q")).stepped(number("Q"), direction, fine)); }));
    watchTurns(*curve_);
    auto gain = knobItem("peakGainDB", Size::MEDIUM);
    gain_ = gain.widget;
    auto & type = options("type");
    Line knobs = {knobItem("fc", Size::MEDIUM), knobItem("Q", Size::MEDIUM), gain};
    band({{{item(*curve_, 9, 48, true)}}, {{item(type, 1, 14), moreItem()}, std::move(knobs)}});
  }

 protected:
  bool hasGain() const {
    Equalizer::Band band;
    band.type = filterTypeOf(text("type"));
    return band.hasGain();
  }
  void refresh(const EffectValues &) override {
    Equalizer filter;
    for (int i = 0; i < Equalizer::kBands; i++) {
      Equalizer::Band band;
      band.on = i == 0;
      band.type = filterTypeOf(text("type"));
      band.freq = number("fc");
      band.q = number("Q");
      band.gain_db = number("peakGainDB");
      filter.setBand(i, band);
    }
    curve_->setCurve([this, filter](float hz) { return filter.responseDb(hz, sampleRate()); });
    curve_->setHandles({{"", "Freq", hasGain() ? "Gain" : "", number("fc"), hasGain() ? number("peakGainDB") : 0.0f}});
    gain_->setEnabled(hasGain());
  }

 private:
  CurveView * curve_ = nullptr;
  cellui::Widget * gain_ = nullptr;
};

class CompressorPanel : public RackPanel {
 public:
  using RackPanel::RackPanel;
  Format format() const override { return {kFull, 2}; }
  void compose() {
    curve_ = &add<CurveView>("Curve", charts(), ValueScale::decibels(-60.0f, 0.0f), ValueScale::decibels(-60.0f, 6.0f));
    curve_->setMarks({{-48.0f, "-48"}, {-24.0f, "-24"}, {0.0f, "0"}});
    keep(curve_->moved.connect([this](int, float x, float) { edit("threshold", x); }));
    watchTurns(*curve_);
    reduction_ = &add<cellui::LevelBar>("Reduction", true);
    band({{{item(*curve_, 7, 40, true)}},
          {{knobItem("threshold", Size::MEDIUM), knobItem("ratio", Size::MEDIUM), knobItem("knee", Size::MEDIUM), knobItem("pregain", Size::MEDIUM), knobItem("postgain", Size::MEDIUM)},
           {item(*reduction_, 1, 54)}}});
    meter(0.0f);
  }
  void meter(float gain_db) override {
    const float db = std::clamp(-gain_db, 0.0f, 60.0f);
    reduction_->setLevel(db / 24.0f, ValueScale::decibels(-60.0f, 0.0f).text(-std::round(db)));
  }

 protected:
  void refresh(const EffectValues &) override {
    const float threshold = number("threshold"), ratio = std::max(1.0f, number("ratio")), knee = number("knee"), pre = number("pregain"), post = number("postgain");
    auto out = [=](float in) { return Compressor::outputDb(in, threshold, ratio, knee, pre, post); };
    curve_->setCurve(out);
    curve_->setHandles({{"", "Threshold", "", threshold, out(threshold)}});
  }

 private:
  CurveView * curve_ = nullptr;
  cellui::LevelBar * reduction_ = nullptr;
};

class EnvelopePanel : public RackPanel {
 public:
  using RackPanel::RackPanel;
  Format format() const override { return {kFull, 1}; }
  void compose() {
    shape_ = &add<CurveView>("Envelope", charts(), ValueScale::seconds(0.0f, 60.0f, ValueScale::Taper::SQUARE), ValueScale::percent());
    shape_->setMarks({{0.1f, "100 ms"}, {1.0f, "1 s"}, {5.0f, "5 s"}, {20.0f, "20 s"}});
    keep(shape_->moved.connect([this](int handle, float x, float y) {
      static constexpr const char * kTimes[] = {"attack", "hold", "decay", "release"};
      Change change = {{kTimes[handle], effectNumberText(x)}};
      if (handle == 2) change.push_back({"sustain", effectNumberText(y)});
      edit(std::move(change));
    }));
    watchTurns(*shape_);
    band({{{item(*shape_, 4, 40, true)}}, {{knobItem("attack"), knobItem("hold"), knobItem("decay"), knobItem("sustain"), knobItem("release")}}, {{moreItem()}}});
  }

 protected:
  void refresh(const EffectValues &) override {
    const float attack = number("attack"), hold = number("hold"), decay = number("decay"), sustain = number("sustain"), release = number("release");
    const float held = attack + hold, fallen = held + decay, let_go = fallen + 0.3f * (1.0f + fallen), gone = let_go + release;
    shape_->setCurve([=](float t) {
      if (t < attack) return t / attack;
      if (t < held) return 1.0f;
      if (t < fallen) return 1.0f + (sustain - 1.0f) * (t - held) / decay;
      if (t < let_go) return sustain;
      return t < gone ? sustain * (1.0f - (t - let_go) / release) : 0.0f;
    });
    shape_->setHandles({{"A", "Attack", "", attack, 1.0f},
                        {"H", "Hold", "", hold, 1.0f, false, attack},
                        {"D", "Decay", "Sustain", decay, sustain, false, held},
                        {"R", "Release", "", release, 0.0f, false, let_go}});
  }

 private:
  CurveView * shape_ = nullptr;
};

class ResonantPanel : public RackPanel {
 public:
  using RackPanel::RackPanel;
  Format format() const override { return {kFull, 2}; }
  void compose() {
    Group knobs = {{knobItem("cut", Size::LARGE), knobItem("res", Size::LARGE)}};
    // An envelope or aftertouch sweeps between the two ends.
    sweep_ = &add<RangeBar>("Sweep", charts(), scaleOf(parameterOf("cutmin")), "Lowest", "Highest");
    keep(sweep_->changed.connect([this](float low, float high) { edit({{"cutmin", effectNumberText(low)}, {"cutmax", effectNumberText(high)}}); }));
    watchTurns(*sweep_);
    band({std::move(knobs), {{item(*sweep_, 3, 40, true)}}, {{moreItem()}}});
  }

 protected:
  PanelLook look() const override { return PanelLook::FILTER; }
  Cap cap() const override { return Cap::SKIRT; }
  void refresh(const EffectValues &) override { sweep_->setRange(number("cutmin"), number("cutmax")); }

 private:
  RangeBar * sweep_ = nullptr;
};

class TremoloPanel : public RackPanel {
 public:
  using RackPanel::RackPanel;
  Format format() const override { return {kFull, 1}; }
  void compose() {
    wave_ = &add<CurveView>("Wave", charts(), ValueScale::seconds(0.0f, 1.0f, ValueScale::Taper::LINEAR), ValueScale::number(0.0f, 2.0f));
    wave_->setMarks({{0.25f, "250 ms"}, {0.5f, "500 ms"}, {0.75f, "750 ms"}});
    band({{{item(*wave_, 4, 40, true)}}, {{knobItem("frequency"), knobItem("amplitude")}}, {{moreItem()}}});
  }

 protected:
  PanelLook look() const override { return PanelLook::TREMOLO; }
  Cap cap() const override { return Cap::POINTER; }
  void refresh(const EffectValues &) override {
    const float rate = number("frequency"), depth = number("amplitude");
    wave_->setCurve([=](float t) { return 1.0f + depth * std::sin(2.0f * static_cast<float>(M_PI) * rate * t); });
  }

 private:
  CurveView * wave_ = nullptr;
};

class ChorusPanel : public RackPanel {
 public:
  using RackPanel::RackPanel;
  Format format() const override { return {kFull, 1}; }
  void compose() {
    band({{{knobItem("rate"), knobItem("depth"), knobItem("delay"), knobItem("mix")}}, {{item(control<Stepper>("voices"), 2, 14)}}, {{moreItem()}}});
  }

 protected:
  PanelLook look() const override { return PanelLook::CHORUS; }
  Cap cap() const override { return Cap::DOT; }
};

class PhaserPanel : public RackPanel {
 public:
  using RackPanel::RackPanel;
  Format format() const override { return {kFull, 2}; }
  void compose() {
    notches_ = &add<CurveView>("Notches", charts(), ValueScale::hertz(20.0f, 20000.0f), ValueScale::decibels(-36.0f, 12.0f));
    notches_->setMarks(kFrequencyMarks);
    sweep_ = &add<RangeBar>("Sweep", charts(), scaleOf(parameterOf("minFreq")), "Lowest", "Highest");
    keep(sweep_->changed.connect([this](float low, float high) { edit({{"minFreq", effectNumberText(low)}, {"maxFreq", effectNumberText(high)}}); }));
    watchTurns(*sweep_);
    band({{{item(*notches_, 5, 36, true)}, {item(*sweep_, 2, 36, true)}},
          {{knobItem("rate", Size::LARGE)}},
          {{knobItem("feedback"), knobItem("mix")}, {item(control<Stepper>("stages"), 2, 10), moreItem()}}});
  }

 protected:
  PanelLook look() const override { return PanelLook::PHASER; }
  Cap cap() const override { return Cap::DOT; }
  void refresh(const EffectValues &) override {
    const float low = std::max(1.0f, number("minFreq")), high = std::max(1.0f, number("maxFreq"));
    const float middle = std::sqrt(low * high), feedback = number("feedback"), mix = number("mix");
    const int stages = std::max(1, static_cast<int>(number("stages")));
    // What it does half way through the sweep.
    notches_->setCurve([=](float hz) {
      const auto all = std::polar(1.0f, -2.0f * static_cast<float>(stages) * std::atan(hz / middle));
      const auto wet = all / (1.0f - feedback * all);
      return 20.0f * std::log10(std::max(1e-3f, std::abs(1.0f - mix + mix * wet)));
    });
    sweep_->setRange(low, high);
  }

 private:
  CurveView * notches_ = nullptr;
  RangeBar * sweep_ = nullptr;
};

class DistortionPanel : public RackPanel {
 public:
  using RackPanel::RackPanel;
  Format format() const override { return {kFull, 2}; }
  void compose() {
    curve_ = &add<CurveView>("Curve", charts(), ValueScale::number(-1.0f, 1.0f), ValueScale::number(-1.1f, 1.1f));
    auto drive = knobItem("drive", Size::LARGE);
    drive_ = drive.widget;
    param_ = &knob("param", Size::LARGE);
    // Another type gives the setting it shares another meaning, so it starts from one that can be heard.
    auto & type = add<cellui::SegmentedControl>("Type", std::vector<std::string>{"Tanh", "Soft clip", "Hard clip", "Bitcrush"});
    type_ = &type;
    keep(type.changed.connect([this](int choice) {
      Change change = {{"type", kTypes[static_cast<size_t>(std::clamp(choice, 0, 3))]}};
      if (choice == 2) change.push_back({"param", "0.5"});
      if (choice == 3) change.push_back({"param", "8"});
      edit(std::move(change));
    }));
    band({{{item(*curve_, 7, 26, true)}},
          {{drive, item(*param_, Knob::rowsOf(Size::LARGE), Knob::colsOf(Size::LARGE))}},
          {{item(type, 1, type.preferredWidth())}, {moreItem()}}});
  }

 protected:
  PanelLook look() const override { return PanelLook::DISTORTION; }
  Cap cap() const override { return Cap::SKIRT; }
  // The accent is dark, for the plate; the curve lies on a dark screen.
  void skinned(cellui::ControlSkin skin) override {
    skin.accent = skin.screen_ink;
    curve_->setSkin(skin);
  }
  void refresh(const EffectValues &) override {
    const auto name = text("type");
    const auto at = std::find(kTypes.begin(), kTypes.end(), name) - kTypes.begin();
    type_->setSelected(static_cast<int>(at));
    const bool bits = name == "bitcrush", clip = name == "hardclip";
    if (bits != bits_) {
      bits_ = bits;
      param_->setCaption(bits ? "Bits" : "Threshold");
      param_->setScale(bits ? ValueScale::number(1.0f, 16.0f, 1, " bit") : ValueScale::number(0.0f, 1.0f));
    }
    param_->setEnabled(bits || clip);
    drive_->setEnabled(name != "tanh");
    const auto type = bits ? DistortionType::BITCRUSH : clip         ? DistortionType::HARD_CLIP
                                                    : name == "tanh" ? DistortionType::TANH
                                                                     : DistortionType::SOFT_CLIP;
    const float drive = number("drive"), param = number("param");
    curve_->setCurve([=](float x) { return Distortion::shaped(type, x, drive, param); });
  }

 private:
  static constexpr std::array<const char *, 4> kTypes = {"tanh", "softclip", "hardclip", "bitcrush"};
  CurveView * curve_ = nullptr;
  cellui::SegmentedControl * type_ = nullptr;
  cellui::Widget * drive_ = nullptr;
  Knob * param_ = nullptr;
  std::optional<bool> bits_;
};

class TapePanel : public RackPanel {
 public:
  using RackPanel::RackPanel;
  Format format() const override { return {kFull, 2}; }
  void compose() {
    band({{{knobItem("wowDepthCents", Size::LARGE), knobItem("flutterDepthCents", Size::LARGE)}},
          {{knobItem("saturationDriveDB", Size::MEDIUM), knobItem("hissLevelDB", Size::MEDIUM), knobItem("dropoutRateHz", Size::MEDIUM), knobItem("hfRolloffHz", Size::MEDIUM), knobItem("mix", Size::MEDIUM)}},
          {{moreItem()}}});
  }

 protected:
  PanelLook look() const override { return PanelLook::TAPE; }
  Cap cap() const override { return Cap::POINTER; }
};

// Eight bands on one curve; the controls beside it are the chosen band's.
class EqualizerPanel : public RackPanel {
 public:
  using RackPanel::RackPanel;
  Format format() const override { return {kFull, 2}; }
  void compose() {
    curve_ = &add<CurveView>("Response", charts(), ValueScale::hertz(Equalizer::kMinFreq, Equalizer::kMaxFreq), ValueScale::decibels(Equalizer::kMinGainDb, Equalizer::kMaxGainDb));
    curve_->setMarks(kFrequencyMarks);
    keep(curve_->chosen.connect([this](int band) { choose(band); }));
    keep(curve_->moved.connect([this](int i, float x, float y) {
      auto changed_band = band(i);
      changed_band.freq = x;
      if (changed_band.hasGain()) changed_band.gain_db = y;
      write(i, changed_band);
    }));
    keep(curve_->wheeled.connect([this](int i, int direction, bool fine) {
      auto changed_band = band(i);
      changed_band.q = q_scale_.stepped(changed_band.q, direction, fine);
      write(i, changed_band);
    }));
    // A double-click turns a band on or off.
    keep(curve_->activated.connect([this](int i) {
      auto changed_band = band(i);
      changed_band.on = !changed_band.on;
      write(i, changed_band);
    }));
    watchTurns(*curve_);

    std::vector<std::string> numbers;
    for (int i = 1; i <= Equalizer::kBands; i++) numbers.push_back(std::to_string(i));
    bands_ = &add<cellui::SegmentedControl>("Band", numbers);
    keep(bands_->changed.connect([this](int i) { choose(i); }));
    on_ = &add<cellui::PowerButton>("Band on");
    keep(on_->toggled.connect([this](bool on) {
      auto changed_band = band(chosen_);
      changed_band.on = on;
      write(chosen_, changed_band);
    }));
    std::vector<std::string> types;
    for (auto & [stored, label] : parameterOf("b1Type").choices) types.push_back(label);
    type_ = &add<cellui::SegmentedControl>("Type", types);
    keep(type_->changed.connect([this](int choice) {
      auto changed_band = band(chosen_);
      changed_band.type = filterTypeOf(parameterOf("b1Type").choices[static_cast<size_t>(choice)].first);
      write(chosen_, changed_band);
    }));
    freq_ = &bandKnob("Freq", scaleOf(parameterOf("b1Freq")), [](Equalizer::Band & changed_band, float value) { changed_band.freq = value; });
    gain_ = &bandKnob("Gain", scaleOf(parameterOf("b1Gain")), [](Equalizer::Band & changed_band, float value) { changed_band.gain_db = value; });
    q_ = &bandKnob("Q", q_scale_, [](Equalizer::Band & changed_band, float value) { changed_band.q = value; });
    auto knob = [](Knob & k) { return item(k, Knob::rowsOf(Size::MEDIUM), Knob::colsOf(Size::MEDIUM)); };
    RackPanel::band({{{item(*curve_, 9, 48, true)}}, {{item(*bands_, 1, bands_->preferredWidth())}, {item(*on_, 1, cellui::PowerButton::kCols), item(*type_, 1, 14)}, {knob(*freq_), knob(*gain_), knob(*q_)}}});
  }

 protected:
  void refresh(const EffectValues &) override {
    Equalizer eq;
    std::vector<CurveHandle> handles;
    for (int i = 0; i < Equalizer::kBands; i++) {
      const auto b = band(i);
      eq.setBand(i, b);
      handles.push_back({std::to_string(i + 1), "Freq", b.hasGain() ? "Gain" : "", b.freq, b.hasGain() ? b.gain_db : 0.0f, !b.on});
    }
    curve_->setCurve([this, eq](float hz) { return eq.responseDb(hz, sampleRate()); });
    curve_->setHandles(std::move(handles));
    choose(chosen_);
  }

 private:
  Knob & bandKnob(const char * caption, ValueScale scale, std::function<void(Equalizer::Band &, float)> set) {
    auto & made = add<Knob>(caption, std::move(scale), Size::MEDIUM);
    keep(made.changed.connect([this, set](float value) {
      auto changed_band = band(chosen_);
      set(changed_band, value);
      write(chosen_, changed_band);
    }));
    keep(made.menu_requested.connect([this, &made](int row, int col) { menu_requested.emit(&made, row, col); }));
    watchTurns(made);
    return made;
  }
  std::string key(int i, const char * part) const { return "b" + std::to_string(i + 1) + part; }
  Equalizer::Band band(int i) const {
    Equalizer::Band out;
    out.type = filterTypeOf(text(key(i, "Type").c_str()));
    out.freq = number(key(i, "Freq").c_str());
    out.gain_db = number(key(i, "Gain").c_str());
    out.q = number(key(i, "Q").c_str());
    const auto on = text(key(i, "On").c_str());
    out.on = on == "true" || on == "1";
    return out;
  }
  // Only what differs is written, so a drag straight up leaves the frequency's text alone.
  void write(int i, const Equalizer::Band & wanted) {
    const auto now = band(i), b = Equalizer::clamped(wanted);
    Change change;
    if (b.type != now.type) change.push_back({key(i, "Type"), to_string(b.type)});
    if (b.freq != now.freq) change.push_back({key(i, "Freq"), effectNumberText(b.freq)});
    if (b.gain_db != now.gain_db) change.push_back({key(i, "Gain"), effectNumberText(b.gain_db)});
    if (b.q != now.q) change.push_back({key(i, "Q"), effectNumberText(b.q)});
    if (b.on != now.on) change.push_back({key(i, "On"), b.on ? "true" : "false"});
    if (!change.empty()) edit(std::move(change));
  }
  void choose(int i) {
    chosen_ = i;
    curve_->select(i);
    bands_->setSelected(i);
    showBand();
  }
  void showBand() {
    const auto b = band(chosen_);
    const auto start = Equalizer().getBand(chosen_);
    on_->setOn(b.on);
    auto & choices = parameterOf("b1Type").choices;
    for (size_t i = 0; i < choices.size(); i++)
      if (choices[i].first == to_string(b.type)) type_->setSelected(static_cast<int>(i));
    auto feed = [](Knob & knob, float value, float back) {
      knob.setDefaultValue(back);
      if (!knob.turning()) knob.setValue(value);
    };
    feed(*freq_, b.freq, start.freq);
    feed(*gain_, b.gain_db, 0.0f);
    feed(*q_, b.q, start.q);
    gain_->setEnabled(b.hasGain());
  }

  ValueScale q_scale_ = scaleOf(parameterOf("b1Q"));
  CurveView * curve_ = nullptr;
  cellui::SegmentedControl *bands_ = nullptr, *type_ = nullptr;
  cellui::PowerButton * on_ = nullptr;
  Knob *freq_ = nullptr, *gain_ = nullptr, *q_ = nullptr;
  int chosen_ = 2;
};

} // namespace

std::unique_ptr<RackPanel> RackPanel::make(cellui::ChildOf parent, const std::string & element, const cellui::Charts & charts, float sample_rate, bool chains) {
  auto designed = [&]<class T>(std::type_identity<T>) -> std::unique_ptr<RackPanel> {
    auto panel = std::make_unique<T>(parent, element, charts, sample_rate);
    panel->chains_ = chains;
    panel->compose();
    return panel;
  };
  if (element == "reverb") return designed(std::type_identity<ReverbPanel>());
  if (element == "delay") return designed(std::type_identity<DelayPanel>());
  if (element == "granular") return designed(std::type_identity<GranularPanel>());
  if (element == "haze") return designed(std::type_identity<HazePanel>());
  if (element == "amplifier") return designed(std::type_identity<AmplifierPanel>());
  if (element == "biquadFilter") return designed(std::type_identity<BiquadPanel>());
  if (element == "compressor") return designed(std::type_identity<CompressorPanel>());
  if (element == "envelope") return designed(std::type_identity<EnvelopePanel>());
  if (element == "resonantFilter") return designed(std::type_identity<ResonantPanel>());
  if (element == "tremolo") return designed(std::type_identity<TremoloPanel>());
  if (element == "chorus") return designed(std::type_identity<ChorusPanel>());
  if (element == "phaser") return designed(std::type_identity<PhaserPanel>());
  if (element == "distortion") return designed(std::type_identity<DistortionPanel>());
  if (element == "tapeDegradation") return designed(std::type_identity<TapePanel>());
  if (element == "equalizer") return designed(std::type_identity<EqualizerPanel>());
  return std::make_unique<GeneratedPanel>(parent, element, charts, sample_rate);
}
