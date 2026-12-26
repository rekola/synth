#ifndef _EFFECTSRACK_H_
#define _EFFECTSRACK_H_

#include "RackPanel.h"
#include "RouteRow.h"
#include "UIElement.h"

#include "../effects/EffectEdits.h"
#include "../model/RoutingTargets.h"

#include <cellui/Fader.h>
#include <cellui/InputEvents.h>
#include <cellui/Tree.h>

#include <memory>
#include <optional>
#include <string>
#include <vector>

// The title row of a unit: what it is, and the handle everything done to the
// whole unit starts from. Enter or a click on the name offers what to put here.
class RackTitle : public cellui::Widget {
 public:
  explicit RackTitle(cellui::ChildOf parent);

  struct Look {
    std::string name, note;                                                          // the note is quiet, after the name
    bool folds = false, folded = false, offers = false, off = false, target = false; // target: a dragged unit would go here
    bool operator==(const Look &) const = default;
  };
  void setLook(Look look);
  // Escape takes a drag back at once.
  bool wantsBareEscape() const override { return dragging_; }
  const std::string & name() const { return look_.name; }
  const Look & look() const { return look_; }
  void restyle(const StyleProvider & styles);
  // Where the button that turns the unit on goes, and where what follows the name can start.
  static constexpr int kPowerCol = 3;
  int nameEnd() const;

  cellui::Signal<> pressed, fold_toggled;
  cellui::Signal<int, int> offer_requested, menu_requested; // at a screen cell
  cellui::Signal<int> dragged, dropped;                     // to a screen row; -1 where the drag was given up

  cellui::SemanticInfo semantics() const override;
  cellui::ActionResult perform(const cellui::ActionRequest & request) override;

 protected:
  void onResize() override { draw(); }

 private:
  void draw();
  int nameCol() const { return look_.folds ? kPowerCol + 4 : 3; }
  void offer();

  Look look_;
  cellui::Color bg_, ink_, quiet_, focus_bg_, focus_ink_;
  bool focused_ = false, dragging_ = false;
  int press_row_ = -1, press_col_ = 0; // of the press being held
};

// The effects as a rack: a list of where effects can be (the send bus, each
// track, the master) and the units of the chosen one, stacked as the sound
// goes through them. A unit is a title row and the panel designed for its
// effect. What the units show is read from the song every time it changes, so
// an undo shows by itself, and everything done here is an edit of the song.
class EffectsRack : public UIElement {
 public:
  EffectsRack(cellui::Plane & parent, const cellui::Charts & charts);

  bool render(const StyleProvider & styles, bool refresh, bool focused);
  void setShown(bool shown);

  // The widget in the rack that has the keys while the rack is what is active.
  cellui::Widget * focusTarget();
  // A value is being typed: every key is its.
  bool isReaderActive() const;
  // What has the focus takes an Escape at once if it has something to give up by it (a drag, a number being typed).
  bool wantsBareEscape() const override { return focus_ && focus_->wantsBareEscape(); }

  // Shows where an effect is and puts the focus on it.
  void showEffect(const EffectPlace & place);
  // Shows a track, or with a negative id the sources, and puts the focus where its routings are.
  void showRoutings(int track_id);

 protected:
  void onResize() override { arrange_ = changed_ = true; }

 private:
  enum class Kind { EFFECT,
                    EMPTY_SLOT,
                    ADD,
                    INSTRUMENT,
                    SENDS,
                    SOURCE,
                    ADD_SOURCE };
  // In the list beside the units: the song's sources.
  static constexpr int kSources = -2;
  // What one unit stands for; a unit is made again only when this changes.
  struct Model {
    Kind kind;
    EffectPlace place;
    std::string element;
    std::string source = {}; // the id of the source a unit is of
    bool operator==(const Model &) const = default;
  };
  // A routing a unit shows.
  struct Route {
    int owner; // the track or the pool instrument that holds it
    size_t index;
    Routing routing;
    bool shared; // it is the instrument's
  };
  struct Unit : public cellui::Widget {
    Unit(cellui::ChildOf parent, Model m) : Widget(parent), model(std::move(m)), title(cellui::ChildOf{*this}) {}
    Model model;
    RackTitle title;
    std::unique_ptr<cellui::PowerButton> power;
    std::unique_ptr<cellui::SegmentedControl> preset;
    std::unique_ptr<cellui::Fader> level; // a bus effect's return
    std::unique_ptr<RackPanel> panel;
    std::vector<std::unique_ptr<cellui::Knob>> sends;
    bool folded = false;
    std::string preset_mark; // which preset has the mark of a changed one, as its label shows it
    EffectValues defaults;
    std::optional<std::string> defaults_of; // the preset they are of
    std::vector<Route> routes;
    std::vector<std::unique_ptr<RouteRow>> route_rows;
    std::unique_ptr<cellui::Button> add_route;
    std::vector<std::string> route_sources; // the ids the rows were made to offer
    std::vector<cellui::Connection> route_connections;
    int row = 0, rows = 1; // in the stack
    std::vector<cellui::Connection> connections;
    cellui::ControlSkin skin;
    void paint();

