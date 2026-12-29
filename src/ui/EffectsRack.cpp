#include "EffectsRack.h"

#include "ContextMenu.h"
#include "Glyphs.h"
#include "TrackNameEdit.h"

#include "../Controller.h"
#include "../bus/BusEffectRegistry.h"
#include "../instruments/InstrumentProvider.h"
#include "../model/InstrumentTrack.h"
#include "../model/SongSource.h"
#include "../state/ParameterSource.h"
#include "../model/TrackNodes.h"
#include "RoutingText.h"
#include "../model/LeafTrack.h"
#include "../model/SendLevels.h"
#include "../model/SongStructure.h"
#include "../playback/ChordPlayer.h"
#include "../playback/KeyboardNotes.h"
#include "../playback/NoteRoute.h"

#include <cellui/TextStyle.h>
#include <cellui/UiContext.h>
#include <cellui/Utf8.h>

#include <algorithm>
#include <cstdlib>

using cellui::EventContext;
using cellui::Handled;
using cellui::Phase;
using cellui::ValueScale;

namespace {

constexpr int kLevelCols = RackPanel::kFull - RackPanel::kBus; // the return fader beside a bus unit's panel
constexpr int kTitleCols = 26;                                 // of a unit that is folded or has nothing but its title
constexpr int kWideTitleCols = 54, kInstrumentCols = 64;
constexpr int kPresetCols = 18;

cellui::ControlSkin skinOf(const PanelColors & colors) {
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
  return skin;
}

const char * slotName(int slot) { return slot == 0 ? "A" : "B"; }

EffectValues sourceValues(const SongSource & source) {
  tracknodes::ParamBag bag;
  source.storeParameters(bag);
  return {bag.values().begin(), bag.values().end()};
}

const SongSource * findSource(const Song & song, const std::string & id) {
  for (auto & source : song.getSources())
    if (source.id() == id) return &source;
  return nullptr;
}

ParameterDescriptor::Offset offsetOf(const std::string & target) {
  const auto parameter = findRoutingTarget(target);
  return parameter ? parameter->offset : ParameterDescriptor::Offset::OCTAVES;
}

std::string counted(int count, const char * what) { return std::to_string(count) + " " + what + (count == 1 ? "" : "s"); }

} // namespace

// --- RackTitle

RackTitle::RackTitle(cellui::ChildOf parent) : Widget(parent) {
  setFocusable(true);
  setAccessibleName("Unit");
  handle<cellui::FocusIn>([this](const cellui::FocusIn &, EventContext &) {
    focused_ = true;
    draw();
    return Handled::no;
  });
  handle<cellui::FocusOut>([this](const cellui::FocusOut &, EventContext &) {
    focused_ = false;
    draw();
    return Handled::no;
  });
  handle<cellui::MouseDown>([this](const cellui::MouseDown & e, EventContext &) {
    auto [row, col] = localCell(e.row, e.col);
    (void)row;
    if (e.button == 3) menu_requested.emit(e.row, e.col);
    if (e.button != 1) return Handled::no;
    pressed.emit();
    if (look_.folds && col < kPowerCol)
      fold_toggled.emit();
    else {
      press_row_ = e.row;
      press_col_ = col;
    }
    return Handled::yes;
  });
  handle<cellui::MouseMove>([this](const cellui::MouseMove & e, EventContext &) {
    if (press_row_ < 0 || !(e.buttons & 1u) || !look_.offers) return Handled::no;
    if (!dragging_ && e.row == press_row_) return Handled::yes;
    dragging_ = true;
    getPlane().setMouseCursor(cellui::MouseCursor::GRABBING);
    dragged.emit(e.row);
    return Handled::yes;
  });
  handle<cellui::MouseUp>([this](const cellui::MouseUp & e, EventContext &) {
    if (e.button != 1 || press_row_ < 0) return Handled::no;
    press_row_ = -1;
    getPlane().setMouseCursor(cellui::MouseCursor::INHERIT);
    if (std::exchange(dragging_, false))
      dropped.emit(e.row);
    else if ((look_.offers || look_.folded) && press_col_ >= nameCol() && press_col_ < nameEnd())
      offer();
    return Handled::yes;
  });
  handle<cellui::KeyDown>([this](const cellui::KeyDown & e, EventContext &) {
    if (e.key == Key::Escape && dragging_) {
      dragging_ = false;
      press_row_ = -1;
      getPlane().setMouseCursor(cellui::MouseCursor::INHERIT);
      dropped.emit(-1);
      return Handled::yes;
    }
    if (e.key != Key::Enter || e.mods.ctrl || e.mods.alt || e.mods.meta || !(look_.offers || look_.folds) || e.repeat) return Handled::no;
    offer();
    return Handled::yes;
  });
}

void RackTitle::setLook(Look look) {
  if (look == look_) return;
  look_ = std::move(look);
  setAccessibleName(look_.name.empty() ? "Unit" : look_.name);
  draw();
}

void RackTitle::restyle(const StyleProvider & styles) {
  auto & colors = styles.panel(PanelLook::PLAIN);
  bg_ = colors.track;
  ink_ = colors.ink;
  quiet_ = colors.quiet;
  focus_bg_ = styles.highlight_bg_color;
  focus_ink_ = styles.highlight_fg_color;
  heading_bg_ = styles.window_bg_color;
  selected_bg_ = styles.row_selected_bg_color;
  draw();
}

int RackTitle::nameEnd() const { return nameCol() + cellui::utf8::displayWidth(look_.name) + (look_.offers ? 2 : 0) + 1; }

void RackTitle::offer() {
  if (look_.folds && (look_.folded || !look_.offers)) return fold_toggled.emit();
  auto [row, col] = screenPosition();
  offer_requested.emit(row, col + nameCol());
}

void RackTitle::draw() {
  if (!hasPlane() || getDim().second <= 0) return;
  const int cols = getDim().second;
  const bool lit = focused_ || look_.target;
  setBgColor(lit ? focus_bg_ : look_.selected            ? selected_bg_
                           : look_.heading || look_.bare ? heading_bg_
                                                         : bg_);
  setFgColor(lit ? focus_ink_ : look_.off ? quiet_
                                          : ink_);
  erase();
  fill();
  if (look_.folds) putstr(0, 1, look_.folded ? glyph::kCollapsed : glyph::kOpen);
  const int name_cols = cellui::utf8::displayWidth(look_.name);
  putstr(0, nameCol(), look_.name, cellui::kBoldFace);
  if (look_.offers && !look_.link) putstr(0, nameCol() + name_cols + 1, glyph::kOffers);
  if (!look_.note.empty()) {
    if (!lit && !look_.selected) setFgColor(quiet_);
    const int room = cols - nameEnd() - 2, wide = cellui::utf8::displayWidth(look_.note);
    if (room >= std::min(wide, 16)) putstr(0, cols - 1 - std::min(room, wide), cellui::utf8::truncateToWidth(look_.note, room));
  }
  invalidate();
}

cellui::SemanticInfo RackTitle::semantics() const {
  auto info = semanticInfo(cellui::Role::Button);
  if (!look_.note.empty()) info.value = look_.note;
  if (look_.offers) info.actions.push_back(cellui::Action::Press);
  if (look_.heading) info.state.selected = look_.selected;
  if (look_.folds) {
    if (!look_.offers) info.actions.push_back(cellui::Action::Press);
    info.state.expanded = !look_.folded;
    info.actions.push_back(look_.folded ? cellui::Action::Expand : cellui::Action::Collapse);
  }
  return info;
}

cellui::ActionResult RackTitle::perform(const cellui::ActionRequest & request) {
  using cellui::Action;
  using cellui::ActionResult;
  if (!semanticActionAvailable()) return ActionResult::Unavailable;
  if (request.action == Action::Press && look_.offers) {
    offer();
    return ActionResult::Applied;
  }
  if (request.action == Action::Press && look_.folds) {
    pressed.emit();
    return ActionResult::Applied;
  }
  if (look_.folds && request.action == (look_.folded ? Action::Expand : Action::Collapse)) {
    fold_toggled.emit();
    return ActionResult::Applied;
  }
  return ActionResult::Unsupported;
}

// --- The rack

void EffectsRack::Unit::paint() {
  if (!hasPlane() || !skin.background) return;
  setBgColor(*skin.background);
  erase();
  fill();
}

EffectsRack::EffectsRack(cellui::Plane & parent, const cellui::Charts & charts)
    : UIElement(parent), charts_(charts), body_(cellui::ChildOf{*this}) {
  // Whatever in the rack drew itself: the frame is to be shown.
  connections_.push_back(on<cellui::Invalidated>([this](const cellui::Invalidated &, EventContext &) {
    changed_ = true;
    return Handled::no;
  }));
  // Ahead of the controls: these keys go between them.
  connections_.push_back(on<cellui::KeyDown>([this](const cellui::KeyDown & e, EventContext &) { return navigate(e) ? Handled::yes : Handled::no; }, Phase::capture));
  connections_.push_back(on<cellui::KeyDown>([this](const cellui::KeyDown & e, EventContext &) {
    if (dispatchCommand(e.key, e.mods)) return Handled::yes;
    if (!e.mods.ctrl && !e.mods.alt && !e.mods.meta) {
      auto unit = selected();
      if (unit && focus_ == &unit->title && (e.key == Key::Delete || e.key == Key::Backspace)) {
        if (!e.repeat) removeUnit(*unit);
        return Handled::yes;
      }
      if (e.key == Key::Up || e.key == Key::Down) {
        stepUnit(e.key == Key::Up ? -1 : 1);
        return Handled::yes;
      }
    }
    return playKey(e) ? Handled::yes : Handled::no;
  }));
  connections_.push_back(on<cellui::KeyUp>([this](const cellui::KeyUp & e, EventContext &) {
    const int key = e.base_key > 0 ? e.base_key : e.key;
    auto & player = getController().chordPlayer();
    if (cellui::isShiftKey(e.key)) return player.lower() ? Handled::yes : Handled::no;
    if (!player.holds(key)) return Handled::no;
    player.release(key);
    return Handled::yes;
  }));
  // The focus came with a press: what is pressed stays where it is.
  connections_.push_back(on<cellui::MouseDown>([this](const cellui::MouseDown &, EventContext &) {
    if (!arrange_) reveal_ = false;
    return Handled::no;
  },
                                               Phase::capture));
  // A wheel no control took scrolls the tree, with Shift across.
  connections_.push_back(on<cellui::Wheel>([this](const cellui::Wheel & e, EventContext &) {
    // Turned away from the user it goes up, and with Shift left.
    const int across = e.dx != 0 ? e.dx : e.mods.shift ? -e.dy
                                                       : 0;
    if (across != 0)
      scrollBy(0, across > 0 ? 8 : -8);
    else
      scrollBy(-3 * e.dy, 0);
    return Handled::yes;
  }));
  handle<cellui::MouseDown>([this](const cellui::MouseDown & e, EventContext &) { return e.button == 1 && dragBar(e) ? Handled::yes : Handled::no; });
  handle<cellui::MouseMove>([this](const cellui::MouseMove & e, EventContext &) {
    if (!bar_drag_.active()) return Handled::no;
    const int rows = viewDim().first;
    view_.rows.jumpTo(bar_drag_.offset(rows, layout_.rows(), rows, e.row - screenPosition().first));
    place();
    return Handled::yes;
  });
  handle<cellui::MouseUp>([this](const cellui::MouseUp &, EventContext &) {
    bar_drag_.end();
    return Handled::no;
  });
  defineCommands();
}

