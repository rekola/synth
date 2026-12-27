#ifndef _RACKPANEL_H_
#define _RACKPANEL_H_

#include "StyleProvider.h"

#include "../effects/EffectParameters.h"

#include <cellui/Charts.h>
#include <cellui/ControlSkin.h>
#include <cellui/Knob.h>
#include <cellui/SegmentedControl.h>
#include <cellui/Signal.h>
#include <cellui/ToggleControl.h>
#include <cellui/ValueControl.h>
#include <cellui/Widget.h>

#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The settings of what a unit of the rack is for: an effect, or a kind of source.
std::vector<ParameterDescriptor> unitParameters(std::string_view element);

// How a setting's value lies along a control and reads.
cellui::ValueScale scaleOf(const ParameterDescriptor & parameter);

// The controls of one effect: widgets laid out on a plate of the effect's own
// colours. It is given the effect's settings and says what the user turns
// them to; the song, undo and which effect it is are its owner's. A panel
// draws nothing itself: a graph on it is a widget fed with numbers.
class RackPanel : public cellui::Widget {
 public:
  using Change = std::vector<std::pair<std::string, std::string>>; // a setting's name and its text

  // The panel designed for an effect, or one made from its parameters. `chains`: what it makes can be sent on to
  // the bus slot before it.
  static std::unique_ptr<RackPanel> make(cellui::ChildOf parent, const std::string & element, const cellui::Charts & charts, float sample_rate, bool chains = false);

  RackPanel(cellui::ChildOf parent, std::string element, const cellui::Charts & charts, float sample_rate);

  // The proportions are those of 19-inch equipment, in cells twice as high as they are wide: a full width is 109 cells
  // and a rack unit 5 rows, the title of the unit one of them. Two halves with a cell between them are a full
  // width; what the sound goes through in turn is never a half, so the order is always from the top down.
  static constexpr int kUnitRows = 5, kFull = 109, kHalf = 54;
  static constexpr int kBus = kFull - 9; // beside the return level
  struct Format {
    int cols, units;
  };
  virtual Format format() const { return {kFull, 2}; }
  int innerCols() const { return format().cols - 2 * kSide; }
  // The rows a height takes in whole rack units.
  static int wholeUnits(int rows) { return (rows + kUnitRows - 1) / kUnitRows * kUnitRows; }
  // Whether every control has the room it needs.
  bool fits() const;
  // Puts the controls in their places, always the same ones, and gives the plane its size. Returns the rows.
  int arrange();
  // The effect's settings, and what each goes back to.
  void show(const EffectValues & values, const EffectValues & defaults);
  void restyle(const StyleProvider & styles);
  const cellui::Color & plate() const { return plate_; }
  // How much a compressor takes away now, in dB; the others show nothing of it.
  virtual void meter(float /*gain_db*/) {}

  // The controls the focus goes through, in the order they are laid out.
  std::vector<cellui::Widget *> controls() const;

  cellui::Signal<Change> edited;
  cellui::Signal<> turn_began, turn_ended;
  cellui::Signal<cellui::Widget *, int, int> menu_requested; // for a control, at a screen cell
  cellui::Signal<> rearranged;                               // it needs another number of rows

 protected:
  // The colours of a panel, the one everything else is asked of.
  virtual PanelLook look() const { return PanelLook::PLAIN; }
  virtual cellui::ControlSkin::Cap cap() const { return cellui::ControlSkin::Cap::LINE; }
  // After every control has been given the panel's colours, for one that needs others.
  virtual void skinned(cellui::ControlSkin) {}
  // Its graphs and what depends on more than one setting, after every change.
  virtual void refresh(const EffectValues &) {}

