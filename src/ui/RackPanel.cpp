#include "RackPanel.h"

#include "../model/SongSource.h"
#include "../util/FloatText.h"

#include <algorithm>
#include <cmath>
#include <numeric>
#include <optional>

using cellui::ValueScale;

namespace {

using Unit = ParameterDescriptor::Unit;
using Taper = ParameterDescriptor::Taper;

ValueScale::Taper taperOf(const ParameterDescriptor & parameter) {
  switch (parameter.taper) {
    case Taper::LOG:
      return ValueScale::Taper::LOG;
    case Taper::SQUARE:
      return ValueScale::Taper::SQUARE;
    case Taper::LINEAR:
      break;
  }
  return ValueScale::Taper::LINEAR;
}

// "3/16" where the value is such a fraction, else a number.
std::string rowsText(float value) {
  for (int under : {1, 2, 3, 4, 6, 8, 12, 16, 32, 64}) {
    const float over = value * static_cast<float>(under), whole = std::round(over);
    if (whole < 1.0f || std::fabs(over - whole) > 1e-3f) continue;
    return std::to_string(static_cast<int>(whole)) + (under == 1 ? "" : "/" + std::to_string(under));
  }
  return float_text::format(std::round(value * 1000.0f) / 1000.0f);
}

std::optional<float> rowsFrom(const std::string & text) {
  auto parsed = [](const std::string & part) { return ValueScale::number(0.0f, 1000.0f).read(part); };
  const auto slash = text.find('/');
  if (slash == std::string::npos) return parsed(text);
  auto over = parsed(text.substr(0, slash)), under = parsed(text.substr(slash + 1));
  if (!over || !under || *under == 0.0f) return std::nullopt;
  return *over / *under;
}

} // namespace

ValueScale scaleOf(const ParameterDescriptor & p) {
  const auto taper = taperOf(p);
  if (p.kind == ParameterDescriptor::Kind::WHOLE) return ValueScale::whole(static_cast<int>(p.min), static_cast<int>(p.max));
  switch (p.unit) {
    case Unit::PERCENT:
      return ValueScale::percent(p.min, p.max);
    case Unit::SECONDS:
      return ValueScale::seconds(p.min, p.max, taper);
    case Unit::MILLISECONDS:
      return ValueScale::number(p.min, p.max, p.max <= 50.0f ? 1 : 0, " ms", taper);
    case Unit::HERTZ:
      return ValueScale::hertz(p.min, p.max);
    case Unit::DECIBELS:
      // A level kept as a factor reads in dB; the others are in dB already.
      return p.min == 0.0f && p.max == 1.0f ? ValueScale::gain() : ValueScale::decibels(p.min, p.max);
    case Unit::DEGREES:
      return ValueScale::number(p.min, p.max, 0, "\u00b0", taper);
    case Unit::CENTS:
      return ValueScale::number(p.min, p.max, 0, " ct", taper);
    case Unit::PER_SECOND:
      return ValueScale::number(p.min, p.max, p.max <= 20.0f ? 1 : 0, " /s", taper);
    case Unit::BITS:
      return ValueScale::number(p.min, p.max, 0, " bit", taper);
    case Unit::ROWS: {
      auto scale = ValueScale::number(p.min, p.max, 3, {}, taper);
      scale.stops = {0.0625f, 0.125f, 0.1875f, 0.25f, 1.0f / 3.0f, 0.375f, 0.5f, 2.0f / 3.0f, 0.75f, 1.0f, 1.5f, 2.0f, 3.0f, 4.0f};
      scale.format = rowsText;
      scale.parse = rowsFrom;
      return scale;
    }
    case Unit::NONE:
      break;
  }
  return ValueScale::number(p.min, p.max, p.max <= 30.0f ? 2 : 0, {}, taper);
}

std::vector<ParameterDescriptor> unitParameters(std::string_view element) {
  const auto source = sourceParameters(element);
  if (!source.empty()) return {source.begin(), source.end()};
  return effectParameters(element);
}

RackPanel::RackPanel(cellui::ChildOf parent, std::string element, const cellui::Charts & charts, float sample_rate)
    : Widget(parent), element_(std::move(element)), charts_(charts), sample_rate_(sample_rate) {}

const ParameterDescriptor & RackPanel::parameterOf(const char * name) const {
  static const ParameterDescriptor none{"", ""};
  for (auto & parameter : sourceParameters(element_))
    if (std::string_view(parameter.name) == name) return parameter;
  auto parameter = findEffectParameter(element_, name);
  return parameter ? *parameter : none;
}

