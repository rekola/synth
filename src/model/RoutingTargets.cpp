#include "RoutingTargets.h"

#include "../instruments/GenericInstrument.h"
#include "CompiledTracks.h"
#include "InstrumentPool.h"
#include "InstrumentTrack.h"

namespace {

void add(std::vector<RoutingTarget> & targets, const Track & node, bool around_track) {
  for (auto & parameter : node.getModulatableParameters()) {
    if (around_track && !parameter.around_track) continue;
    RoutingTarget * found = nullptr;
    for (auto & target : targets)
      if (target.parameter->target == parameter.target && target.around_track == around_track) found = &target;
    if (found)
      found->nodes.push_back(&node);
    else
      targets.push_back({&parameter, around_track, {&node}});
  }
}

// An instrument and everything it is made of, outermost first.
void addInstrument(std::vector<RoutingTarget> & targets, const Track & node) {
  add(targets, node, false);
  if (auto * generic = dynamic_cast<const GenericInstrument *>(&node)) {
    if (auto concrete = generic->getConcreteInstrument()) addInstrument(targets, *concrete);
  }
  for (auto & child : node.getChildren()) addInstrument(targets, *child);
}

// The effects and groups the track is in, outermost first.
bool pathTo(const Track & node, int track_id, std::vector<const Track *> & path) {
  if (node.getInternalId() == track_id) return true;
  for (auto & child : node.getChildren()) {
    path.push_back(&node);
    if (pathTo(*child, track_id, path)) return true;
    path.pop_back();
  }
  return false;
}

void findTracks(const Track & node, std::vector<const Track *> & out) {
  if (dynamic_cast<const LeafTrack *>(&node)) out.push_back(&node);
  for (auto & child : node.getChildren()) findTracks(*child, out);
}

void compileTrack(CompiledTracks & tracks, const InstrumentTrack & track) {
  const Track * instrument = tracks.pool->getByIndex(track.getInstrumentId());
  if (track.getRoutings().empty() && (!instrument || instrument->getRoutings().empty())) return;
  const int track_id = track.getInternalId();
  const auto targets = routingTargets(*tracks.master, track_id, *tracks.pool);

  auto add = [&](const Routing & routing) {
    const auto target = findTarget(targets, routing);
    if (!target || routing.depth == 0.0f) return;
    if (routing.source == kAftertouchSource) {
      // A filter around the track is one for all its notes, so no note's pressure can move it.
      if (!target->around_track) tracks.curves[track_id].pressure[static_cast<size_t>(voiceCurveOf(target->parameter->target))] += routing.depth;
      return;
    }
    for (auto & source : tracks.sources) {
      if (source.id() != routing.source) continue;
      const CurveTerm term{source.settings, routing.depth, routing.two_sided};
      if (restartsWithNotes(source.settings)) {
        // As for pressure: a filter around the track has no note of its own.
        if (!target->around_track) tracks.curves[track_id].note[static_cast<size_t>(voiceCurveOf(target->parameter->target))].add(term);
        return;
      }
      if (!target->around_track) {
        tracks.curves[track_id].voice[static_cast<size_t>(voiceCurveOf(target->parameter->target))].add(term);
        return;
      }
      for (auto effect : target->nodes) {
        auto & around = tracks.around[effect->getInternalId()];
        around.track_id = track_id;
        around.spec.add(term);
      }
      return;
    }
  };
  // What is around the track is no part of the instrument.
  if (instrument)
    for (auto & routing : instrument->getRoutings())
      if (!routing.around_track) add(routing);
  for (auto & routing : track.getRoutings()) add(routing);
}

void compileNodes(CompiledTracks & tracks, const Track & node) {
  if (auto * track = dynamic_cast<const InstrumentTrack *>(&node)) compileTrack(tracks, *track);
  for (auto & child : node.getChildren()) compileNodes(tracks, *child);
}

} // namespace

std::vector<RoutingTarget> routingTargets(const Track & master, int track_id, const InstrumentPool & pool) {
  std::vector<RoutingTarget> targets;
  std::vector<const Track *> path;
  if (!pathTo(master, track_id, path)) return targets;
  auto track = dynamic_cast<const InstrumentTrack *>(master.getChildByInternalId(track_id));
  if (!track) return targets;
  if (auto instrument = pool.getByIndex(track->getInstrumentId())) addInstrument(targets, *instrument);
  for (auto it = path.rbegin(); it != path.rend(); ++it)
    if (soleTrackUnder(**it) == track) add(targets, **it, true);
  targets.push_back({&kTrackVolume, false, {track}});
  return targets;
}

const RoutingTarget * findTarget(const std::vector<RoutingTarget> & targets, const Routing & routing) {
  for (auto & target : targets)
    if (target.around_track == routing.around_track && routing.target == target.parameter->name) return &target;
  return nullptr;
}

const Track * soleTrackUnder(const Track & effect) {
  std::vector<const Track *> tracks;
  findTracks(effect, tracks);
  return tracks.size() == 1 ? tracks.front() : nullptr;
}

void compileCurves(CompiledTracks & tracks) {
  if (tracks.master && tracks.pool) compileNodes(tracks, *tracks.master);
}
