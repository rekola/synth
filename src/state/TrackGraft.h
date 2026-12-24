#ifndef _TRACKGRAFT_H_
#define _TRACKGRAFT_H_

#include "InstrumentTrackState.h"
#include "TrackState.h"

#include <map>
#include <memory>
#include <typeinfo>
#include <utility>
#include <vector>

// Carries what is sounding over to a changed track tree: the states of the old
// tree are taken apart, and a tree made for the new one takes back every state
// that still fits its place, with its voices, filters and delay lines.
class TrackGraft {
 public:
  void add(int id, std::unique_ptr<TrackState> state) {
    auto children = std::move(state->getChildren());
    state->getChildren().clear();
    loose_[id] = std::move(state);
    for (auto & [child_id, child] : children) add(child_id, std::move(child));
  }
  bool holds(int id) const { return loose_.count(id) > 0; }

  // `fresh`, the state made for the track `id`, with the old states in place of new ones where there are any.
  std::unique_ptr<TrackState> graft(int id, std::unique_ptr<TrackState> fresh) {
    auto children = std::move(fresh->getChildren());
    fresh->getChildren().clear();
    const size_t before = loose_.size();
    for (auto & [child_id, child] : children) child = graft(child_id, std::move(child));
    const bool playing = loose_.size() != before;
    if (auto it = loose_.find(id); it != loose_.end() && fits(*it->second, *fresh)) {
      // An effect that sums its children to mono has come or gone above a track: what already
      // sounds keeps the shape it was made with (LeafTrackState::renderVoices() converts it).
      it->second->getMutableChannelConfiguration() = fresh->getChannelConfiguration();
      std::swap(fresh, it->second);
      left_over_.push_back(std::move(it->second));
      loose_.erase(it);
    } else if (playing) {
      fresh->enterPlaying();
    }
    fresh->getChildren() = std::move(children);
    return fresh;
  }

  // What found no place.
  std::map<int, std::unique_ptr<TrackState>> takeLoose() { return std::move(loose_); }
  std::vector<std::unique_ptr<TrackState>> takeLeftOver() { return std::move(left_over_); }

 private:
  static bool fits(const TrackState & old, const TrackState & fresh) {
    if (typeid(old) != typeid(fresh)) return false;
    if (auto * instrument = dynamic_cast<const InstrumentTrackState *>(&old)) return instrument->getInstrumentId() == static_cast<const InstrumentTrackState &>(fresh).getInstrumentId();
    if (dynamic_cast<const LeafTrackState *>(&old)) return true;
    return old.getChannelConfiguration().numberOfChannels() == fresh.getChannelConfiguration().numberOfChannels();
  }

  std::map<int, std::unique_ptr<TrackState>> loose_;
  std::vector<std::unique_ptr<TrackState>> left_over_;
};

#endif
