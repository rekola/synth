#include "../playback/KeyboardNotes.h"
#include "Glyphs.h"
#include "TrackDrag.h"
#include "OutlineView.h"

#include "../Controller.h"
#include "../model/Song.h"
#include "../model/SongStructure.h"
#include "../model/InstrumentTrack.h"
#include "../model/PercussionTrack.h"
#include "../model/RhythmPatternLibrary.h"
#include "../effects/EffectRegistry.h"
#include "../instruments/GenericInstrument.h"
#include "../instruments/GmInstrumentDescriptions.h"
#include "../instruments/Instrument.h"
#include "../playback/InputEvent.h"
#include "../playback/PlaybackControlEvent.h"
#include "../util/constants.h"
#include "../util/Utf8.h"
#include <cellui/Markdown.h>
#include "ContextMenu.h"
#include "RoutingText.h"
#include "StyleProvider.h"

#include <algorithm>
#include <unordered_map>
#include <fmt/core.h>

using namespace std;

namespace {

// The description shown for a Song > Instruments (pool) row - a custom
// authored one (Instrument::getDescription()) if present, else, for a
// GenericInstrument slot, whatever its resolved SoundFont/taxonomy entry
// says (GmInstrumentDescriptions.h, keyed by its own `from`); empty if
// neither applies (e.g. an Oscillator slot with nothing authored).
string poolInstrumentDescription(const Track * instrument) {
  if (auto * generic = dynamic_cast<const GenericInstrument *>(instrument)) {
    if (!generic->getDescription().empty()) return generic->getDescription();
    if (auto * inherited = findGmInstrumentDescription(generic->getFrom())) return inherited;
    return {};
  }
  if (auto * plain = dynamic_cast<const Instrument *>(instrument)) return plain->getDescription();
  return {};
}

bool holdsTracks(const Track & track) {
  return track.getType() == TrackType::GROUP || track.getType() == TrackType::EFFECT;
}

// The track that has `id` directly under it (null for the master and for no such track), and where.
pair<const Track *, int> parentOf(const Track & track, int id) {
  auto & children = track.getChildren();
  for (size_t i = 0; i < children.size(); i++) {
    if (children[i]->getInternalId() == id) return {&track, static_cast<int>(i)};
    if (auto found = parentOf(*children[i], id); found.first) return found;
  }
  return {nullptr, -1};
}

// The group or effect the track is in, null at the top.
const Track * containerOf(const Track & master, int id) {
  auto parent = parentOf(master, id).first;
  return parent != &master ? parent : nullptr;
}

// The group or effect just before the track among its siblings, or null.
const Track * containerAbove(const Track & master, int id) {
  auto [parent, index] = parentOf(master, id);
  if (!parent || index < 1) return nullptr;
  auto & above = parent->getChild(index - 1);
  return holdsTracks(above) ? &above : nullptr;
}

} // namespace

bool
OutlineView::render(const StyleProvider & styles, bool refresh, bool focused) {
  bool render_all = refresh;
  auto & song = getController().getSong();

  buildRows();

  // A click released over another widget never reaches this one.
  if (!focused && click_pending_) {
    click_pending_ = false;
    pressed_ = ClickTarget();
    details_dirty_ = true;
  }

  // The tree is a plane of its own between the heading and the button bar,
  // which are drawn on the overlay, and only the tree scrolls by parts of a
  // row.
  if (!panel_ready_) {
    panel_ready_ = true;
    getPlane().setMouseCursor(cellui::MouseCursor::POINTER);
    getPlane().makeTransparent();
    getPlane().moveToTop();
    overlay_ = getPlane().createChild();
    overlay_->makeTransparent();
    bar_ = getPlane().createChild();
    bar_->setCornerRadius(kBarCornerRadius);
  }
  placeChild(*overlay_, 0, 0);
  if (overlay_->getDim() != getDim()) overlay_->resize(getDim().first, getDim().second);
  bar_->setVisible(buttonBarRows() > 0);
  if (buttonBarRows() > 0) {
    placeChild(*bar_, buttonBarTop(), 0);
    if (bar_->getDim() != std::pair{buttonBarRows(), getDim().second}) bar_->resize(buttonBarRows(), getDim().second);
  }
  auto tree_rows = treeRows();
  tree_.resize(tree_rows, getDim().second).placeIn(getPlane(), kTreeTop, 0);
  if (tree_rows != tree_area_rows_ && tree_.cursor() >= 0) tree_.setCursor(tree_.cursor());
  tree_area_rows_ = tree_rows;
  tree_.setVisible(true);
  // Preserve the original focus-time selection and navigation semantics.
  if (focused && tree_.view().pressed() < 0) tree_.view().ensureCursor();
  tree_.setFocused(focused);
  // First layout can occur after setRows() rendered into a zero-sized
  // tree. Rendering here also keeps its own plane current on layout.
  if (refresh) tree_.view().invalidate();
  tree_.render();

  if (song.getMajorVersion() != current_song_version_ || focused != current_focused_) render_all = true;
  bool cursor_changed = tree_.cursor() != current_cursor_row_;

  bool need_refresh = false;
  // The button bar depends on which row the cursor is
  // on (a different kind may show completely different actions, or none), so
  // it is drawn again whenever the cursor, the row's details (the target-track
  // picker committing a choice, the details dialog opening or closing) or the view
  // changed.
  if (render_all || cursor_changed || details_dirty_) {
    swapPlane(overlay_, false);  // not owned: it must not take the tree's pointer events
    erase();
    renderHeading(styles);
    swapPlane(overlay_, false);
    if (buttonBarRows() > 0) {
      swapPlane(bar_, false);
      renderButtonBar(styles);
      swapPlane(bar_, false);
    }
    renderInfoDialog(styles);
    need_refresh = true;
  }

  current_song_version_ = song.getMajorVersion();
  current_cursor_row_ = tree_.cursor();
  current_focused_ = focused;
  details_dirty_ = false;

  return need_refresh;
}

// The tracks in `parent`, each followed by those in it.
void OutlineView::appendTrackRows(const Track & parent, const SongStructure & structure, int level) {
  auto & song = getController().getSong();
  // "T<N>" (N = color_ordinal_, the same 0-based, color-eligible-leaf-only
  // count PatternEditor/ClipGrid/ArrangementGrid already show next to
  // this exact track elsewhere - see PatternEditor.cpp's own header-row
  // comment) followed by the artist's own name, mirroring that same
  // convention exactly; a Group or Effect, not itself color-eligible, has
  // just its name, or what it is.
  unordered_map<string, int> used;
  unordered_map<string, int> used_routes;
  for (auto & track : parent.getChildren()) {
    auto & baseline = structure.getBaselineInfo(track->getInternalId());
    string label;
    if (baseline.color_ordinal_ >= 0) {
      label = "T" + to_string(baseline.color_ordinal_);
      if (!track->getName().empty()) label += " " + track->getName();
    } else if (track->getType() == TrackType::EFFECT) {
      label = effectDisplayName(*track);
    } else {
      label = track->getDisplayName();
      if (label.empty()) label = "Group";
    }
    // The tree knows a row by its label among its siblings.
    if (auto count = ++used[label]; count > 1) label += " " + to_string(count);
    outline_row_s row;
    row.level = level;
    row.type = track->getType();
    row.kind = OutlineRowKind::TRACK;
    row.label = label;
    row.ref_id = track->getInternalId();
    all_.push_back(std::move(row));
    if (auto playable = dynamic_cast<const InstrumentTrack *>(track.get())) {
      auto add = [&](int owner, bool from_instrument) {
        const auto routings = song.getRoutings(owner);
        for (size_t at = 0; at < routings.size(); at++) {
          outline_row_s routing;
          routing.level = level + 1;
          routing.type = track->getType();
          routing.kind = OutlineRowKind::ROUTING;
          routing.label = routingtext::describe(routings[at], from_instrument);
          if (auto count = ++used_routes[routing.label]; count > 1) routing.label += " " + to_string(count);
          routing.ref_id = track->getInternalId();
          routing.route_owner = owner;
          routing.route_index = static_cast<int>(at);
          all_.push_back(std::move(routing));
        }
      };
      used_routes.clear();
      if (auto pooled = song.getInstrumentPool().getByIndex(playable->getInstrumentId())) add(pooled->getInternalId(), true);
      add(track->getInternalId(), false);
    }
    appendTrackRows(*track, structure, level + 1);
  }
}

