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

constexpr int kListCols = 24;
constexpr int kLevelCols = 9; // the return fader beside a bus unit's panel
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
    if (e.key != Key::Enter || e.mods.ctrl || e.mods.alt || e.mods.meta || !look_.offers || e.repeat) return Handled::no;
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
  setBgColor(lit ? focus_bg_ : bg_);
  setFgColor(lit ? focus_ink_ : look_.off ? quiet_
                                          : ink_);
  erase();
  fill();
  if (look_.folds) putstr(0, 1, look_.folded ? glyph::kCollapsed : glyph::kOpen);
  const int name_cols = cellui::utf8::displayWidth(look_.name);
  putstr(0, nameCol(), look_.name, cellui::kBoldFace);
  if (look_.offers) putstr(0, nameCol() + name_cols + 1, glyph::kOffers);
  if (!look_.note.empty()) {
    if (!lit) setFgColor(quiet_);
    const int room = std::min(cols / 2, cols - nameEnd() - 2), wide = cellui::utf8::displayWidth(look_.note);
    if (room > 4) putstr(0, cols - 1 - std::min(room, wide), cellui::utf8::truncateToWidth(look_.note, room));
  }
  invalidate();
}

cellui::SemanticInfo RackTitle::semantics() const {
  auto info = semanticInfo(cellui::Role::Button, look_.note);
  if (look_.offers) info.actions.push_back(cellui::Action::Press);
  if (look_.folds) {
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
    : UIElement(parent), charts_(charts), list_(cellui::ChildOf{*this}), stack_(cellui::ChildOf{*this}) {
  list_.setAccessibleName("Where the effects are");
  connections_.push_back(list_.activated.connect([this](int) { stepUnit(1); }));
  connections_.push_back(list_.on<cellui::FocusIn>([this](const cellui::FocusIn &, EventContext &) {
    focus_ = &list_;
    return Handled::no;
  }));
  focus_ = &list_;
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
  // A wheel no control took scrolls the units.
  connections_.push_back(on<cellui::Wheel>([this](const cellui::Wheel & e, EventContext &) {
    top_ += e.dy > 0 ? 3 : e.dy < 0 ? -3
                                    : 0;
    placeUnits();
    return Handled::yes;
  }));
  defineCommands();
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
    if (effectParameters(killed_->element).empty() || shown_ == kSources) return;
    // A bus effect goes in a slot of the bus, a track effect around a track.
    if ((findBusEffectDescriptor(killed_->element) != nullptr) != (shown_ == 0)) return getController().log(shown_ == 0 ? "A track effect cannot go on the send bus" : "A bus effect cannot go on a track");
    if (shown_ == 0) return put(unit, *killed_);
    afterPut(effectedit::add(getController().getSong(), shown_, *killed_));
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
  define("fold-effect", [this](Unit & unit) { unit.title.fold_toggled.emit(); });
  commands_.define(Command{"add-effect"}, [this] {
    if (shown_ == kSources) return addSource();
    for (auto & unit : units_) {
      if (unit->model.kind != Kind::EMPTY_SLOT && unit->model.kind != Kind::ADD) continue;
      auto [row, col] = unit->title.screenPosition();
      return offerEffects(*unit, row, col + 3);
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
  // It follows the track chosen elsewhere, unless it shows the bus or the master.
  const int current = song.getCurrentTrackId();
  const bool other_track = current != seen_track_;
  seen_track_ = current;
  if (song_changed) {
    seen_song_ = &song;
    seen_version_ = packed;
    syncList();
  }
  if (other_track && shown_ > 0 && shown_ != song.getMasterTrack().getInternalId()) show(current);
  if (list_.cursor() != list_cursor_ && list_.cursor() >= 0) {
    list_cursor_ = list_.cursor();
    const int chosen = list_ids_[static_cast<size_t>(list_cursor_)];
    if (chosen != shown_) {
      top_ = 0;
      shown_ = chosen;
      arrange_ = true;
      auto playable = song.getPlayableTrackIds();
      if (std::find(playable.begin(), playable.end(), chosen) != playable.end()) {
        song.setCurrentTrackId(chosen);
        seen_track_ = chosen;
      }
      syncUnits();
    }
  }
  if (song_changed) syncUnits();
  if (refresh) {
    setBgColor(styles.window_bg_color);
    erase();
    fill();
    stack_.setBgColor(styles.window_bg_color);
    stack_.erase();
    stack_.fill();
    for (auto & unit : units_) {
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
  if (arrange_) arrange();
  // How much the compressors take away.
  for (auto & unit : units_) {
    if (unit->panel && unit->model.element == "compressor") {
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

cellui::Widget * EffectsRack::focusTarget() { return focus_ ? focus_ : &list_; }

bool EffectsRack::isReaderActive() const {
  auto control = dynamic_cast<const cellui::ValueControl *>(focus_);
  return control && control->entering();
}

void EffectsRack::syncList() {
  auto & song = getController().getSong();
  std::vector<cellui::TreeRow> rows = {{0, "Bus", true}};
  list_ids_ = {0};
  for (int id : song.getPlayableTrackIds()) {
    rows.push_back({0, trackLabel(song, id)});
    list_ids_.push_back(id);
  }
  rows.push_back({0, "Master", true});
  list_ids_.push_back(song.getMasterTrack().getInternalId());
  rows.push_back({0, "Sources", true});
  list_ids_.push_back(kSources);
  list_.setRows(std::move(rows));
  if (std::find(list_ids_.begin(), list_ids_.end(), shown_) == list_ids_.end()) shown_ = 0;
  show(shown_);
}

void EffectsRack::show(int which) {
  auto at = std::find(list_ids_.begin(), list_ids_.end(), which);
  if (at == list_ids_.end()) return;
  const int row = static_cast<int>(at - list_ids_.begin());
  if (list_.cursor() != row) list_.setCursor(row);
  if (which == shown_) list_cursor_ = row;
}

std::vector<EffectsRack::Model> EffectsRack::models() const {
  auto & song = getController().getSong();
  std::vector<Model> out;
  if (shown_ == kSources) {
    for (auto & source : song.getSources()) out.push_back({Kind::SOURCE, EffectPlace::track(0), source.element(), source.id()});
    out.push_back({Kind::ADD_SOURCE, EffectPlace::track(0), ""});
    return out;
  }
  if (shown_ == 0) {
    for (int slot : {0, 1}) {
      auto element = effectedit::element(song, EffectPlace::bus(slot));
      out.push_back({element.empty() ? Kind::EMPTY_SLOT : Kind::EFFECT, EffectPlace::bus(slot), element});
    }
    return out;
  }
  const bool master = shown_ == song.getMasterTrack().getInternalId();
  // As the sound goes: what makes it, the effects from the innermost out, where it is sent.
  if (!master) out.push_back({Kind::INSTRUMENT, EffectPlace::track(shown_), ""});
  for (int id : effectedit::chainOf(song, shown_)) out.push_back({Kind::EFFECT, EffectPlace::track(id), effectedit::element(song, EffectPlace::track(id))});
  out.push_back({Kind::ADD, EffectPlace::track(shown_), ""});
  if (!master) out.push_back({Kind::SENDS, EffectPlace::track(shown_), ""});
  return out;
}

void EffectsRack::syncUnits() {
  auto wanted = models();
  const Unit * was = selected();
  size_t at = 0;
  for (; was && at < units_.size() && units_[at].get() != was; at++) {
  }
  const bool in_units = was != nullptr;
  std::vector<std::unique_ptr<Unit>> units;
  bool same = wanted.size() == units_.size();
  for (size_t i = 0; i < wanted.size(); i++) {
    auto kept = std::find_if(units_.begin(), units_.end(), [&](auto & unit) { return unit && unit->model == wanted[i]; });
    same &= kept != units_.end() && static_cast<size_t>(kept - units_.begin()) == i;
    units.push_back(kept != units_.end() ? std::move(*kept) : make(wanted[i]));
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
  if (!same) arrange_ = true;
  if (wanted_) {
    for (auto & unit : units_)
      if (unit->model.place == *wanted_ && (unit->model.kind == Kind::EFFECT || unit->model.kind == Kind::EMPTY_SLOT)) {
        focus(&unit->title);
        lost = false;
      }
    wanted_.reset();
  }
  if (wanted_source_) {
    for (auto & unit : units_)
      if (unit->model.kind == Kind::SOURCE && unit->model.source == *wanted_source_) {
        focus(&unit->title);
        lost = false;
      }
    wanted_source_.reset();
  }
  if (in_units && lost) focus(units_.empty() ? static_cast<cellui::Widget *>(&list_) : &units_[std::min(at, units_.size() - 1)]->title);
  // A control that has gone from its panel, or was turned off, gives the focus to its unit.
  if (auto unit = selected(); unit && focus_ != &list_) {
    auto all = stops(*unit);
    if (std::find(all.begin(), all.end(), focus_) == all.end()) focus(&unit->title);
  }
}

std::unique_ptr<EffectsRack::Unit> EffectsRack::make(Model model) {
  auto made = std::make_unique<Unit>(cellui::ChildOf(stack_), std::move(model));
  auto & unit = *made;
  auto & styles = synthStyles();
  auto & keep = unit.connections;
  unit.skin = skinOf(styles.panel(PanelLook::PLAIN));
  unit.title.restyle(styles);
  keep.push_back(unit.title.menu_requested.connect([this, &unit](int row, int col) { unitMenu(unit, row, col); }));
  keep.push_back(unit.title.offer_requested.connect([this, &unit](int row, int col) { offerEffects(unit, row, col); }));
  keep.push_back(unit.title.dragged.connect([this, &unit](int row) { dragUnit(unit, row, false); }));
  keep.push_back(unit.title.dropped.connect([this, &unit](int row) { dragUnit(unit, row, true); }));
  keep.push_back(unit.title.fold_toggled.connect([this, &unit] {
    if (!unit.panel && unit.sends.empty()) return;
    unit.folded = !unit.folded;
    if (unit.folded) focus(&unit.title);
    feed(unit);
    arrange_ = changed_ = true;
    invalidate();
  }));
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
      watchFocus(unit, *unit.level);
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
      keep.push_back(unit.panel->rearranged.connect([this] {
        arrange_ = changed_ = true;
        invalidate();
      }));
      for (auto child : unit.panel->children()) watchFocus(unit, *child);
    }
    watchFocus(unit, *unit.power);
    if (unit.preset) watchFocus(unit, *unit.preset);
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
    for (auto child : unit.panel->children()) watchFocus(unit, *child);
  }
  if (unit.model.kind == Kind::SENDS) {
    const int track = place.track_id;
    for (int send : {0, 1, 2}) {
      auto knob = std::make_unique<Knob>(cellui::ChildOf(unit), send == 0 ? "Main" : send == 1 ? "Send A"
                                                                                               : "Send B",
                                         ValueScale::gain(), Knob::Size::MEDIUM);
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
      watchFocus(unit, *knob);
      unit.sends.push_back(std::move(knob));
    }
  }
  watchFocus(unit, unit.title);
  return made;
}

// The song's values into a unit's widgets.
void EffectsRack::feed(Unit & unit) {
  auto & song = getController().getSong();
  auto & place = unit.model.place;
  RackTitle::Look look;
  if (unit.model.kind == Kind::INSTRUMENT || unit.model.kind == Kind::EFFECT) feedRoutes(unit);
  look.folds = unit.panel || !unit.sends.empty() || !unit.route_rows.empty() || unit.add_route;
  look.folded = unit.folded;
  switch (unit.model.kind) {
    case Kind::EMPTY_SLOT:
      look.name = std::string(slotName(place.bus_slot)) + "  Add effect";
      look.offers = true;
      break;
    case Kind::ADD:
      look.name = "Add effect";
      look.offers = true;
      break;
    case Kind::SENDS: {
      look.name = "Sends";
      auto track = song.getMasterTrack().getChildByInternalId(place.track_id);
      if (!track) break;
      const auto sends = track->getSends();
      const float levels[] = {sends.main, sends.a, sends.b};
      for (size_t i = 0; i < unit.sends.size(); i++)
        if (!unit.sends[i]->turning()) unit.sends[i]->setValue(levels[i]);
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
      look.note = trackLabel(song, place.track_id);
      break;
    }
    case Kind::EFFECT: {
      look.name = effectedit::name(song, place);
      if (place.isBus()) look.name = std::string(slotName(place.bus_slot)) + "  " + look.name;
      look.offers = true;
      const bool on = effectedit::isEnabled(song, place);
      look.off = !on;
      unit.power->setOn(on);
      if (!place.isBus()) {
        for (int id : effectedit::tracksIn(song, place.track_id))
          if (id != shown_) look.note += (look.note.empty() ? "also on " : ", ") + trackLabel(song, id);
        if (shown_ == song.getMasterTrack().getInternalId()) look.note = "on every track";
      } else if (place.bus_slot == 1) {
        look.note = "feeds A";
      }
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

void EffectsRack::arrange() {
  arrange_ = false;
  const auto [rows, cols] = getDim();
  if (rows <= 0 || cols <= 0) return;
  const int list_cols = std::min(kListCols, cols / 4);
  list_.resize(rows, list_cols - 1);
  list_.place(0, 0);
  const int width = std::max(1, cols - list_cols - 1);
  stack_.resize(rows, width);
  stack_.place(0, list_cols);
  int row = 0;
  for (auto & unit : units_) {
    unit->row = row;
    int high = 1;
    const bool open = !unit->folded;
    if (unit->panel) {
      const int level = unit->level ? kLevelCols : 0;
      unit->panel->setVisible(open);
      if (unit->level) unit->level->setVisible(open);
      if (open) {
        const int panel_rows = unit->panel->arrange(width - level);
        unit->panel->place(1, 0);
        if (unit->level) {
          unit->level->resize(std::max(4, panel_rows - 2), kLevelCols - 2);
          unit->level->place(2, width - kLevelCols + 1);
        }
        high += panel_rows;
      }
    }
    if (!unit->sends.empty()) {
      const int knob_rows = Knob::rowsOf(Knob::Size::MEDIUM), knob_cols = Knob::colsOf(Knob::Size::MEDIUM);
      int col = 2;
      for (auto & knob : unit->sends) {
        knob->setVisible(open);
        knob->resize(knob_rows, knob_cols);
        knob->place(2, col);
        col += knob_cols + 1;
      }
      if (open) high += knob_rows + 2;
    }
    for (auto & route : unit->route_rows) {
      route->setVisible(open);
      if (!open) continue;
      route->arrange(width);
      route->place(high, 0);
      high += RouteRow::kRows + 1;
    }
    if (unit->add_route) {
      unit->add_route->setVisible(open);
      if (open) {
        unit->add_route->place(high, 2);
        high += 2;
      }
    }
    unit->rows = high;
    unit->resize(high, width);
    unit->title.resize(1, width);
    unit->title.place(0, 0);
    if (unit->power) unit->power->place(0, RackTitle::kPowerCol);
    if (unit->preset) {
      const int at = unit->title.nameEnd() + 2;
      unit->preset->setVisible(at + kPresetCols < width);
      unit->preset->resize(1, kPresetCols);
      unit->preset->place(0, at);
    }
    row += high + 1;
  }
  content_rows_ = std::max(0, row - 1);
  if (auto unit = selected()) reveal(*unit);
  placeUnits();
  changed_ = true;
}

void EffectsRack::reveal(const Unit & unit) {
  const int rows = getDim().first;
  if (unit.row + unit.rows > top_ + rows) top_ = unit.row + unit.rows - rows;
  if (unit.row < top_) top_ = unit.row;
}

void EffectsRack::placeUnits() {
  top_ = std::clamp(top_, 0, std::max(0, content_rows_ - getDim().first));
  for (auto & unit : units_) unit->place(unit->row - top_, 0);
  changed_ = true;
  invalidate();
}

// --- The focus

std::vector<cellui::Widget *> EffectsRack::stops(const Unit & unit) const {
  auto & u = const_cast<Unit &>(unit);
  std::vector<cellui::Widget *> out = {&u.title};
  if (u.power) out.push_back(u.power.get());
  if (u.preset) out.push_back(u.preset.get());
  if (u.folded) return out;
  if (u.panel)
    for (auto control : u.panel->controls()) out.push_back(control);
  for (auto & knob : u.sends) out.push_back(knob.get());
  if (u.level) out.push_back(u.level.get());
  for (auto & route : u.route_rows)
    for (auto control : route->controls()) out.push_back(control);
  if (u.add_route) out.push_back(u.add_route.get());
  return out;
}

std::vector<cellui::Widget *> EffectsRack::allStops() const {
  std::vector<cellui::Widget *> out = {const_cast<cellui::Tree *>(&list_)};
  for (auto & unit : units_)
    for (auto widget : stops(*unit)) out.push_back(widget);
  return out;
}

void EffectsRack::watchFocus(Unit & unit, cellui::Widget & widget) {
  unit.connections.push_back(widget.on<cellui::FocusIn>([this, &widget](const cellui::FocusIn &, EventContext &) {
    if (focus_ != &widget) focus(&widget);
    return Handled::no;
  }));
}

void EffectsRack::focus(cellui::Widget * widget) {
  // Steps on one control undo together, not with the next one's.
  if (widget != focus_) getController().getSong().breakTypingRun();
  focus_ = widget;
  if (auto unit = selected(); unit && !arrange_) {
    reveal(*unit);
    placeUnits();
  }
  changed_ = true;
  invalidate();
}

EffectsRack::Unit * EffectsRack::unitOf(const cellui::Widget * widget) const {
  for (auto at = const_cast<cellui::Widget *>(widget); at; at = at->parent())
    for (auto & unit : units_)
      if (at == unit.get()) return unit.get();
  return nullptr;
}

void EffectsRack::step(int by) {
  auto all = allStops();
  auto at = std::find(all.begin(), all.end(), focus_);
  const int next = std::clamp(static_cast<int>(at == all.end() ? 0 : at - all.begin()) + by, 0, static_cast<int>(all.size()) - 1);
  focus(all[static_cast<size_t>(next)]);
}

void EffectsRack::stepUnit(int by) {
  if (units_.empty()) return;
  int at = -1;
  for (size_t i = 0; i < units_.size(); i++)
    if (units_[i].get() == selected()) at = static_cast<int>(i);
  at = std::clamp(at + by, 0, static_cast<int>(units_.size()) - 1);
  focus(&units_[static_cast<size_t>(at)]->title);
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
      if (focus_ == &list_) return false;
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
  auto & song = getController().getSong();
  int which = 0;
  if (!place.isBus()) {
    // The current track where it goes through the effect, else the first that does.
    auto inside = effectedit::tracksIn(song, place.track_id);
    auto around_all = effectedit::chainOf(song, song.getMasterTrack().getInternalId());
    const int current = song.getCurrentTrackId();
    if (std::find(inside.begin(), inside.end(), current) != inside.end())
      which = current;
    else if (std::find(around_all.begin(), around_all.end(), place.track_id) != around_all.end())
      which = song.getMasterTrack().getInternalId();
    else if (!inside.empty())
      which = inside.front();
    else
      return;
  }
  shown_ = which;
  if (which > 0 && which != song.getMasterTrack().getInternalId() && which != song.getCurrentTrackId()) song.setCurrentTrackId(which);
  seen_track_ = song.getCurrentTrackId();
  syncList();
  list_cursor_ = list_.cursor();
  wanted_ = place;
  arrange_ = true;
  syncUnits();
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
  if (unit.model.kind == Kind::INSTRUMENT || unit.model.kind == Kind::SENDS || unit.model.kind == Kind::SOURCE) return;
  auto alive = unit.life();
  const auto offered = effectedit::available(shown_ == 0);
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
  auto & song = getController().getSong();
  seen_track_ = song.getCurrentTrackId();
  shown_ = kSources;
  auto playable = song.getPlayableTrackIds();
  if (track_id >= 0 && !playable.empty()) shown_ = std::find(playable.begin(), playable.end(), track_id) != playable.end() ? track_id : playable.front();
  syncList();
  list_cursor_ = list_.cursor();
  arrange_ = true;
  syncUnits();
  if (units_.empty()) return;
  Unit * found = units_.front().get();
  for (auto & unit : units_)
    if (!unit->route_rows.empty()) {
      found = unit.get();
      break;
    }
  focus(&found->title);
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
  if (shown_ <= 0) return out;
  const bool instrument = unit.model.kind == Kind::INSTRUMENT;
  const auto effect = instrument ? nullptr : song.getMasterTrack().getChildByInternalId(unit.model.place.track_id);
  for (auto & target : routingTargets(song.getMasterTrack(), shown_, song.getInstrumentPool()))
    if (instrument ? !target.around_track : target.around_track && target.nodes.front() == effect) out.push_back(target);
  return out;
}

// The instrument's unit holds what is in the instrument, and what has lost its
// target; an effect's holds what moves that effect around the track.
std::vector<EffectsRack::Route> EffectsRack::routesOf(const Unit & unit) const {
  auto & song = getController().getSong();
  std::vector<Route> out;
  if (shown_ <= 0 || unit.model.place.isBus()) return out;
  auto track = dynamic_cast<const InstrumentTrack *>(song.getMasterTrack().getChildByInternalId(shown_));
  if (!track) return out;
  const auto targets = routingTargets(song.getMasterTrack(), shown_, song.getInstrumentPool());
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
  take(shown_, song.getRoutings(shown_), false);
  return out;
}

void EffectsRack::feedRoutes(Unit & unit) {
  auto & song = getController().getSong();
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
    arrange_ = changed_ = true;
  }
  for (size_t at = 0; at < unit.routes.size(); at++) {
    auto & route = unit.routes[at];
    auto & row = *unit.route_rows[at];
    std::string note = route.shared ? "instrument, on " + counted(tracksUsingInstrumentOf(shown_), "track") : "this track";
    if (auto obstacle = routingtext::obstacle(song, shown_, route.routing); !obstacle.empty()) note += "; " + obstacle;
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
  auto track = dynamic_cast<const InstrumentTrack *>(song.getMasterTrack().getChildByInternalId(shown_));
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
    const int owner = shared ? pooled->getInternalId() : shown_;
    const std::string where = shared ? " (in the instrument, on " + counted(tracksUsingInstrumentOf(shown_), "track") + ")" : "";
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
  const int row = screen_row - stack_.screenPosition().first + top_;
  for (auto & other : units_) {
    if (row < other->row || row >= other->row + other->rows) continue;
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
  auto placeOf = [this](const Unit & wanted) {
    return static_cast<int>(std::find_if(units_.begin(), units_.end(), [&](auto & entry) { return entry.get() == &wanted; }) - units_.begin());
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