  // --- What a panel is composed of. Each is bound to its setting.
  cellui::Knob & knob(const char * name, cellui::Knob::Size size = cellui::Knob::Size::SMALL);
  template <class T, class... Args>
  T & control(const char * name, Args &&... args) {
    auto & parameter = parameterOf(name);
    auto & made = add<T>(std::string(parameter.label), scaleOf(parameter), std::forward<Args>(args)...);
    bind(name, made);
    return made;
  }
  cellui::SegmentedControl & options(const char * name);
  cellui::LatchButton & latch(const char * name);
  // A widget of the panel's own, bound to nothing.
  template <class T, class... Args>
  T & add(Args &&... args) {
    auto made = std::make_unique<T>(cellui::ChildOf(*this), std::forward<Args>(args)...);
    auto & widget = *made;
    skins_.push_back([&widget](const cellui::ControlSkin & skin) { widget.setSkin(skin); });
    widgets_.push_back(std::move(made));
    return widget;
  }
  void bind(const char * name, cellui::ValueControl & control);
  // For a widget with signals of its own.
  void keep(cellui::Connection connection) { connections_.push_back(std::move(connection)); }
  template <class T>
  void watchTurns(T & widget) {
    keep(widget.turn_began.connect([this] { turn_began.emit(); }));
    keep(widget.turn_ended.connect([this] { turn_ended.emit(); }));
  }
  void edit(Change change) { edited.emit(change); }
  void edit(const char * name, float value) { edit({{name, effectNumberText(value)}}); }
  const ParameterDescriptor & parameterOf(const char * name) const;
  const cellui::Charts & charts() const { return charts_; }
  float sampleRate() const { return sample_rate_; }
  bool chains() const { return chains_; }
  float number(const char * name) const { return effectNumber(values_, name); }
  std::string text(const char * name) const;

  // --- How they are laid out: a panel is bands, one below another; a band is groups side by side; a group is lines of
  // widgets that stay together. What is left of a band goes to the widgets that stretch.
  struct Item {
    cellui::Widget * widget = nullptr;
    int rows = 1, cols = 9;
    bool stretch = false;
  };
  using Line = std::vector<Item>;
  using Group = std::vector<Line>;
  using Band = std::vector<Group>;
  static constexpr int kSide = 2, kBetweenGroups = 2, kBetweenItems = 1;
  // The groups of a panel's next band. They must fit in innerCols().
  void band(Band band) {
    for (auto & group : band)
      for (auto & line : group) std::erase_if(line, [](const Item & item) { return !item.widget; });
    bands_.push_back(std::move(band));
  }
  // Goes to the last band where it fits there, else to a new one.
  void append(std::vector<Band> & bands, Group group) const;
  static int colsOf(const Line & line);
  static int colsOf(const Group & group);
  static int colsOf(const Band & band);
  static Item item(cellui::Widget & widget, int rows, int cols, bool stretch = false) { return {&widget, rows, cols, stretch}; }
  // A knob by the name of its setting, as large as its size takes.
  Item knobItem(const char * name, cellui::Knob::Size size = cellui::Knob::Size::SMALL);
  Item optionsItem(const char * name);
  // The button for the settings seldom turned, which show in rack units below the panel's own. No widget where there are none.
  Item moreItem();
  static int rowsOf(const Line & line);
  static int rowsOf(const Group & group);
  static int rowsOf(const Band & band);
  int bandRows() const;
  std::vector<Band> bands_;

  void onResize() override { paint(); }

 private:
  void paint();

  std::string element_;
  const cellui::Charts & charts_;
  float sample_rate_;
  bool chains_ = false;
  std::vector<std::unique_ptr<cellui::Widget>> widgets_;
  std::vector<std::function<void(const cellui::ControlSkin &)>> skins_;
  std::vector<std::function<void(const EffectValues &, const EffectValues &)>> feeds_;
  std::vector<cellui::Connection> connections_;
  std::vector<cellui::Widget *> more_; // shown while more_on_
  std::vector<Band> more_bands_;
  bool more_on_ = false;
  EffectValues values_, defaults_;
  cellui::Color plate_;
};

#endif