void OutlineView::buildRows() {
  auto & song = getController().getSong();
  auto & instrument_provider = getController().getInstrumentProvider();

  all_.clear();
  all_.push_back({0, TrackType::MASTER, OutlineRowKind::SECTION, "Song"});
  all_.push_back({1, TrackType::UNKNOWN, OutlineRowKind::SECTION, "Instruments"});
  for (size_t i = 0; i < song.getInstrumentPool().getInstruments().size(); i++) {
    auto & instrument = *(song.getInstrumentPool().getInstruments()[i]);
    outline_row_s row;
    row.level = 2;
    row.type = TrackType::INSTRUMENT;
    row.kind = OutlineRowKind::POOL_INSTRUMENT;
    row.label = instrument.getDisplayName();
    row.ref_id = static_cast<int>(i);
    all_.push_back(std::move(row));
  }
  all_.push_back({1, TrackType::UNKNOWN, OutlineRowKind::SECTION, "Tracks"});
  appendTrackRows(song.getMasterTrack(), SongStructure(song), 2);
  all_.push_back({0, TrackType::UNKNOWN, OutlineRowKind::SECTION, "Library"});
  // One level-1 heading per RhythmPatternTemplate::group actually present
  // (today just "Rhythms") - a direct child of Library, not nested under
  // any further "Clips" grouping (there's nothing else under that name to
  // group it with) - derived from the library itself rather than
  // hardcoded, so a future group (e.g. a bass-line companion) shows up
  // here without touching this loop. Relies on same-group entries being
  // stored contiguously in getRhythmPatternLibrary()'s own table (they
  // are, by construction) rather than sorting/grouping them itself.
  {
    string current_group;
    for (auto & pattern : getRhythmPatternLibrary()) {
      if (pattern.group != current_group) {
        current_group = pattern.group;
        all_.push_back({1, TrackType::UNKNOWN, OutlineRowKind::SECTION, current_group});
      }
      outline_row_s row;
      row.level = 2;
      row.kind = OutlineRowKind::LIBRARY_RHYTHM;
      row.label = pattern.name;
      row.ref_name = pattern.name;
      all_.push_back(std::move(row));
    }
  }
  // Empty for now - synthesized ambient textures (waves, campfire,
  // thunder, rain, ...) belong here once that content exists; no entries
  // yet.
  all_.push_back({1, TrackType::UNKNOWN, OutlineRowKind::SECTION, "Ambience"});
  all_.push_back({1, TrackType::UNKNOWN, OutlineRowKind::SECTION, "Instruments"});
  // The curated taxonomy paths (e.g. "piano.acoustic.grand"), not
  // getInstruments()'s own "native:"-namespaced SF2 preset names - see
  // InstrumentProvider::getTaxonomyPaths()'s own doc comment. Sorted:
  // unordered_map iteration order is otherwise arbitrary (and would
  // reshuffle every render besides).
  vector<string> library_paths;
  library_paths.reserve(instrument_provider.getTaxonomyPaths().size());
  for (auto & [ path, instrument ] : instrument_provider.getTaxonomyPaths()) library_paths.push_back(path);
  sort(library_paths.begin(), library_paths.end());
  for (auto & path : library_paths) {
    outline_row_s row;
    row.level = 2;
    row.type = TrackType::INSTRUMENT;
    row.kind = OutlineRowKind::LIBRARY_INSTRUMENT;
    row.label = path;
    row.ref_name = path;
    all_.push_back(std::move(row));
  }

  std::vector<cellui::TreeRow> tree_rows;
  tree_rows.reserve(all_.size());
  for (auto & row : all_) tree_rows.push_back({row.level, row.label, row.kind == OutlineRowKind::SECTION});
  tree_.setRows(std::move(tree_rows));
}
int
OutlineView::treeRows() const {
  // Everything between the heading and the button bar.
  return std::max(0, getDim().first - kTreeTop - buttonBarRows());
}
int
OutlineView::buttonBarRows() const {
  // Fixed, so the tree's area (and the cursor's edge in it) does not move with the row's kind.
  return std::clamp(getDim().first - kTreeTop, 0, kButtonBarRows);
}

void
OutlineView::renderHeading(const StyleProvider & styles) {
  auto cols = getDim().second;

  setFgColor(styles.window_accent_fg_color);
  setBgColor(styles.heading_bg_color);
  putstr(0, 0, string(static_cast<size_t>(cols), ' '));
  putText(0, 1, std::max(0, cols - 1), "Outline", cellui::TextStyle{cellui::TextFont::PROPORTIONAL, cellui::TextOverflow::CLIP, cellui::TextFace{600}});
}

// The details dialog's text for `row`, as Markdown: a heading, an optional
// hint and the description. Empty when the row has none.
string
OutlineView::infoMarkdown(const outline_row_s & row) const {
  string title, hint, description;
  switch (row.kind) {
  case OutlineRowKind::POOL_INSTRUMENT:
    title = row.label;
    hint = "Play note keys to preview";
    description = poolInstrumentDescription(getController().getSong().getInstrumentPool().getByIndex(row.ref_id));
    break;
  case OutlineRowKind::LIBRARY_INSTRUMENT: {
    auto name = libraryInstrumentName(row.ref_name);
    title = name.empty() ? row.label : name;
    hint = "Play note keys to preview";
    if (auto * found = findGmInstrumentDescription(row.ref_name)) description = found;
    break;
  }
  case OutlineRowKind::LIBRARY_RHYTHM:
    title = row.label;
    if (auto * pattern = findRhythmPattern(row.ref_name)) {
      description = pattern->description;
      if (pattern->swing > swing::kStraight) description += " Swing " + std::to_string(pattern->swing) + "%.";
    }
    break;
  case OutlineRowKind::TRACK:
  case OutlineRowKind::ROUTING:
  case OutlineRowKind::SECTION:
    return "";
  }
  string text = "# " + cellui::markdown::escape(title) + "\n";
  if (!hint.empty()) text += "\n*" + cellui::markdown::escape(hint) + "*\n";
  if (!description.empty()) text += "\n" + cellui::markdown::escape(description) + "\n";
  return text;
}

