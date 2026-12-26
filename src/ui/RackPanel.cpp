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
  return item(made, 1, made.preferredWidth());
}

void RackPanel::groupOfMore() {
  std::vector<Group> groups;
  const size_t before = widgets_.size();
  for (auto & parameter : unitParameters(element_)) {
    if (!parameter.more) continue;
    if (parameter.kind == ParameterDescriptor::Kind::SWITCH) {
      groups.push_back({{item(latch(parameter.name), 1, static_cast<int>(std::string_view(parameter.label).size()) + 4)}});
    } else {
      groups.push_back({{knobItem(parameter.name)}});
    }
  }
  if (groups.empty()) return;
  for (size_t i = before; i < widgets_.size(); i++) {
    more_.push_back(widgets_[i].get());
    widgets_[i]->setVisible(false);
  }
  more_groups_ = std::move(groups);
  auto & button = add<cellui::LatchButton>("More");
  keep(button.toggled.connect([this](bool on) {
    more_on_ = on;
    for (auto widget : more_) widget->setVisible(on);
    rearranged.emit();
  }));
  group({{item(button, 1, 8)}});
}

std::vector<cellui::Widget *> RackPanel::controls() const {
  std::vector<cellui::Widget *> out;
  auto take = [&out](const std::vector<Group> & groups) {
    for (auto & group : groups)
      for (auto & line : group)
        for (auto & item : line)
          if (item.widget->focusable() && item.widget->enabled()) out.push_back(item.widget);
  };
  take(groups_);
  if (more_on_) take(more_groups_);
  return out;
}

int RackPanel::arrange(int cols) {
  constexpr int kSide = 2, kBetweenGroups = 2, kBetweenItems = 1;
  const int width = std::max(1, cols - 2 * kSide);
  auto lineCols = [](const Line & line) {
    return std::accumulate(line.begin(), line.end(), static_cast<int>(line.size()) * kBetweenItems - kBetweenItems, [](int sum, const Item & item) { return sum + item.cols; });
  };
  auto lineRows = [](const Line & line) {
    int rows = 0;
    for (auto & item : line) rows = std::max(rows, item.rows);
    return rows;
  };
  struct Box {
    const Group * group;
    int rows = 0, cols = 0;
    bool stretch = false;
  };
  int row = 1;
  auto flow = [&](const std::vector<Group> & groups) {
    std::vector<Box> band;
    int used = 0;
    auto finish = [&] {
      if (band.empty()) return;
      int rows = 0;
      auto stretching = std::count_if(band.begin(), band.end(), [](const Box & box) { return box.stretch; });
      for (auto & box : band) rows = std::max(rows, box.rows);
      int left = std::max(0, width - used), col = kSide;
      for (auto & box : band) {
        int extra = 0;
        if (box.stretch) {
          extra = left / static_cast<int>(stretching);
          left -= extra;
          stretching--;
        }
        int at = row + (rows - box.rows) / 2;
        for (auto & line : *box.group) {
          const auto wide = std::count_if(line.begin(), line.end(), [](const Item & item) { return item.stretch; });
          int spare = std::max(0, box.cols + extra - lineCols(line)), x = col;
          auto share = wide;
          const int high = lineRows(line);
          for (auto & item : line) {
            int item_cols = std::min(item.cols, width);
            if (item.stretch) {
              const int more = spare / static_cast<int>(share);
              spare -= more;
              share--;
              item_cols = std::min(item.cols + more, width);
            }
            item.widget->resize(item.rows, item_cols);
            item.widget->place(at + (high - item.rows) / 2, x);
            x += item_cols + kBetweenItems;
          }
          at += high;
        }
        col += box.cols + extra + kBetweenGroups;
      }
      row += rows + 1;
      band.clear();
      used = 0;
    };
    for (auto & group : groups) {
      Box box{&group};
      for (auto & line : group) {
        box.rows += lineRows(line);
        box.cols = std::max(box.cols, lineCols(line));
        for (auto & item : line) box.stretch |= item.stretch;
      }
      const int gap = band.empty() ? 0 : kBetweenGroups;
      if (!band.empty() && used + gap + box.cols > width) finish();
      used += (band.empty() ? 0 : kBetweenGroups) + box.cols;
      band.push_back(box);
    }
    finish();
  };
  flow(groups_);
  if (more_on_) flow(more_groups_);
  resize(row, cols);
  return row;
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
  paint();
}

void RackPanel::paint() {
  setBgColor(plate_);
  erase();
  fill();
}
