#ifndef _EFFECTSRACK_H_
#define _EFFECTSRACK_H_

#include "RackPanel.h"
#include "RouteRow.h"
#include "UIElement.h"

#include "../effects/EffectEdits.h"
#include "../model/RoutingTargets.h"

#include <cellui/Fader.h>
#include <cellui/InputEvents.h>
#include <cellui/Scrollbar.h>

#include <memory>
#include <optional>
#include <string>
#include <vector>

// The title row of a unit: what it is, and the handle everything done to the
// whole unit starts from. Enter or a click on the name offers what to put here,
// or goes where a link leads. The heading of a column is one too, which folds it.
class RackTitle : public cellui::Widget {
 public:
  explicit RackTitle(cellui::ChildOf parent);

  struct Look {
    std::string name, note;                                         // the note is quiet, after the name
    bool heading = false, folded = false, selected = false;         // of a column
    bool power = false;                                             // it has a button to turn it on
    bool offers = false, link = false, off = false, target = false; // target: a dragged unit would go here
    bool operator==(const Look &) const = default;
  };
  void setLook(Look look);
  // Escape takes a drag back at once.
  bool wantsBareEscape() const override { return dragging_; }
  const std::string & name() const { return look_.name; }
  const Look & look() const { return look_; }
  void restyle(const StyleProvider & styles);
  // Where the button that turns the unit on goes, and where what follows the name can start.
  static constexpr int kPowerCol = 1;
  int nameEnd() const;

  cellui::Signal<> pressed, fold_toggled;
  cellui::Signal<int, int> offer_requested, menu_requested; // at a screen cell
  cellui::Signal<int, int> dragged, dropped;                // to a screen cell; -1 where the drag was given up

  cellui::SemanticInfo semantics() const override;
  cellui::ActionResult perform(const cellui::ActionRequest & request) override;

 protected:
  void onResize() override { draw(); }

 private:
  void draw();
  int nameCol() const { return look_.heading ? 3 : look_.power ? kPowerCol + 4
                                                               : 2; }
  void offer();

  Look look_;
  cellui::Color bg_, ink_, quiet_, focus_bg_, focus_ink_, heading_bg_, heading_ink_, selected_bg_;
  bool focused_ = false, dragging_ = false;
  int press_row_ = -1, press_col_ = 0; // of the press being held
};