bool EffectsRack::dragBar(const cellui::MouseDown & e) {
  const auto [row, col] = localCell(e.row, e.col);
  const auto [rows, cols] = viewDim();
  if (col != cols) return false;
  if (auto to = bar_drag_.begin(rows, layout_.rows(), rows, view_.rows.offset(), row)) view_.rows.jumpTo(*to);
  place();
  return bar_drag_.active();
}

void EffectsRack::defineCommands() {
  using cellui::Command;
  using cellui::KeymapProfile;
  using cellui::Shortcut;
  auto define = [this](const char * name, std::function<void(Unit &)> run) {
    commands_.define(Command{name}, [this, run = std::move(run)] {
      auto unit = selected();
      if (!unit) return;
      endTurn();
      run(*unit);
    });
  };
  auto keep = [this](Unit & unit) {
    if (unit.model.kind != Kind::EFFECT) return false;
    killed_ = effectedit::copy(getController().getSong(), unit.model.place);
    return true;
  };
  define("kill-region", [this, keep](Unit & unit) {
    if (keep(unit)) removeUnit(unit);
  });
  define("kill-ring-save", [this, keep](Unit & unit) {
    if (keep(unit)) getController().log("Copied " + unit.title.name());
  });
  define("yank", [this](Unit & unit) {
    if (!killed_) return getController().log("No effect has been cut or copied");
    const bool bus = unit.node == kBus;
    if (effectParameters(killed_->element).empty() || unit.node == kSources) return;
    // A bus effect goes in a slot of the bus, a track effect in the tree.
    if ((findBusEffectDescriptor(killed_->element) != nullptr) != bus) return getController().log(bus ? "A track effect cannot go on the send bus" : "A bus effect cannot go on a track");
    if (!bus) return afterPut(addAfter(unit, *killed_));
    auto slot = unit.model.kind == Kind::BUS ? find(kBus, Kind::EMPTY_SLOT) : &unit;
    if (!slot) return getController().log("Both effects of the bus are in use");
    put(*slot, *killed_);
  });
  define("toggle-effect", [this](Unit & unit) {
    if (unit.model.kind == Kind::EFFECT) effectedit::setEnabled(getController().getSong(), unit.model.place, !effectedit::isEnabled(getController().getSong(), unit.model.place));
  });
  define("remove-effect", [this](Unit & unit) { removeUnit(unit); });
  define("switch-effect", [this](Unit & unit) {
    auto [row, col] = unit.title.screenPosition();
    offerEffects(unit, row, col + RackTitle::kPowerCol);
  });
  define("choose-effect-preset", [this](Unit & unit) {
    if (!unit.preset) return;
    auto [row, col] = unit.preset->screenPosition();
    choosePreset(unit, row, col);
  });
  define("fold-in-rack", [this](Unit & unit) { foldAt(unit, true); });
  define("open-in-rack", [this](Unit & unit) { foldAt(unit, false); });
  define("fold-rack-branch", [this](Unit & unit) { setBranchFolded(unit.node, !isBranchFolded(unit.node)); });
  define("fold-rack-upstream", [this](Unit & unit) {
    // The join its sound comes from, or that of its branch.
    const auto path = pathTo(unit.node);
    const Track * at = path.empty() ? nullptr : path.back();
    while (at && !joinsAt(*at) && at->getChildren().size() == 1) at = at->getChildren()[0].get();
    for (size_t i = path.size(); at && !joinsAt(*at) && i-- > 0;)
      if (joinsAt(*path[i])) at = path[i];
    if (!at || !joinsAt(*at)) return getController().log("Nothing is joined here");
    if (auto bar = find(at->getInternalId(), Kind::JOIN)) foldAt(*bar, !bar->title.look().folded);
  });
  commands_.define(Command{"focus-rack-path"}, [this] { focusPath(); });
  commands_.define(Command{"open-rack"}, [this] { foldAll(false); });
  commands_.define(Command{"fold-rack"}, [this] { foldAll(true); });
  commands_.define(Command{"toggle-rack-follow"}, [this] {
    setFollowing(!following_);
    getController().log(following_ ? "The rack shows the path of the current track only" : "The rack shows every branch");
  });
  define("rack-context-menu", [this](Unit & unit) {
    auto [row, col] = unit.title.screenPosition();
    unitMenu(unit, row, col + RackTitle::kPowerCol);
  });
  commands_.define(Command{"next-rack-branch"}, [this] { stepBranch(1); });
  commands_.define(Command{"previous-rack-branch"}, [this] { stepBranch(-1); });
  define("add-effect", [this](Unit & unit) {
    if (unit.node == kSources) return addSource();
    auto at = unit.node == kBus ? find(kBus, Kind::EMPTY_SLOT) : &unit;
    if (!at) return getController().log("Both effects of the bus are in use");
    focus(&at->title); // the menu opens beside it, so it is to be in view
    auto [row, col] = at->title.screenPosition();
    offerNew(*at, row, col + 2);
  });
  commands_.define(Command{"move-effect-up"}, [this] { moveUnit(false); });
  commands_.define(Command{"move-effect-down"}, [this] { moveUnit(true); });
  keymap_.bind(Shortcut{.terminal = "C-w", .desktop = "Ctrl+X"}, Command{"kill-region"});
  keymap_.bind(Shortcut{.terminal = "M-w", .desktop = "Ctrl+C"}, Command{"kill-ring-save"});
  keymap_.bind(Shortcut{.terminal = "C-y", .desktop = "Ctrl+V"}, Command{"yank"});
  keymap_.bind(Shortcut{.terminal = "C-Up", .desktop = "Ctrl+Up"}, Command{"move-effect-up"});
  keymap_.bind(Shortcut{.terminal = "C-Down", .desktop = "Ctrl+Down"}, Command{"move-effect-down"});
  keymap_.bind(Shortcut{.terminal = "C-Right", .desktop = "Ctrl+Right"}, Command{"next-rack-branch"});
  keymap_.bind(Shortcut{.terminal = "C-Left", .desktop = "Ctrl+Left"}, Command{"previous-rack-branch"});
  keymap_.bind(Shortcut{.terminal = "M-Up", .desktop = "Alt+Up"}, Command{"fold-in-rack"});
  keymap_.bind(Shortcut{.terminal = "M-Down", .desktop = "Alt+Down"}, Command{"open-in-rack"});
  keymap_.bind(Shortcut{.terminal = "S-F10", .desktop = "Shift+F10"}, Command{"rack-context-menu"});
  assertCommandBindingsValid();
}

bool EffectsRack::render(const StyleProvider & styles, bool refresh, bool focused) {
  // Freed a frame after they were taken down: the input dispatcher may focus one
  // until it has been given focusTarget() again. Widgets go before the units they are in.
  if (!activeModal()) {
    released_widgets_ = std::exchange(gone_widgets_, {});
    released_ = std::exchange(gone_, {});
  }
  auto & song = getController().getSong();
  const auto version = song.getVersion();
  const uint64_t packed = (static_cast<uint64_t>(static_cast<uint32_t>(version.getMajor())) << 32) | static_cast<uint32_t>(version.getMinor());
  const bool song_changed = refresh || seen_song_ != &song || seen_version_ != packed;
  // A song that was only just opened may have none.
  if (const auto playable = song.getPlayableTrackIds(); !nodeAt(song.getCurrentTrackId()) && !playable.empty()) song.setCurrentTrackId(playable.front());
  const int current = song.getCurrentTrackId();
  const bool other_track = current != seen_track_;
  seen_track_ = current;
  if (song_changed) {
    if (seen_song_ != &song) {
      fold_.clear();
      hidden_.clear();
      stood_.clear();
      view_ = {};
    }
    seen_song_ = &song;
    seen_version_ = packed;
    sync();
  }
  // Chosen elsewhere: its way is shown, and the focus goes to it from what does not process it.
  if (other_track) {
    currentChanged();
    revealPath(current);
  }
  const auto at = selected();
  if (!at || (other_track && inTree(*at) && !processes(*at, current))) goTo(find(current) ? current : song.getMasterTrack().getInternalId());
  if (refresh) {
    setBgColor(styles.window_bg_color);
    erase();
    fill();
    for (auto & unit : units_) {
      unit->title.restyle(styles);
      unit->skin = skinOf(styles.panel(PanelLook::PLAIN));
      if (unit->preset) unit->preset->setSkin(unit->skin);
      for (auto & row : unit->route_rows) row->restyle(unit->skin, styles.panel(PanelLook::PLAIN).quiet);
      if (unit->panel) {
        unit->panel->restyle(styles);
        unit->skin.background = unit->panel->plate();
      }
      if (unit->level) unit->level->setSkin(unit->skin);
      unit->paint();
    }
  }
  // Nothing goes from under a control being dragged.
  if (arrange_ && !turning_) {
    arrange();
  } else if (std::exchange(reveal_, false) && !turning_) {
    reveal();
    place();
  } else if (song_changed || refresh) {
    place();
  }
  // How much the compressors take away.
  for (auto & unit : units_) {
    if (!unit->in_view || unit->folded || !unit->panel || unit->model.element != "compressor") continue;
    const auto info = getController().getPlaybackInfo().getTrackInfo(unit->model.place.track_id);
    unit->panel->meter(info.isActive() && !unit->title.look().off ? info.getMeterValue() : 0.0f);
  }
  (void)focused;
  return std::exchange(changed_, false) || refresh;
}

void EffectsRack::setShown(bool shown) {
  setVisible(shown);
  if (shown && !shown_on_screen_) seen_version_.reset();
  shown_on_screen_ = shown;
}

cellui::Widget * EffectsRack::focusTarget() { return focus_ ? focus_ : this; }

bool EffectsRack::isReaderActive() const {
  auto control = dynamic_cast<const cellui::ValueControl *>(focus_);
  return control && control->entering();
}

// --- The tree

const Song & EffectsRack::song() const { return getController().getSong(); }

const Track * EffectsRack::nodeAt(int id) const {
  auto & master = song().getMasterTrack();
  return id == master.getInternalId() ? &master : master.getChildByInternalId(id);
}

bool EffectsRack::isTrack(int id) const { return dynamic_cast<const LeafTrack *>(nodeAt(id)) != nullptr; }