vector<OutlineView::ButtonPlacement>
OutlineView::placeButtons(const outline_row_s & row) const {
  auto cols = std::max(0, getDim().second - 2 * kBarPadding);
  vector<pair<DetailsAction, string>> buttons;
  for (auto & line : buildDetailsLines(row)) buttons.push_back({ line.action, line.text });
  if (!infoMarkdown(row).empty()) buttons.push_back({ DetailsAction::TOGGLE_INFO, keyChip("outline-info", "?") + " Info" });

  vector<ButtonPlacement> placed;
  int bar_row = 0, x = 0;
  for (auto & [ action, text ] : buttons) {
    auto text_width = std::min(Utf8::displayWidth(text), cols);
    if (x > 0 && x + text_width > cols) {
      bar_row++;
      x = 0;
    }
    if (bar_row >= kButtonBarRows) break;
    placed.push_back({ bar_row, x, action, Utf8::truncateToWidth(text, cols) });
    x += text_width + 1;
  }
  return placed;
}

void
OutlineView::renderButtonBar(const StyleProvider & styles) {
  auto cols = getDim().second;

  // The tree's surface, set apart by a border, hatched where nothing is written. The panel is swapped in while it
  // is drawn.
  erase();
  getPlane().setHatch(cellui::Hatch{styles.panel_border_color, styles.window_bg_color});
  getPlane().setBorder(styles.panel_border_color, kBarBorderWidth);

  // Every button's own text is "[Key] Label": the "[Key]" part is a coloured chip, so it reads as the pressable
  // key. The label is written word by word, so the hatching runs through its spaces too. A label may hold a
  // multibyte glyph, but ']' and the space are ASCII, so finding them by byte is safe.
  auto draw_button = [&](int row, int col, const string & text, const cellui::Color & chip_bg) {
    auto bracket_end = text.find(']');
    auto key_part = bracket_end != string::npos ? text.substr(0, bracket_end + 1) : string();
    auto rest_part = text.substr(key_part.size());
    setFgColor(styles.button_fg_color);
    setBgColor(chip_bg);
    putstr(row, col, key_part);
    setFgColor(styles.window_fg_color);
    setBgColor(styles.window_bg_color);
    auto rest_col = col + Utf8::displayWidth(key_part);
    for (size_t start = rest_part.find_first_not_of(' '); start != string::npos;) {
      auto end = std::min(rest_part.find(' ', start), rest_part.size());
      putstr(row, rest_col + Utf8::displayWidth(rest_part.substr(0, start)), rest_part.substr(start, end - start));
      start = rest_part.find_first_not_of(' ', end);
    }
  };

  // Before focus, show the available navigation commands rather than
  // pretending that a row has been selected.
  if (!cursorRow()) {
    draw_button(0, kBarPadding, Utf8::truncateToWidth(keyChip("tree-next", "Down") + " Navigate", std::max(0, cols - 2 * kBarPadding)),
                styles.key_go_bg_color);
    return;
  }
  for (auto & button : placeButtons((*cursorRow()))) {
    if (pressed_.action == button.action) {
      setFgColor(styles.button_fg_color);
      setBgColor(styles.button_pressed_bg_color);
      putstr(button.row, kBarPadding + button.x, button.text);
      continue;
    }
    const cellui::Color * chip_bg = &styles.key_info_bg_color;
    switch (button.action) {
      case DetailsAction::ADD_TO_SONG:
        chip_bg = &styles.key_go_bg_color;
        break;
      case DetailsAction::PREVIEW:
        chip_bg = &styles.key_play_bg_color;
        break;
      case DetailsAction::STOP:
      case DetailsAction::DELETE:
        chip_bg = &styles.key_stop_bg_color;
        break;
      case DetailsAction::TOGGLE_TARGET_PICKER:
        chip_bg = &styles.key_pick_bg_color;
        break;
      case DetailsAction::TOGGLE_INFO:
      case DetailsAction::ADD_EFFECT:
      case DetailsAction::ROUTINGS:
      case DetailsAction::EFFECT_SETTINGS:
      case DetailsAction::MOVE_UP:
      case DetailsAction::MOVE_DOWN:
      case DetailsAction::PROMOTE:
      case DetailsAction::DEMOTE:
        break;
    }
    draw_button(button.row, kBarPadding + button.x, button.text, *chip_bg);
  }
}

void
OutlineView::closeInfoDialog() {
  info_open_ = false;
  info_dialog_.close();
}

void
OutlineView::renderInfoDialog(const StyleProvider & styles) {
  string text;
  if (info_open_ && cursorRow()) {
    text = infoMarkdown((*cursorRow()));
  }
  if (text.empty()) {
    info_dialog_.close();
    return;
  }

  // Centered on the screen, made from the plane that holds the widget so the panel's edge does not clip it.
  info_dialog_.show(overlayParent(), "Details", text, std::min(kInfoDialogWidth, screen_cols_), screen_rows_);
  info_dialog_.center(screen_rows_, screen_cols_);
}

// The instrument's own name (a SoundFont's preset name, without the
// registry's namespace prefix) - empty when it has none.
string
OutlineView::libraryInstrumentName(const string & ref_name) const {
  auto & provider = getController().getInstrumentProvider();
  shared_ptr<Track> instrument = provider.tryGetByLiteralName(ref_name);
  if (!instrument) instrument = provider.resolvePath(ref_name);
  if (!instrument) return "";
  auto name = instrument->getName();
  constexpr string_view kNativePrefix = "native:";
  if (name.compare(0, kNativePrefix.size(), kNativePrefix) == 0) name = name.substr(kNativePrefix.size());
  return name;
}

vector<DetailsLine>
OutlineView::buildDetailsLines(const outline_row_s & row) const {
  vector<DetailsLine> lines;
  switch (row.kind) {
    case OutlineRowKind::ROUTING:
      lines.push_back({keyChip("outline-routings", "Enter") + " Edit", DetailsAction::ROUTINGS});
      lines.push_back({keyChip("outline-delete-row", "Del") + " Remove", DetailsAction::DELETE});
      break;
    case OutlineRowKind::TRACK:
      lines.push_back({keyChip("outline-delete-row", "Del") + (row.type == TrackType::EFFECT ? " Remove" : " Delete"), DetailsAction::DELETE});
      break;
    case OutlineRowKind::POOL_INSTRUMENT:
      lines.push_back({keyChip("outline-delete-row", "Del") + " Delete", DetailsAction::DELETE});
      lines.push_back({keyChip("outline-stop-preview", "a") + " Stop", DetailsAction::STOP});
      break;
    case OutlineRowKind::LIBRARY_INSTRUMENT:
      lines.push_back({keyChip("tree-toggle-or-activate", "Enter") + " Add to Song", DetailsAction::ADD_TO_SONG});
      lines.push_back({keyChip("outline-stop-preview", "a") + " Stop", DetailsAction::STOP});
      break;
    case OutlineRowKind::LIBRARY_RHYTHM:
      lines.push_back({keyChip("tree-toggle-or-activate", "Enter") + " Add to Song", DetailsAction::ADD_TO_SONG});
      // Shows Add to Song's own current destination - 't' or a click opens
      // a real floating picker plane over this one to change it
      // (openTargetPicker()), always this row's own fixed screen position
      // (that method relies on it staying exactly the second line here).
      lines.push_back({keyChip("outline-choose-target-track", "t") + " Target: " + targetTrackLabel(resolveTargetTrackId()), DetailsAction::TOGGLE_TARGET_PICKER});
      lines.push_back({keyChip("outline-preview-rhythm", "p") + " Preview", DetailsAction::PREVIEW});
      lines.push_back({keyChip("outline-stop-preview", "a") + " Stop", DetailsAction::STOP});
      break;
    case OutlineRowKind::SECTION:
      break;
  }
  return lines;
}
void
OutlineView::addSelectedLibraryInstrumentToPool() {
  if (!cursorRow()) return;
  auto & row = (*cursorRow());
  if (row.kind != OutlineRowKind::LIBRARY_INSTRUMENT) return;

  auto instrument = make_unique<GenericInstrument>();
  instrument->setFrom(row.ref_name);
  // Resolved right away (not left for the next song load) so it's
  // immediately usable - matches Song::open()'s own load-then-prepare
  // contract for every other pool entry (see GenericInstrument::prepare()'s
  // own doc comment).
  instrument->prepare(getController().getInstrumentProvider());
  auto & song = getController().getSong();
  song.addInstrument(std::move(instrument));
  // Heard from the next note on, so its tables are built here, not on the audio thread.
  getController().prewarmSongInstruments(song);
}