   protected:
    void onResize() override { paint(); }
  };

  void defineCommands();
  void syncList();
  int shownTrack() const { return shown_ > 0 ? shown_ : -1; }
  void show(int which);
  std::vector<Model> models() const;
  void syncUnits();
  std::unique_ptr<Unit> make(Model model);
  void feed(Unit & unit);
  void feedRoutes(Unit & unit);
  // What a unit of the shown track could be routed to.
  std::vector<RoutingTarget> targetsOf(const Unit & unit) const;
  std::vector<Route> routesOf(const Unit & unit) const;
  void makeRouteRow(Unit & unit, size_t at);
  void changeRoute(Unit & unit, size_t at, const std::function<void(Routing &)> & change);
  void removeRoute(Unit & unit, size_t at);
  void offerRoutes(Unit & unit, int row, int col);
  void addSource();
  int tracksUsingInstrumentOf(int track_id) const;
  void arrange();
  void reveal(const Unit & unit);
  void placeUnits();

  // The widgets of a unit the focus goes through.
  std::vector<cellui::Widget *> stops(const Unit & unit) const;
  std::vector<cellui::Widget *> allStops() const;
  void focus(cellui::Widget * widget);
  void watchFocus(Unit & unit, cellui::Widget & widget);
  Unit * unitOf(const cellui::Widget * widget) const;
  Unit * selected() const { return unitOf(focus_); }
  void step(int by);
  void stepUnit(int by);
  bool navigate(const cellui::KeyDown & e);
  bool playKey(const cellui::KeyDown & e);

  void offerEffects(Unit & unit, int row, int col);
  void unitMenu(Unit & unit, int row, int col);
  void controlMenu(cellui::Widget * control, int row, int col);
  void choosePreset(Unit & unit, int row, int col);
  // A drag of a control of a unit, one undo step. It ends with the button, or when its unit goes or a command runs.
  void beginTurn(const Unit & unit, const std::string & label);
  void endTurn();
  void edit(Unit & unit, const RackPanel::Change & change);
  void put(Unit & unit, const EffectCopy & effect);
  void afterPut(const EffectPlace & place);
  void removeUnit(Unit & unit);
  void moveUnit(bool outward);
  Unit * dropTarget(const Unit & unit, int screen_row) const;
  void dragUnit(Unit & unit, int screen_row, bool drop);

  const cellui::Charts & charts_;
  cellui::Tree list_;
  cellui::Widget stack_; // the units are in it, as tall as all of them and cut to what is in view
  std::vector<int> list_ids_;
  // What is shown: 0 is the bus, else a track or the master.
  int shown_ = 0, list_cursor_ = -1, seen_track_ = -1;
  std::vector<std::unique_ptr<Unit>> units_;
  std::vector<std::unique_ptr<Unit>> gone_; // taken down outside their own handlers
  std::vector<std::unique_ptr<cellui::Widget>> gone_widgets_;
  std::vector<std::unique_ptr<Unit>> released_;
  std::vector<std::unique_ptr<cellui::Widget>> released_widgets_;
  cellui::Widget * focus_ = nullptr;
  int top_ = 0, content_rows_ = 0;
  std::optional<uint64_t> seen_version_;
  const void * seen_song_ = nullptr;
  bool changed_ = true, arrange_ = true, shown_on_screen_ = true;
  const Unit * turning_ = nullptr; // the unit a control of is being dragged
  std::optional<EffectPlace> wanted_; // to focus once its unit is there
  std::optional<std::string> wanted_source_;
  std::optional<EffectCopy> killed_;
  std::vector<cellui::Connection> connections_;
};

#endif