std::vector<const Track *> EffectsRack::pathTo(int id) const {
  std::vector<const Track *> path = {&song().getMasterTrack()};
  while (path.back()->getInternalId() != id) {
    const Track * next = nullptr;
    for (auto & child : path.back()->getChildren())
      if (child->getInternalId() == id || child->getChildByInternalId(id)) next = child.get();
    if (!next) return {};
    path.push_back(next);
  }
  return path;
}

bool EffectsRack::joinsAt(const Track & node) { return node.getType() == TrackType::GROUP || node.getChildren().size() > 1; }

bool EffectsRack::processes(const Unit & unit, int node) const {
  if (!inTree(unit)) return false;
  const auto path = pathTo(node);
  return std::any_of(path.begin(), path.end(), [&](auto at) { return at->getInternalId() == unit.node; });
}

std::string EffectsRack::trackName(int track_id) const {
  const auto found = track_names_.find(track_id);
  return found == track_names_.end() ? std::string() : found->second;
}

std::string EffectsRack::branchName(const Track & branch) const {
  const Track * at = &branch;
  while (at->getType() == TrackType::EFFECT && at->getChildren().size() == 1) at = at->getChildren()[0].get();
  if (at->getType() == TrackType::MASTER) return "Master";
  if (at->getType() == TrackType::GROUP) return at->getName().empty() ? "Group" : at->getName();
  if (at->getType() == TrackType::EFFECT) return effectedit::name(song(), EffectPlace::track(at->getInternalId()));
  return trackName(at->getInternalId());
}

// --- The units

// As the sound goes: the branches, then what they come together in.
void EffectsRack::collect(const Track & node, bool branch, std::vector<std::pair<int, Model>> & out) const {
  const bool joins = joinsAt(node);
  for (auto & child : node.getChildren()) collect(*child, joins, out);
  const int id = node.getInternalId();
  const auto place = EffectPlace::track(id);
  if (joins) out.push_back({id, {Kind::JOIN, place}});
  if (node.getType() == TrackType::MASTER) {
    out.push_back({id, {Kind::ADD, place}});
    out.push_back({id, {Kind::MASTER, place}});
  } else if (node.getType() == TrackType::EFFECT) {
    out.push_back({id, {Kind::EFFECT, place, effectedit::element(song(), place)}});
  } else if (node.getType() != TrackType::GROUP) {
    out.push_back({id, {Kind::TRACK, place}});
    out.push_back({id, {Kind::INSTRUMENT, place}});
  }
  if (branch) out.push_back({id, {Kind::ADD, place}});
}

void EffectsRack::sync() {
  auto & song = this->song();
  track_names_.clear();
  const SongStructure structure(song);
  for (int id : song.getPlayableTrackIds()) {
    auto leaf = dynamic_cast<const LeafTrack *>(song.getMasterTrack().getChildByInternalId(id));
    track_names_[id] = track_name_edit::label(structure.getBaselineInfo(id).color_ordinal_, leaf ? leaf->getName() : std::string(), false);
  }
  const bool first = fold_.empty();
  path_.clear();
  for (auto node : pathTo(song.getCurrentTrackId())) path_.insert(node->getInternalId());

  std::vector<std::pair<int, Model>> wanted;
  collect(song.getMasterTrack(), false, wanted);
  wanted.push_back({kBus, {Kind::BUS, EffectPlace::track(0)}});
  for (int slot : {0, 1}) {
    auto element = effectedit::element(song, EffectPlace::bus(slot));
    const auto kind = element.empty() ? Kind::EMPTY_SLOT : Kind::EFFECT;
    wanted.push_back({kBus, {kind, EffectPlace::bus(slot), std::move(element)}});
  }
  wanted.push_back({kSources, {Kind::SOURCES, EffectPlace::track(0)}});
  for (auto & source : song.getSources()) wanted.push_back({kSources, {Kind::SOURCE, EffectPlace::track(0), source.element(), source.id()}});
  wanted.push_back({kSources, {Kind::ADD_SOURCE, EffectPlace::track(0)}});

  const Unit * was = selected();
  const auto before = static_cast<size_t>(std::find_if(units_.begin(), units_.end(), [&](auto & unit) { return unit.get() == was; }) - units_.begin());
  std::vector<std::unique_ptr<Unit>> units;
  bool same = wanted.size() == units_.size();
  for (size_t i = 0; i < wanted.size(); i++) {
    auto & [node, model] = wanted[i];
    auto kept = std::find_if(units_.begin(), units_.end(), [&, &made_of = model](auto & unit) { return unit && unit->model == made_of; });
    same &= kept != units_.end() && static_cast<size_t>(kept - units_.begin()) == i;
    if (folds(model.kind)) fold_.try_emplace(keyOf(model), first && node > 0 && !path_.contains(node) ? Fold::AUTO : Fold::OPEN);
    units.push_back(kept != units_.end() ? std::move(*kept) : make(node, model));
  }
  bool lost = false;
  for (auto & unit : units_) {
    if (!unit) continue;
    lost |= unit.get() == was;
    if (unit.get() == turning_) endTurn();
    unit->setVisible(false);
    unit->detach();
    gone_.push_back(std::move(unit));
  }
  units_ = std::move(units);
  if (!same) arrange_ = true;
  feedTitles();
  for (auto & unit : units_) {
    unit->stale = true;
    if (!isFolded(*unit) && (unit->model.kind == Kind::INSTRUMENT || unit->model.kind == Kind::EFFECT)) feedRoutes(*unit);
  }
  if (lost) {
    focus_ = nullptr;
    focus(&units_[std::min(before, units_.size() - 1)]->title);
  }
}

void EffectsRack::feedTitles() {
  for (auto & unit : units_) feedTitle(*unit);
}

void EffectsRack::currentChanged() {
  path_.clear();
  for (auto node : pathTo(song().getCurrentTrackId())) path_.insert(node->getInternalId());
  feedTitles();
  if (following_)
    arrange_ = true;
  else if (!arrange_)
    drawWires();
  changed_ = true;
}

std::unique_ptr<EffectsRack::Unit> EffectsRack::make(int node, Model model) {
  auto made = std::make_unique<Unit>(cellui::ChildOf(body_), std::move(model));
  made->node = node;
  made->setVisible(false); // until it is given its place
  auto & unit = *made;
  auto & styles = synthStyles();
  auto & keep = unit.connections;
  unit.skin = skinOf(styles.panel(PanelLook::PLAIN));
  unit.title.restyle(styles);
  keep.push_back(unit.title.menu_requested.connect([this, &unit](int row, int col) { unitMenu(unit, row, col); }));
  keep.push_back(unit.title.offer_requested.connect([this, &unit](int row, int col) { offerEffects(unit, row, col); }));
  keep.push_back(unit.title.fold_toggled.connect([this, &unit] { foldAt(unit, !unit.title.look().folded); }));
  keep.push_back(unit.title.dragged.connect([this, &unit](int row) { dragUnit(unit, row, false); }));
  keep.push_back(unit.title.dropped.connect([this, &unit](int row) { dragUnit(unit, row, true); }));
  const auto place = unit.model.place;
  auto song = [this]() -> Song & { return getController().getSong(); };
  if (unit.model.kind == Kind::EFFECT) {
    const auto name = effectedit::name(song(), place);
    unit.power = std::make_unique<cellui::PowerButton>(cellui::ChildOf(unit), name + " on");
    keep.push_back(unit.power->toggled.connect([song, place](bool on) { effectedit::setEnabled(song(), place, on); }));
    if (auto presets = findEffectParameter(unit.model.element, "preset")) {
      std::vector<std::string> labels;
      for (auto & choice : presets->choices) labels.push_back(choice.second);
      unit.preset = std::make_unique<cellui::SegmentedControl>(cellui::ChildOf(unit), "Preset", labels);
      unit.preset->setSkin(unit.skin);
      keep.push_back(unit.preset->changed.connect([song, place, presets](int chosen) {
        if (chosen >= 0 && chosen < static_cast<int>(presets->choices.size())) effectedit::choosePreset(song(), place, presets->choices[static_cast<size_t>(chosen)].first);
      }));
    }
    if (place.isBus()) {
      const int slot = place.bus_slot;
      unit.level = std::make_unique<cellui::Fader>(cellui::ChildOf(unit), "Return", ValueScale::gain());
      unit.level->setDefaultValue(1.0f);
      unit.level->setSkin(unit.skin);
      keep.push_back(unit.level->changed.connect([this, song, slot](float level) {
        const int master = song().getMasterTrack().getInternalId();
        const float db = sendLinearToDb(level);
        if (slot == 0)
          getController().setTrackSendA(master, db);
        else
          getController().setTrackSendB(master, db);
      }));
      keep.push_back(unit.level->turn_began.connect([this, &unit] { beginTurn(unit, "set return"); }));
      keep.push_back(unit.level->turn_ended.connect([this] { endTurn(); }));
      watchFocus(keep, *unit.level);
    }
    watchFocus(keep, *unit.power);
    if (unit.preset) watchFocus(keep, *unit.preset);
  }
  watchFocus(keep, unit.title);
  return made;
}

void EffectsRack::makePanel(Unit & unit) {
  auto & styles = synthStyles();
  auto & keep = unit.connections;
  unit.stale = true;
  if (unit.model.kind == Kind::EFFECT && !effectParameters(unit.model.element).empty()) {
    unit.panel = RackPanel::make(cellui::ChildOf(unit), unit.model.element, charts_, static_cast<float>(getController().getSampleRate()), unit.model.place.bus_slot == 1);
    unit.panel->restyle(styles);
    unit.skin.background = unit.panel->plate();
    if (unit.level) unit.level->setSkin(unit.skin);
    keep.push_back(unit.panel->edited.connect([this, &unit](const RackPanel::Change & change) { edit(unit, change); }));
    keep.push_back(unit.panel->turn_began.connect([this, &unit] { beginTurn(unit, "edit " + unit.title.name()); }));
    keep.push_back(unit.panel->turn_ended.connect([this] { endTurn(); }));
    keep.push_back(unit.panel->menu_requested.connect([this](cellui::Widget * control, int row, int col) { controlMenu(control, row, col); }));
    keep.push_back(unit.panel->rearranged.connect([this, &unit] {
      unit.arrange = arrange_ = changed_ = true;
      invalidate();
    }));
    for (auto child : unit.panel->children()) watchFocus(keep, *child);
  }
  if (unit.model.kind == Kind::SOURCE) {
    const auto id = unit.model.source;
    unit.panel = RackPanel::make(cellui::ChildOf(unit), unit.model.element, charts_, static_cast<float>(getController().getSampleRate()));
    unit.panel->restyle(styles);
    unit.skin.background = unit.panel->plate();
    keep.push_back(unit.panel->edited.connect([this, id](const RackPanel::Change & change) {
      auto & edited = getController().getSong();
      Song::Edit scope(edited, "edit source", Song::Edit::Kind::STRUCTURE, Song::Edit::Origin::USER, !turning_);
      edited.editSource(id, [&](SongSource & source) {
        tracknodes::ParamBag bag;
        source.storeParameters(bag);
        for (auto & [name, text] : change) bag.set(name, text);
        source.loadParameters(bag);
      });
    }));
    keep.push_back(unit.panel->turn_began.connect([this, &unit] { beginTurn(unit, "edit " + unit.title.name()); }));
    keep.push_back(unit.panel->turn_ended.connect([this] { endTurn(); }));
    keep.push_back(unit.panel->menu_requested.connect([this](cellui::Widget * control, int row, int col) { controlMenu(control, row, col); }));
    for (auto child : unit.panel->children()) watchFocus(keep, *child);
  }
}

