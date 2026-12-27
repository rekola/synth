#ifndef _EFFECTSRACK_H_
#define _EFFECTSRACK_H_

#include "RackLayout.h"
#include "RackPanel.h"
#include "RouteRow.h"
#include "UIElement.h"

#include "../effects/EffectEdits.h"
#include "../model/RoutingTargets.h"

#include <cellui/Fader.h>
#include <cellui/InputEvents.h>
#include <cellui/Scrollbar.h>
#include <cellui/Viewport.h>

#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

// The title row of a unit: what it is, and the handle everything done to the
// whole unit starts from. Enter or a click on the name offers what to put here,
// or goes where a link leads; one that is folded opens. The bar where branches
// come together is one too, which folds them.
class RackTitle : public cellui::Widget {
 public:
  explicit RackTitle(cellui::ChildOf parent);

  struct Look {
    std::string name, note;                                         // the note is quiet, after the name
    bool heading = false, selected = false;                         // of a branch, that of the current track
    bool folds = false, folded = false;
    bool bare = false;                                              // no device: on the background of the rack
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
  int nameCol() const { return look_.power ? kPowerCol + 4 : look_.folds ? 3
                                                                         : 2; }
  void offer();

  Look look_;
  cellui::Color bg_, ink_, quiet_, focus_bg_, focus_ink_, heading_bg_, selected_bg_;
  bool focused_ = false, dragging_ = false;
  int press_row_ = -1, press_col_ = 0; // of the press being held
};

// The effects as a rack: the processing tree of the song from the top down. A
// branch is a stack of units as the sound goes through them; branches that are
// processed together stand side by side, and what processes them is once, under
// their join. The send bus and the sources are no part of the tree and stand
// beside it. RackLayout says where all of it goes, a Viewport what of it is
// seen. What is folded is the rack's own, kept by what it is of. What the
// units show is read from the song every time it changes, so an undo shows by
// itself, and everything done here is an edit of the song.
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
  enum class Kind { TRACK, // the heading of a branch
                    INSTRUMENT,
                    EFFECT,
                    ADD, // at the end of a branch
                    JOIN,
                    MASTER,
                    BUS, // headings
                    SOURCES,
                    EMPTY_SLOT,
                    SOURCE,
                    ADD_SOURCE };
  // The nodes that are in no tree.
  static constexpr int kBus = -10, kSources = -11;
  // What one unit stands for; a unit is made again only when this changes.
  struct Model {
    Kind kind;
    EffectPlace place;
    std::string element = {};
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
    int node = 0; // of the tree, kBus or kSources
    RackTitle title;
    std::unique_ptr<cellui::PowerButton> power;
    std::unique_ptr<cellui::SegmentedControl> preset;
    std::unique_ptr<cellui::Fader> level; // a bus effect's return
    std::unique_ptr<RackPanel> panel;     // made when it is first open
    std::string preset_mark;              // which preset has the mark of a changed one, as its label shows it
    EffectValues defaults;
    std::optional<std::string> defaults_of; // the preset they are of
    std::vector<Route> routes;
    std::vector<std::unique_ptr<RouteRow>> route_rows;
    std::unique_ptr<cellui::Button> add_route;
    std::vector<std::string> route_sources; // the ids the rows were made to offer
    std::vector<cellui::Connection> route_connections;
    bool folded = false;
    bool laid = false; // it is in the layout: no branch it is in is hidden
    bool in_view = false;
    bool stale = true;         // its controls are behind the song
    bool arrange = true;       // its widgets are not where they go
    int row = 0, segment = -1; // in the layout
    RackSize size;
    std::vector<cellui::Connection> connections;
    cellui::ControlSkin skin;
    void paint();

   protected:
    void onResize() override { paint(); }
  };
  // AUTO is what the rack folded by itself when it first showed the song.
  enum class Fold { OPEN,
                    FOLDED,
                    AUTO };

  void defineCommands();
  const Song & song() const;
  // --- The tree
  const Track * nodeAt(int id) const;
  bool isTrack(int id) const;
  // From the master to a node, both included; empty for none.
  std::vector<const Track *> pathTo(int id) const;
  // Whether a node has a bar its branches come together in.
  static bool joinsAt(const Track & node);
  bool inTree(const Unit & unit) const { return unit.node > 0; }
  // Whether the sound of a node goes through a unit.
  bool processes(const Unit & unit, int node) const;
  std::string trackName(int track_id) const;
  // What a branch is called: its track, its group or the effect around several.
  std::string branchName(const Track & branch) const;