vector<const outline_row_s *>
OutlineView::compatibleTargetTrackRows() const {
  vector<const outline_row_s *> rows;
  for (auto & candidate : all_) {
    if (candidate.kind == OutlineRowKind::TRACK && candidate.type == TrackType::PERCUSSION_CONTROL) rows.push_back(&candidate);
  }
  return rows;
}

int
OutlineView::resolveTargetTrackId() const {
  if (selected_target_track_id_ == kNewTrackTargetId) return kNewTrackTargetId;
  for (auto * candidate : compatibleTargetTrackRows()) {
    if (candidate->ref_id == selected_target_track_id_) return selected_target_track_id_;
  }
  auto candidates = compatibleTargetTrackRows();
  return candidates.empty() ? kNewTrackTargetId : candidates.front()->ref_id;
}

string
OutlineView::targetTrackLabel(int track_id) const {
  auto label = track_id != kNewTrackTargetId ? rowLabel(track_id) : string();
  return label.empty() ? "New track" : label;
}

void
OutlineView::openTargetPicker() {
  if (!choose_) return;

  // The compatible tracks, then "New track"; starts on the current choice.
  std::vector<std::pair<std::string, int>> entries;
  auto target_id = resolveTargetTrackId();
  auto current = -1;
  for (auto * candidate : compatibleTargetTrackRows()) {
    if (candidate->ref_id == target_id) current = static_cast<int>(entries.size());
    entries.push_back({candidate->label, candidate->ref_id});
  }
  if (current < 0) current = static_cast<int>(entries.size());
  entries.push_back({"New track", kNewTrackTargetId});
  choose_("Target track", std::move(entries), current, [this](const int & track_id) { applyTargetPickerSelection(track_id); });
}

void OutlineView::applyTargetPickerSelection(int track_id) {
  selected_target_track_id_ = track_id;
  details_dirty_ = true; // the "[t] Target: ..." line's own text just changed with no cursor move to otherwise trigger a redraw
}

void
OutlineView::addSelectedLibraryRhythmToSong() {
  if (!cursorRow()) return;
  auto & row = (*cursorRow());
  if (row.kind != OutlineRowKind::LIBRARY_RHYTHM) return;
  auto * pattern = findRhythmPattern(row.ref_name);
  if (!pattern) return;

  auto & song = getController().getSong();
  Song::Edit edit(song, "add rhythm to song");

  // The target track picker's own current choice (see this class's own
  // header comment) - an existing PercussionTrack, or a freshly
  // created one (the same plain default-constructed PercussionTrack
  // "add-percussion-track", PatternEditor.cpp, itself creates) if it
  // resolves to kNewTrackTargetId.
  auto target_id = resolveTargetTrackId();
  const Track * percussion_track = nullptr;
  if (target_id != kNewTrackTargetId) {
    percussion_track = song.getMasterTrack().getChildByInternalId(target_id);
  }
  if (!percussion_track) percussion_track = &song.addTrack(make_unique<PercussionTrack>());
  // Sticks the picker to whatever track actually got used - covers both
  // "resolved to kNewTrackTargetId because nothing existed yet" and "the
  // user explicitly picked New track" alike, so a second Add to Song
  // reuses this same fresh track instead of creating yet another one.
  selected_target_track_id_ = percussion_track->getInternalId();

  Clip clip(percussion_track->getInternalId());
  clip.setName(pattern->name);
  clip.setLength(pattern->length);
  auto & leaf_pattern = clip.getLeafPattern();
  // Hits landing on the same row become successive note columns - this
  // engine's own polyphony convention (a chord/simultaneous drum hits are
  // never one Note, they're several notes in the same row's own distinct
  // columns), exactly how two real, simultaneously-authored notes already
  // coexist in any ordinary pattern.
  unordered_map<int, int> next_column_by_row;
  for (auto & hit : pattern->hits) {
    auto & column = next_column_by_row[hit.row];
    leaf_pattern.setNote(hit.row, column, Note(hit.note, hit.velocity));
    column++;
  }
  // The clip lands in the scene at the end of the track's clip list; a
  // scene with a time signature of its own keeps it.
  auto scene = static_cast<int>(song.getClips(percussion_track->getInternalId()).size());
  song.addClip(std::move(clip));
  if (!song.getSceneTimeSignature(scene).isSet()) {
    song.setSceneTimeSignature(scene, {pattern->time_numerator, pattern->time_denominator});
  }

  // A swung rhythm brings its swing along (overwriting the song's); a
  // straight one leaves the song's swing alone.
  if (pattern->swing > swing::kStraight && song.getSwing() != pattern->swing) {
    getController().setSwing(pattern->swing);
  }
}

void
OutlineView::deleteSelectedRow() {
  if (!cursorRow()) return;
  auto & row = (*cursorRow());
  auto & song = getController().getSong();

  if (row.kind == OutlineRowKind::TRACK) {
    // An effect's tracks outlive it. The last playable track stays (Song::removeTrack() refuses it).
    const bool removed = row.type == TrackType::EFFECT ? song.unwrapTrack(row.ref_id) : song.removeTrack(row.ref_id);
    auto recording = getController().getRecordingTrackId();
    if (removed && recording > 0 && !song.getMasterTrack().getChildByInternalId(recording)) getController().setRecordingTrackId(0);
  } else if (row.kind == OutlineRowKind::ROUTING) {
    auto routings = song.getRoutings(row.route_owner);
    if (row.route_index < static_cast<int>(routings.size())) {
      routings.erase(routings.begin() + row.route_index);
      song.setRoutings(row.route_owner, routings);
    }
  } else if (row.kind == OutlineRowKind::POOL_INSTRUMENT) {
    song.removeInstrument(row.ref_id);
  }
}

void OutlineView::openEffectPicker() {
  if (!choose_ || !cursorRow() || cursorRow()->kind != OutlineRowKind::TRACK) return;
  vector<pair<string, int>> entries;
  for (auto & descriptor : effectRegistry()) entries.push_back({descriptor.name, static_cast<int>(entries.size())});
  auto track_id = cursorRow()->ref_id;
  choose_("Effect for " + cursorRow()->label, std::move(entries), 0, [this, track_id](const int & choice) {
    auto effect_id = getController().getSong().wrapTrack(track_id, makeEffect(effectRegistry()[static_cast<size_t>(choice)]));
    if (effect_id >= 0) selectRow(OutlineRowKind::TRACK, effect_id);
  });
}