void EffectsRack::feedTitle(Unit & unit) {
  auto & song = getController().getSong();
  auto & place = unit.model.place;
  RackTitle::Look look;
  std::string description;
  auto node = inTree(unit) ? nodeAt(unit.node) : nullptr;
  auto listed = [](const std::vector<std::string> & names) {
    std::string out;
    for (auto & name : names) out += (out.empty() ? "" : ", ") + name;
    return out;
  };
  auto tracks = [&] {
    std::vector<std::string> names;
    for (int id : effectedit::tracksIn(song, unit.node)) names.push_back(trackName(id));
    return names;
  };
  look.folds = folds(unit.model.kind);
  look.folded = look.folds && isFolded(unit);
  switch (unit.model.kind) {
    case Kind::TRACK:
      look.name = trackName(unit.node);
      look.heading = look.folds = true;
      look.folded = isBranchFolded(unit.node);
      look.selected = unit.node == song.getCurrentTrackId();
      break;
    case Kind::JOIN: {
      if (!node) break;
      const auto type = node->getType();
      look.name = type == TrackType::GROUP ? branchName(*node) : (type == TrackType::MASTER ? "Mix" : effectedit::name(song, place) + " input");
      look.bare = look.folds = true;
      std::vector<std::string> hidden;
      for (auto & child : node->getChildren())
        if (isHidden(*child)) hidden.push_back(branchName(*child));
      look.folded = !hidden.empty();
      look.note = look.folded ? "+ " + listed(hidden) : counted(static_cast<int>(tracks().size()), "track");
      description = "Sums " + listed(tracks());
      break;
    }
    case Kind::MASTER: {
      look.name = "Master";
      look.offers = look.link = true;
      std::vector<std::string> returns;
      for (int slot : {0, 1})
        if (!effectedit::element(song, EffectPlace::bus(slot)).empty()) returns.push_back(std::string(slotName(slot)) + " " + effectedit::name(song, EffectPlace::bus(slot)));
      if (!returns.empty()) look.note = "+ returns of " + listed(returns);
      break;
    }
    case Kind::BUS:
      look.name = "Send Bus";
      look.heading = look.folds = true;
      look.folded = isBranchFolded(unit.node);
      break;
    case Kind::SOURCES:
      look.name = "Sources";
      look.heading = true;
      look.folds = !song.getSources().empty();
      look.folded = look.folds && isBranchFolded(unit.node);
      break;
    case Kind::EMPTY_SLOT:
      look.name = std::string(slotName(place.bus_slot)) + "  Add effect";
      look.offers = look.bare = look.off = true;
      break;
    case Kind::ADD:
      look.name = "Add effect";
      look.offers = look.bare = look.off = true;
      break;
    case Kind::ADD_SOURCE:
      look.name = "Add LFO";
      look.offers = look.bare = look.off = true;
      break;
    case Kind::SOURCE: {
      const auto source = findSource(song, unit.model.source);
      if (!source) break;
      look.name = source->name();
      look.note = counted(song.countRoutings(source->id()), "routing");
      break;
    }
    case Kind::INSTRUMENT: {
      auto track = song.getMasterTrack().getChildByInternalId(place.track_id);
      auto played = dynamic_cast<const InstrumentTrack *>(track);
      const auto & pool = song.getInstrumentPool().getInstruments();
      if (played && played->getInstrumentId() >= 0 && played->getInstrumentId() < static_cast<int>(pool.size()))
        look.name = pool[static_cast<size_t>(played->getInstrumentId())]->getDisplayName();
      if (look.name.empty()) look.name = track && track->getType() == TrackType::PERCUSSION_CONTROL ? "Drums" : track && track->getType() == TrackType::SAMPLE ? "Audio"
                                                                                                                                                               : "Instrument";
      if (played)
        for (int id : song.getPlayableTrackIds()) {
          auto other = dynamic_cast<const InstrumentTrack *>(song.getMasterTrack().getChildByInternalId(id));
          if (other && other != played && other->getInstrumentId() == played->getInstrumentId()) look.note += (look.note.empty() ? "shared with " : ", ") + trackName(id);
        }
      break;
    }
    case Kind::EFFECT: {
      look.name = effectedit::name(song, place);
      if (place.isBus()) look.name = std::string(slotName(place.bus_slot)) + "  " + look.name;
      look.offers = look.power = true;
      const bool on = effectedit::isEnabled(song, place);
      look.off = !on;
      unit.power->setOn(on);
      if (place.bus_slot == 1) look.note = "feeds A";
      if (const auto names = node ? tracks() : std::vector<std::string>(); names.size() > 1) description = "Processes " + listed(names);
      break;
    }
  }
  if (look.name != unit.title.name()) unit.arrange = arrange_ = true;
  unit.title.setLook(std::move(look));
  unit.title.setDescription(std::move(description));
}

// The song's values into a unit's controls.
void EffectsRack::feed(Unit & unit) {
  auto & song = getController().getSong();
  auto & place = unit.model.place;
  unit.stale = false;
  if (unit.model.kind == Kind::SOURCE) {
    const auto source = findSource(song, unit.model.source);
    if (!source || !unit.panel) return;
    if (auto fresh = makeSource(source->element())) unit.panel->show(sourceValues(*source), sourceValues(*fresh));
  }
  if (unit.model.kind != Kind::EFFECT) return;
  const auto values = effectedit::values(song, place);
  auto preset = values.find("preset");
  const auto chosen = preset == values.end() ? std::string() : preset->second;
  if (unit.defaults_of != chosen) {
    unit.defaults = defaultEffectValues(unit.model.element, chosen);
    unit.defaults_of = chosen;
  }
  if (unit.preset) {
    auto & choices = findEffectParameter(unit.model.element, "preset")->choices;
    const bool differs = differsFromPreset(unit.model.element, values, unit.defaults);
    std::vector<std::string> labels;
    std::string mark;
    for (auto & choice : choices) {
      labels.push_back(choice.second);
      if (differs && choice.first == chosen) mark = labels.back() += " *";
    }
    if (mark != unit.preset_mark) {
      unit.preset_mark = mark;
      unit.preset->setOptions(std::move(labels));
    }
    int index = -1;
    for (size_t i = 0; i < choices.size(); i++)
      if (choices[i].first == chosen) index = static_cast<int>(i);
    unit.preset->setSelected(index);
  }
  if (unit.level && !unit.level->turning()) {
    const auto sends = song.getMasterTrack().getSends();
    unit.level->setValue(place.bus_slot == 0 ? sends.a : sends.b);
  }
  if (unit.panel) unit.panel->show(values, unit.defaults);
}

// --- What is folded

std::string EffectsRack::keyOf(const Model & model) {
  if (model.kind == Kind::SOURCE) return "source " + model.source;
  if (model.place.isBus()) return "bus " + std::to_string(model.place.bus_slot);
  return (model.kind == Kind::INSTRUMENT ? "instrument " : "effect ") + std::to_string(model.place.track_id);
}

bool EffectsRack::isFolded(const Unit & unit) const {
  const auto found = fold_.find(keyOf(unit.model));
  if (!folds(unit.model.kind) || found == fold_.end()) return false;
  return found->second == Fold::FOLDED || (found->second == Fold::AUTO && !following_);
}

bool EffectsRack::isHidden(const Track & branch) const { return following_ ? !path_.contains(branch.getInternalId()) : hidden_.contains(branch.getInternalId()); }

void EffectsRack::setFolded(Unit & unit, bool folded) {
  if (!folds(unit.model.kind)) return;
  fold_[keyOf(unit.model)] = folded ? Fold::FOLDED : Fold::OPEN;
  foldingChanged();
}

std::vector<EffectsRack::Unit *> EffectsRack::devicesBeside(int node) const {
  std::set<int> nodes = {node};
  const auto path = pathTo(node);
  if (!path.empty()) {
    for (auto at = path.back(); !joinsAt(*at) && at->getChildren().size() == 1; at = at->getChildren()[0].get()) nodes.insert(at->getChildren()[0]->getInternalId());
    for (size_t i = path.size() - 1; i > 0 && !joinsAt(*path[i - 1]); i--) nodes.insert(path[i - 1]->getInternalId());
  }
  std::vector<Unit *> out;
  for (auto & unit : units_)
    if (nodes.contains(unit->node) && folds(unit->model.kind)) out.push_back(unit.get());
  return out;
}

bool EffectsRack::isBranchFolded(int node) const {
  const auto devices = devicesBeside(node);
  return !devices.empty() && std::all_of(devices.begin(), devices.end(), [this](auto unit) { return isFolded(*unit); });
}

void EffectsRack::setBranchFolded(int node, bool folded) {
  for (auto unit : devicesBeside(node)) fold_[keyOf(unit->model)] = folded ? Fold::FOLDED : Fold::OPEN;
  foldingChanged();
}

void EffectsRack::setUpstreamFolded(int node, bool folded) {
  auto at = nodeAt(node);
  if (!at) return;
  if (!folded) following_ = false; // which would go on hiding them
  for (auto & child : at->getChildren()) {
    if (folded)
      hidden_.insert(child->getInternalId());
    else
      hidden_.erase(child->getInternalId());
  }
  foldingChanged();
}

void EffectsRack::foldAt(Unit & unit, bool folded) {
  switch (unit.model.kind) {
    case Kind::TRACK:
    case Kind::BUS:
    case Kind::SOURCES:
      return setBranchFolded(unit.node, folded);
    case Kind::JOIN:
      return setUpstreamFolded(unit.node, folded);
    default:
      return setFolded(unit, folded);
  }
}

void EffectsRack::revealPath(int node) {
  for (auto at : pathTo(node)) {
    const int id = at->getInternalId();
    hidden_.erase(id);
    for (auto & unit : units_)
      if (unit->node == id && folds(unit->model.kind))
        if (auto & fold = fold_[keyOf(unit->model)]; fold == Fold::AUTO) fold = Fold::OPEN;
  }
  foldingChanged();
}

void EffectsRack::focusPath() {
  const auto path = pathTo(song().getCurrentTrackId());
  for (size_t i = 0; i < path.size(); i++) {
    if (i > 0 && joinsAt(*path[i - 1]))
      for (auto & child : path[i - 1]->getChildren()) hidden_.insert(child->getInternalId());
    hidden_.erase(path[i]->getInternalId());
    for (auto & unit : units_)
      if (unit->node == path[i]->getInternalId() && folds(unit->model.kind)) fold_[keyOf(unit->model)] = Fold::OPEN;
  }
  foldingChanged();
}

