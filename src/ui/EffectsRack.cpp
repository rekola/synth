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
using cellui::Knob;
using cellui::Phase;
using cellui::ValueScale;

namespace {

constexpr int kLevelCols = RackPanel::kFull - RackPanel::kBus; // the return fader beside a bus unit's panel
constexpr int kFoldedCols = 22;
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

std::string trackLabel(const Song & song, int track_id) {
  auto leaf = dynamic_cast<const LeafTrack *>(song.getMasterTrack().getChildByInternalId(track_id));
  return track_name_edit::label(SongStructure(song).getBaselineInfo(track_id).color_ordinal_, leaf ? leaf->getName() : std::string(), false);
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
    if (look_.heading && col < nameCol())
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
    else if (look_.offers && press_col_ >= nameCol() && press_col_ < nameEnd())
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
    if (e.key != Key::Enter || e.mods.ctrl || e.mods.alt || e.mods.meta || !(look_.offers || look_.heading) || e.repeat) return Handled::no;
    if (look_.heading)
      fold_toggled.emit();
    else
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
  heading_ink_ = colors.ink;
  selected_bg_ = styles.row_selected_bg_color;
  draw();
}

int RackTitle::nameEnd() const { return nameCol() + cellui::utf8::displayWidth(look_.name) + (look_.offers ? 2 : 0) + 1; }

void RackTitle::offer() {
  auto [row, col] = screenPosition();
  offer_requested.emit(row, col + nameCol());
}

void RackTitle::draw() {
  if (!hasPlane() || getDim().second <= 0) return;
  const int cols = getDim().second;
  const bool lit = focused_ || look_.target;
  setBgColor(lit ? focus_bg_ : look_.selected ? selected_bg_
                           : look_.heading    ? heading_bg_
                                              : bg_);
  setFgColor(lit ? focus_ink_ : look_.heading ? heading_ink_
                            : look_.off       ? quiet_
                                              : ink_);
  erase();
  fill();
  if (look_.heading) putstr(0, 1, look_.folded ? glyph::kCollapsed : glyph::kOpen);
  const int name_cols = cellui::utf8::displayWidth(look_.name);
  putstr(0, nameCol(), look_.name, cellui::kBoldFace);
  if (look_.offers && !look_.link) putstr(0, nameCol() + name_cols + 1, glyph::kOffers);
  if (!look_.note.empty()) {
    if (!lit && !look_.selected) setFgColor(quiet_);
    const int room = std::min(cols / 2, cols - nameEnd() - 2), wide = cellui::utf8::displayWidth(look_.note);
    if (room >= std::min(wide, 16)) putstr(0, cols - 1 - std::min(room, wide), cellui::utf8::truncateToWidth(look_.note, room));
  }
  invalidate();
}

cellui::SemanticInfo RackTitle::semantics() const {
  auto info = semanticInfo(cellui::Role::Button, look_.note);
  if (look_.offers) info.actions.push_back(cellui::Action::Press);
  if (look_.heading) {
    info.actions.push_back(cellui::Action::Press);
    info.state.selected = look_.selected;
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
  if (request.action == Action::Press && look_.heading) {
    pressed.emit();
    return ActionResult::Applied;
  }
  if (look_.heading && request.action == (look_.folded ? Action::Expand : Action::Collapse)) {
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
    : UIElement(parent), charts_(charts) {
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
    if (!player.holds(key)) return Handled::no;
    player.release(key);
    return Handled::yes;
  }));
  // A wheel no control took scrolls the column under it, or goes across the columns.
  connections_.push_back(on<cellui::Wheel>([this](const cellui::Wheel & e, EventContext &) {
    // Turned away from the user it goes up, and with Shift left.
    const int across = e.dx != 0 ? e.dx : e.mods.shift ? -e.dy
                                                       : 0;
    if (across != 0) {
      scrollColumns(across > 0 ? 8 : -8);
      return Handled::yes;
    }
    const int col = e.col - screenPosition().second + left_;
    for (auto & column : columns_) {
      if (col < column->left || col >= column->left + column->cols) continue;
      column->top -= 3 * e.dy;
      placeUnits(*column);
    }
    return Handled::yes;
  }));
  handle<cellui::MouseDown>([this](const cellui::MouseDown & e, EventContext &) { return e.button == 1 && dragBar(e) ? Handled::yes : Handled::no; });
  handle<cellui::MouseMove>([this](const cellui::MouseMove & e, EventContext &) {
    auto column = this->column(bar_of_);
    if (!bar_drag_.active() || !column) return Handled::no;
    column->top = bar_drag_.offset(viewRows(), column->content_rows, viewRows(), e.row - screenPosition().first - 1);
    placeUnits(*column);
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
  for (auto & column : columns_) {
    if (col != column->left + column->cols - left_ || row < 1) continue;
    bar_of_ = column->which;
    if (auto to = bar_drag_.begin(viewRows(), column->content_rows, viewRows(), column->top, row - 1)) column->top = *to;
    placeUnits(*column);
    return bar_drag_.active();
  }
  return false;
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
  commands_.define(Command{"yank"}, [this] {
    auto column = here();
    if (!column) return;
    endTurn();
    if (!killed_) return getController().log("No effect has been cut or copied");
    const bool bus = column->which == kBus;
    if (effectParameters(killed_->element).empty() || column->which == kSources) return;
    // A bus effect goes in a slot of the bus, a track effect around a track.
    if ((findBusEffectDescriptor(killed_->element) != nullptr) != bus) return getController().log(bus ? "A track effect cannot go on the send bus" : "A bus effect cannot go on a track");
    if (!bus) return afterPut(effectedit::add(getController().getSong(), column->which, *killed_));
    auto unit = selected();
    for (auto & slot : column->units)
      if (!unit && slot->model.kind == Kind::EMPTY_SLOT) unit = slot.get();
    if (!unit) return getController().log("Both effects of the bus are in use");
    put(*unit, *killed_);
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
  commands_.define(Command{"fold-rack-column"}, [this] {
    if (auto column = here()) setFolded(*column, !column->folded);
  });
  // The one being worked on alone, or all of them again.
  commands_.define(Command{"fold-other-rack-columns"}, [this] {
    auto kept = here();
    const bool fold = std::any_of(columns_.begin(), columns_.end(), [&](auto & column) { return column.get() != kept && !column->folded; });
    for (auto & column : columns_) setFolded(*column, column.get() != kept && fold);
  });
  commands_.define(Command{"next-rack-column"}, [this] { stepColumn(1); });
  commands_.define(Command{"previous-rack-column"}, [this] { stepColumn(-1); });
  commands_.define(Command{"add-effect"}, [this] {
    auto column = here();
    if (!column) return;
    if (column->which == kSources) return addSource();
    for (auto & unit : column->units) {
      if (unit->model.kind != Kind::EMPTY_SLOT && unit->model.kind != Kind::ADD) continue;
      focus(&unit->title); // the menu opens beside it, so it is to be in view
      auto [row, col] = unit->title.screenPosition();
      return offerEffects(*unit, row, col + 2);
    }
    getController().log("Both effects of the bus are in use");
  });
  commands_.define(Command{"move-effect-up"}, [this] { moveUnit(false); });
  commands_.define(Command{"move-effect-down"}, [this] { moveUnit(true); });
  keymap_.bind(Shortcut{.terminal = "C-w", .desktop = "Ctrl+X"}, Command{"kill-region"});
  keymap_.bind(Shortcut{.terminal = "M-w", .desktop = "Ctrl+C"}, Command{"kill-ring-save"});
  keymap_.bind(Shortcut{.terminal = "C-y", .desktop = "Ctrl+V"}, Command{"yank"});
  keymap_.bind(Shortcut{.terminal = "C-Up", .desktop = "Ctrl+Up"}, Command{"move-effect-up"});
  keymap_.bind(Shortcut{.terminal = "C-Down", .desktop = "Ctrl+Down"}, Command{"move-effect-down"});
  keymap_.bind(Shortcut{.terminal = "C-Right", .desktop = "Ctrl+Right"}, Command{"next-rack-column"});
  keymap_.bind(Shortcut{.terminal = "C-Left", .desktop = "Ctrl+Left"}, Command{"previous-rack-column"});
  assertCommandBindingsValid();
}

bool EffectsRack::render(const StyleProvider & styles, bool refresh, bool focused) {
  // Freed a frame after they were taken down: the input dispatcher may focus one
  // until it has been given focusTarget() again. Widgets go before the units they are in.
  if (!activeModal()) {
    released_widgets_ = std::exchange(gone_widgets_, {});
    released_ = std::exchange(gone_, {});
    released_columns_ = std::exchange(gone_columns_, {});
  }
  auto & song = getController().getSong();
  const auto version = song.getVersion();
  const uint64_t packed = (static_cast<uint64_t>(static_cast<uint32_t>(version.getMajor())) << 32) | static_cast<uint32_t>(version.getMinor());
  const bool song_changed = refresh || seen_song_ != &song || seen_version_ != packed;
  const int current = song.getCurrentTrackId();
  const bool other_track = current != seen_track_;
  seen_track_ = current;
  if (song_changed) {
    if (seen_song_ != &song)
      for (auto & column : columns_) column->folded = false;
    seen_song_ = &song;
    seen_version_ = packed;
    syncColumns();
  }
  // It follows the track chosen elsewhere, unless what is worked on is of no track.
  const auto at = here();
  if (!at || (other_track && at->which > 0 && !isMaster(at->which) && at->which != current)) goTo(current);
  if (refresh) {
    setBgColor(styles.window_bg_color);
    erase();
    fill();
    for (auto & column : columns_) {
      column->head.restyle(styles);
      for (cellui::Widget * under : {static_cast<cellui::Widget *>(column.get()), &column->body}) {
        under->setBgColor(styles.window_bg_color);
        under->erase();
        under->fill();
      }
      for (auto & unit : column->units) {
        unit->title.restyle(styles);
        unit->skin = skinOf(styles.panel(PanelLook::PLAIN));
        if (unit->preset) unit->preset->setSkin(unit->skin);
        for (auto & knob : unit->sends) knob->setSkin(unit->skin);
        for (auto & row : unit->route_rows) row->restyle(unit->skin, styles.panel(PanelLook::PLAIN).quiet);
        if (unit->panel) {
          unit->panel->restyle(styles);
          unit->skin.background = unit->panel->plate();
        }
        if (unit->level) unit->level->setSkin(unit->skin);
        unit->paint();
      }
    }
  }
  if (arrange_) arrangeColumns();
  // How much the compressors take away.
  for (auto & column : columns_) {
    if (!inView(*column)) continue;
    for (auto & unit : column->units) {
      if (!unit->panel || unit->model.element != "compressor") continue;
      const auto info = getController().getPlaybackInfo().getTrackInfo(unit->model.place.track_id);
      unit->panel->meter(info.isActive() && !unit->title.look().off ? info.getMeterValue() : 0.0f);
    }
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

// --- The columns

const Song & EffectsRack::song() const { return getController().getSong(); }

bool EffectsRack::isMaster(int which) const { return which == song().getMasterTrack().getInternalId(); }

bool EffectsRack::isTrack(int which) const {
  const auto playable = song().getPlayableTrackIds();
  return std::find(playable.begin(), playable.end(), which) != playable.end();
}

int EffectsRack::homeOf(int effect_id) const {
  auto & master = song().getMasterTrack();
  const Track * at = master.getChildByInternalId(effect_id);
  while (at && at->getType() == TrackType::EFFECT && at->getChildren().size() == 1) at = at->getChildren()[0].get();
  if (!at) return master.getInternalId();
  if (at->getType() != TrackType::EFFECT) return at->getInternalId();
  // Around several tracks that are in no group: a column of its own, or the master's where it is around everything.
  const auto around_all = effectedit::chainOf(song(), master.getInternalId());
  return std::find(around_all.begin(), around_all.end(), at->getInternalId()) != around_all.end() ? master.getInternalId() : at->getInternalId();
}

std::vector<int> EffectsRack::effectsIn(int which) const {
  std::vector<int> out;
  if (which <= 0) return out;
  auto at = song().getMasterTrack().getChildByInternalId(which);
  if (at && at->getType() == TrackType::EFFECT) out.push_back(which);
  for (int id : effectedit::chainOf(song(), which))
    if (homeOf(id) == which) out.push_back(id);
  return out;
}

int EffectsRack::nextOf(int which) const {
  auto & master = song().getMasterTrack();
  int next = master.getInternalId();
  // From the outside in, so the last one found is the nearest.
  for (const Track * at = &master; at && at->getInternalId() != which;) {
    const Track * inner = nullptr;
    for (auto & child : at->getChildren())
      if (child->getInternalId() == which || child->getChildByInternalId(which)) inner = child.get();
    if (!inner || inner->getInternalId() == which) break;
    if (inner->getType() == TrackType::GROUP)
      next = inner->getInternalId();
    else if (inner->getType() == TrackType::EFFECT)
      if (const int home = homeOf(inner->getInternalId()); home != which) next = home;
    at = inner;
  }
  return next;
}

std::vector<int> EffectsRack::columnIds() const {
  std::vector<int> ids;
  auto add = [&ids](int id) {
    if (std::find(ids.begin(), ids.end(), id) == ids.end()) ids.push_back(id);
  };
  const int master = song().getMasterTrack().getInternalId();
  for (int track : song().getClipColumnIds(false)) {
    // What is around several tracks comes before the first of them, as a group does.
    auto chain = effectedit::chainOf(song(), track);
    for (auto it = chain.rbegin(); it != chain.rend(); ++it)
      if (const int home = homeOf(*it); home != master && home != track) add(home);
    add(track);
  }
  add(master);
  ids.push_back(kBus);
  ids.push_back(kSources);
  return ids;
}

std::string EffectsRack::nameOf(int which) const {
  if (which == kBus) return "Send Bus";
  if (which == kSources) return "Sources";
  if (isMaster(which)) return "Master";
  if (isTrack(which)) return trackLabel(song(), which);
  auto track = song().getMasterTrack().getChildByInternalId(which);
  if (track && track->getType() == TrackType::GROUP) return track->getName().empty() ? "Group" : track->getName();
  return "Several tracks";
}

void EffectsRack::syncColumns() {
  const auto ids = columnIds();
  const auto was = here();
  const auto before = std::find_if(columns_.begin(), columns_.end(), [&](auto & column) { return column.get() == was; }) - columns_.begin();
  std::vector<std::unique_ptr<Column>> columns;
  auto & styles = synthStyles();
  for (int id : ids) {
    auto kept = std::find_if(columns_.begin(), columns_.end(), [&](auto & column) { return column && column->which == id; });
    if (kept != columns_.end()) {
      columns.push_back(std::move(*kept));
      continue;
    }
    auto made = std::make_unique<Column>(cellui::ChildOf{*this}, id);
    auto & column = *made;
    column.setBgColor(styles.window_bg_color);
    column.body.setBgColor(styles.window_bg_color);
    column.head.restyle(styles);
    column.connections.push_back(column.head.pressed.connect([this, &column] { focus(&column.head); }));
    column.connections.push_back(column.head.fold_toggled.connect([this, &column] { setFolded(column, !column.folded); }));
    column.connections.push_back(column.head.menu_requested.connect([this, &column](int row, int col) { columnMenu(column, row, col); }));
    watchFocus(column.connections, column.head);
    columns.push_back(std::move(made));
  }
  bool lost = false;
  for (auto & column : columns_) {
    if (!column) continue;
    lost |= column.get() == was;
    if (turning_ && &turning_->column == column.get()) endTurn();
    column->setVisible(false);
    column->detach();
    gone_columns_.push_back(std::move(column));
  }
  columns_ = std::move(columns);
  for (auto & column : columns_) {
    column->stale = true;
    feedHead(*column);
  }
  if (lost) {
    focus_ = nullptr;
    goTo(columns_[std::min(static_cast<size_t>(before), columns_.size() - 1)]->which);
  }
  arrange_ = true;
}

void EffectsRack::feedHead(Column & column) {
  RackTitle::Look look;
  look.name = nameOf(column.which);
  look.heading = true;
  look.folded = column.folded;
  look.selected = &column == here();
  if (column.which > 0 && !isTrack(column.which) && !isMaster(column.which)) look.note = counted(static_cast<int>(effectedit::tracksIn(song(), column.which).size()), "track");
  column.head.setLook(std::move(look));
}

std::vector<EffectsRack::Model> EffectsRack::models(int which) const {
  std::vector<Model> out;
  if (which == kSources) {
    for (auto & source : song().getSources()) out.push_back({Kind::SOURCE, EffectPlace::track(0), source.element(), source.id()});
    out.push_back({Kind::ADD_SOURCE, EffectPlace::track(0), ""});
    return out;
  }
  if (which == kBus) {
    for (int slot : {0, 1}) {
      auto element = effectedit::element(song(), EffectPlace::bus(slot));
      out.push_back({element.empty() ? Kind::EMPTY_SLOT : Kind::EFFECT, EffectPlace::bus(slot), element});
    }
    return out;
  }
  // As the sound goes: what makes it, the effects from the innermost out, where it is sent and what it goes on to.
  const auto place = EffectPlace::track(which);
  if (isTrack(which)) out.push_back({Kind::INSTRUMENT, place, ""});
  for (int id : effectsIn(which)) out.push_back({Kind::EFFECT, EffectPlace::track(id), effectedit::element(song(), EffectPlace::track(id))});
  out.push_back({Kind::ADD, place, ""});
  if (isTrack(which)) out.push_back({Kind::SENDS, place, ""});
  if (!isMaster(which)) out.push_back({Kind::LINK, place, ""});
  return out;
}

void EffectsRack::syncUnits(Column & column) {
  column.stale = false;
  auto & units_ = column.units;
  auto wanted = models(column.which);
  const Unit * was = here() == &column ? selected() : nullptr;
  size_t at = 0;
  for (; was && at < units_.size() && units_[at].get() != was; at++) {
  }
  std::vector<std::unique_ptr<Unit>> units;
  bool same = wanted.size() == units_.size();
  for (size_t i = 0; i < wanted.size(); i++) {
    auto kept = std::find_if(units_.begin(), units_.end(), [&](auto & unit) { return unit && unit->model == wanted[i]; });
    same &= kept != units_.end() && static_cast<size_t>(kept - units_.begin()) == i;
    units.push_back(kept != units_.end() ? std::move(*kept) : make(column, wanted[i]));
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
  for (auto & unit : units_) feed(*unit);
  if (!same) column.arrange = true;
  if (lost) {
    focus_ = nullptr;
    focus(&units_[std::min(at, units_.size() - 1)]->title);
  }
  // A control that has gone from its panel, or was turned off, gives the focus to its unit.
  if (auto unit = here() == &column ? selected() : nullptr) {
    auto all = stops(*unit);
    if (std::find(all.begin(), all.end(), focus_) == all.end()) focus(&unit->title);
  }
}

bool EffectsRack::Unit::half() const { return panel && panel->format().cols == RackPanel::kHalf; }

std::unique_ptr<EffectsRack::Unit> EffectsRack::make(Column & column, Model model) {
  auto made = std::make_unique<Unit>(cellui::ChildOf(column.body), column, std::move(model));
  auto & unit = *made;
  auto & styles = synthStyles();
  auto & keep = unit.connections;
  unit.skin = skinOf(styles.panel(PanelLook::PLAIN));
  unit.title.restyle(styles);
  keep.push_back(unit.title.menu_requested.connect([this, &unit](int row, int col) { unitMenu(unit, row, col); }));
  keep.push_back(unit.title.offer_requested.connect([this, &unit](int row, int col) {
    // A folded column opens at what was chosen in it.
    if (unit.column.folded && unit.model.kind != Kind::LINK) {
      setFolded(unit.column, false);
      return focus(&unit.title);
    }
    offerEffects(unit, row, col);
  }));
  keep.push_back(unit.title.dragged.connect([this, &unit](int row) { dragUnit(unit, row, false); }));
  keep.push_back(unit.title.dropped.connect([this, &unit](int row) { dragUnit(unit, row, true); }));
  const auto place = unit.model.place;
  auto song = [this]() -> Song & { return getController().getSong(); };
  if (unit.model.kind == Kind::EFFECT) {
    const auto name = effectedit::name(song(), place);
    unit.power = std::make_unique<cellui::PowerButton>(cellui::ChildOf(unit), name + " on");
    keep.push_back(unit.power->toggled.connect([song, place](bool on) { effectedit::setEnabled(song(), place, on); }));
    auto & parameters = effectParameters(unit.model.element);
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
    if (!parameters.empty()) {
      unit.panel = RackPanel::make(cellui::ChildOf(unit), unit.model.element, charts_, static_cast<float>(getController().getSampleRate()), unit.model.place.bus_slot == 1);
      unit.panel->restyle(styles);
      unit.skin.background = unit.panel->plate();
      if (unit.level) unit.level->setSkin(unit.skin);
      keep.push_back(unit.panel->edited.connect([this, &unit](const RackPanel::Change & change) { edit(unit, change); }));
      keep.push_back(unit.panel->turn_began.connect([this, &unit] { beginTurn(unit, "edit " + unit.title.name()); }));
      keep.push_back(unit.panel->turn_ended.connect([this] { endTurn(); }));
      keep.push_back(unit.panel->menu_requested.connect([this](cellui::Widget * control, int row, int col) { controlMenu(control, row, col); }));
      keep.push_back(unit.panel->rearranged.connect([this, &unit] {
        unit.column.arrange = arrange_ = changed_ = true;
        invalidate();
      }));
      for (auto child : unit.panel->children()) watchFocus(keep, *child);
    }
    watchFocus(keep, *unit.power);
    if (unit.preset) watchFocus(keep, *unit.preset);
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
  if (unit.model.kind == Kind::SENDS) {
    const int track = place.track_id;
    for (int send : {0, 1, 2}) {
      auto knob = std::make_unique<Knob>(cellui::ChildOf(unit), send == 0 ? "Main" : send == 1 ? "Send A"
                                                                                               : "Send B",
                                         ValueScale::gain());
      knob->setSkin(unit.skin);
      knob->setDefaultValue(send == 0 ? 1.0f : 0.0f);
      keep.push_back(knob->changed.connect([this, track, send](float level) {
        const float db = sendLinearToDb(level);
        if (send == 0)
          getController().setTrackSendMain(track, db);
        else if (send == 1)
          getController().setTrackSendA(track, db);
        else
          getController().setTrackSendB(track, db);
      }));
      keep.push_back(knob->turn_began.connect([this, &unit] { beginTurn(unit, "set send"); }));
      keep.push_back(knob->turn_ended.connect([this] { endTurn(); }));
      watchFocus(keep, *knob);
      unit.sends.push_back(std::move(knob));
    }
  }
  watchFocus(keep, unit.title);
  return made;
}

// The song's values into a unit's widgets.
void EffectsRack::feed(Unit & unit) {
  auto & song = getController().getSong();
  auto & place = unit.model.place;
  RackTitle::Look look;
  if (unit.model.kind == Kind::INSTRUMENT || unit.model.kind == Kind::EFFECT) feedRoutes(unit);
  switch (unit.model.kind) {
    case Kind::EMPTY_SLOT:
      look.name = std::string(slotName(place.bus_slot)) + "  Add effect";
      look.offers = true;
      break;
    case Kind::ADD:
      look.name = "Add effect";
      look.offers = true;
      break;
    case Kind::LINK: {
      const int next = nextOf(unit.model.place.track_id);
      look.name = std::string(glyph::kRoutedTo) + " " + nameOf(next);
      look.offers = look.link = true;
      for (int id : effectsIn(next)) look.note += (look.note.empty() ? "" : ", ") + effectedit::name(song, EffectPlace::track(id));
      break;
    }
    case Kind::SENDS: {
      look.name = "Sends";
      auto track = song.getMasterTrack().getChildByInternalId(place.track_id);
      if (!track) break;
      const auto sends = track->getSends();
      const float levels[] = {sends.main, sends.a, sends.b};
      for (size_t i = 0; i < unit.sends.size(); i++)
        if (!unit.sends[i]->turning()) unit.sends[i]->setValue(levels[i]);
      for (int slot : {0, 1})
        if (!effectedit::element(song, EffectPlace::bus(slot)).empty()) look.note += std::string(look.note.empty() ? "" : ", ") + slotName(slot) + " " + effectedit::name(song, EffectPlace::bus(slot));
      break;
    }
    case Kind::ADD_SOURCE:
      look.name = "Add LFO";
      look.offers = true;
      break;
    case Kind::SOURCE: {
      const auto source = findSource(song, unit.model.source);
      if (!source) break;
      look.name = source->name();
      look.note = counted(song.countRoutings(source->id()), "routing");
      if (auto fresh = makeSource(source->element()); fresh && unit.panel) unit.panel->show(sourceValues(*source), sourceValues(*fresh));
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
          if (other && other != played && other->getInstrumentId() == played->getInstrumentId()) look.note += (look.note.empty() ? "also on " : ", ") + trackLabel(song, id);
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
      break;
    }
  }
  unit.title.setLook(std::move(look));
}

void EffectsRack::arrangeColumns() {
  arrange_ = false;
  const auto [rows, cols] = getDim();
  if (rows <= 1 || cols <= 0) return;
  int at = 0;
  for (auto & column : columns_) {
    const int wide = column->folded ? kFoldedCols : RackPanel::kFull;
    column->left = at;
    if (column->cols != wide || column->getDim().first != rows) column->arrange = true;
    column->cols = wide;
    at += wide + 1;
  }
  if (wanted_) {
    if (auto found = column(homeOf(*wanted_))) {
      bringUp(*found);
      for (auto & unit : found->units)
        if (unit->model.place == *wanted_ && (unit->model.kind == Kind::EFFECT || unit->model.kind == Kind::EMPTY_SLOT)) focus(&unit->title);
    }
    wanted_.reset();
  }
  if (wanted_source_) {
    if (auto found = column(kSources)) {
      bringUp(*found);
      for (auto & unit : found->units)
        if (unit->model.kind == Kind::SOURCE && unit->model.source == *wanted_source_) focus(&unit->title);
    }
    wanted_source_.reset();
  }
  if (auto column = here()) bringUp(*column);
  if (std::exchange(reveal_, false)) reveal();
  scrollColumns(0);
}

bool EffectsRack::inView(const Column & column) const { return column.left + column.cols > left_ && column.left < left_ + getDim().second; }

void EffectsRack::bringUp(Column & column) {
  if (column.stale) syncUnits(column);
  if (column.arrange) arrange(column);
}

// Those that come into view are brought up as they do.
void EffectsRack::scrollColumns(int by) {
  const auto [rows, cols] = getDim();
  if (rows <= 1 || columns_.empty()) return;
  left_ = std::clamp(left_ + by, 0, std::max(0, columns_.back()->left + columns_.back()->cols + 1 - cols));
  for (auto & column : columns_) {
    if (inView(*column)) bringUp(*column);
    column->place(0, column->left - left_);
  }
  setBgColor(synthStyles().window_bg_color);
  erase();
  fill();
  for (auto & column : columns_) drawBar(*column);
  changed_ = true;
  invalidate();
}

void EffectsRack::setFolded(Column & column, bool folded) {
  if (column.folded == folded) return;
  if (folded && here() == &column) focus(&column.head);
  column.folded = folded;
  feedHead(column);
  column.arrange = arrange_ = reveal_ = changed_ = true;
  invalidate();
}

void EffectsRack::arrange(Column & column) {
  column.arrange = false;
  const int width = column.cols, view = getDim().first;
  column.resize(view, width);
  column.head.resize(1, width);
  column.head.place(0, 0);
  column.body.resize(view - 1, width);
  column.body.place(1, 0);
  for (cellui::Widget * under : {static_cast<cellui::Widget *>(&column), &column.body}) {
    under->erase();
    under->fill();
  }
  const bool open = !column.folded;
  int row = 0, slot = 0; // the first free row, and that of the slot being filled
  bool beside = false;   // its right half is free
  for (auto & unit : column.units) {
    const bool half = open && unit->half();
    const int cols = half ? RackPanel::kHalf : width;
    if (half && beside) {
      unit->col = RackPanel::kFull - RackPanel::kHalf;
      beside = false;
    } else {
      unit->col = 0;
      slot = row;
      beside = half;
    }
    unit->row = slot;
    int high = 1;
    if (unit->panel) {
      unit->panel->setVisible(open);
      if (unit->level) unit->level->setVisible(open);
      if (open) {
        const int panel_rows = unit->panel->arrange();
        unit->panel->place(1, 0);
        if (unit->level) {
          unit->level->resize(panel_rows - 2, kLevelCols - 2);
          unit->level->place(2, width - kLevelCols + 1);
        }
        high += panel_rows;
      }
    }
    if (!unit->sends.empty()) {
      const int knob_rows = Knob::rowsOf(Knob::Size::SMALL), knob_cols = Knob::colsOf(Knob::Size::SMALL);
      int col = 2;
      for (auto & knob : unit->sends) {
        knob->setVisible(open);
        knob->resize(knob_rows, knob_cols);
        knob->place(1, col);
        col += knob_cols + 1;
      }
      if (open) high += knob_rows;
    }
    for (auto & route : unit->route_rows) {
      route->setVisible(open);
      if (!open) continue;
      route->arrange(cols);
      route->place(high, 0);
      high += RouteRow::kRows;
    }
    if (unit->add_route) {
      unit->add_route->setVisible(open);
      // On the title of a panel, which has no row to spare.
      if (open && unit->panel) unit->add_route->place(0, cols - unit->add_route->getDim().second - 1);
      if (open && !unit->panel) unit->add_route->place(high++, 2);
    }
    if (open && (high > 1 || unit->model.kind == Kind::INSTRUMENT)) high = RackPanel::wholeUnits(high);
    unit->rows = high;
    unit->resize(high, cols);
    unit->title.resize(1, cols);
    unit->title.place(0, 0);
    if (unit->power) unit->power->place(0, RackTitle::kPowerCol);
    if (unit->preset) {
      const int at = unit->title.nameEnd() + 2;
      unit->preset->setVisible(open && at + kPresetCols < cols);
      unit->preset->resize(1, kPresetCols);
      unit->preset->place(0, at);
    }
    row = std::max(row, slot + high);
  }
  column.content_rows = row;
  placeUnits(column);
}

// The column of what has the focus as far as it fits, and its unit; the control itself in any case.
void EffectsRack::reveal() {
  auto column = here();
  if (!column || !focus_) return;
  auto show = [](int & offset, int view, int from, int size) {
    if (from + size > offset + view) offset = from + size - view;
    if (from < offset) offset = from;
  };
  const auto [rows, cols] = getDim();
  const auto [row, col] = focus_->screenPosition();
  const auto [high, wide] = focus_->getDim();
  show(left_, cols, column->left, column->cols + 1); // with its scrollbar
  if (auto unit = selected()) {
    show(left_, cols, column->left + unit->col, unit->getDim().second);
    show(column->top, rows - 1, unit->row, unit->rows);
    show(column->top, rows - 1, unit->row + row - unit->screenPosition().first, high);
    placeUnits(*column);
  }
  show(left_, cols, column->left + col - column->screenPosition().second, std::min(wide, cols));
}

void EffectsRack::placeUnits(Column & column) {
  column.top = std::clamp(column.top, 0, std::max(0, column.content_rows - viewRows()));
  for (auto & unit : column.units) unit->place(unit->row - column.top, unit->col);
  drawBar(column);
  changed_ = true;
  invalidate();
}

void EffectsRack::drawBar(const Column & column) {
  const int col = column.left + column.cols - left_;
  if (col < 0 || col >= getDim().second) return;
  auto & styles = synthStyles();
  cellui::drawScrollbar(getPlane(), 1, col, viewRows(), column.content_rows, viewRows(), column.top, styles.window_bg_color, styles.theme.surface_overlay, styles.window_accent_fg_color);
}

// --- The focus

std::vector<cellui::Widget *> EffectsRack::stops(const Unit & unit) const {
  auto & u = const_cast<Unit &>(unit);
  std::vector<cellui::Widget *> out = {&u.title};
  if (u.power) out.push_back(u.power.get());
  if (u.preset) out.push_back(u.preset.get());
  if (u.column.folded) return {&u.title};
  if (u.panel)
    for (auto control : u.panel->controls()) out.push_back(control);
  for (auto & knob : u.sends) out.push_back(knob.get());
  if (u.level) out.push_back(u.level.get());
  for (auto & route : u.route_rows)
    for (auto control : route->controls()) out.push_back(control);
  if (u.add_route) out.push_back(u.add_route.get());
  return out;
}

std::vector<cellui::Widget *> EffectsRack::stops(const Column & column) const {
  std::vector<cellui::Widget *> out = {const_cast<RackTitle *>(&column.head)};
  for (auto & unit : column.units)
    for (auto widget : stops(*unit)) out.push_back(widget);
  return out;
}

void EffectsRack::watchFocus(std::vector<cellui::Connection> & keep, cellui::Widget & widget) {
  keep.push_back(widget.on<cellui::FocusIn>([this, &widget](const cellui::FocusIn &, EventContext &) {
    if (focus_ != &widget) focus(&widget);
    return Handled::no;
  }));
}

void EffectsRack::focus(cellui::Widget * widget) {
  auto & song = getController().getSong();
  // Steps on one control undo together, not with the next one's.
  if (widget != focus_) song.breakTypingRun();
  auto from = here();
  focus_ = widget;
  auto to = here();
  if (from != to) {
    if (from) feedHead(*from);
    if (to) feedHead(*to);
    // The column worked in is the current track everywhere.
    if (to && isTrack(to->which) && song.getCurrentTrackId() != to->which) {
      song.setCurrentTrackId(to->which);
      seen_track_ = to->which;
    }
  }
  if (arrange_) {
    reveal_ = true;
  } else if (to) {
    bringUp(*to);
    reveal();
    scrollColumns(0);
  }
  changed_ = true;
  invalidate();
}

EffectsRack::Column * EffectsRack::columnOf(const cellui::Widget * widget) const {
  for (auto at = widget; at; at = at->parent())
    for (auto & column : columns_)
      if (at == column.get()) return column.get();
  return nullptr;
}

EffectsRack::Column * EffectsRack::column(int which) const {
  for (auto & column : columns_)
    if (column->which == which) return column.get();
  return nullptr;
}

EffectsRack::Unit * EffectsRack::unitOf(const cellui::Widget * widget) const {
  auto column = columnOf(widget);
  if (!column) return nullptr;
  for (auto at = widget; at; at = at->parent())
    for (auto & unit : column->units)
      if (at == unit.get()) return unit.get();
  return nullptr;
}

void EffectsRack::goTo(int which) {
  auto to = column(which);
  if (!to && !columns_.empty() && !here()) to = columns_.front().get();
  if (to) focus(&to->head);
}

// The control before or after, going on into the next column.
void EffectsRack::step(int by) {
  auto column = here();
  if (!column) return;
  const auto all = stops(*column);
  const auto at = std::find(all.begin(), all.end(), focus_) - all.begin() + by;
  if (at >= 0 && at < static_cast<std::ptrdiff_t>(all.size())) return focus(all[static_cast<size_t>(at)]);
  stepColumn(by);
  if (by < 0 && here() != column) focus(stops(*here()).back());
}

void EffectsRack::stepColumn(int by) {
  const auto at = std::find_if(columns_.begin(), columns_.end(), [&](auto & column) { return column.get() == here(); }) - columns_.begin() + by;
  if (at >= 0 && at < static_cast<std::ptrdiff_t>(columns_.size())) focus(&columns_[static_cast<size_t>(at)]->head);
}

void EffectsRack::stepUnit(int by) {
  auto column = here();
  if (!column) return;
  int at = -1;
  for (size_t i = 0; i < column->units.size(); i++)
    if (column->units[i].get() == selected()) at = static_cast<int>(i);
  at = std::clamp(at + by, -1, static_cast<int>(column->units.size()) - 1);
  focus(at < 0 ? &column->head : &column->units[static_cast<size_t>(at)]->title);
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
  syncColumns();
  seen_track_ = song().getCurrentTrackId();
  if (auto found = column(homeOf(place))) {
    found->folded = false;
    feedHead(*found);
  }
  wanted_ = place;
  invalidate();
}

void EffectsRack::edit(Unit & unit, const RackPanel::Change & change) { effectedit::setValues(getController().getSong(), unit.model.place, change, !turning_); }

void EffectsRack::put(Unit & unit, const EffectCopy & effect) {
  auto & song = getController().getSong();
  afterPut(unit.model.kind == Kind::ADD ? effectedit::add(song, unit.model.place.track_id, effect) : effectedit::replace(song, unit.model.place, effect));
}

void EffectsRack::afterPut(const EffectPlace & place) {
  if (!place.isBus() && place.track_id == 0) return;
  wanted_ = place;
  seen_version_.reset();
  invalidate();
}

void EffectsRack::offerEffects(Unit & unit, int row, int col) {
  if (unit.model.kind == Kind::ADD_SOURCE) return addSource();
  if (unit.model.kind == Kind::LINK) return goTo(nextOf(unit.model.place.track_id));
  if (unit.model.kind == Kind::INSTRUMENT || unit.model.kind == Kind::SENDS || unit.model.kind == Kind::SOURCE) return;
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
  syncColumns();
  seen_track_ = song().getCurrentTrackId();
  auto found = column(kSources);
  if (track_id >= 0) {
    const auto playable = song().getPlayableTrackIds();
    if (auto of = column(isTrack(track_id) || playable.empty() ? track_id : playable.front())) found = of;
  }
  if (!found) return;
  found->folded = false;
  feedHead(*found);
  arrangeColumns();
  bringUp(*found);
  for (auto & unit : found->units)
    if (!unit->route_rows.empty()) return focus(&unit->title);
  focus(found->units.empty() ? &found->head : &found->units.front()->title);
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
    unit.column.arrange = arrange_ = changed_ = true;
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
  const int row = screen_row - unit.column.body.screenPosition().first + unit.column.top;
  for (auto & other : unit.column.units) {
    if (row < other->row || row >= other->row + other->rows) continue;
    const bool takes = other->model.kind == Kind::EFFECT || (other->model.kind == Kind::EMPTY_SLOT && unit.model.place.isBus());
    return takes && other.get() != &unit ? other.get() : nullptr;
  }
  return nullptr;
}

void EffectsRack::dragUnit(Unit & unit, int screen_row, bool drop) {
  auto target = dropTarget(unit, screen_row);
  for (auto & other : unit.column.units) {
    auto look = other->title.look();
    look.target = !drop && other.get() == target;
    other->title.setLook(std::move(look));
  }
  changed_ = true;
  if (!drop || !target) return;
  auto placeOf = [&units = unit.column.units](const Unit & wanted) {
    return static_cast<int>(std::find_if(units.begin(), units.end(), [&](auto & entry) { return entry.get() == &wanted; }) - units.begin());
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
  if (unit.model.kind == Kind::EFFECT) {
    auto & song = getController().getSong();
    items = {Item::named(effectedit::isEnabled(song, unit.model.place) ? "Turn Off" : "Turn On", "toggle-effect"), Item::named("Switch To...", "switch-effect"), Item::line(),
             Item::named("Cut", "kill-region"), Item::named("Copy", "kill-ring-save"), Item::named("Paste", "yank"), Item::line(),
             Item::named("Move Up", "move-effect-up"), Item::named("Move Down", "move-effect-down"), Item::line(), Item::named("Remove", "remove-effect")};
    items[5].enabled = killed_.has_value();
    items[7].enabled = effectedit::canMove(song, unit.model.place, false);
    items[8].enabled = effectedit::canMove(song, unit.model.place, true);
  } else if (unit.model.kind == Kind::SOURCE) {
    items = {Item::named("Remove", "remove-effect")};
  } else if (unit.model.kind == Kind::ADD || unit.model.kind == Kind::EMPTY_SLOT) {
    items = {Item::named("Add Effect...", "add-effect"), Item::named("Paste", "yank")};
    items[1].enabled = killed_.has_value();
  } else {
    return;
  }
  focus(&unit.title);
  postToRoot(OpenContextMenu{std::move(items), row, col});
}

void EffectsRack::columnMenu(Column & column, int row, int col) {
  using Item = ContextMenuItem;
  focus(&column.head);
  std::vector<Item> items = {Item::named(column.folded ? "Unfold" : "Fold", "fold-rack-column"), Item::named("Fold the Others", "fold-other-rack-columns")};
  if (column.which != kSources) {
    items.push_back(Item::line());
    items.push_back(Item::named("Add Effect...", "add-effect"));
    items.push_back(Item::named("Paste", "yank"));
    items.back().enabled = killed_.has_value();
  }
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
