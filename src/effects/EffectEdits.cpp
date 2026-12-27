#include "EffectEdits.h"

#include "../bus/BusEffectRegistry.h"
#include "../model/LeafTrack.h"
#include "../model/Song.h"
#include "../model/TrackNodes.h"
#include "Effect.h"
#include "EffectRegistry.h"

#include <algorithm>
#include <functional>

namespace effectedit {

namespace {

const Effect * effectAt(const Song & song, const EffectPlace & place) {
  return place.isBus() ? nullptr : dynamic_cast<const Effect *>(song.getMasterTrack().getChildByInternalId(place.track_id));
}

const Track * parentOf(const Track & root, int track_id) {
  for (auto & child : root.getChildren()) {
    if (child->getInternalId() == track_id) return &root;
    if (auto found = parentOf(*child, track_id)) return found;
  }
  return nullptr;
}

std::unique_ptr<Track> makeTrackEffect(const EffectCopy & effect) {
  auto track = tracknodes::makeTrack(effect.element);
  if (!dynamic_cast<Effect *>(track.get())) return nullptr;
  tracknodes::ParamBag bag;
  for (auto & [name, text] : effect.values)
    if (name != "id") bag.set(name, text); // it gets one of its own
  track->loadParameters(bag);
  return track;
}

void editEffect(Song & song, const EffectPlace & place, const char * label, const std::function<void(SongObject &)> & edit, bool run = false) {
  if (element(song, place).empty()) return;
  Song::Edit scope(song, label, Song::Edit::Kind::STRUCTURE, Song::Edit::Origin::USER, run);
  if (place.isBus())
    song.editBusEffect(place.bus_slot, edit);
  else
    song.editTrack(place.track_id, edit);
}

} // namespace

std::string element(const Song & song, const EffectPlace & place) {
  if (place.isBus()) {
    auto kind = song.getBusSlotKind(place.bus_slot);
    return kind == BusEffectKind::None ? std::string() : findBusEffectDescriptor(kind).xmlName;
  }
  auto effect = effectAt(song, place);
  return effect ? effect->getElementName() : "";
}

std::string name(const Song & song, const EffectPlace & place) {
  if (place.isBus()) return findBusEffectDescriptor(song.getBusSlotKind(place.bus_slot)).displayName;
  auto effect = effectAt(song, place);
  return effect ? effectDisplayName(*effect) : std::string();
}

bool isEnabled(const Song & song, const EffectPlace & place) {
  if (place.isBus()) return song.getBusSlot(place.bus_slot).isEnabled();
  auto effect = effectAt(song, place);
  return effect && effect->isEnabled();
}

EffectValues values(const Song & song, const EffectPlace & place) {
  if (place.isBus()) return effectValues(song.getBusSlot(place.bus_slot));
  auto effect = effectAt(song, place);
  return effect ? effectValues(*effect) : EffectValues{};
}

void setValues(Song & song, const EffectPlace & place, const std::vector<std::pair<std::string, std::string>> & values, bool run) {
  editEffect(song, place, "change effect", [&](SongObject & effect) {
    for (auto & [name, text] : values) setEffectValue(effect, name, text); }, run);
}

void choosePreset(Song & song, const EffectPlace & place, const std::string & preset) {
  editEffect(song, place, "choose effect preset", [&](SongObject & effect) { chooseEffectPreset(effect, preset); });
}

void setEnabled(Song & song, const EffectPlace & place, bool enabled) {
  if (isEnabled(song, place) == enabled) return;
  editEffect(song, place, enabled ? "turn effect on" : "turn effect off", [&](SongObject & effect) {
    if (auto bus = dynamic_cast<BusEffect *>(&effect)) bus->setEnabled(enabled);
    if (auto track = dynamic_cast<Effect *>(&effect)) track->setEnabled(enabled);
  });
}

std::vector<std::pair<std::string, EffectCopy>> available(bool bus) {
  std::vector<std::pair<std::string, EffectCopy>> out;
  if (bus) {
    for (auto & entry : busEffectRegistry())
      if (entry.kind != BusEffectKind::None) out.push_back({entry.displayName, {entry.xmlName, {}}});
    return out;
  }
  for (auto & entry : effectRegistry()) {
    EffectCopy effect{entry.element, {}};
    for (auto & [name, text] : entry.parameters) effect.values[name] = text;
    out.push_back({entry.name, std::move(effect)});
  }
  return out;
}

EffectPlace replace(Song & song, const EffectPlace & place, const EffectCopy & effect) {
  const bool off = !element(song, place).empty() && !isEnabled(song, place);
  if (place.isBus()) {
    auto descriptor = findBusEffectDescriptor(effect.element);
    if (!descriptor) return place;
    auto made = descriptor->factory(44100);
    tracknodes::ParamBag bag;
    for (auto & [name, text] : effect.values) bag.set(name, text);
    made->loadParameters(bag);
    if (off) made->setEnabled(false);
    Song::Edit edit(song, "switch effect");
    song.setBusSlotKind(place.bus_slot, descriptor->kind, made.get());
    return place;
  }
  auto made = makeTrackEffect(effect);
  if (!made || !effectAt(song, place)) return place;
  if (off) static_cast<Effect &>(*made).setEnabled(false);
  Song::Edit edit(song, "switch effect");
  const int id = song.wrapTrack(place.track_id, std::move(made));
  if (id < 0) return place;
  song.unwrapTrack(place.track_id);
  return EffectPlace::track(id);
}

EffectPlace add(Song & song, int track_id, const EffectCopy & effect) {
  if (track_id == song.getMasterTrack().getInternalId()) return addInside(song, track_id, effect);
  auto made = makeTrackEffect(effect);
  const int id = made ? song.wrapTrack(track_id, std::move(made)) : -1;
  return id < 0 ? EffectPlace{} : EffectPlace::track(id);
}

EffectPlace addInside(Song & song, int track_id, const EffectCopy & effect) {
  auto made = makeTrackEffect(effect);
  const int id = made ? song.wrapContents(track_id, std::move(made)) : -1;
  return id < 0 ? EffectPlace{} : EffectPlace::track(id);
}

bool remove(Song & song, const EffectPlace & place) {
  if (element(song, place).empty()) return false;
  if (!place.isBus()) return song.unwrapTrack(place.track_id);
  Song::Edit edit(song, "remove effect");
  song.setBusSlotKind(place.bus_slot, BusEffectKind::None);
  return true;
}

EffectCopy copy(const Song & song, const EffectPlace & place) {
  EffectCopy out{element(song, place), {}};
  if (!out.element.empty()) out.values = values(song, place);
  // Where it stood is not part of what it is.
  out.values.erase("id");
  if (out.element == "resonantFilter") {
    // Its cut-off is one value or two ends, never both.
    if (out.values["cutmin"] == out.values["cutmax"]) {
      out.values.erase("cutmin");
      out.values.erase("cutmax");
    } else {
      out.values.erase("cut");
    }
  }
  return out;
}

bool canMove(const Song & song, const EffectPlace & place, bool outward) {
  if (place.isBus()) return outward ? place.bus_slot == 0 : place.bus_slot == 1;
  auto effect = effectAt(song, place);
  if (!effect) return false;
  if (!outward) return effect->getChildren().size() == 1 && effect->getChildren()[0]->getType() == TrackType::EFFECT;
  auto parent = parentOf(song.getMasterTrack(), place.track_id);
  return parent && parent->getType() == TrackType::EFFECT && parent->getChildren().size() == 1;
}

bool move(Song & song, const EffectPlace & place, bool outward) {
  if (!canMove(song, place, outward)) return false;
  if (place.isBus()) {
    Song::Edit edit(song, "move effect");
    song.swapBusEffects();
    return true;
  }
  return song.swapWithInner(outward ? parentOf(song.getMasterTrack(), place.track_id)->getInternalId() : place.track_id);
}

std::vector<int> chainOf(const Song & song, int track_id) {
  std::vector<int> chain; // from the outside in
  auto at = &song.getMasterTrack();
  if (track_id == at->getInternalId()) {
    while (at->getChildren().size() == 1 && at->getChildren()[0]->getType() == TrackType::EFFECT) {
      at = at->getChildren()[0].get();
      chain.push_back(at->getInternalId());
    }
  }
  while (at && at->getInternalId() != track_id && track_id != song.getMasterTrack().getInternalId()) {
    const Track * next = nullptr;
    for (auto & child : at->getChildren())
      if (child->getInternalId() == track_id || child->getChildByInternalId(track_id)) next = child.get();
    at = next;
    if (at && at->getInternalId() != track_id && at->getType() == TrackType::EFFECT) chain.push_back(at->getInternalId());
  }
  std::reverse(chain.begin(), chain.end());
  return chain;
}

std::vector<int> tracksIn(const Song & song, int effect_id) {
  std::vector<int> out;
  std::function<void(const Track &)> visit = [&](const Track & track) {
    if (dynamic_cast<const LeafTrack *>(&track)) out.push_back(track.getInternalId());
    for (auto & child : track.getChildren()) visit(*child);
  };
  if (auto effect = song.getMasterTrack().getChildByInternalId(effect_id)) visit(*effect);
  return out;
}

} // namespace effectedit
