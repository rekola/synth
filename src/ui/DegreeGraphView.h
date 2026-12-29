#pragma once

#include "../model/DegreeGraph.h"
#include "../playback/ChordPlayer.h"

#include <cellui/Charts.h>
#include <cellui/Graph.h>
#include <cellui/Signal.h>
#include <cellui/StyleProvider.h>

#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

class Controller;
class DegreeGraphModel;

// The degrees of a scale as a graph that sounds them on the current track, for the dialog and Live View's panel: one node for each,
// joined to those nearest to it by the exact interval between them (chords::degreeEdges()), whatever the chords on them, in the
// colour of its Tenor's direction. The mouse button sounds a degree while it is down, Enter for a moment, each voiced after the one
// heard before it: its Tenor, or its Alto while `shifted()`, when those without one are dimmed and are no destination.
class DegreeGraphView : public cellui::Graph {
 public:
  enum class Labels { NAME,          // "G"
                      NAME_AND_RATIO // "G 3/2"
  };
  DegreeGraphView(cellui::Plane & parent, const cellui::Charts & charts, Controller & controller, Labels labels);

  // The colours of the degrees whose Tenor is built up from the root and of those whose Tenor hangs down from it.
  static constexpr cellui::Color cellui::StyleProvider::*kUpwardInk = &cellui::StyleProvider::window_accent_fg_color;
  static constexpr cellui::Color cellui::StyleProvider::*kDownwardInk = &cellui::StyleProvider::emphasis_color;

  // The scale to show, in place of the last, with no degrees of another.
  void setScale(const chords::ScaleChords & scale);
  const chords::ScaleChords & scale() const { return scale_; }
  // The degrees (gamut indices) that only the other scale has to show beside the scale's own, which keep their places.
  void setOtherDegrees(const std::set<std::size_t> & others);
  const std::vector<chords::Degree> & degrees() const { return degrees_; }
  // The node of a degree (gamut index).
  std::optional<uint32_t> nodeOf(std::size_t ratio) const;
  // The degrees (gamut indices) that keep their full colour, the others being faint; with none of them all do.
  void setUsed(const std::set<std::size_t> & used);

  void setShifted(bool shifted);
  bool shifted() const { return shifted_; }
  // The register a move plays now.
  chords::Register target() const { return shifted_ ? chords::Register::ALTO : chords::Register::TENOR; }
  // Whether a degree can be gone to at a register: any at the Tenor, those that have an Alto there.
  bool isDestination(uint32_t node, chords::Register at) const { return structureOf(node, at) != nullptr; }

  // Sounds a degree; one that is no destination says so and sounds nothing.
  void sound(uint32_t node, chords::Register at, bool held = false);
  // Puts the cursor on the degree a key played; the next degree is voiced after what sounds.
  void follow(const ChordPlayer::Sounding & sounding);
  // Nothing sounded, for this reason.
  void refuse(std::string reason);
  static constexpr const char * kNoTrack = "Choose a pitched track to hear it";

  // What was played last, whatever played it, or why nothing was.
  const std::string & played() const { return played_; }
  // The degree and register of that, where it was a structure of a degree.
  const std::optional<std::pair<uint32_t, chords::Register>> & playedFrom() const { return played_from_; }
  // played() is another; false where nothing sounded.
  cellui::Signal<bool> sounded;

 private:
  void showDegrees();
  // What a degree has at a register; none where it has no Alto.
  const chords::RootedChord * structureOf(uint32_t node, chords::Register at) const;

  Controller & controller_;
  const Labels label_kind_;
  chords::ScaleChords scale_;
  std::set<std::size_t> others_;
  std::vector<chords::Degree> degrees_;
  std::shared_ptr<DegreeGraphModel> degree_model_;
  std::set<std::size_t> used_;
  bool shifted_ = false;

  // What sounded last, which the next is voiced after.
  struct Heard {
    std::optional<chords::RootedChord> chord;
    std::vector<int> notes;
  };
  Heard heard_;
  std::string played_;
  std::optional<std::pair<uint32_t, chords::Register>> played_from_;
  // The pointer went down on a degree that is no destination: where the cursor stays.
  std::optional<std::optional<uint32_t>> refused_;
  cellui::Connection activated_, pressed_, released_, clicked_;
};

// The names of notes of the scale, "C E G".
std::string degreeNames(const chords::ScaleChords & scale, const std::vector<std::size_t> & notes);