  // --- The units there are, brought up to the song, in the order the focus goes through them
  void sync();
  void collect(const Track & node, bool branch, std::vector<std::pair<int, Model>> & out) const;
  RackNode layoutOf(const Track & node);
  RackNode nodeOf(int id);
  std::unique_ptr<Unit> make(int node, Model model);
  void makePanel(Unit & unit);
  void feedTitle(Unit & unit);
  void feedTitles();
  // What follows the current track: its heading, its wires, and what is shown in the follow mode.
  void currentChanged();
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

  // --- What is folded
  static std::string keyOf(const Model & model);
  static bool folds(Kind kind) { return kind == Kind::INSTRUMENT || kind == Kind::EFFECT || kind == Kind::SOURCE; }
  bool isFolded(const Unit & unit) const;
  // Whether a branch of a join is not shown.
  bool isHidden(const Track & branch) const;
  void setFolded(Unit & unit, bool folded);
  // The devices of a branch down to its join, or of the bus or the sources.
  std::vector<Unit *> devicesBeside(int node) const;
  bool isBranchFolded(int node) const;
  void setBranchFolded(int node, bool folded);
  void setUpstreamFolded(int node, bool folded);
  // What a unit's arrow folds: itself, its branch or what is upstream of it.
  void foldAt(Unit & unit, bool folded);
  // Shows the way of a node to the master. What was folded by hand stays so.
  void revealPath(int node);
  void focusPath();
  void foldAll(bool folded);
  void setFollowing(bool following);
  void foldingChanged();

  // --- Where they are
  void arrange();
  void arrangeUnit(Unit & unit);
  // Puts the units where the view shows them, and brings those in it up to the song.
  void place(bool all = false);
  void drawWires();
  void drawBar();
  std::pair<int, int> viewDim() const { return {getDim().first, getDim().second - 1}; }
  int shownCol(int segment) const { return stands_[static_cast<size_t>(segment)]; }
  void reveal();
  void scrollBy(int rows, int cols);
  bool dragBar(const cellui::MouseDown & e);

  // The widgets of a unit the focus goes through.
  std::vector<cellui::Widget *> stops(const Unit & unit) const;
  void focus(cellui::Widget * widget, bool at_once = true);
  void watchFocus(std::vector<cellui::Connection> & keep, cellui::Widget & widget);
  Unit * unitOf(const cellui::Widget * widget) const;
  Unit * selected() const { return unitOf(focus_); }
  Unit * find(int node, std::optional<Kind> kind = {}) const;
  // Puts the focus on the first unit of a node, shown first if it was not.
  void goTo(int node);
  // To the branch a node ends, at its track.
  void enter(const Track & branch);
  void step(int by);
  void stepUnit(int by);
  void stepBranch(int by);
  bool navigate(const cellui::KeyDown & e);
  bool playKey(const cellui::KeyDown & e);

  void offerEffects(Unit & unit, int row, int col);
  // A new effect directly downstream of a unit.
  void offerNew(Unit & unit, int row, int col);
  EffectPlace addAfter(const Unit & unit, const EffectCopy & effect);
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
  cellui::Widget body_; // the units are in it, cut to the view; the wires are drawn on it
  std::vector<std::unique_ptr<Unit>> units_;
  std::map<int, std::string> track_names_;
  RackLayout layout_;
  cellui::Viewport view_;
  std::vector<int> stands_;          // where each segment is shown
  std::map<int, int> stood_;         // the same by the node a segment begins with, across layouts
  std::map<std::string, Fold> fold_; // by what the device is
  std::set<int> hidden_;             // branches
  bool following_ = false;           // only the path of the current track is shown
  std::set<int> path_;               // the nodes of it
  int seen_track_ = -1;
  cellui::ScrollbarDrag bar_drag_;
  std::vector<std::unique_ptr<Unit>> gone_; // taken down outside their own handlers
  std::vector<std::unique_ptr<cellui::Widget>> gone_widgets_;
  std::vector<std::unique_ptr<Unit>> released_;
  std::vector<std::unique_ptr<cellui::Widget>> released_widgets_;
  cellui::Widget * focus_ = nullptr;
  std::optional<uint64_t> seen_version_;
  const void * seen_song_ = nullptr;
  bool changed_ = true, arrange_ = true, reveal_ = true, shown_on_screen_ = true;
  std::pair<int, int> laid_view_;   // the size of the view at the last arrange()
  const Unit * revealed_ = nullptr; // the unit the view was last moved to, only compared
  const Unit * turning_ = nullptr; // the unit a control of is being dragged
  std::optional<EffectPlace> wanted_; // to focus once its unit is there
  std::optional<std::string> wanted_source_;
  std::optional<EffectCopy> killed_;
  std::vector<cellui::Connection> connections_;
};

#endif