void EffectsRack::foldAll(bool folded) {
  if (!folded) {
    hidden_.clear();
    following_ = false;
  }
  for (auto & unit : units_)
    if (folds(unit->model.kind)) fold_[keyOf(unit->model)] = folded ? Fold::FOLDED : Fold::OPEN;
  foldingChanged();
}

void EffectsRack::setFollowing(bool following) {
  following_ = following;
  foldingChanged();
}

void EffectsRack::foldingChanged() {
  feedTitles();
  arrange_ = reveal_ = changed_ = true;
  invalidate();
}

// --- Where they are

RackNode EffectsRack::nodeOf(int id) {
  RackNode out;
  out.id = id;
  for (auto & unit : units_) {
    if (unit->node != id) continue;
    unit->laid = true;
    out.units.push_back(unit->size);
  }
  return out;
}

RackNode EffectsRack::layoutOf(const Track & node) {
  auto out = nodeOf(node.getInternalId());
  out.joins = joinsAt(node);
  for (auto & child : node.getChildren())
    if (!out.joins || !isHidden(*child)) out.upstream.push_back(layoutOf(*child));
  return out;
}

void EffectsRack::arrange() {
  const auto [rows, cols] = viewDim();
  if (rows <= 0 || cols <= 0) return;
  arrange_ = false;
  // What is worked on stays where it is on the screen, and in view when that gets smaller.
  const auto held = selected();
  const bool holds = held && held->laid && held->in_view;
  if (std::exchange(laid_view_, viewDim()) != viewDim() && holds) reveal_ = true;
  const int held_row = holds ? held->row - view_.rows.offset() : 0, held_col = holds ? shownCol(held->segment) - view_.cols.offset() : 0;

  for (auto & unit : units_) {
    unit->laid = false;
    const bool folded = isFolded(*unit);
    if (!folded && !unit->panel) makePanel(*unit);
    if (!folded && (unit->model.kind == Kind::INSTRUMENT || unit->model.kind == Kind::EFFECT)) feedRoutes(*unit);
    if (std::exchange(unit->folded, folded) != folded || unit->arrange) arrangeUnit(*unit);
  }
  arrange_ = false; // by the routings that were made
  layout_ = RackLayout({layoutOf(song().getMasterTrack()), nodeOf(kBus), nodeOf(kSources)});
  std::map<std::pair<int, int>, const RackLayout::Unit *> places;
  for (auto & unit : layout_.units()) places[{unit.node, unit.index}] = &unit;
  std::map<int, int> count;
  std::vector<int> begins(layout_.segments().size(), 0); // the nodes the segments begin with
  for (auto & unit : units_) {
    unit->setVisible(unit->laid);
    if (!unit->laid) {
      unit->in_view = false;
      continue;
    }
    const auto place = places.at({unit->node, count[unit->node]++});
    unit->row = place->row;
    unit->segment = place->segment;
    if (auto & begin = begins[static_cast<size_t>(unit->segment)]; begin == 0) begin = unit->node;
  }
  stands_.clear();
  for (size_t i = 0; i < begins.size(); i++) {
    const auto was = stood_.find(begins[i]);
    stands_.push_back(was == stood_.end() ? layout_.segments()[i].left : was->second);
  }
  stood_.clear();
  view_.setExtent(layout_.rows(), layout_.cols(), rows, cols);

  if (holds && held->laid) {
    auto & segment = layout_.segments()[static_cast<size_t>(held->segment)];
    view_.rows.scrollTo(held->row - held_row);
    view_.cols.scrollTo(held_col == 0 ? std::clamp(view_.cols.offset(), segment.left, std::max(segment.left, segment.end - segment.cols)) : segment.left - held_col);
  }
  if (wanted_ || wanted_source_) {
    for (auto & unit : units_) {
      const bool found = wanted_source_ ? unit->model.kind == Kind::SOURCE && unit->model.source == *wanted_source_
                                        : unit->model.place == *wanted_ && (unit->model.kind == Kind::EFFECT || unit->model.kind == Kind::EMPTY_SLOT);
      if (!found) continue;
      wanted_.reset();
      wanted_source_.reset();
      // Shown, and laid out again where it was not.
      if (!unit->laid || isFolded(*unit)) {
        if (inTree(*unit)) {
          following_ = following_ && path_.contains(unit->node);
          for (auto at : pathTo(unit->node)) hidden_.erase(at->getInternalId());
        }
        setFolded(*unit, false);
      }
      focus(&unit->title);
      if (arrange_) return arrange();
      break;
    }
    wanted_.reset();
    wanted_source_.reset();
  }
  // The focus goes from a hidden branch to the bar it was folded into, and from a folded panel to its title.
  if (auto unit = selected(); unit && !unit->laid) {
    const auto path = pathTo(unit->node);
    for (size_t i = path.size(); i-- > 0;)
      if (auto bar = find(path[i]->getInternalId(), Kind::JOIN); bar && bar->laid) {
        focus(&bar->title);
        break;
      }
  } else if (unit) {
    const auto all = stops(*unit);
    if (std::find(all.begin(), all.end(), focus_) == all.end()) focus(&unit->title);
  }
  if (std::exchange(reveal_, false)) reveal();
  place(true);
}

void EffectsRack::arrangeUnit(Unit & unit) {
  unit.arrange = false;
  const auto kind = unit.model.kind;
  const bool open = !unit.folded;
  int cols = kTitleCols, high = 1;
  if (kind == Kind::JOIN || kind == Kind::MASTER) cols = kWideTitleCols;
  if (open && kind == Kind::INSTRUMENT) cols = kInstrumentCols;
  if (open && unit.panel) cols = unit.panel->format().cols + (unit.level ? kLevelCols : 0);
  if (unit.panel) {
    unit.panel->setVisible(open);
    if (open) {
      const int panel_rows = unit.panel->arrange();
      unit.panel->place(1, 0);
      if (unit.level) {
        unit.level->resize(panel_rows - 2, kLevelCols - 2);
        unit.level->place(2, cols - kLevelCols + 1);
      }
      high += panel_rows;
    }
  }
  if (unit.level) unit.level->setVisible(open && unit.panel);
  for (auto & route : unit.route_rows) {
    route->setVisible(open);
    if (!open) continue;
    route->arrange(cols);
    route->place(high, 0);
    high += RouteRow::kRows;
  }
  if (unit.add_route) {
    unit.add_route->setVisible(open);
    if (open && unit.panel) unit.add_route->place(0, cols - unit.add_route->getDim().second - 1);
    if (open && !unit.panel) unit.add_route->place(high++, 2);
  }
  unit.size = {high, cols};
  unit.resize(high, cols);
  unit.title.resize(1, cols);
  unit.title.place(0, 0);
  if (unit.power) unit.power->place(0, RackTitle::kPowerCol);
  if (unit.preset) {
    const int at = unit.title.nameEnd() + 2;
    unit.preset->setVisible(open && at + kPresetCols < cols);
    unit.preset->resize(1, kPresetCols);
    unit.preset->place(0, at);
  }
}

void EffectsRack::place(bool all) {
  const auto [rows, cols] = viewDim();
  if (rows <= 0 || cols <= 0 || arrange_) return;
  const int top = view_.rows.offset(), left = view_.cols.offset();
  body_.resize(rows, cols);
  body_.place(0, 0);
  auto & segments = layout_.segments();
  for (size_t i = 0; i < segments.size() && !turning_; i++) stands_[i] = RackLayout::stand(segments[i], left, cols, stands_[i]);
  for (auto & unit : units_) {
    if (!unit->laid) continue;
    const int row = unit->row - top, col = shownCol(unit->segment) - left;
    const bool in_view = row < rows && row + unit->size.rows > 0 && col < cols && col + unit->size.cols > 0;
    stood_[unit->node] = shownCol(unit->segment);
    if (all || in_view || unit->in_view) unit->place(row, col);
    unit->in_view = in_view;
    if (in_view && unit->stale && !unit->folded) feed(*unit);
  }
  drawWires();
  drawBar();
  changed_ = true;
  invalidate();
}

void EffectsRack::drawWires() {
  auto & styles = synthStyles();
  const int rows = body_.getDim().first, cols = body_.getDim().second;
  const int top = view_.rows.offset(), left = view_.cols.offset();
  body_.setBgColor(styles.window_bg_color);
  body_.erase();
  body_.fill();
  auto put = [&](int row, int col, const char * glyph) {
    row -= top;
    col -= left;
    if (row >= 0 && row < rows && col >= 0 && col < cols) body_.putstr(row, col, glyph);
  };
  auto down = [&](int col, int from, int to) {
    for (int row = std::max(from, top); row < std::min(to, top + rows); row++) put(row, col, glyph::kVerticalLine);
  };
  auto across = [&](int row, int from, int to) {
    for (int col = std::max(from, left); col < std::min(to, left + cols); col++) put(row, col, glyph::kHorizontalLine);
  };
  body_.setFgColor(styles.panel(PanelLook::PLAIN).quiet);
  for (int rule : layout_.rules()) down(rule, 0, std::max(layout_.rows(), top + rows));
  std::vector<int> ends(layout_.segments().size(), 0); // the last node of each
  for (auto & unit : layout_.units()) ends[static_cast<size_t>(unit.segment)] = unit.node;
  // The path of the current track lies over the other wires.
  for (const bool current : {false, true}) {
    if (current) body_.setFgColor(styles.window_accent_fg_color);
    for (auto & join : layout_.joins()) {
      const int bar = shownCol(join.segment);
      int first = bar, last = bar;
      for (int input : join.inputs) {
        first = std::min(first, shownCol(input) + 1);
        last = std::max(last, shownCol(input) + 1);
      }
      if (!current) across(join.row, first, last + 1);
      for (int input : join.inputs) {
        const int col = shownCol(input) + 1;
        if (current && !path_.contains(ends[static_cast<size_t>(input)])) continue;
        if (current) across(join.row, std::min(col, bar), std::max(col, bar) + 1);
        down(col, layout_.segments()[static_cast<size_t>(input)].bottom, join.row);
        put(join.row, col, col == first ? glyph::kJoinLeft : col == last ? glyph::kJoinRight
                                                                         : glyph::kJoin);
      }
    }
  }
}

void EffectsRack::drawBar() {
  auto & styles = synthStyles();
  const auto [rows, cols] = viewDim();
  setBgColor(styles.window_bg_color);
  for (int row = 0; row < rows; row++) putstr(row, cols, " ");
  cellui::drawScrollbar(getPlane(), 0, cols, rows, layout_.rows(), rows, view_.rows.offset(), styles.window_bg_color, styles.theme.surface_overlay, styles.window_accent_fg_color);
}

void EffectsRack::scrollBy(int rows, int cols) {
  if (turning_) return; // the control stays under the pointer
  view_.rows.scrollBy(rows);
  view_.cols.scrollBy(cols);
  place();
}

