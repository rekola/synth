#include "DegreeGraphView.h"

#include "../Controller.h"
#include "../model/Gamut.h"
#include "NoteText.h"

#include <algorithm>
#include <fmt/format.h>

namespace {
constexpr int kOctave = 4;        // the octave a degree is first sounded in
constexpr float kFaintMix = 0.5f; // of the background in a degree that is not used
constexpr float kAccidentalMix = 0.4f; // of white in an accidental, over its letter's colour
} // namespace

std::string degreeNames(const chords::ScaleChords & scale, const std::vector<std::size_t> & notes) {
  std::string out;
  for (auto note : notes) out += (out.empty() ? "" : " ") + scale.noteName(note);
  return out;
}

class DegreeGraphModel : public cellui::GraphModel {
 public:
  // `plane` has the styles, and outlives the model.
  DegreeGraphModel(const cellui::Plane & plane, const chords::ScaleChords & scale, const std::vector<chords::Degree> & degrees, DegreeGraphView::Labels labels) : plane_(plane) {
    std::vector<std::size_t> ratios;
    for (auto & degree : degrees) {
      const Ratio ratio = gamut::kExtendedDiamond[degree.ratio].ratio;
      // A degree of each scale may have one name: the ratio tells the other scale's.
      const bool named = !scale.contains(degree.ratio) && std::any_of(degrees.begin(), degrees.end(), [&](const chords::Degree & d) { return d.ratio != degree.ratio && scale.noteName(d.ratio) == scale.noteName(degree.ratio); });
      labels_.push_back(labels == DegreeGraphView::Labels::NAME && !named ? scale.noteName(degree.ratio) : fmt::format("{} {}/{}", scale.noteName(degree.ratio), ratio.num, ratio.den));
      ratios.push_back(degree.ratio);
      directions_.push_back(degree.tenor.notes.size() < 2 ? kPlain : degree.tenor.direction == chords::Direction::DOWNWARD ? kDownward
                                                                                                                           : kUpward);
      has_alto_.push_back(degree.alto.has_value());
    }
    std::vector<cellui::GraphEdge> joined;
    std::vector<float> weights;
    for (auto & edge : chords::degreeEdges(ratios, chords::kNearestOfEach)) {
      joined.push_back({static_cast<uint32_t>(edge.a), static_cast<uint32_t>(edge.b)});
      weights.push_back(static_cast<float>(std::clamp(edge.affinity, 0.0, 1.0)));
    }
    topology_ = cellui::GraphTopology::make(static_cast<uint32_t>(degrees.size()), std::move(joined), std::move(weights));
    keys_.assign(ratios.begin(), ratios.end());
    setColors({}, false);
  }
  // Neither touches the topology, so nothing moves.
  void setColors(const std::set<std::size_t> & used, bool altos_only) {
    const bool any_used = std::any_of(keys_.begin(), keys_.end(), [&](uint64_t key) { return used.contains(key); });
    std::vector<uint8_t> colors;
    for (std::size_t i = 0; i < keys_.size(); i++) {
      if (altos_only && !has_alto_[i])
        colors.push_back(kDimmed);
      else
        colors.push_back(static_cast<uint8_t>(directions_[i] + (any_used && !used.contains(keys_[i]) ? kFaint : 0)));
    }
    colors_ = std::make_shared<const std::vector<uint8_t>>(std::move(colors));
  }

  std::shared_ptr<const cellui::GraphTopology> topology() const override { return topology_; }
  std::string label(uint32_t node) const override { return labels_[node]; }
  // The comma arrows in their hues, as faint as the name, the other accidentals whiter than its letter; a dimmed name is all one colour.
  cellui::StyledLine styledLabel(uint32_t node) const override {
    const uint8_t color = (*colors_)[node];
    if (color == kDimmed) return {};
    const auto & styles = synthStyles(plane_);
    const auto paint = palette()[color];
    const auto * role = std::get_if<cellui::Color cellui::StyleProvider::*>(&paint);
    const cellui::Color letter = role ? styles.**role : std::get<cellui::Color>(paint);
    const auto accidental = letter.blend(kAccidentalMix, cellui::Color(255, 255, 255));
    auto line = styledNoteText(labels_[node], styles, accidental);
    for (auto & span : line.spans) {
      if (color >= kFaint && span.color && *span.color != accidental) span.color = span.color->blend(kFaintMix, styles.window_bg_color);
    }
    return line;
  }
  std::optional<uint64_t> nodeKey(uint32_t node) const override { return keys_[node]; }
  std::shared_ptr<const std::vector<uint8_t>> nodeColors() const override { return colors_; }
  std::vector<Paint> palette() const override {
    const auto & styles = plane_.getStyles();
    const auto faint = [&](cellui::Color cellui::StyleProvider::*ink) { return (styles.*ink).blend(kFaintMix, styles.window_bg_color); };
    constexpr auto plain = &cellui::StyleProvider::window_fg_color;
    return {DegreeGraphView::kUpwardInk, DegreeGraphView::kDownwardInk, plain, faint(DegreeGraphView::kUpwardInk), faint(DegreeGraphView::kDownwardInk), faint(plain), styles.theme.text_disabled};
  }

 private:
  // Indices into the palette; kFaint is added to one of the first three.
  static constexpr uint8_t kUpward = 0, kDownward = 1, kPlain = 2, kFaint = 3, kDimmed = 6;

  const cellui::Plane & plane_;
  std::vector<std::string> labels_;
  std::vector<uint64_t> keys_;
  std::vector<uint8_t> directions_;
  std::vector<bool> has_alto_;
  std::shared_ptr<const std::vector<uint8_t>> colors_;
  std::shared_ptr<const cellui::GraphTopology> topology_;
};

