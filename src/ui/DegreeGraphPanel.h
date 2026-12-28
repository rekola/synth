#pragma once

#include "../model/SongDegrees.h"
#include "../model/Version.h"
#include "ScopePanel.h"

#include <cellui/Charts.h>
#include <cellui/Graph.h>

#include <memory>
#include <optional>
#include <set>
#include <utility>
#include <vector>

class DegreePanelModel;
class Song;

// The degrees of the song's scale as a small map, the same graph as the degree graph dialog's: the ones the song goes through in the accent colour, the others
// quiet, and the cursor on the degree of what sounds at the song's position. It only shows: a click does not move
// the cursor, and it never has the keys.
class DegreeGraphPanel : public ScopePanel {
 public:
  DegreeGraphPanel(cellui::Plane & parent, const cellui::Charts & charts);

  // Where a track is: the pattern it plays and the row of that.
  struct TrackRow {
    int track_id;
    PatternView pattern;
    int row;
  };
  // Shows the song at these places. What has not changed since the last call is not looked at again.
  void show(const Song & song, const std::vector<TrackRow> & places);

  // The width of a panel `rows` high whose graph is as wide as it is high.
  int squareCols(int rows) const;
  // The degree the cursor is on (gamut index), kept while nothing sounds.
  std::optional<std::size_t> position() const { return position_; }

 private:
  void moveCursor();

  cellui::Graph graph_;
  cellui::Connection clicked_;
  std::shared_ptr<DegreePanelModel> model_;
  std::vector<std::size_t> degrees_;
  std::optional<std::size_t> position_;
  // What is shown.
  const Song * song_ = nullptr;
  Scale scale_ = Scale::NONE;
  Tuning tuning_ = Tuning::EDO12;
  int key_ = 0;
  std::optional<Version> version_;
  std::vector<std::pair<doc::NodeId, int>> places_;
  std::set<std::size_t> used_;
};
