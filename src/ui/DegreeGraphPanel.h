#pragma once

#include "../model/SongDegrees.h"
#include "../model/Version.h"
#include "DegreeGraphView.h"
#include "ScopePanel.h"

#include <cellui/Charts.h>

#include <optional>
#include <set>
#include <utility>
#include <vector>

class Controller;
class LiveNotes;
class Song;

// The degrees of the song's scale as a small map, the degree graph dialog's own view: the ones the song goes through in full
// colour, the others faint, those of the other scale only where the song has them, and the cursor on the degree of what sounds at the song's position. A press sounds a degree, with Shift
// its Alto; the cursor is the song's, so a click does not move it by itself, and the panel never has the keys.
class DegreeGraphPanel : public ScopePanel {
 public:
  DegreeGraphPanel(cellui::Plane & parent, const cellui::Charts & charts, Controller & controller);

  // Where a track is.
  struct TrackRow {
    int track_id;
    chords::PlayedPattern played;
  };
  // Shows the song at these places, or the chord last struck of `live` instead. What has not changed since the last call is
  // not looked at again. `degree`, where known, is the one the chord there was played as; else its notes tell it.
  void show(const Song & song, const std::vector<TrackRow> & places, const LiveNotes * live = nullptr, std::optional<std::size_t> degree = std::nullopt);

  // The width of a panel `rows` high whose graph is as wide as it is high.
  int squareCols(int rows) const;
  // The degree the cursor is on (gamut index), kept while nothing sounds.
  std::optional<std::size_t> position() const { return position_; }

  // A press has sounded a degree.
  cellui::Signal<> struck;

 private:
  void moveCursor();

  DegreeGraphView graph_;
  cellui::Connection clicked_, sounded_, left_;
  std::optional<std::size_t> position_;
  std::set<std::size_t> others_; // the degrees shown that only the other scale has
  // What is shown.
  const Song * song_ = nullptr;
  Scale scale_ = Scale::NONE;
  Tuning tuning_ = Tuning::EDO12;
  int key_ = 0;
  std::optional<Version> version_;
  std::vector<std::pair<doc::NodeId, int>> places_;
  std::optional<unsigned long long> strikes_; // of the live notes shown
  std::optional<std::size_t> played_;         // the degree given
  // The live chord shown, and the position before it: the notes of one chord begin one by one, and those before the last decide nothing.
  unsigned long long live_chord_ = 0;
  std::optional<std::size_t> before_chord_;
};
