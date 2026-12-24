#ifndef _CLIPHIGHLIGHT_H_
#define _CLIPHIGHLIGHT_H_

#include <vector>

// A clip slot's transport/recording state (LaunchpadManager::
// clipHighlight()) - on a Launchpad, Live View's per-pad overlay
// (DeviceState::clip_highlight) on top of a clip's own identity-hue
// static color, matching the live-sequencer convention of a fixed green
// flash/pulse for "about to launch"/"currently playing" regardless of
// that hue, rather than a lighter/darker shade of it; the terminal's clip
// grid shows the same states.
// NONE/QUEUED/PLAYING/PAUSED are the plain (green) transport overlay
// every track uses normally - PAUSED a launched clip while the transport
// is paused, static rather than pulsing; ARMED_EMPTY/RECORD_QUEUED/RECORDING/
// RECORD_STOPPING are an armed track's own (red) recording overlay,
// reached instead of - never alongside - the plain three the moment
// Controller::isTrackArmed() is true for that track's column, since
// every pad press there is now record-oriented
// (ClipPlayer::triggerClip()'s own armed branch), not plain
// audition/launch: a pad is always exactly one of these eight states,
// never two at once, so one enum/one array covers it, not a pair of
// independently-tracked overlays that would otherwise have to agree on
// which one wins. ARMED_EMPTY is a genuinely new visual (an unarmed
// empty slot shows nothing at all); RECORD_QUEUED/RECORDING mirror
// QUEUED/PLAYING but for a take rather than a plain launch;
// RECORD_STOPPING is unique to the recording side - pressing the pad
// currently being recorded into again queues a stop for just that take,
// shown as a flash (the same lighting type RECORD_QUEUED uses) rather
// than a new color, to keep the palette small, but tracked as its own
// state since it overrides RECORDING rather than combining with it.
enum class ClipHighlight { NONE, QUEUED, PLAYING, PAUSED, ARMED_EMPTY, RECORD_QUEUED, RECORDING, RECORD_STOPPING };

// The state of several tracks' slots at once, for a group's slot and a scene's: queued while any is about to launch or
// record, playing while any plays or records. `state_of` gives one track's.
template <typename StateOf>
ClipHighlight combinedClipState(const std::vector<int> & track_ids, int clip_index, StateOf && state_of) {
  auto state = ClipHighlight::NONE;
  for (auto id : track_ids) {
    const auto one = state_of(id, clip_index);
    if (one == ClipHighlight::QUEUED || one == ClipHighlight::RECORD_QUEUED) return ClipHighlight::QUEUED;
    if (one == ClipHighlight::PLAYING || one == ClipHighlight::RECORDING) state = ClipHighlight::PLAYING;
    if (one == ClipHighlight::PAUSED && state == ClipHighlight::NONE) state = ClipHighlight::PAUSED;
  }
  return state;
}

// A group's slot: its tracks' recording states first, as each press there records them together; an empty armed slot
// only where all are.
template <typename StateOf>
ClipHighlight groupClipState(const std::vector<int> & track_ids, int clip_index, StateOf && state_of) {
  bool all_armed_empty = !track_ids.empty();
  auto recording = ClipHighlight::NONE;
  for (auto id : track_ids) {
    const auto one = state_of(id, clip_index);
    all_armed_empty = all_armed_empty && one == ClipHighlight::ARMED_EMPTY;
    if (one == ClipHighlight::RECORD_STOPPING || (one == ClipHighlight::RECORDING && recording != ClipHighlight::RECORD_STOPPING) ||
        (one == ClipHighlight::RECORD_QUEUED && recording == ClipHighlight::NONE))
      recording = one;
  }
  if (recording != ClipHighlight::NONE) return recording;
  return all_armed_empty ? ClipHighlight::ARMED_EMPTY : combinedClipState(track_ids, clip_index, state_of);
}

#endif