void OutlineView::moveSelectedRow(int delta) {
  if (!cursorRow()) return;
  auto row = *cursorRow();
  auto & song = getController().getSong();
  if (row.kind == OutlineRowKind::POOL_INSTRUMENT) {
    if (song.moveInstrument(row.ref_id, row.ref_id + delta)) selectRow(row.kind, row.ref_id + delta);
  } else if (row.kind == OutlineRowKind::TRACK) {
    auto [parent, index] = parentOf(song.getMasterTrack(), row.ref_id);
    if (!parent || index + delta < 0) return;
    if (song.reparentTrack(row.ref_id, parent->getInternalId(), index + delta)) selectRow(row.kind, row.ref_id);
  }
}

void OutlineView::promoteSelectedRow() {
  if (!cursorRow() || cursorRow()->kind != OutlineRowKind::TRACK) return;
  auto id = cursorRow()->ref_id;
  auto & song = getController().getSong();
  auto parent = containerOf(song.getMasterTrack(), id);
  if (!parent) return;
  auto [above, index] = parentOf(song.getMasterTrack(), parent->getInternalId());
  if (above && song.reparentTrack(id, above->getInternalId(), index + 1)) selectRow(OutlineRowKind::TRACK, id);
}

void OutlineView::demoteSelectedRow() {
  if (!cursorRow() || cursorRow()->kind != OutlineRowKind::TRACK) return;
  auto id = cursorRow()->ref_id;
  auto & song = getController().getSong();
  auto into = containerAbove(song.getMasterTrack(), id);
  if (!into) return;
  auto count = static_cast<int>(into->getChildren().size());
  if (song.reparentTrack(id, into->getInternalId(), count)) selectRow(OutlineRowKind::TRACK, id);
}

bool OutlineView::openContextMenu(int screen_y, int screen_x) {
  if (!cursorRow()) return false;
  using Item = ContextMenuItem;
  auto row = *cursorRow();
  auto & song = getController().getSong();
  OpenContextMenu menu{{}, screen_y, screen_x};
  auto & items = menu.items;
  auto add_moves = [&items](int index, int count) {
    items.push_back(Item::named("Move Up", "outline-move-up"));
    items.back().enabled = index > 0;
    items.push_back(Item::named("Move Down", "outline-move-down"));
    items.back().enabled = index + 1 < count;
  };
  switch (row.kind) {
    case OutlineRowKind::TRACK: {
      auto & master = song.getMasterTrack();
      auto [parent, index] = parentOf(master, row.ref_id);
      if (!parent) return false;
      if (row.type == TrackType::EFFECT) {
        items.push_back(Item::named("Settings...", "outline-effect-settings"));
      }
      items.push_back(Item::named("Add Effect...", "outline-add-effect"));
      if (dynamic_cast<const InstrumentTrack *>(master.getChildByInternalId(row.ref_id)))
        items.push_back(Item::named("Routings...", "outline-routings"));
      items.push_back(Item::line());
      add_moves(index, static_cast<int>(parent->getChildren().size()));
      if (auto container = containerOf(master, row.ref_id)) items.push_back(Item::named("Move Out of " + rowLabel(container->getInternalId()), "outline-promote"));
      if (auto container = containerAbove(master, row.ref_id)) items.push_back(Item::named("Move Into " + rowLabel(container->getInternalId()), "outline-demote"));
      items.push_back(Item::line());
      items.push_back(Item::named(row.type == TrackType::EFFECT ? "Remove Effect" : row.type == TrackType::GROUP ? "Delete Group" : "Delete Track", "outline-delete-row"));
      break;
    }
    case OutlineRowKind::ROUTING:
      items.push_back(Item::named("Routings...", "outline-routings"));
      items.push_back(Item::named("Remove Routing", "outline-delete-row"));
      break;
    case OutlineRowKind::POOL_INSTRUMENT:
      add_moves(row.ref_id, static_cast<int>(song.getInstrumentPool().getInstruments().size()));
      items.push_back(Item::line());
      items.push_back(Item::named("Delete Instrument", "outline-delete-row"));
      break;
    case OutlineRowKind::LIBRARY_INSTRUMENT:
      items = {{"Add to Song", [this] { runDetailsAction(DetailsAction::ADD_TO_SONG); }}};
      break;
    case OutlineRowKind::LIBRARY_RHYTHM:
      items = {{"Add to Song", [this] { runDetailsAction(DetailsAction::ADD_TO_SONG); }},
               Item::named("Target: " + targetTrackLabel(resolveTargetTrackId()) + "...", "outline-choose-target-track"),
               Item::line(),
               Item::named("Preview", "outline-preview-rhythm"),
               Item::named("Stop Preview", "outline-stop-preview")};
      break;
    case OutlineRowKind::SECTION:
      return false;
  }
  if (!infoMarkdown(row).empty()) {
    items.push_back(Item::line());
    items.push_back(Item::named("Details", "outline-info"));
  }
  postToRoot(std::move(menu));
  return true;
}

void OutlineView::openContextMenuAtCursor() {
  auto [top, left] = screenPosition();
  for (int y = top + kTreeTop; y < top + getDim().first; y++) {
    if (tree_.view().rowAt(y, left) != tree_.cursor()) continue;
    openContextMenu(y, left + kMenuIndent);
    return;
  }
}

string OutlineView::rowLabel(int track_id) const {
  auto found = find_if(all_.begin(), all_.end(), [&](const outline_row_s & row) { return row.kind == OutlineRowKind::TRACK && row.ref_id == track_id; });
  return found != all_.end() ? found->label : string();
}

void OutlineView::selectRow(OutlineRowKind kind, int ref_id) {
  buildRows();
  auto found = find_if(all_.begin(), all_.end(), [&](const outline_row_s & row) { return row.kind == kind && row.ref_id == ref_id; });
  if (found == all_.end()) return;
  auto source = static_cast<int>(found - all_.begin());
  auto & view = tree_.view();
  // Each pass opens the innermost shown heading over it, and shows at least one level more.
  while (view.shownIndex(source) < 0) {
    auto above = source;
    for (int i = source - 1; i >= 0 && view.shownIndex(above) < 0; i--) {
      if (all_[static_cast<size_t>(i)].level < all_[static_cast<size_t>(above)].level) above = i;
    }
    auto shown = view.shownIndex(above);
    if (shown < 0 || !view.collapsed(shown)) return;
    view.toggle(shown);
  }
  tree_.setCursor(view.shownIndex(source));
  details_dirty_ = true;
}

int OutlineView::sourceRowAt(int screen_y, int screen_x) const {
  return tree_.view().sourceIndex(tree_.view().rowAt(screen_y, screen_x));
}

