#include "DegreeGraphPanel.h"

#include "../Controller.h"
#include "../model/Song.h"
#include "../playback/LiveNotes.h"

#include <cellui/InputEvents.h>

#include <cmath>

DegreeGraphPanel::DegreeGraphPanel(cellui::Plane & parent, const cellui::Charts & charts, Controller & controller)
    : ScopePanel(parent, "Degrees"), graph_(contentPlane(), charts, controller, DegreeGraphView::Labels::NAME) {
  graph_.attach(*this); // for its frames
  graph_.setFocusable(false);
  graph_.setBorder({.radius = 0}); // square, to meet the title bar
  clicked_ = graph_.clicked.connect([this](uint32_t) { moveCursor(); });
  sounded_ = graph_.sounded.connect([this, &controller](bool sounds) {
    if (sounds)
      struck.emit();
    else
      controller.log(graph_.played());
  });
  // The panel has no keys, so the pointer's events tell Shift, before the graph has them.
  handle<cellui::MouseDown>(
      [this](const cellui::MouseDown & e, cellui::EventContext &) {
        graph_.setShifted(e.mods.shift);
        return cellui::Handled::no;
      },
      cellui::Phase::capture);
  handle<cellui::MouseMove>(
      [this](const cellui::MouseMove & e, cellui::EventContext &) {
        if (e.buttons == 0) graph_.setShifted(e.mods.shift);
        return cellui::Handled::no;
      },
      cellui::Phase::capture);
  left_ = graph_.on<cellui::Leave>([this](const cellui::Leave &, cellui::EventContext &) {
    graph_.setShifted(false);
    return cellui::Handled::no;
  });
  fit(graph_);
}

int DegreeGraphPanel::squareCols(int rows) const {
  int height = 0, width = 0;
  const bool known = getPlane().cellPixelSize(height, width) && height > 0 && width > 0;
  const double cols_per_row = known ? static_cast<double>(height) / width : 2.0;
  return static_cast<int>(std::lround((rows - kContentRow) * cols_per_row));
}

void DegreeGraphPanel::show(const Song & song, const std::vector<TrackRow> & places, const LiveNotes * live, std::optional<std::size_t> degree) {
  const bool other_song = song_ != &song;
  const bool other_scale = other_song || !version_ || scale_ != song.getScale() || tuning_ != song.getTuning() || key_ != song.getKey();
  const bool edited = other_scale || version_ != song.getVersion();
  std::vector<std::pair<doc::NodeId, int>> at;
  for (auto & place : places) at.push_back({place.played.pattern.node(), place.played.row});
  const auto strikes = live ? std::optional(live->strikes()) : std::nullopt;
  if (!edited && at == places_ && strikes == strikes_ && degree == played_) return;
  const bool live_before = strikes_.has_value();
  strikes_ = strikes;
  played_ = degree;
  song_ = &song;
  version_ = song.getVersion();
  places_ = std::move(at);
  scale_ = song.getScale();
  tuning_ = song.getTuning();
  key_ = song.getKey();

  if (other_scale) {
    graph_.setScale(chords::ScaleChords(scale_, tuning_, key_));
    position_.reset();
    others_.clear();
  }
  const auto & scale = graph_.scale();
  if (edited) {
    const auto used = chords::degreesUsed(song, scale);
    others_.clear();
    for (auto ratio : used) {
      if (!scale.contains(ratio)) others_.insert(ratio);
    }
    if (position_ && !scale.contains(*position_)) others_.insert(*position_);
    graph_.setOtherDegrees(others_);
    graph_.setUsed(used);
  }
  if (live) {
    if (!live_before || other_scale || live->chords() != live_chord_) before_chord_ = position_;
    live_chord_ = live->chords();
  }
  if (degree && scale.hasChords() && chords::isRoot(scale.lists(), *degree)) {
    position_ = degree;
    moveCursor();
    return;
  }
  if (live) {
    std::vector<chords::SoundingNote> sounding;
    for (auto & note : live->lastStruck()) {
      if (note.track_id != LiveNotes::kPreview && !chords::playsDegrees(song, note.track_id)) continue;
      if (auto ratio = scale.noteAt(note.value, note.correction)) sounding.push_back({note.value, *ratio});
    }
    if (auto found = chords::degreeOf(scale, sounding, before_chord_)) position_ = found;
    moveCursor();
    return;
  }
  std::vector<chords::PlayedPattern> played;
  for (auto & place : places) {
    if (chords::playsDegrees(song, place.track_id)) played.push_back(place.played);
  }
  if (auto found = chords::degreeAt(scale, played, position_)) position_ = found;
  moveCursor();
}

void DegreeGraphPanel::moveCursor() {
  if (position_ && !graph_.scale().contains(*position_) && others_.insert(*position_).second) graph_.setOtherDegrees(others_);
  const auto node = position_ ? graph_.nodeOf(*position_) : std::nullopt;
  if (node != graph_.cursor()) graph_.setCursor(node);
}