std::string RackPanel::text(const char * name) const {
  auto found = values_.find(name);
  return found == values_.end() ? std::string() : found->second;
}

void RackPanel::bind(const char * name, cellui::ValueControl & control) {
  control.setName(name);
  keep(control.changed.connect([this, name](float value) { edit(name, value); }));
  keep(control.menu_requested.connect([this, &control](int row, int col) { menu_requested.emit(&control, row, col); }));
  watchTurns(control);
  feeds_.push_back([name, &control](const EffectValues & values, const EffectValues & defaults) {
    control.setDefaultValue(effectNumber(defaults, name));
    if (!control.turning()) control.setValue(effectNumber(values, name));
  });
}

cellui::Knob & RackPanel::knob(const char * name, cellui::Knob::Size size) { return control<cellui::Knob>(name, size); }

cellui::SegmentedControl & RackPanel::options(const char * name) {
  auto & parameter = parameterOf(name);
  std::vector<std::string> labels;
  for (auto & [stored, label] : parameter.choices) labels.push_back(label);
  auto & made = add<cellui::SegmentedControl>(std::string(parameter.label), std::move(labels));
  made.setName(name);
  keep(made.changed.connect([this, name, &parameter](int choice) {
    if (choice >= 0 && choice < static_cast<int>(parameter.choices.size())) edit({{name, parameter.choices[static_cast<size_t>(choice)].first}});
  }));
  feeds_.push_back([name, &made, &parameter](const EffectValues & values, const EffectValues &) {
    auto found = values.find(name);
    int chosen = -1;
    for (size_t i = 0; found != values.end() && i < parameter.choices.size(); i++)
      if (found->second == parameter.choices[i].first) chosen = static_cast<int>(i);
    made.setSelected(chosen);
  });
  return made;
}

cellui::LatchButton & RackPanel::latch(const char * name) {
  auto & made = add<cellui::LatchButton>(std::string(parameterOf(name).label));
  made.setName(name);
  keep(made.toggled.connect([this, name](bool on) { edit({{name, on ? "true" : "false"}}); }));
  feeds_.push_back([name, &made](const EffectValues & values, const EffectValues &) {
    auto found = values.find(name);
    made.setOn(found != values.end() && (found->second == "true" || found->second == "1"));
  });
  return made;
}

RackPanel::Item RackPanel::knobItem(const char * name, cellui::Knob::Size size) {
  return item(knob(name, size), cellui::Knob::rowsOf(size), cellui::Knob::colsOf(size));
}

RackPanel::Item RackPanel::optionsItem(const char * name) {
  auto & made = options(name);
  const int cols = made.preferredWidth();
  return item(made, 1, cols <= innerCols() ? cols : 14); // else a list
}

int RackPanel::colsOf(const Line & line) {
  return std::accumulate(line.begin(), line.end(), static_cast<int>(line.size()) * kBetweenItems - kBetweenItems, [](int sum, const Item & item) { return sum + item.cols; });
}

int RackPanel::colsOf(const Group & group) {
  int cols = 0;
  for (auto & line : group) cols = std::max(cols, colsOf(line));
  return cols;
}

int RackPanel::colsOf(const Band & band) {
  return std::accumulate(band.begin(), band.end(), static_cast<int>(band.size()) * kBetweenGroups - kBetweenGroups, [](int sum, const Group & group) { return sum + colsOf(group); });
}

int RackPanel::rowsOf(const Line & line) {
  int rows = 0;
  for (auto & item : line) rows = std::max(rows, item.rows);
  return rows;
}

int RackPanel::rowsOf(const Group & group) {
  return std::accumulate(group.begin(), group.end(), 0, [](int sum, const Line & line) { return sum + rowsOf(line); });
}

int RackPanel::rowsOf(const Band & band) {
  int rows = 0;
  for (auto & group : band) rows = std::max(rows, rowsOf(group));
  return rows;
}

int RackPanel::bandRows() const {
  return std::accumulate(bands_.begin(), bands_.end(), 0, [](int sum, const Band & band) { return sum + rowsOf(band); });
}

void RackPanel::append(std::vector<Band> & bands, Group group) const {
  if (bands.empty() || colsOf(bands.back()) + kBetweenGroups + colsOf(group) > innerCols()) bands.emplace_back();
  bands.back().push_back(std::move(group));
}