void OutlineView::connectDragging() {
  using cellui::EventContext;
  using cellui::Handled;
  using cellui::Phase;
  connections_.push_back(on<cellui::MouseDown>([this](const cellui::MouseDown & e, EventContext &) {
    drag_candidate_.reset();
    if (e.button == 3) {
      // The menu is about the row under the pointer, so the cursor goes there.
      auto shown = info_open_ ? -1 : tree_.view().rowAt(e.row, e.col);
      if (shown < 0) return Handled::no;
      tree_.setCursor(shown);
      details_dirty_ = true;
      return openContextMenu(e.row, e.col) ? Handled::yes : Handled::no;
    }
    auto source = e.button == 1 && !info_open_ ? sourceRowAt(e.row, e.col) : -1;
    if (source >= 0) {
      auto kind = all_[static_cast<size_t>(source)].kind;
      if (kind == OutlineRowKind::TRACK || kind == OutlineRowKind::POOL_INSTRUMENT) drag_candidate_ = DragCandidate{source, e.y, e.x};
    }
    return Handled::no;
  },
                                               Phase::capture));
  connections_.push_back(on<cellui::MouseMove>([this](const cellui::MouseMove & e, EventContext &) {
    if (!drag_candidate_ || !(e.buttons & 1u) || !cellui::dragStarted(drag_candidate_->y, drag_candidate_->x, e.y, e.x)) return Handled::no;
    return startRowDrag(e) ? Handled::yes : Handled::no;
  },
                                               Phase::capture));
  connections_.push_back(on<cellui::MouseUp>([this](const cellui::MouseUp &, EventContext &) {
    drag_candidate_.reset();
    return Handled::no;
  },
                                             Phase::capture));
  connections_.push_back(on<cellui::DragOver>([this](const cellui::DragOver & e, EventContext &) { return dragOver(e) ? Handled::yes : Handled::no; }));
  connections_.push_back(on<cellui::Drop>([this](const cellui::Drop & e, EventContext &) { return drop(e) ? Handled::yes : Handled::no; }));
  // Said to the widget that was under the pointer, the tree.
  connections_.push_back(tree_.on<cellui::DragLeave>([this](const cellui::DragLeave &, EventContext &) {
    showDropTarget(-1);
    return Handled::no;
  }));
  connections_.push_back(on<cellui::DragMove>([this](const cellui::DragMove & e, EventContext &) {
    if (ghost_) {
      ghost_->setAccepted(e.accepted);
      ghost_->moveTo(e.y, e.x);
    }
    return Handled::yes;
  }));
  connections_.push_back(on<cellui::DragEnd>([this](const cellui::DragEnd &, EventContext &) {
    ghost_.reset();
    return Handled::yes;
  }));
}

// A ghost of the row's name follows the pointer.
bool OutlineView::startRowDrag(const cellui::MouseMove & e) {
  if (!drag_candidate_) return false;
  auto candidate = *drag_candidate_;
  drag_candidate_.reset();
  if (candidate.source_row >= static_cast<int>(all_.size())) return false;
  auto row = all_[static_cast<size_t>(candidate.source_row)];
  auto payload = row.kind == OutlineRowKind::TRACK ? cellui::DragPayload{"track", TrackDrag{row.ref_id}}
                                                   : cellui::DragPayload{"instrument", PoolInstrumentDrag{row.ref_id}};
  if (postToRoot(cellui::StartDrag{this, std::move(payload)}) != cellui::Handled::yes) return false;
  showDropTarget(-1); // the press that began it
  auto width = std::clamp(Utf8::displayWidth(row.label) + 2, 3, std::max(3, getDim().second));
  ghost_ = make_unique<cellui::DragGhost>(overlayParent(), 1, width, e.y - static_cast<float>(e.row), 1.0f, [label = row.label, width](cellui::Plane & plane, int y, int x, bool) {
    auto & styles = ::synthStyles(plane);
    plane.setLift(styles.theme.elevation.card);
    plane.setFgColor(styles.window_accent_fg_color);
    plane.setBgColor(styles.heading_bg_color);
    plane.putstr(y, x, string(static_cast<size_t>(width), ' '));
    plane.putText(y, x + 1, width - 1, label, cellui::TextStyle{cellui::TextFont::PROPORTIONAL, cellui::TextOverflow::ELLIPSIS});
  });
  ghost_->moveTo(e.y, e.x);
  return true;
}

optional<OutlineView::TrackPlace>
OutlineView::trackDropPlace(int track_id, int source_row) const {
  if (source_row < 0) return nullopt;
  auto & song = getController().getSong();
  auto & master = song.getMasterTrack();
  auto & row = all_[static_cast<size_t>(source_row)];
  TrackPlace place{master.getInternalId(), static_cast<int>(master.getChildren().size())};
  if (row.kind == OutlineRowKind::TRACK) {
    auto onto = master.getChildByInternalId(row.ref_id);
    if (!onto) return nullopt;
    if (row.ref_id != track_id && holdsTracks(*onto)) {
      place = {row.ref_id, static_cast<int>(onto->getChildren().size())};
    } else {
      auto [parent, index] = parentOf(master, row.ref_id);
      if (!parent) return nullopt;
      place = {parent->getInternalId(), index};
    }
  } else if (source_row + 1 >= static_cast<int>(all_.size()) || all_[static_cast<size_t>(source_row) + 1].kind != OutlineRowKind::TRACK) {
    return nullopt; // not the Tracks heading, which always has a track after it
  }
  if (!song.canReparentTrack(track_id, place.parent_id)) return nullopt;
  return place;
}

bool OutlineView::acceptsDrop(const cellui::DragPayload & payload, int source_row) const {
  if (source_row < 0) return false;
  if (auto * track = payload.get<TrackDrag>()) return trackDropPlace(track->track_id, source_row).has_value();
  return payload.get<PoolInstrumentDrag>() && all_[static_cast<size_t>(source_row)].kind == OutlineRowKind::POOL_INSTRUMENT;
}

// The row a drop would act on is shown as a pressed one is.
void OutlineView::showDropTarget(int shown_row) {
  tree_.view().setPressed(shown_row);
  tree_.render();
}

bool OutlineView::dragOver(const cellui::DragOver & e) {
  auto accepted = acceptsDrop(e.payload, sourceRowAt(e.row, e.col));
  showDropTarget(accepted ? tree_.view().rowAt(e.row, e.col) : -1);
  return accepted;
}

bool OutlineView::drop(const cellui::Drop & e) {
  auto source = sourceRowAt(e.row, e.col);
  showDropTarget(-1);
  if (!acceptsDrop(e.payload, source)) return false;
  auto & song = getController().getSong();
  if (auto * track = e.payload.get<TrackDrag>()) {
    auto place = trackDropPlace(track->track_id, source);
    if (place && song.reparentTrack(track->track_id, place->parent_id, place->index)) getController().log("Moved track");
    selectRow(OutlineRowKind::TRACK, track->track_id);
  } else if (auto * instrument = e.payload.get<PoolInstrumentDrag>()) {
    auto to = all_[static_cast<size_t>(source)].ref_id;
    if (song.moveInstrument(instrument->index, to)) getController().log("Moved instrument");
    selectRow(OutlineRowKind::POOL_INSTRUMENT, to);
  }
  return true;
}