// The unit of what has the focus as far as it fits when the focus has come to it; the control itself in any case.
void EffectsRack::reveal() {
  auto unit = selected();
  if (!unit || !unit->laid || !focus_) return;
  const bool entered = std::exchange(revealed_, unit) != unit;
  const auto [rows, cols] = viewDim();
  const auto [top, left] = unit->screenPosition();
  const auto [row, col] = focus_->screenPosition();
  const auto [high, wide] = focus_->getDim();
  auto show = [](cellui::ScrollAxis & axis, int from, int size) {
    int to = axis.offset();
    if (from + size > to + axis.view()) to = from + size - axis.view();
    axis.scrollTo(std::min(to, from));
  };
  if (entered) show(view_.rows, unit->row, unit->size.rows);
  show(view_.rows, unit->row + row - top, high);
  auto & segment = layout_.segments()[static_cast<size_t>(unit->segment)];
  if (segment.cols <= cols) {
    // Anywhere in between it stands in view by itself.
    const int last = std::max(segment.left, segment.end - segment.cols);
    view_.cols.scrollTo(std::clamp(view_.cols.offset(), std::min(segment.left + segment.cols - cols, last), last));
    return;
  }
  const int at = RackLayout::stand(segment, view_.cols.offset(), cols, shownCol(unit->segment));
  if (entered) show(view_.cols, at, unit->size.cols);
  show(view_.cols, at + col - left, std::min(wide, cols));
}

// --- The focus

std::vector<cellui::Widget *> EffectsRack::stops(const Unit & unit) const {
  auto & u = const_cast<Unit &>(unit);
  std::vector<cellui::Widget *> out = {&u.title};
  if (u.folded) return out;
  if (u.power) out.push_back(u.power.get());
  if (u.preset) out.push_back(u.preset.get());
  if (u.panel)
    for (auto control : u.panel->controls()) out.push_back(control);
  if (u.level) out.push_back(u.level.get());
  for (auto & route : u.route_rows)
    for (auto control : route->controls()) out.push_back(control);
  if (u.add_route) out.push_back(u.add_route.get());
  return out;
}

void EffectsRack::watchFocus(std::vector<cellui::Connection> & keep, cellui::Widget & widget) {
  // The view moves at the next frame: a press may be what brought the focus.
  keep.push_back(widget.on<cellui::FocusIn>([this, &widget](const cellui::FocusIn &, EventContext &) {
    if (focus_ != &widget) focus(&widget, false);
    return Handled::no;
  }));
}

void EffectsRack::focus(cellui::Widget * widget, bool at_once) {
  auto & song = getController().getSong();
  // Steps on one control undo together, not with the next one's.
  if (widget != focus_) song.breakTypingRun();
  focus_ = widget;
  // The track worked on is the current one everywhere; what is of several leaves it as it is among them.
  if (auto unit = selected(); unit && inTree(*unit)) {
    const auto tracks = effectedit::tracksIn(song, unit->node);
    const int current = song.getCurrentTrackId();
    if (!tracks.empty() && std::find(tracks.begin(), tracks.end(), current) == tracks.end()) {
      song.setCurrentTrackId(tracks.front());
      seen_track_ = song.getCurrentTrackId();
      currentChanged();
    }
  }
  if (at_once && !arrange_ && !turning_) {
    reveal();
    place();
  } else {
    reveal_ = true;
  }
  changed_ = true;
  invalidate();
}

EffectsRack::Unit * EffectsRack::unitOf(const cellui::Widget * widget) const {
  for (auto at = widget; at; at = at->parent())
    for (auto & unit : units_)
      if (at == unit.get()) return unit.get();
  return nullptr;
}

EffectsRack::Unit * EffectsRack::find(int node, std::optional<Kind> kind) const {
  for (auto & unit : units_)
    if (unit->node == node && (!kind || unit->model.kind == *kind)) return unit.get();
  return nullptr;
}

void EffectsRack::goTo(int node) {
  auto unit = find(node);
  if (!unit) return;
  if (inTree(*unit) && !following_) {
    bool shown = true;
    for (auto at : pathTo(node)) shown &= hidden_.erase(at->getInternalId()) == 0;
    if (!shown) foldingChanged();
  }
  focus(&unit->title);
}

void EffectsRack::enter(const Track & branch) {
  const Track * at = &branch;
  while (!at->getChildren().empty()) {
    const Track * next = nullptr;
    for (auto & child : at->getChildren())
      if (!next && (following_ || !joinsAt(*at) || !isHidden(*child))) next = child.get();
    if (!next) break; // all of it is folded into its bar
    at = next;
  }
  goTo(at->getInternalId());
}

// The control before or after, going on into the next unit.
void EffectsRack::step(int by) {
  auto unit = selected();
  if (!unit) return;
  const auto all = stops(*unit);
  const auto at = std::find(all.begin(), all.end(), focus_) - all.begin() + by;
  if (at >= 0 && at < static_cast<std::ptrdiff_t>(all.size())) return focus(all[static_cast<size_t>(at)]);
  Unit * next = nullptr;
  bool passed = false;
  for (auto & other : units_) {
    if (other.get() == unit) {
      if (by < 0) break;
      passed = true;
    } else if (other->laid && (by < 0 || passed)) {
      next = other.get();
      if (by > 0) break;
    }
  }
  if (next) focus(by < 0 ? stops(*next).back() : &next->title);
}

// Along the signal: within the segment, then into the join or back into the branch of the current track.
void EffectsRack::stepUnit(int by) {
  auto unit = selected();
  if (!unit || arrange_) return;
  std::vector<std::vector<Unit *>> segments(layout_.segments().size());
  for (auto & other : units_)
    if (other->laid) segments[static_cast<size_t>(other->segment)].push_back(other.get());
  auto & beside = segments[static_cast<size_t>(unit->segment)];
  const auto at = std::find(beside.begin(), beside.end(), unit) - beside.begin() + by;
  if (at >= 0 && at < static_cast<std::ptrdiff_t>(beside.size())) return focus(&beside[static_cast<size_t>(at)]->title);
  if (by > 0) {
    if (auto join = layout_.joinAfter(unit->segment)) focus(&segments[static_cast<size_t>(join->segment)].front()->title);
    return;
  }
  Unit * into = nullptr;
  for (auto & join : layout_.joins()) {
    if (join.segment != unit->segment) continue;
    for (int input : join.inputs) {
      auto last = segments[static_cast<size_t>(input)].back();
      if (!into || processes(*last, song().getCurrentTrackId())) into = last;
    }
  }
  if (into) focus(&into->title);
}

void EffectsRack::stepBranch(int by) {
  auto unit = selected();
  if (!unit) return;
  if (unit->node == kSources) return by < 0 ? goTo(kBus) : void();
  if (unit->node == kBus) return goTo(by > 0 ? kSources : song().getCurrentTrackId());
  const auto path = pathTo(unit->node);
  for (size_t i = path.size(); i-- > 1;) {
    if (!joinsAt(*path[i - 1])) continue;
    std::vector<const Track *> branches;
    for (auto & child : path[i - 1]->getChildren())
      if (following_ || !isHidden(*child)) branches.push_back(child.get());
    const auto at = std::find(branches.begin(), branches.end(), path[i]) - branches.begin() + by;
    if (at >= 0 && at < static_cast<std::ptrdiff_t>(branches.size())) return enter(*branches[static_cast<size_t>(at)]);
  }
  if (by > 0) goTo(kBus);
}

bool EffectsRack::navigate(const cellui::KeyDown & e) {
  if (isReaderActive() || e.mods.ctrl || e.mods.alt || e.mods.meta || e.mods.shift) return false;
  switch (e.key) {
    case Key::Left:
      step(-1);
      return true;
    case Key::Right:
      step(1);
      return true;
    case Key::PageUp:
    case Key::PageDown:
      stepUnit(e.key == Key::PageUp ? -1 : 1);
      return true;
    default:
      return false;
  }
}

// A note key plays the current track, to hear what is being turned; nothing is written.
bool EffectsRack::playKey(const cellui::KeyDown & e) {
  if (e.mods.ctrl || e.mods.alt || e.mods.meta) return false;
  auto & controller = getController();
  if (cellui::isShiftKey(e.key)) return !e.repeat && controller.chordPlayer().raise();
  auto & song = controller.getSong();
  const int key = e.mods.shift && e.base_key > 0 ? e.base_key : e.key;
  const bool root = isRootKey(key, song.getScale());
  const auto route = routeKey(song.getCurrentTrackId(), root, controller.getGlobalOctave());
  auto track = song.getMasterTrack().getChildByInternalId(route.track_id);
  if (!track || track->getType() == TrackType::SAMPLE) return false;
  const auto tuning = song.getTuningForTrack(*track);
  int note = -1;
  std::optional<std::size_t> ratio;
  if (auto found = keyToNote(key, tuning, song.getScale(), song.getKey(), route.octave)) {
    note = found->value;
    ratio = found->gamut_index;
  } else if (auto named = keyToMidiNote(key, tuning, song.getScale()); !named.empty()) {
    note = Note(named, tuning, 0x28, 0, route.octave).getValue();
  }
  if (note < 0 || Note::belowOctaveZero(tuning, note)) return false;
  if (!e.repeat) controller.chordPlayer().press(key, route.track_id, 0, note, ratio, e.release_reported, root, e.mods.shift);
  return true;
}

// --- What is done to a unit

void EffectsRack::showEffect(const EffectPlace & place) {
  sync();
  seen_track_ = song().getCurrentTrackId();
  currentChanged();
  wanted_ = place;
  arrange_ = true;
  invalidate();
}

void EffectsRack::edit(Unit & unit, const RackPanel::Change & change) { effectedit::setValues(getController().getSong(), unit.model.place, change, !turning_); }

void EffectsRack::put(Unit & unit, const EffectCopy & effect) {
  afterPut(unit.model.kind == Kind::ADD ? addAfter(unit, effect) : effectedit::replace(getController().getSong(), unit.model.place, effect));
}

EffectPlace EffectsRack::addAfter(const Unit & unit, const EffectCopy & effect) {
  auto & song = getController().getSong();
  auto node = nodeAt(unit.node);
  if (!node) return {};
  // What is joined goes into the effect the join is of: the new one is between them.
  const bool inside = unit.model.kind == Kind::JOIN && node->getType() == TrackType::EFFECT;
  return inside ? effectedit::addInside(song, unit.node, effect) : effectedit::add(song, unit.node, effect);
}

void EffectsRack::afterPut(const EffectPlace & place) {
  if (!place.isBus() && place.track_id == 0) return;
  wanted_ = place;
  seen_version_.reset();
  invalidate();
}