// The effects as a rack: a column for each track and group of the song in the
// song's order, the master, the send bus and the sources, each a stack of
// units as the sound goes through them. A unit is a title row and the panel
// designed for its effect, always laid out the same way; what does not fit is
// scrolled to. An effect is in one column, that of what it is around; the
// others lead there. What the units show is read from the song every time it
// changes, so an undo shows by itself, and everything done here is an edit of
// the song.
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
                    LINK,
                    SOURCE,
                    ADD_SOURCE };
  // The columns that are of no track.
  static constexpr int kBus = 0, kSources = -2;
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
  struct Column;
  struct Unit : public cellui::Widget {
    Unit(cellui::ChildOf parent, Column & in, Model m) : Widget(parent), column(in), model(std::move(m)), title(cellui::ChildOf{*this}) {}
    Column & column;
    Model model;
    RackTitle title;
    std::unique_ptr<cellui::PowerButton> power;
    std::unique_ptr<cellui::SegmentedControl> preset;
    std::unique_ptr<cellui::Fader> level; // a bus effect's return
    std::unique_ptr<RackPanel> panel;
    std::vector<std::unique_ptr<cellui::Knob>> sends;
    std::string preset_mark; // which preset has the mark of a changed one, as its label shows it
    EffectValues defaults;
    std::optional<std::string> defaults_of; // the preset they are of
    std::vector<Route> routes;
    std::vector<std::unique_ptr<RouteRow>> route_rows;
    std::unique_ptr<cellui::Button> add_route;
    std::vector<std::string> route_sources; // the ids the rows were made to offer
    std::vector<cellui::Connection> route_connections;
    int row = 0, rows = 1, col = 0; // in the column
    bool half() const;              // two of them fit side by side
    std::vector<cellui::Connection> connections;
    cellui::ControlSkin skin;
    void paint();

   protected:
    void onResize() override { paint(); }
  };

  struct Column : public cellui::Widget {
    Column(cellui::ChildOf parent, int of) : Widget(parent), which(of), head(cellui::ChildOf{*this}), body(cellui::ChildOf{*this}) {}
    const int which; // a track, a group, an effect around several tracks, the master, kBus or kSources
    RackTitle head;
    cellui::Widget body; // the units are in it, cut to what is in view
    std::vector<std::unique_ptr<Unit>> units;
    bool folded = false;
    bool stale = true, arrange = true; // the units are behind the song, or not where they go
    int left = 0, cols = 0;            // among the columns
    int top = 0, content_rows = 0;     // scrolled down by, and how much there is
    std::vector<cellui::Connection> connections;
  };

  void defineCommands();
  const Song & song() const;
  // The columns there are, in their order.
  std::vector<int> columnIds() const;
  // The column an effect is in: that of what it is around.
  int homeOf(int effect_id) const;
  int homeOf(const EffectPlace & place) const { return place.isBus() ? kBus : homeOf(place.track_id); }
  std::vector<int> effectsIn(int which) const;
  // Where a column's sound goes on to.
  int nextOf(int which) const;
  std::string nameOf(int which) const;
  bool isMaster(int which) const;
  bool isTrack(int which) const;
  void syncColumns();
  void feedHead(Column & column);
  std::vector<Model> models(int which) const;
  void syncUnits(Column & column);
  std::unique_ptr<Unit> make(Column & column, Model model);
  void feed(Unit & unit);
  void feedRoutes(Unit & unit);
  // The track whose routings a unit shows: the instrument's, or the only one an effect is around. -1 for none.
  int trackOf(const Unit & unit) const;
  // What a unit could be routed to.
  std::vector<RoutingTarget> targetsOf(const Unit & unit) const;
  std::vector<Route> routesOf(const Unit & unit) const;
  void makeRouteRow(Unit & unit, size_t at);
  void changeRoute(Unit & unit, size_t at, const std::function<void(Routing &)> & change);
  void removeRoute(Unit & unit, size_t at);
  void offerRoutes(Unit & unit, int row, int col);
  void addSource();
  int tracksUsingInstrumentOf(int track_id) const;
  // Puts the columns side by side and brings those in view, and the one with the focus, up to the song.
  void arrangeColumns();
  bool inView(const Column & column) const;
  void bringUp(Column & column);
  void arrange(Column & column);
  void reveal();
  void placeUnits(Column & column);
  // The scrollbar of a column is in the space after it.
  void drawBar(const Column & column);
  int viewRows() const { return getDim().first - 1; }
  bool dragBar(const cellui::MouseDown & e);
  void scrollColumns(int by);
  void setFolded(Column & column, bool folded);

  // The widgets of a unit, and of a column, the focus goes through.
  std::vector<cellui::Widget *> stops(const Unit & unit) const;
  std::vector<cellui::Widget *> stops(const Column & column) const;
  void focus(cellui::Widget * widget);
  void watchFocus(std::vector<cellui::Connection> & keep, cellui::Widget & widget);
  Column * columnOf(const cellui::Widget * widget) const;
  Column * column(int which) const;
  Unit * unitOf(const cellui::Widget * widget) const;
  Unit * selected() const { return unitOf(focus_); }
  Column * here() const { return columnOf(focus_); }
  // Puts the focus on a column's heading.
  void goTo(int which);
  void step(int by);
  void stepUnit(int by);
  void stepColumn(int by);
  bool navigate(const cellui::KeyDown & e);
  bool playKey(const cellui::KeyDown & e);

  void offerEffects(Unit & unit, int row, int col);
  void unitMenu(Unit & unit, int row, int col);
  void columnMenu(Column & column, int row, int col);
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
  Unit * dropTarget(const Unit & unit, int screen_row, int screen_col) const;
  void dragUnit(Unit & unit, int screen_row, int screen_col, bool drop);

  const cellui::Charts & charts_;
  std::vector<std::unique_ptr<Column>> columns_;
  int seen_track_ = -1;
  int left_ = 0; // the columns are scrolled across by
  cellui::ScrollbarDrag bar_drag_;
  int bar_of_ = 0; // the column it scrolls
  std::vector<std::unique_ptr<Column>> gone_columns_, released_columns_;
  std::vector<std::unique_ptr<Unit>> gone_; // taken down outside their own handlers
  std::vector<std::unique_ptr<cellui::Widget>> gone_widgets_;
  std::vector<std::unique_ptr<Unit>> released_;
  std::vector<std::unique_ptr<cellui::Widget>> released_widgets_;
  cellui::Widget * focus_ = nullptr;
  std::optional<uint64_t> seen_version_;
  const void * seen_song_ = nullptr;
  bool changed_ = true, arrange_ = true, reveal_ = true, shown_on_screen_ = true;
  const Unit * turning_ = nullptr; // the unit a control of is being dragged
  std::optional<EffectPlace> wanted_; // to focus once its unit is there
  std::optional<std::string> wanted_source_;
  std::optional<EffectCopy> killed_;
  std::vector<cellui::Connection> connections_;
};

#endif