void
OutlineView::runDetailsAction(DetailsAction action) {
  switch (action) {
    case DetailsAction::ADD_EFFECT:
      openEffectPicker();
      break;
    case DetailsAction::EFFECT_SETTINGS:
      if (auto row = cursorRow(); row && row->kind == OutlineRowKind::TRACK && row->type == TrackType::EFFECT && open_settings_) open_settings_(int{row->ref_id});
      break;
    case DetailsAction::ROUTINGS:
      if (auto row = cursorRow(); row && (row->kind == OutlineRowKind::ROUTING || row->kind == OutlineRowKind::TRACK) && open_routings_) open_routings_(int{row->ref_id});
      break;
    case DetailsAction::MOVE_UP:
      moveSelectedRow(-1);
      break;
    case DetailsAction::MOVE_DOWN:
      moveSelectedRow(1);
      break;
    case DetailsAction::PROMOTE:
      promoteSelectedRow();
      break;
    case DetailsAction::DEMOTE:
      demoteSelectedRow();
      break;
    case DetailsAction::DELETE:
      deleteSelectedRow();
      break;
    case DetailsAction::ADD_TO_SONG:
      // Exactly one of these actually does anything, depending on which
      // kind of Library row the cursor is on - both no-op harmlessly
      // otherwise (see each one's own guard).
      addSelectedLibraryInstrumentToPool();
      addSelectedLibraryRhythmToSong();
      break;
    case DetailsAction::PREVIEW:
      // Only a Library > Rhythms row actually has a PREVIEW action to run
      // (see buildDetailsLines()) - a Library > Instruments row's own
      // preview is driven by note keys instead, not this action, so
      // there's nothing to guard against here beyond the row still
      // actually being a rhythm.
      if (cursorRow() &&
          (*cursorRow()).kind == OutlineRowKind::LIBRARY_RHYTHM) {
        auto & name = (*cursorRow()).ref_name;
        getController().getPlaybackEventQueue().push(make_unique<PlaybackControlEvent>(PlaybackControlEvent::PREVIEW_RHYTHM, name));
      }
      break;
    case DetailsAction::STOP:
      held_preview_key_ = -1;
      getController().chordPlayer().stopAll();
      getController().sendNoteEvent(make_unique<PlaybackControlEvent>(PlaybackControlEvent::PREVIEW_STOP));
      break;
    case DetailsAction::TOGGLE_TARGET_PICKER:
      openTargetPicker();
      break;
    case DetailsAction::TOGGLE_INFO:
      info_open_ = !info_open_;
      details_dirty_ = true;
      break;
  }
}

bool OutlineView::handleClick(int screen_y, int screen_x, bool release) {
  // Resolved on release only, matching cellui::Spinner's own click convention.
  // A press - and each drag while held, which arrives as another press -
  // shows what is under the mouse as pressed, and holds off placing a
  // cursor on focus, which the release does instead.
  auto target = hitTest(screen_y, screen_x);
  if (!release) {
    click_pending_ = true;
    pressed_ = target;
    details_dirty_ = true;
    return true;
  }
  auto pressed = pressed_;
  click_pending_ = false;
  pressed_ = ClickTarget();
  details_dirty_ = true;

  // Only what was shown pressed - a terminal that doesn't report drags never
  // moved it here.
  if (target.action && target == pressed) runDetailsAction(*target.action);
  return true;
}

OutlineView::ClickTarget
OutlineView::hitTest(int screen_y, int screen_x) const {
  ClickTarget target;
  auto [pos_y, pos_x] = screenPosition();
  auto [rows, cols] = getDim();
  auto y = screen_y - pos_y, x = screen_x - pos_x;
  if (y < kTreeTop || y >= rows || x < 0 || x >= cols) return target; // outside, or the heading row

  auto bar_row = y - buttonBarTop();
  // Above the bar is the tree's, which takes its own pointer.
  if (bar_row >= 0 && cursorRow()) {
    // The exact same placements renderButtonBar() just drew.
    for (auto & button : placeButtons((*cursorRow()))) {
      auto left = kBarPadding + button.x;
      if (button.row == bar_row && x >= left && x < left + Utf8::displayWidth(button.text)) {
        target.action = button.action;
        break;
      }
    }
  }
  return target;
}

bool OutlineView::mouseDown(int row, int col) {
  if (info_open_) return true;
  return handleClick(row, col, false);
}

bool OutlineView::mouseUp(int row, int col) {
  // The details dialog closes on a click's release.
  if (info_open_) {
    runDetailsAction(DetailsAction::TOGGLE_INFO);
    return true;
  }
  return handleClick(row, col, true);
}

bool OutlineView::wheel(const cellui::Wheel & e) {
  if (info_open_) return true;
  return tree_.wheel(e);
}

bool OutlineView::keyUp(const cellui::KeyUp & e) {
  // A held preview-note key's release stops it, even with the details dialog open.
  auto & chord_player = getController().chordPlayer();
  if (cellui::isShiftKey(e.key)) return chord_player.lower();
  const int note_key = e.base_key > 0 ? e.base_key : e.key;
  if (chord_player.holds(note_key)) {
    chord_player.release(note_key);
    return true;
  }
  if (note_key != held_preview_key_) return false;
  held_preview_key_ = -1;
  getController().sendNoteEvent(make_unique<PlaybackControlEvent>(PlaybackControlEvent::PREVIEW_STOP));
  return true;
}

void OutlineView::defineCommands() {
  using cellui::Command;
  using cellui::Shortcut;
  auto define = [this](const char * name, const char * description, DetailsAction action) {
    commands_.define(Command{name}, description, [this, action] { runDetailsAction(action); });
  };
  define("outline-info", "Show or hide the details of the outline row", DetailsAction::TOGGLE_INFO);
  define("outline-delete-row", "Delete the outline row's track or pool instrument, or take its effect away", DetailsAction::DELETE);
  define("outline-routings", "Show the routings of the outline row's track in the effects rack", DetailsAction::ROUTINGS);
  define("outline-add-effect", "Put an effect around the outline row's track", DetailsAction::ADD_EFFECT);
  define("outline-effect-settings", "Open the settings of the outline row's effect", DetailsAction::EFFECT_SETTINGS);
  define("outline-move-up", "Move the outline row's track or pool instrument up", DetailsAction::MOVE_UP);
  define("outline-move-down", "Move the outline row's track or pool instrument down", DetailsAction::MOVE_DOWN);
  define("outline-promote", "Move the outline row's track out of its group or effect", DetailsAction::PROMOTE);
  define("outline-demote", "Move the outline row's track into the group or effect above it", DetailsAction::DEMOTE);
  define("outline-preview-rhythm", "Loop the rhythm under the cursor", DetailsAction::PREVIEW);
  define("outline-choose-target-track", "Choose the track a library rhythm is added to", DetailsAction::TOGGLE_TARGET_PICKER);
  define("outline-stop-preview", "Stop the outline's previews", DetailsAction::STOP);
  commands_.define(Command{"outline-context-menu"}, "Open the menu of the outline row", [this] { openContextMenuAtCursor(); });
  // The tree's own commands, so M-x reaches them while the outline has the focus (its keys stay the tree's).
  for (auto & name : tree_.commandNames("tree-")) {
    commands_.define(Command{name}, [this, name] {
      tree_.executeCommand(name);
      tree_.render();
    });
  }
  keymap_.bind(Shortcut{"?"}, Command{"outline-info"});
  // A window, and a terminal that reports modifiers, sends the Shift it is typed with too.
  keymap_.bind(Shortcut{"S-?"}, Command{"outline-info"});
  keymap_.bind(Shortcut{"Delete"}, Command{"outline-delete-row"});
  keymap_.bind(Shortcut{"Backspace"}, Command{"outline-delete-row"});
  keymap_.bind(Shortcut{.terminal = "S-F10", .desktop = "Shift+F10"}, Command{"outline-context-menu"});
  keymap_.bind(Shortcut{.terminal = "M-Up", .desktop = "Alt+Up"}, Command{"outline-move-up"});
  keymap_.bind(Shortcut{.terminal = "M-Down", .desktop = "Alt+Down"}, Command{"outline-move-down"});
  keymap_.bind(Shortcut{"p"}, Command{"outline-preview-rhythm"});
  keymap_.bind(Shortcut{"t"}, Command{"outline-choose-target-track"});
  keymap_.bind(Shortcut{"CapsLock"}, Command{"outline-stop-preview"});
  keymap_.bind(Shortcut{"`"}, Command{"outline-stop-preview"});
  keymap_.bind(Shortcut{"§"}, Command{"outline-stop-preview"});
  assertCommandBindingsValid();
}