DegreeGraphView::DegreeGraphView(cellui::Plane & parent, const cellui::Charts & charts, Controller & controller, Labels labels)
    : Graph(parent, charts), controller_(controller), label_kind_(labels), scale_(Scale::NONE, Tuning::EDO12, 0) {
  setAccessibleName("Degrees");
  activated_ = activated.connect([this](uint32_t node) { sound(node, target()); });
  // Like a key of an instrument: it sounds from the press to the release.
  pressed_ = pressed.connect([this](uint32_t node) {
    refused_.reset();
    if (!isDestination(node, target())) refused_ = cursor();
    sound(node, target(), true);
  });
  released_ = released.connect([this] { controller_.chordPlayer().releaseChord(); });
  clicked_ = clicked.connect([this](uint32_t) {
    if (refused_) setCursor(*refused_);
    refused_.reset();
  });
}

void DegreeGraphView::setScale(const chords::ScaleChords & scale) {
  heard_ = {};
  played_.clear();
  played_from_.reset();
  refused_.reset();
  used_.clear();
  others_.clear();
  scale_ = scale;
  showDegrees();
}

void DegreeGraphView::setOtherDegrees(const std::set<std::size_t> & others) {
  if (others == others_) return;
  others_ = others;
  played_from_.reset(); // the nodes have other numbers
  refused_.reset();
  showDegrees();
}

void DegreeGraphView::showDegrees() {
  degrees_ = chords::degreesOf(scale_);
  for (auto ratio : others_) degrees_.push_back(chords::degreeOn(scale_, ratio));
  degree_model_ = std::make_shared<DegreeGraphModel>(getPlane(), scale_, degrees_, label_kind_);
  degree_model_->setColors(used_, shifted_);
  setModel(degree_model_);
}

std::optional<uint32_t> DegreeGraphView::nodeOf(std::size_t ratio) const {
  const auto found = std::find_if(degrees_.begin(), degrees_.end(), [&](const chords::Degree & degree) { return degree.ratio == ratio; });
  if (found == degrees_.end()) return std::nullopt;
  return static_cast<uint32_t>(found - degrees_.begin());
}

void DegreeGraphView::setUsed(const std::set<std::size_t> & used) {
  if (used == used_ || !degree_model_) return;
  used_ = used;
  degree_model_->setColors(used_, shifted_);
  modelChanged();
}

void DegreeGraphView::setShifted(bool shifted) {
  if (shifted == shifted_) return;
  shifted_ = shifted;
  if (!degree_model_) return;
  degree_model_->setColors(used_, shifted_);
  modelChanged();
}

const chords::RootedChord * DegreeGraphView::structureOf(uint32_t node, chords::Register at) const {
  if (at == chords::Register::TENOR) return &degrees_[node].tenor;
  const auto & alto = degrees_[node].alto;
  return alto ? &*alto : nullptr;
}

void DegreeGraphView::refuse(std::string reason) {
  played_ = std::move(reason);
  played_from_.reset();
  sounded.emit(false);
}

void DegreeGraphView::sound(uint32_t node, chords::Register at, bool held) {
  const auto * structure = structureOf(node, at);
  if (!structure) return refuse(degree_model_->label(node) + " has no Alto");
  const auto & chord = *structure;
  const auto & song = controller_.getSong();
  const int edo = scale_.edo(), key = std::max<int>(song.getKey(), 0);
  auto notes = chords::voicedAfter(scale_, heard_.chord ? &*heard_.chord : nullptr, heard_.notes, chord, (kOctave + 1) * edo, key);
  controller_.chordPlayer().stopAll(); // what the keys hold gives way
  std::vector<chords::Placed> placed;
  for (size_t i = 0; i < notes.size(); i++) placed.push_back({notes[i], chord.notes[i]});
  if (!controller_.chordPlayer().soundChord(song.getCurrentTrackId(), at, placed, held, chord.root)) return refuse(kNoTrack);
  heard_ = {chord, std::move(notes)};
  played_ = "Played: " + (chord.notes.size() < 2 ? chord.name : chord.name + ", " + degreeNames(scale_, chord.notes));
  played_from_ = {node, at};
  sounded.emit(true);
}

void DegreeGraphView::follow(const ChordPlayer::Sounding & sounding) {
  if (!sounding.ratio) return;
  played_ = "Played: " + (sounding.notes.size() < 2 ? sounding.name : sounding.name + ", " + degreeNames(scale_, sounding.notes));
  played_from_.reset();
  // A bass under a held chord leaves the chord sounding, which the next move still goes on from.
  if (!sounding.over_chord) heard_ = {};
  // It leaves the cursor with the chord too, and the note of an Alto there is none of leaves it where it was.
  if (const auto node = nodeOf(*sounding.ratio); node && !sounding.over_chord) {
    const bool alone = sounding.notes.size() < 2;
    for (auto at : {chords::Register::TENOR, chords::Register::ALTO}) {
      const auto * structure = structureOf(*node, at);
      if (!structure || sounding.values.size() != structure->notes.size()) continue;
      std::vector<int> values;
      for (auto note : structure->notes) {
        const auto place = std::find(sounding.notes.begin(), sounding.notes.end(), note);
        if (place != sounding.notes.end()) values.push_back(sounding.values[static_cast<size_t>(place - sounding.notes.begin())]);
      }
      if (values.size() != structure->notes.size()) continue;
      heard_ = {*structure, std::move(values)};
      if (!alone) played_from_ = {*node, at};
      break;
    }
    if (!alone || sounding.bass || isDestination(*node, target())) setCursor(node);
  }
  sounded.emit(true);
}