void EffectsRack::offerEffects(Unit & unit, int row, int col) {
  if (unit.model.kind == Kind::ADD_SOURCE) return addSource();
  if (unit.model.kind == Kind::MASTER) return goTo(kBus);
  if (unit.model.kind == Kind::ADD) return offerNew(unit, row, col);
  if (unit.model.kind != Kind::EFFECT && unit.model.kind != Kind::EMPTY_SLOT) return;
  auto alive = unit.life();
  const auto offered = effectedit::available(unit.model.place.isBus());
  std::vector<std::string> names;
  int current = -1;
  for (auto & [name, effect] : offered) {
    if (effect.element == unit.model.element) current = static_cast<int>(names.size());
    names.push_back(name);
  }
  const int chosen = uiContext()->chooseFromMenu(names, current, row, col);
  if (chosen < 0 || chosen == current || alive.expired()) return;
  put(unit, offered[static_cast<size_t>(chosen)].second);
}

void EffectsRack::offerNew(Unit & unit, int row, int col) {
  if (unit.model.kind == Kind::EMPTY_SLOT) return offerEffects(unit, row, col);
  auto alive = unit.life();
  const auto offered = effectedit::available(false);
  std::vector<std::string> names;
  for (auto & [name, effect] : offered) names.push_back(name);
  const int chosen = uiContext()->chooseFromMenu(names, -1, row, col);
  if (chosen >= 0 && !alive.expired()) afterPut(addAfter(unit, offered[static_cast<size_t>(chosen)].second));
}

void EffectsRack::choosePreset(Unit & unit, int row, int col) {
  const auto place = unit.model.place;
  auto presets = findEffectParameter(unit.model.element, "preset");
  std::vector<std::string> names;
  for (auto & choice : presets->choices) names.push_back(choice.second);
  const int chosen = uiContext()->chooseFromMenu(names, unit.preset->selected(), row, col);
  if (chosen >= 0) effectedit::choosePreset(getController().getSong(), place, presets->choices[static_cast<size_t>(chosen)].first);
}

void EffectsRack::beginTurn(const Unit & unit, const std::string & label) {
  turning_ = &unit;
  getController().beginEffectGesture(label);
}

void EffectsRack::endTurn() {
  turning_ = nullptr;
  getController().endEffectGesture();
}

void EffectsRack::removeUnit(Unit & unit) {
  if (unit.model.kind == Kind::EFFECT) effectedit::remove(getController().getSong(), unit.model.place);
  if (unit.model.kind == Kind::SOURCE) {
    const auto name = sourceName(unit.model.source);
    const int gone = getController().getSong().removeSource(unit.model.source);
    if (gone >= 0) getController().log("Removed " + name + (gone ? " and its " + counted(gone, "routing") : ""));
  }
}

void EffectsRack::addSource() {
  wanted_source_ = getController().getSong().addSource("lfo");
  seen_version_.reset();
  invalidate();
}

// --- Routings

void EffectsRack::showRoutings(int track_id) {
  sync();
  seen_track_ = song().getCurrentTrackId();
  currentChanged();
  if (track_id < 0) return goTo(kSources);
  const auto playable = song().getPlayableTrackIds();
  if (!isTrack(track_id) && !playable.empty()) track_id = playable.front();
  if (!find(track_id)) return;
  revealPath(track_id);
  goTo(track_id);
  for (auto unit : devicesBeside(track_id)) {
    if (routesOf(*unit).empty()) continue;
    setFolded(*unit, false);
    return focus(&unit->title);
  }
  if (auto instrument = find(track_id, Kind::INSTRUMENT)) focus(&instrument->title);
}

int EffectsRack::trackOf(const Unit & unit) const {
  if (unit.model.kind == Kind::INSTRUMENT) return unit.model.place.track_id;
  if (unit.model.kind != Kind::EFFECT || unit.model.place.isBus()) return -1;
  auto effect = song().getMasterTrack().getChildByInternalId(unit.model.place.track_id);
  auto track = effect ? soleTrackUnder(*effect) : nullptr;
  return track ? track->getInternalId() : -1;
}

int EffectsRack::tracksUsingInstrumentOf(int track_id) const {
  auto & song = getController().getSong();
  auto track = dynamic_cast<const InstrumentTrack *>(song.getMasterTrack().getChildByInternalId(track_id));
  if (!track) return 0;
  int count = 0;
  for (int id : song.getPlayableTrackIds()) {
    auto other = dynamic_cast<const InstrumentTrack *>(song.getMasterTrack().getChildByInternalId(id));
    if (other && other->getInstrumentId() == track->getInstrumentId()) count++;
  }
  return count;
}

std::vector<RoutingTarget> EffectsRack::targetsOf(const Unit & unit) const {
  auto & song = getController().getSong();
  std::vector<RoutingTarget> out;
  const int track_id = trackOf(unit);
  if (track_id < 0) return out;
  const bool instrument = unit.model.kind == Kind::INSTRUMENT;
  const auto effect = instrument ? nullptr : song.getMasterTrack().getChildByInternalId(unit.model.place.track_id);
  for (auto & target : routingTargets(song.getMasterTrack(), track_id, song.getInstrumentPool()))
    if (instrument ? !target.around_track : target.around_track && target.nodes.front() == effect) out.push_back(target);
  return out;
}

// The instrument's unit holds what is in the instrument, and what has lost its
// target; an effect's holds what moves that effect around the track.
std::vector<EffectsRack::Route> EffectsRack::routesOf(const Unit & unit) const {
  auto & song = getController().getSong();
  std::vector<Route> out;
  const int track_id = trackOf(unit);
  if (track_id < 0) return out;
  auto track = dynamic_cast<const InstrumentTrack *>(song.getMasterTrack().getChildByInternalId(track_id));
  if (!track) return out;
  const auto targets = routingTargets(song.getMasterTrack(), track_id, song.getInstrumentPool());
  const bool instrument = unit.model.kind == Kind::INSTRUMENT;
  const auto effect = instrument ? nullptr : song.getMasterTrack().getChildByInternalId(unit.model.place.track_id);
  auto take = [&](int owner, const std::vector<Routing> & routings, bool shared) {
    for (size_t i = 0; i < routings.size(); i++) {
      const auto target = findTarget(targets, routings[i]);
      const bool around = !shared && target && target->around_track;
      if (instrument ? !around : around && target->nodes.front() == effect) out.push_back({owner, i, routings[i], shared});
    }
  };
  if (auto pooled = song.getInstrumentPool().getByIndex(track->getInstrumentId())) take(pooled->getInternalId(), song.getRoutings(pooled->getInternalId()), true);
  take(track_id, song.getRoutings(track_id), false);
  return out;
}

void EffectsRack::feedRoutes(Unit & unit) {
  auto & song = getController().getSong();
  const int track_id = trackOf(unit);
  auto routes = routesOf(unit);
  const bool offers = !targetsOf(unit).empty();
  std::vector<std::string> sources, names;
  for (auto & source : song.getSources()) {
    sources.push_back(source.id());
    names.push_back(source.name());
  }
  sources.emplace_back(kAftertouchSource);
  names.push_back(sourceName(kAftertouchSource));
  // A source that is not in the list is still shown by its name.
  for (auto & route : routes)
    if (std::find(sources.begin(), sources.end(), route.routing.source) == sources.end()) {
      sources.push_back(route.routing.source);
      names.push_back(sourceName(route.routing.source) + " (missing)");
    }
  auto same = [](const Route & a, const Route & b) { return a.owner == b.owner && a.index == b.index && a.routing.target == b.routing.target; };
  const bool keep = sources == unit.route_sources && routes.size() == unit.routes.size() && std::equal(routes.begin(), routes.end(), unit.routes.begin(), same) && offers == static_cast<bool>(unit.add_route);
  unit.routes = std::move(routes);
  if (!keep) {
    unit.route_connections.clear();
    auto drop = [this, &unit](std::unique_ptr<cellui::Widget> widget) {
      if (auto row = dynamic_cast<RouteRow *>(widget.get())) {
        const auto controls = row->controls();
        if (std::find(controls.begin(), controls.end(), focus_) != controls.end()) focus_ = &unit.title;
      } else if (widget.get() == focus_) {
        focus_ = &unit.title;
      }
      widget->setVisible(false);
      widget->detach();
      gone_widgets_.push_back(std::move(widget));
    };
    for (auto & row : unit.route_rows) drop(std::move(row));
    unit.route_rows.clear();
    if (unit.add_route) drop(std::move(unit.add_route));
    unit.route_sources = sources;
    for (size_t at = 0; at < unit.routes.size(); at++) {
      unit.route_rows.push_back(std::make_unique<RouteRow>(cellui::ChildOf(unit), names, offsetOf(unit.routes[at].routing.target)));
      makeRouteRow(unit, at);
    }
    if (offers) {
      unit.add_route = std::make_unique<cellui::Button>(cellui::ChildOf(unit), "Add routing");
      auto & button = *unit.add_route;
      unit.route_connections.push_back(button.clicked.connect([this, &unit, &button] {
        const auto [row, col] = button.screenPosition();
        offerRoutes(unit, row, col);
      }));
      unit.route_connections.push_back(button.on<cellui::FocusIn>([this, &button](const cellui::FocusIn &, EventContext &) {
        if (focus_ != &button) focus(&button);
        return Handled::no;
      }));
    }
    unit.arrange = arrange_ = changed_ = true;
  }
  for (size_t at = 0; at < unit.routes.size(); at++) {
    auto & route = unit.routes[at];
    auto & row = *unit.route_rows[at];
    std::string note = route.shared ? "instrument, on " + counted(tracksUsingInstrumentOf(track_id), "track") : "this track";
    if (auto obstacle = routingtext::obstacle(song, track_id, route.routing); !obstacle.empty()) note += "; " + obstacle;
    row.restyle(unit.skin, synthStyles().panel(PanelLook::PLAIN).quiet);
    row.setText(routingtext::targetName(route.routing), note);
    const auto chosen = std::find(unit.route_sources.begin(), unit.route_sources.end(), route.routing.source);
    row.show(static_cast<int>(chosen - unit.route_sources.begin()), route.routing);
  }
}

void EffectsRack::makeRouteRow(Unit & unit, size_t at) {
  auto & row = *unit.route_rows[at];
  auto & keep = unit.route_connections;
  keep.push_back(row.source.changed.connect([this, &unit, &row, at] {
    const auto chosen = static_cast<size_t>(row.source.selected());
    if (chosen < unit.route_sources.size()) changeRoute(unit, at, [&](Routing & routing) { routing.source = unit.route_sources[chosen]; });
  }));
  keep.push_back(row.depth.changed.connect([this, &unit, at](float value) { changeRoute(unit, at, [value](Routing & routing) { routing.depth = value; }); }));
  keep.push_back(row.depth.turn_began.connect([this, &unit] { beginTurn(unit, "edit routing"); }));
  keep.push_back(row.depth.turn_ended.connect([this] { endTurn(); }));
  keep.push_back(row.depth.menu_requested.connect([this, &row](int screen_row, int col) { controlMenu(&row.depth, screen_row, col); }));
  keep.push_back(row.sides.changed.connect([this, &unit, at](int chosen) { changeRoute(unit, at, [chosen](Routing & routing) { routing.two_sided = chosen == 1; }); }));
  keep.push_back(row.remove.clicked.connect([this, &unit, at] { removeRoute(unit, at); }));
  for (auto control : row.controls())
    keep.push_back(control->on<cellui::FocusIn>([this, control](const cellui::FocusIn &, EventContext &) {
      if (focus_ != control) focus(control);
      return Handled::no;
    }));
}