RackPanel::Item RackPanel::moreItem() {
  const size_t before = widgets_.size();
  for (auto & parameter : unitParameters(element_)) {
    if (!parameter.more) continue;
    if (parameter.kind == ParameterDescriptor::Kind::SWITCH)
      append(more_bands_, {{item(latch(parameter.name), 1, static_cast<int>(std::string_view(parameter.label).size()) + 4)}});
    else
      append(more_bands_, {{knobItem(parameter.name)}});
  }
  if (more_bands_.empty()) return {};
  for (size_t i = before; i < widgets_.size(); i++) {
    more_.push_back(widgets_[i].get());
    widgets_[i]->setVisible(false);
  }
  auto & button = add<cellui::LatchButton>("More");
  keep(button.toggled.connect([this](bool on) {
    more_on_ = on;
    for (auto widget : more_) widget->setVisible(on);
    rearranged.emit();
  }));
  return item(button, 1, 8);
}

std::vector<cellui::Widget *> RackPanel::controls() const {
  std::vector<cellui::Widget *> out;
  auto take = [&out](const std::vector<Band> & bands) {
    for (auto & band : bands)
      for (auto & group : band)
        for (auto & line : group)
          for (auto & item : line)
            if (item.widget->focusable() && item.widget->enabled()) out.push_back(item.widget);
  };
  take(bands_);
  if (more_on_) take(more_bands_);
  return out;
}

int RackPanel::arrange() {
  auto stretches = [](const Line & line) { return std::count_if(line.begin(), line.end(), [](const Item & item) { return item.stretch; }); };
  int row = 0;
  auto put = [&](const Band & band) {
    const int rows = rowsOf(band);
    std::ptrdiff_t stretching = 0;
    auto groupStretches = [&](const Group & group) { return std::any_of(group.begin(), group.end(), [&](const Line & line) { return stretches(line) > 0; }); };
    for (auto & group : band) stretching += groupStretches(group);
    int left = std::max(0, innerCols() - colsOf(band)), col = kSide;
    for (auto & group : band) {
      int cols = colsOf(group);
      if (groupStretches(group)) {
        const int extra = left / static_cast<int>(stretching--);
        left -= extra;
        cols += extra;
      }
      int at = row + (rows - rowsOf(group)) / 2;
      for (auto & line : group) {
        int spare = cols - colsOf(line), x = col;
        auto share = stretches(line);
        const int high = rowsOf(line);
        for (auto & item : line) {
          int item_cols = item.cols;
          if (item.stretch) {
            const int more = spare / static_cast<int>(share--);
            spare -= more;
            item_cols += more;
          }
          item.widget->resize(item.rows, item_cols);
          item.widget->place(at + (high - item.rows) / 2, x);
          x += item_cols + kBetweenItems;
        }
        at += high;
      }
      col += cols + kBetweenGroups;
    }
    row += rows;
  };
  // In the middle of its height, the bands apart where there is room.
  const int high = format().units * kUnitRows - 1, count = static_cast<int>(bands_.size());
  const int spare = std::max(0, high - bandRows()), between = count > 1 && spare >= count - 1 ? 1 : 0;
  row = (spare - between * std::max(0, count - 1)) / 2;
  for (auto & band : bands_) {
    put(band);
    row += between;
  }
  row = high;
  if (more_on_)
    for (auto & band : more_bands_) {
      const int from = row;
      put(band);
      row = from + wholeUnits(row - from);
    }
  resize(row, format().cols);
  return row;
}

bool RackPanel::fits() const {
  for (auto bands : {&bands_, &more_bands_})
    for (auto & band : *bands)
      if (colsOf(band) > innerCols()) return false;
  return bandRows() < format().units * kUnitRows;
}

void RackPanel::show(const EffectValues & values, const EffectValues & defaults) {
  if (values == values_ && defaults == defaults_) return;
  values_ = values;
  defaults_ = defaults;
  for (auto & feed : feeds_) feed(values_, defaults_);
  refresh(values_);
}

void RackPanel::restyle(const StyleProvider & styles) {
  auto & colors = styles.panel(look());
  plate_ = colors.plate;
  cellui::ControlSkin skin;
  skin.background = colors.plate;
  skin.ink = colors.ink;
  skin.quiet = colors.quiet;
  skin.accent = colors.accent;
  skin.track = colors.track;
  skin.cap = colors.cap;
  skin.pointer = colors.pointer;
  skin.screen = colors.screen;
  skin.screen_ink = colors.screen_ink;
  skin.cap_shape = cap();
  for (auto & give : skins_) give(skin);
  skinned(skin);
  paint();
}

void RackPanel::paint() {
  setBgColor(plate_);
  erase();
  fill();
}