std::string OutlineView::keyChip(const std::string & command, const std::string & fallback) const {
  // Where the display delivers Caps Lock the chip names it; elsewhere it shows the key that works there.
  if (command == "outline-stop-preview" && getPlane().displayReportsCapsLock()) return std::string("[") + glyph::kCapsLock + "]";
  auto binding = command.rfind("tree-", 0) == 0 ? tree_.bindingFor(command) : bindingFor(command);
  return "[" + (binding.empty() ? fallback : binding) + "]";
}

bool OutlineView::commandKeyApplies(const cellui::KeyDown & e) const {
  if (e.mods.ctrl || e.mods.alt || e.mods.meta) return true;
  if (e.key != 'p' && e.key != 't') return true;
  return cursorRow() && (*cursorRow()).kind == OutlineRowKind::LIBRARY_RHYTHM;
}

bool OutlineView::keyDown(const cellui::KeyDown & e) {
  // The details dialog is modal: it closes on its own keys and swallows
  // everything else.
  if (info_open_) {
    if (e.repeat) return true;
    if (e.key == '?' || e.key == Key::Escape || (e.mods.ctrl && e.key == 'g')) runDetailsAction(DetailsAction::TOGGLE_INFO);
    return true;
  }

  // Shift after a held note key moves the note up a register, as Shift before it does.
  if (cellui::isShiftKey(e.key)) return !e.repeat && getController().chordPlayer().raise();

  // A held p, t or ? does not repeat its command, nor does a note key that Shift has made a ?.
  if (e.repeat && !e.mods.ctrl && (e.key == 'p' || e.key == 't' || e.key == '?') && commandKeyApplies(e)) return true;
  if (commandKeyApplies(e) && dispatchCommand(e.key, e.mods)) return true;
  if (tree_.keyDown(e)) return true;
  if (cursorRow() &&
             ((*cursorRow()).kind == OutlineRowKind::LIBRARY_INSTRUMENT ||
              (*cursorRow()).kind == OutlineRowKind::POOL_INSTRUMENT)) {
    // A held key's terminal-generated auto-repeat must not retrigger a
    // fresh preview note (holding a key should sustain the one already
    // sounding, not restart its envelope over and over) - mirrors
    // PatternEditor's own identical guard.
    if (e.repeat) return true;

    auto & preview_song = getController().getSong();
    int midi_note;
    std::optional<std::size_t> key_ratio; // the key's note in the gamut, where it has one
    // Bass keys sound in the root octave, as they do in the pattern editor.
    // Shift moves a key up a register on any layout: the key is the one without Shift where the display says which ('1' for Shift+1).
    const bool shifted = e.mods.shift && !e.mods.ctrl && !e.mods.alt && !e.mods.meta;
    const int note_key = shifted && e.base_key > 0 ? e.base_key : e.key;
    auto & row = (*cursorRow());
    // A drum kit's notes are drum numbers: the keys are the percussion rack, one note each.
    const bool kit = row.kind == OutlineRowKind::LIBRARY_INSTRUMENT && isKitPath(row.ref_name);
    const Tuning key_tuning = kit ? Tuning::PERCUSSION : preview_song.getTuning();
    const bool root_key = !kit && isRootKey(note_key, preview_song.getScale());
    const int preview_octave = routeKey(-1, root_key, getController().getGlobalOctave()).octave;
    if (auto key_note = kit ? std::nullopt : keyToNote(note_key, preview_song.getTuning(), preview_song.getScale(), preview_song.getKey(), preview_octave)) {
      midi_note = key_note->value;
      key_ratio = key_note->gamut_index;
    } else {
      auto input_note = keyToMidiNote(note_key, key_tuning, preview_song.getScale());
      if (input_note.empty()) return false;
      midi_note = Note(input_note, key_tuning, 0x28, 0, preview_octave).getValue();
    }

    if (row.kind == OutlineRowKind::LIBRARY_INSTRUMENT && !kit) {
      // The cursor's width does not matter here: a chord key sounds its Tenor, with Shift its Alto, and Shift and hammering work as in the pattern editor.
      auto & chord_player = getController().chordPlayer();
      chord_player.setPreviewInstrument(row.ref_name);
      if (chord_player.completes(ChordPlayer::kPreviewTrack)) {
        chord_player.press(note_key, ChordPlayer::kPreviewTrack, 0, midi_note, key_ratio, e.release_reported, root_key, shifted);
        return true;
      }
    }
    if (row.kind == OutlineRowKind::LIBRARY_INSTRUMENT) {
      // Resolved here too (the same literal-name-then-taxonomy-path order
      // Player::handlePlaybackControlEvent() uses for the real PREVIEW_NOTE
      // handling) purely to prewarm it - see prewarmInstrumentForPreview()'s
      // own comment for why this must happen on this (UI) thread, before
      // the event reaches the audio thread, not just once at startup.
      auto & provider = getController().getInstrumentProvider();
      shared_ptr<Track> track_instrument = provider.tryGetByLiteralName(row.ref_name);
      if (!track_instrument) track_instrument = provider.resolvePath(row.ref_name);
      getController().prewarmInstrumentForPreview(track_instrument.get(), midi_note, kit ? std::optional<Tuning>(Tuning::PERCUSSION) : std::nullopt);
      getController().getPlaybackEventQueue().push(make_unique<PlaybackControlEvent>(
          PlaybackControlEvent::PREVIEW_NOTE, row.ref_name, midi_note, constants::DEFAULT_NOTE_ON_VELOCITY));
    } else {
      // POOL_INSTRUMENT - addresses row.ref_id (the pool's own index) via
      // PREVIEW_POOL_NOTE rather than PREVIEW_NOTE, so the exact pool slot
      // (generator overrides/custom Oscillator parameters included) is
      // what sounds, not a fresh re-resolve of some name. Never
      // provider-registered, so it's never covered by the constructor-time
      // taxonomy-wide prewarm sweep at all - prewarming it here is the only
      // time it ever happens.
      auto song = getController().getCurrentSong();
      auto pool_instrument = song ? song->getInstrumentPool().getByIndex(row.ref_id) : nullptr;
      getController().prewarmInstrumentForPreview(pool_instrument, midi_note);
      auto event = make_unique<PlaybackControlEvent>(
          PlaybackControlEvent::PREVIEW_POOL_NOTE, "", row.ref_id, midi_note, constants::DEFAULT_NOTE_ON_VELOCITY);
      if (key_ratio) event->setTuningCorrection(ratioCorrectionCents(key_tuning, preview_song.getScale(), *key_ratio));
      getController().sendNoteEvent(std::move(event));
    }
    // A terminal with no Kitty keyboard protocol reports every keystroke
    // as InputEvent::Kind::UNKNOWN (see PatternEditor.cpp's own identical
    // comment) - there is no way to ever learn such a key was released, so
    // held_preview_key_ must stay untouched (a fresh PREVIEW_NOTE/
    // PREVIEW_POOL_NOTE replaces the sounding voice outright either way -
    // see Player.h's own comment on preview_note_voice_).
    if (e.release_reported) held_preview_key_ = note_key;
    return true;
  }

  return false;
}