void EffectsRack::changeRoute(Unit & unit, size_t at, const std::function<void(Routing &)> & change) {
  if (at >= unit.routes.size()) return;
  auto & song = getController().getSong();
  auto & route = unit.routes[at];
  auto routings = song.getRoutings(route.owner);
  if (route.index >= routings.size()) return;
  change(routings[route.index]);
  Song::Edit scope(song, "edit routing", Song::Edit::Kind::STRUCTURE, Song::Edit::Origin::USER, !turning_);
  song.setRoutings(route.owner, routings);
}

void EffectsRack::removeRoute(Unit & unit, size_t at) {
  if (at >= unit.routes.size()) return;
  auto & song = getController().getSong();
  auto & route = unit.routes[at];
  auto routings = song.getRoutings(route.owner);
  if (route.index >= routings.size()) return;
  routings.erase(routings.begin() + static_cast<std::ptrdiff_t>(route.index));
  song.setRoutings(route.owner, routings);
}

// Each source to each parameter of the unit: on this track first, then, for what
// is in the instrument, in the instrument.
void EffectsRack::offerRoutes(Unit & unit, int row, int col) {
  auto & song = getController().getSong();
  const int track_id = trackOf(unit);
  auto track = dynamic_cast<const InstrumentTrack *>(song.getMasterTrack().getChildByInternalId(track_id));
  if (!track) return;
  const auto pooled = song.getInstrumentPool().getByIndex(track->getInstrumentId());
  struct Offer {
    int owner;
    std::string source; // empty for a new one
    std::string target;
    bool around_track;
  };
  std::vector<Offer> offers;
  std::vector<std::string> names;
  const auto targets = targetsOf(unit);
  for (const bool shared : {false, true}) {
    if (shared && (!pooled || unit.model.kind != Kind::INSTRUMENT)) break;
    const int owner = shared ? pooled->getInternalId() : track_id;
    const std::string where = shared ? " (in the instrument, on " + counted(tracksUsingInstrumentOf(track_id), "track") + ")" : "";
    for (auto & target : targets) {
      std::vector<std::pair<std::string, std::string>> sources;
      for (auto & source : song.getSources()) sources.emplace_back(source.id(), source.name());
      sources.emplace_back("", "New LFO");
      if (!target.around_track) sources.emplace_back(kAftertouchSource, sourceName(kAftertouchSource));
      for (auto & [id, name] : sources) {
        offers.push_back({owner, id, target.parameter->name, target.around_track});
        names.push_back(name + " " + glyph::kRoutedTo + " " + target.parameter->label + where);
      }
    }
  }
  auto alive = unit.life();
  const int chosen = uiContext()->chooseFromMenu(names, -1, row, col);
  if (chosen < 0 || alive.expired()) return;
  auto offer = offers[static_cast<size_t>(chosen)];
  Song::Edit scope(song, "add routing");
  if (offer.source.empty()) offer.source = song.addSource("lfo");
  auto routings = song.getRoutings(offer.owner);
  // A vibrato swings both ways; the others go down from the value.
  const auto offset = offsetOf(offer.target);
  const bool swings = offset == ParameterDescriptor::Offset::CENTS;
  float depth = swings ? 20.0f : offset == ParameterDescriptor::Offset::DECIBELS ? -6.0f : -2.0f;
  bool two_sided = swings;
  // Pressure starts from nothing and adds: up, and from one side.
  if (offer.source == kAftertouchSource) {
    depth = swings ? 100.0f : std::fabs(depth);
    two_sided = false;
  }
  routings.push_back({offer.source, offer.target, offer.around_track, depth, two_sided});
  song.setRoutings(offer.owner, routings);
}

void EffectsRack::moveUnit(bool outward) {
  auto unit = selected();
  if (!unit || unit->model.kind != Kind::EFFECT) return;
  auto & song = getController().getSong();
  const auto place = unit->model.place;
  if (!effectedit::canMove(song, place, outward)) return getController().log("The effect cannot go further here");
  if (effectedit::move(song, place, outward)) afterPut(place.isBus() ? EffectPlace::bus(outward ? 1 : 0) : place);
}

// The unit an effect dragged to a row would take the place of.
EffectsRack::Unit * EffectsRack::dropTarget(const Unit & unit, int screen_row) const {
  if (screen_row < 0 || unit.model.kind != Kind::EFFECT) return nullptr;
  const int row = screen_row - body_.screenPosition().first + view_.rows.offset();
  for (auto & other : units_) {
    if (!other->laid || other->segment != unit.segment || row < other->row || row >= other->row + other->size.rows) continue;
    const bool takes = other->model.kind == Kind::EFFECT || (other->model.kind == Kind::EMPTY_SLOT && unit.model.place.isBus());
    return takes && other.get() != &unit ? other.get() : nullptr;
  }
  return nullptr;
}

void EffectsRack::dragUnit(Unit & unit, int screen_row, bool drop) {
  auto target = dropTarget(unit, screen_row);
  for (auto & other : units_) {
    auto look = other->title.look();
    look.target = !drop && other.get() == target;
    other->title.setLook(std::move(look));
  }
  changed_ = true;
  if (!drop || !target) return;
  // Counted in effects: they are one below another in the segment.
  auto placeOf = [&](const Unit & wanted) {
    int at = 0;
    for (auto & other : units_) {
      if (other.get() == &wanted) break;
      at += other->laid && other->segment == wanted.segment && (other->model.kind == Kind::EFFECT || other->model.kind == Kind::EMPTY_SLOT);
    }
    return at;
  };
  auto & song = getController().getSong();
  auto place = unit.model.place;
  const int steps = placeOf(*target) - placeOf(unit);
  Song::Edit edit(song, "move effect");
  for (int i = 0; i < std::abs(steps); i++) {
    if (!effectedit::move(song, place, steps > 0)) break;
    if (place.isBus()) place = EffectPlace::bus(steps > 0 ? 1 : 0);
  }
  afterPut(place);
}

void EffectsRack::unitMenu(Unit & unit, int row, int col) {
  using Item = ContextMenuItem;
  std::vector<Item> items;
  const bool folded = unit.title.look().folded;
  auto addLines = [&] {
    items.push_back(Item::line());
    items.push_back(Item::named("Add Effect...", "add-effect"));
    items.push_back(Item::named("Paste", "yank"));
    items.back().enabled = killed_.has_value();
  };
  switch (unit.model.kind) {
    case Kind::EFFECT: {
      auto & song = getController().getSong();
      items = {Item::named(effectedit::isEnabled(song, unit.model.place) ? "Turn Off" : "Turn On", "toggle-effect"), Item::named("Switch To...", "switch-effect"), Item::line(),
               Item::named("Cut", "kill-region"), Item::named("Copy", "kill-ring-save"), Item::named("Paste", "yank"), Item::line(),
               Item::named("Move Up", "move-effect-up"), Item::named("Move Down", "move-effect-down"), Item::line(), Item::named("Remove", "remove-effect")};
      items[5].enabled = killed_.has_value();
      items[7].enabled = effectedit::canMove(song, unit.model.place, false);
      items[8].enabled = effectedit::canMove(song, unit.model.place, true);
      if (inTree(unit)) items.insert(items.begin() + 2, Item::named("Add Effect After...", "add-effect"));
      items.push_back(Item::line());
      items.push_back(folded ? Item::named("Open", "open-in-rack") : Item::named("Fold", "fold-in-rack"));
      break;
    }
    case Kind::SOURCE:
      items = {Item::named("Remove", "remove-effect"), Item::line(), folded ? Item::named("Open", "open-in-rack") : Item::named("Fold", "fold-in-rack")};
      break;
    case Kind::JOIN: {
      items.push_back(folded ? Item::named("Show All Branches", "open-in-rack") : Item::named("Hide Branches", "fold-in-rack"));
      const int node = unit.node;
      auto devices = [this, node](bool fold) {
        return [this, node, fold] {
          for (auto & other : units_)
            if (folds(other->model.kind) && other->node != node && inTree(*other) && nodeAt(node) && nodeAt(node)->getChildByInternalId(other->node)) fold_[keyOf(other->model)] = fold ? Fold::FOLDED : Fold::OPEN;
          foldingChanged();
        };
      };
      items.push_back({"Fold Devices Above", devices(true)});
      items.push_back({"Open Devices Above", devices(false)});
      items.push_back(Item::line());
      if (auto at = nodeAt(node))
        for (auto & child : at->getChildren())
          items.push_back({"Go to " + branchName(*child), [this, id = child->getInternalId()] {
                             if (!nodeAt(id)) return;
                             hidden_.erase(id);
                             foldingChanged();
                             enter(*nodeAt(id));
                           }});
      addLines();
      break;
    }
    case Kind::TRACK:
    case Kind::INSTRUMENT:
      items = {folded ? Item::named("Open", "open-in-rack") : Item::named("Fold", "fold-in-rack"), Item::line(), Item::named("Show This Path Only", "focus-rack-path"),
               Item::named(following_ ? "Stop Following the Track" : "Follow the Current Track", "toggle-rack-follow")};
      addLines();
      break;
    case Kind::MASTER:
      items = {{"Go to the Send Bus", [this] { goTo(kBus); }}, Item::line(), Item::named("Open All", "open-rack"), Item::named("Fold All", "fold-rack")};
      addLines();
      break;
    case Kind::BUS:
    case Kind::SOURCES:
      items = {folded ? Item::named("Open", "open-in-rack") : Item::named("Fold", "fold-in-rack"), Item::line(), Item::named(unit.model.kind == Kind::BUS ? "Add Effect..." : "Add LFO", "add-effect")};
      break;
    case Kind::ADD:
    case Kind::EMPTY_SLOT:
      items = {Item::named("Add Effect...", "add-effect"), Item::named("Paste", "yank")};
      items[1].enabled = killed_.has_value();
      break;
    case Kind::ADD_SOURCE:
      return;
  }
  focus(&unit.title, false);
  postToRoot(OpenContextMenu{std::move(items), row, col});
}

void EffectsRack::controlMenu(cellui::Widget * widget, int row, int col) {
  auto control = dynamic_cast<cellui::ValueControl *>(widget);
  if (!control) return;
  focus(widget);
  std::weak_ptr<void> alive = control->life();
  auto with = [alive, control](void (cellui::ValueControl::*act)()) {
    return [alive, control, act] {
      if (!alive.expired()) (control->*act)();
    };
  };
  postToRoot(OpenContextMenu{{{"Type Value...", with(&cellui::ValueControl::startEntry)}, {"Default", with(&cellui::ValueControl::reset)}}, row, col});
}
