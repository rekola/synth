#include "DegreeGraphPanel.h"

#include "../model/DegreeGraph.h"
#include "../model/Song.h"
#include "../playback/LiveNotes.h"

#include <algorithm>
#include <cmath>
#include <set>

class DegreePanelModel : public cellui::GraphModel {
 public:
  DegreePanelModel(const chords::ScaleChords & scale, const std::vector<std::size_t> & degrees) {
    for (auto degree : degrees) labels_.push_back(scale.noteName(degree));
    std::vector<cellui::GraphEdge> edges;
    std::vector<float> weights;
    for (auto & edge : chords::degreeEdges(degrees, chords::kNearestOfEach)) {
      edges.push_back({static_cast<uint32_t>(edge.a), static_cast<uint32_t>(edge.b)});
      weights.push_back(static_cast<float>(edge.affinity));
    }
    topology_ = cellui::GraphTopology::make(static_cast<uint32_t>(degrees.size()), std::move(edges), std::move(weights));
  }
  void setUsed(const std::vector<std::size_t> & degrees, const std::set<std::size_t> & used) {
    std::vector<uint8_t> colors;
    for (auto degree : degrees) colors.push_back(used.contains(degree) ? 0 : 1);
    colors_ = std::make_shared<const std::vector<uint8_t>>(std::move(colors));
  }
  std::shared_ptr<const cellui::GraphTopology> topology() const override { return topology_; }
  std::string label(uint32_t node) const override { return labels_[node]; }
  std::shared_ptr<const std::vector<uint8_t>> nodeColors() const override { return colors_; }
  std::vector<Paint> palette() const override { return {&cellui::StyleProvider::window_accent_fg_color, &cellui::StyleProvider::window_fg_color}; }

 private:
  std::vector<std::string> labels_;
  std::shared_ptr<const std::vector<uint8_t>> colors_;
  std::shared_ptr<const cellui::GraphTopology> topology_;
};

DegreeGraphPanel::DegreeGraphPanel(cellui::Plane & parent, const cellui::Charts & charts) : ScopePanel(parent, "Degrees"), graph_(contentPlane(), charts) {
  graph_.attach(*this); // for its frames
  graph_.setFocusable(false);
  graph_.setAccessibleName("Degrees");
  graph_.setBorder({.radius = 0}); // square, to meet the title bar
  clicked_ = graph_.clicked.connect([this](uint32_t) { moveCursor(); });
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
  const bool other_scale = other_song || !model_ || scale_ != song.getScale() || tuning_ != song.getTuning() || key_ != song.getKey();
  const bool edited = other_scale || version_ != song.getVersion();
  std::vector<std::pair<doc::NodeId, int>> at;
  for (auto & place : places) at.push_back({place.pattern.node(), place.row});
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

  const chords::ScaleChords scale(scale_, tuning_, key_);
  if (other_scale) {
    degrees_ = scale.hasChords() ? scaleGamutIndices(scale.lists()) : std::vector<std::size_t>();
    model_ = std::make_shared<DegreePanelModel>(scale, degrees_);
    position_.reset();
  }
  if (edited) {
    auto used = chords::degreesUsed(song, scale);
    if (other_scale || used != used_) {
      used_ = std::move(used);
      model_->setUsed(degrees_, used_);
      if (other_scale)
        graph_.setModel(model_);
      else
        graph_.modelChanged();
    }
  }
  std::vector<chords::SoundingNote> sounding;
  if (live) {
    if (!live_before || other_scale || live->chords() != live_chord_) before_chord_ = position_;
    live_chord_ = live->chords();
  }
  if (degree && std::find(degrees_.begin(), degrees_.end(), *degree) != degrees_.end()) {
    position_ = degree;
    moveCursor();
    return;
  }
  if (live) {
    for (auto & note : live->lastStruck()) {
      if (note.track_id != LiveNotes::kPreview && !chords::playsDegrees(song, note.track_id)) continue;
      if (auto ratio = scale.noteAt(note.value, note.correction)) sounding.push_back({note.value, *ratio});
    }
    if (auto found = chords::degreeOf(scale, sounding, before_chord_)) position_ = found;
    moveCursor();
    return;
  }
  for (auto & place : places) {
    if (!chords::playsDegrees(song, place.track_id)) continue;
    auto notes = chords::soundingNotes(scale, place.pattern, place.row);
    sounding.insert(sounding.end(), notes.begin(), notes.end());
  }
  if (auto found = chords::degreeOf(scale, sounding, position_)) position_ = found;
  moveCursor();
}

void DegreeGraphPanel::moveCursor() {
  std::optional<uint32_t> node;
  for (std::size_t i = 0; i < degrees_.size(); i++) {
    if (degrees_[i] == position_) node = static_cast<uint32_t>(i);
  }
  if (node != graph_.cursor()) graph_.setCursor(node);
}
