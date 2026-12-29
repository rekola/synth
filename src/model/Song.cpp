#include "PitchGlideDuration.h"
#include "../util/FileOpen.h"
#include "../util/FloatText.h"
#include "Song.h"
#include "SongStructure.h"

#include <charconv>
#include <chrono>
#include <mutex>
#include <cstdlib>
#include <cstring>
#include <set>

#include "../state/SongState.h"

#include "TrackCompiler.h"
#include "TrackNodes.h"

#include "InstrumentTrack.h"
#include "PercussionTrack.h"
#include "SampleTrack.h"
#include "SampleContent.h"
#include "Group.h"
#include "../audio/SampleFileLoader.h"
#include "../instruments/Oscillator.h"
#include "../instruments/PadSynth.h"
#include "../instruments/Noise.h"
#include "../instruments/FM.h"
#include "../instruments/Additive.h"
#include "../instruments/GenericInstrument.h"

#include "../effects/Distortion.h"
#include "../effects/ResonantFilter.h"
#include "../effects/BiquadFilter.h"
#include "../effects/Chorus.h"
#include "../effects/Phaser.h"
#include "../effects/Tremolo.h"
#include "../effects/Amplifier.h"
#include "../effects/EnvelopeFilter.h"
#include "../effects/Compressor.h"
#include "../effects/TapeDegradation.h"

#include "../bus/BusEffectRegistry.h"
#include "../state/MemoryParameterSource.h"
#include "../instruments/SF2GeneratorTable.h"

#include <tinyxml2/tinyxml2.h>

#include "../util/constants.h"

#include <fmt/core.h>
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <unordered_set>

using namespace std;
using namespace tinyxml2;

class XMLParameterSource : public ParameterSource {
public:
  XMLParameterSource(XMLElement * element) : element_(element) { }

  bool has(const std::string & name) const override { return element_->Attribute(name.c_str()) != 0; }

  void set(const std::string & name, int value) override { element_->SetAttribute(name.c_str(), value); }
  virtual void set(const std::string & name, float value) { element_->SetAttribute(name.c_str(), float_text::format(value).c_str()); }
  virtual void set(const std::string & name, const std::string & value) { element_->SetAttribute(name.c_str(), value.c_str()); }

protected:
  int getIntImpl(const std::string & name, int default_value) const override {
    auto value = element_->Attribute(name.c_str());
    return value ? atoi(value) : default_value;
  }
  string getTextImpl(const std::string & name, const std::string & default_value) const override {
    auto value = element_->Attribute(name.c_str());
    return value ? value : default_value;
  }
  float getFloatImpl(const std::string & name, float default_value) const override {
    auto value = element_->Attribute(name.c_str());
    return value ? float_text::parse(value) : default_value;
  }

private:
  XMLElement * element_;
};

// A <note>/<command> element's own "track" attribute prefers a track's
// textual id (SongObject::getId(), e.g. "chords") over its raw internal
// id, matching how every other track reference in the file (e.g. a
// <track id="..."> element itself) already reads - falls back to the
// internal id, stringified, only for a track with no textual id of its
// own. resolveTrackReference() below is this function's own inverse.
static string trackReferenceText(const Song & song, int track_id) {
  auto track = song.getMasterTrack().getChildByInternalId(track_id);
  if (track && !track->getId().empty()) return track->getId();
  return to_string(track_id);
}

// The inverse of trackReferenceText() above: a track attribute may be
// either a track's own textual id or its raw internal id written as a
// decimal string (a track with no textual id of its own) - tried in that
// order, so a numeric-looking textual id (however unlikely) still wins
// over misreading it as an internal id. nullptr if neither resolves.
static const Track * resolveTrackReference(const Song & song, const char * text) {
  auto track = song.getMasterTrack().getChildById(text);
  if (track) return track;
  return song.getMasterTrack().getChildByInternalId(atoi(text));
}

string
sampleSidecarPath(const string & song_filename, const string & clip_id, int layer_index) {
  filesystem::path song_path(song_filename);
  auto stem = layer_index == 0 ? clip_id : clip_id + "_" + to_string(layer_index + 1);
  auto sample_path = song_path.parent_path() / (song_path.stem().string() + ".samples") / (stem + ".wav");
  return sample_path.string();
}

// A SampleTrack's own background bed's sidecar .wav stem/path - the same
// `<song-stem>.samples/` directory a clip's own sidecar uses
// (sampleSidecarPath() above), named by track id.
static string
sampleBackgroundStem(int track_id) {
  return "background_" + to_string(track_id);
}

static string
sampleBackgroundSidecarPath(const string & song_filename, int track_id) {
  filesystem::path song_path(song_filename);
  auto sample_path = song_path.parent_path() / (song_path.stem().string() + ".samples") / (sampleBackgroundStem(track_id) + ".wav");
  return sample_path.string();
}

// Parses a <pattern>'s own <note>/<command> children (and optional
// `length` attribute) directly into `pattern` - shared by the arrangement
// reader (Arrangement::patterns_by_track_id_'s own entry) and the clip reader
// below, which parse the identical <pattern> shape into two different
// kinds of owning container. false (with the malformed-command
// diagnostic already printed) on a corrupt <command>, matching both
// readers' own "bail the whole load out" contract on that.
static bool parsePatternContent(XMLElement & pattern_element, Pattern & pattern, Tuning tuning, const string & filename) {
  pattern.loadParameters(XMLParameterSource(&pattern_element));

  for (auto it = pattern_element.FirstChildElement("note"); it ; it = it->NextSiblingElement("note")) {
    auto row_text = it->Attribute("row");
    auto column_text = it->Attribute("column");
    auto velocity_text = it->Attribute("velocity");
    auto delay_text = it->Attribute("delay");
    auto fx_text = it->Attribute("fx");
    auto glide_text = it->Attribute("glide");

    auto value_text = it->GetText();
    if (!value_text) value_text = it->Attribute("value");

    if (value_text) {
      int row = row_text ? atoi(row_text) : 0;
      int start_column = column_text ? atoi(column_text) : 0;
      int velocity = velocity_text ? atoi(velocity_text) : constants::NEUTRAL_VELOCITY;
      int delay = delay_text ? atoi(delay_text) : 0;

      auto notes = Note::createFromString(value_text, velocity, delay, tuning);
      for (int i = 0; i < static_cast<int>(notes.size()); i++) {
        auto note = notes[static_cast<size_t>(i)];
        if (fx_text) note.setFx(fx_text);
        if (glide_text) note.setPitchGlideCode(pitch_glide::parse(glide_text));
	pattern.setNote(row, start_column + i, note);
      }
    } else if (velocity_text || fx_text) {
      // No note: aftertouch when it has a velocity (its pressure), else a cell that only carries fx.
      Note cell;
      if (velocity_text) cell = Note::aftertouch(atoi(velocity_text), delay_text ? atoi(delay_text) : 0);
      if (!fx_text || cell.setFx(fx_text)) pattern.setNote(row_text ? atoi(row_text) : 0, column_text ? atoi(column_text) : 0, cell);
    }
  }

  for (auto it = pattern_element.FirstChildElement("command"); it; it = it->NextSiblingElement("command")) {
    auto row_text = it->Attribute("row");
    auto column_text = it->Attribute("column");
    auto data_text = it->Attribute("data");

    if (data_text) {
      int row = row_text ? atoi(row_text) : 0;
      int column = column_text ? atoi(column_text) : 0;
      // setData(), not the Command(string_view) constructor: untrusted
      // file data has to be actually detected as malformed here, not
      // silently fall back to a defined-but-wrong "----".
      Command command;
      if (!command.setData(data_text)) {
	fmt::print(stderr, "Malformed command \"{}\" at row {} in {}\n", data_text, row, filename);
	return false;
      }
      pattern.setCommand(row, column, command);
    }
  }
  return true;
}

// The pitched tuning a file names; a file without one is in 53-EDO.
static std::optional<Tuning> parseTuning(string_view text) {
  if (text.empty()) return Tuning::EDO53;
  for (auto tuning : kPitchedTunings) {
    if (text == to_string(tuning)) return tuning;
  }
  return std::nullopt;
}

// <generator name="..." value="..."/> children of an <instrument> element -
// song-authored SF2 generator overrides. Parsed *before* prepare() runs -
// prepare() is what actually applies these
// (GenericInstrument::prepare() -> Instrument::cloneWithOverrides()) and
// needs the full set already populated to decide whether cloning is even
// necessary. A recognized name resolves to its id and lands in
// generator_overrides_ (SF2GeneratorTable.h); an unrecognized one is kept,
// by name, in unknown_generator_overrides_ - preserved for a lossless
// round-trip but never applied by any backend (see that table's own doc
// comment for why an unrecognized name isn't simply rejected).
// "N/D": two whole numbers around a slash.
static bool parseSignatureText(const char * text, int & numerator, int & denominator) {
  const char * end = text + std::strlen(text);
  auto read = [&](const char *& at, int & out) {
    while (at != end && *at == ' ') at++;
    auto r = std::from_chars(at, end, out);
    if (r.ec != std::errc()) return false;
    at = r.ptr;
    return true;
  };
  const char * at = text;
  if (!read(at, numerator) || at == end || *at != '/') return false;
  at++;
  return read(at, denominator);
}

static void loadGeneratorOverrides(GenericInstrument & instrument, XMLElement & element) {
  for (auto it = element.FirstChildElement("generator"); it; it = it->NextSiblingElement("generator")) {
    auto name = it->Attribute("name");
    auto value_text = it->Attribute("value");
    if (!name || !value_text) continue;
    float value = float_text::parse(value_text);
    auto id = sf2GeneratorIdForName(name);
    if (id) instrument.addGeneratorOverride(*id, value);
    else instrument.addUnknownGeneratorOverride(name, value);
  }
}

static void storeGeneratorOverrides(const GenericInstrument & instrument, XMLDocument & doc, XMLElement * track_element) {
  for (auto & [id, value] : instrument.getGeneratorOverrides()) {
    auto name = sf2GeneratorNameForId(id);
    if (!name) continue; // every id here came from a known name in the first place
    auto generator_element = doc.NewElement("generator");
    generator_element->SetAttribute("name", name);
    generator_element->SetAttribute("value", float_text::format(value).c_str());
    track_element->InsertEndChild(generator_element);
  }
  for (auto & [name, value] : instrument.getUnknownGeneratorOverrides()) {
    auto generator_element = doc.NewElement("generator");
    generator_element->SetAttribute("name", name.c_str());
    generator_element->SetAttribute("value", float_text::format(value).c_str());
    track_element->InsertEndChild(generator_element);
  }
}

// The pool index a track's `instrument` attribute names: the id of a pool
// entry. -1 if it names none.
static int poolIndexForReference(const InstrumentPool & pool, const char * text) {
  auto & instruments = pool.getInstruments();
  for (size_t i = 0; i < instruments.size(); i++) {
    if (!instruments[i]->getId().empty() && instruments[i]->getId() == text) return static_cast<int>(i);
  }
  return -1;
}

static std::unique_ptr<Track> parseChildTrack(XMLElement & element, const InstrumentProvider & provider, const InstrumentPool & pool) {
  // "master" is the tree parent, never an element a song names
  if (string_view(element.Name()) == "master") return std::unique_ptr<Track>(nullptr);
  auto track = tracknodes::makeTrack(element.Name());
  if (!track) return std::unique_ptr<Track>(nullptr);

  track->loadParameters(XMLParameterSource(&element));
  if (auto * instrument_track = dynamic_cast<InstrumentTrack *>(track.get())) {
    if (auto text = element.Attribute("instrument")) {
      auto index = poolIndexForReference(pool, text);
      if (index >= 0) instrument_track->setInstrumentId(index);
    }
  }

  auto generic_instrument = dynamic_cast<GenericInstrument *>(track.get());
  if (generic_instrument) {
    loadGeneratorOverrides(*generic_instrument, element);
  }

  auto instrument = dynamic_cast<Instrument *>(track.get());
  if (instrument) {
    instrument->prepare(provider);
  }

  for (auto it = element.FirstChildElement(); it ; it = it->NextSiblingElement() ) {
    if (string_view(it->Name()) == "generator") continue; // data, not a nested track - handled above
    if (string_view(it->Name()) == tracknodes::kRoutingType) continue; // read below
    auto child = parseChildTrack(*it, provider, pool);
    if (!child) return std::unique_ptr<Track>(nullptr);
    track->addChild(std::move(child));
  }

  std::vector<Routing> routings;
  for (auto it = element.FirstChildElement(tracknodes::kRoutingType); it; it = it->NextSiblingElement(tracknodes::kRoutingType)) {
    routings.emplace_back().loadParameters(XMLParameterSource(it));
  }
  track->setRoutings(std::move(routings));

  // A leaf instrument has nothing to do with children (they used to be FM
  // modulators).
  if (instrument && !track->getChildren().empty()) {
    return std::unique_ptr<Track>(nullptr);
  }

  return track;
}

// Writes <note>/<command> children into `pattern_element` for every row
// `pattern` actually has content on, in ascending row order - the write
// side of parsePatternContent() above, shared the same way by the
// arrangement writer and the clip writer below. Reads the raw row->note-
// columns map directly (sorted, since it's an unordered_map) rather than
// looping some external row bound.
static void storePatternContent(XMLDocument & doc, XMLElement * pattern_element, const Pattern & pattern, Tuning tuning) {
  XMLParameterSource pattern_parameters(pattern_element);
  pattern.storeParameters(pattern_parameters);

  vector<unsigned short> rows;
  for (auto & [ row, nv ] : pattern.getNotesByRow()) rows.push_back(row);
  sort(rows.begin(), rows.end());
  for (auto row : rows) {
    auto & nv = pattern.getNotesByRow().at(row);
    // TODO: check if velocity and delay are same, and store notes in single element
    for (size_t col = 0; col < nv.size(); col++) {
      auto & note = nv[col];
      // An undefined note (Note::isDefined() false) carries no data worth
      // persisting, and its toString() text ("···") isn't a value
      // Note::stringToKey() can parse back on load - only ever meant for
      // display. A column can still hold one of these as a mid-vector gap
      // (e.g. a chord's lower note deleted while a higher one stays
      // defined - Pattern::deleteNote only trims trailing entries), so
      // skip it here rather than assuming the vector itself never holds one.
      // A cell with only fx (no note) is kept, as a <note> with no text.
      if (!note.hasContent()) continue;
      auto note_element = doc.NewElement("note");
      note_element->SetAttribute("row", static_cast<int>(row));
      if (col > 0) note_element->SetAttribute("column", static_cast<int>(col));
      if (note.hasVelocityAndDelay()) {
        // A note-on's velocity, an OFF's lift, or the pressure of aftertouch;
        // neutral is left out, except for aftertouch: with no text and no value
        // its velocity is what tells it from a cell with only fx.
        if (note.isAftertouch() || note.getVelocity() != constants::NEUTRAL_VELOCITY) note_element->SetAttribute("velocity", note.getVelocity());
        if (note.getDelay() > 0) note_element->SetAttribute("delay", note.getDelay());
      }
      if (note.hasFx()) note_element->SetAttribute("fx", std::string(note.getFx()).c_str());
      if (note.hasPitchGlide()) note_element->SetAttribute("glide", pitch_glide::text(note.getPitchGlideCode()).c_str());
      // The text is the note or OFF; aftertouch has none, like its empty note column.
      if (note.isDefined() && !note.isAftertouch()) note_element->SetText(note.toString(tuning).c_str());
      pattern_element->InsertEndChild(note_element);
    }
  }

  for (auto & [ row, cv ] : pattern.getCommandsByRow()) {
    for (size_t col = 0; col < cv.size(); col++) {
      auto & command = cv[col];
      // A mid-vector gap (one column's own command cleared while a
      // higher-numbered one stays defined) is possible the same way it is
      // for notes - see storePatternContent()'s own note-writing loop
      // above for why this is skipped rather than assumed unreachable.
      if (!command.isDefined()) continue;
      auto data = to_string(command);
      auto command_element = doc.NewElement("command");
      command_element->SetAttribute("row", static_cast<int>(row));
      if (col > 0) command_element->SetAttribute("column", static_cast<int>(col));
      command_element->SetAttribute("data", data.c_str());
      pattern_element->InsertEndChild(command_element);
    }
  }
}

static void storeChildTrack(const Track & track, XMLDocument & doc, XMLElement * target_element, const InstrumentPool & pool) {
  auto name = track.getElementName();
  auto track_element = doc.NewElement(name);
  XMLParameterSource parameters(track_element);
  track.storeParameters(parameters);
  // A track names its instrument by the instrument's id, so reordering the
  // pool in the file doesn't repoint it.
  if (auto * instrument_track = dynamic_cast<const InstrumentTrack *>(&track)) {
    auto index = instrument_track->getInstrumentId();
    auto & instruments = pool.getInstruments();
    if (index >= 0 && index < static_cast<int>(instruments.size()) && !instruments[static_cast<size_t>(index)]->getId().empty()) {
      track_element->SetAttribute("instrument", instruments[static_cast<size_t>(index)]->getId().c_str());
    }
  }

  for (auto & routing : track.getRoutings()) {
    auto element = doc.NewElement(tracknodes::kRoutingType);
    XMLParameterSource values(element);
    routing.storeParameters(values);
    track_element->InsertEndChild(element);
  }

  for (auto & child : track.getChildren()) {
    storeChildTrack(*child, doc, track_element, pool);
  }

  auto generic_instrument = dynamic_cast<const GenericInstrument *>(&track);
  if (generic_instrument) {
    storeGeneratorOverrides(*generic_instrument, doc, track_element);
  }

  target_element->InsertEndChild(track_element);
}

// Every InstrumentTrack in the tree (Group/Effect wrappers included - a pool
// index has no notion of "root track only") whose pool index `remap` changes,
// with the new one.
static void collectInstrumentIdChanges(const Track & track, const std::function<int(int)> & remap, std::vector<std::pair<int, int>> & changes) {
  if (auto * instrument_track = dynamic_cast<const InstrumentTrack *>(&track)) {
    auto id = instrument_track->getInstrumentId();
    if (auto new_id = remap(id); new_id != id) changes.emplace_back(track.getInternalId(), new_id);
  }
  for (auto & child : track.getChildren()) collectInstrumentIdChanges(*child, remap, changes);
}

void
Song::removeInstrument(int index) {
  auto & instruments = getInstrumentPool().getInstruments();
  if (index < 0 || index >= static_cast<int>(instruments.size())) return;
  Edit edit(*this, "remove instrument");
  std::vector<std::pair<int, int> > changes;
  // Pointing past the slot shifts down, pointing at it is unassigned.
  collectInstrumentIdChanges(getMasterTrack(), [index](int id) { return id == index ? -1 : id > index ? id - 1
                                                                                                      : id; }, changes);
  doc_->removeChild(poolNode(), tracknodes::kChildrenSlot, static_cast<size_t>(index));
  for (auto [ track_id, new_id ] : changes) {
    editTrack(track_id, [&](Track & track) { static_cast<InstrumentTrack &>(track).setInstrumentId(new_id); });
  }
}

bool Song::moveInstrument(int from, int to) {
  auto count = static_cast<int>(getInstrumentPool().getInstruments().size());
  if (from == to || from < 0 || to < 0 || from >= count || to >= count) return false;
  Edit edit(*this, "move instrument");
  std::vector<std::pair<int, int>> changes;
  collectInstrumentIdChanges(getMasterTrack(), [from, to](int id) {
    if (id == from) return to;
    if (from < id && id <= to) return id - 1;
    if (to <= id && id < from) return id + 1;
    return id; }, changes);
  doc_->moveChild(poolNode(), tracknodes::kChildrenSlot, static_cast<size_t>(from), static_cast<size_t>(to));
  for (auto [track_id, new_id] : changes) {
    editTrack(track_id, [&](Track & track) { static_cast<InstrumentTrack &>(track).setInstrumentId(new_id); });
  }
  return true;
}

void
Song::addInstrument(std::unique_ptr<Track> instrument) {
  Edit edit(*this, "add instrument");
  if (instrument->getId().empty()) instrument->setId(generateUniqueInstrumentId());
  std::shared_ptr<Track> shared = std::move(instrument);
  auto node = compiler_->adopt(*doc_, shared);
  auto pool = poolNode();
  auto slot = doc_->get(pool)->children(tracknodes::kChildrenSlot);
  doc_->insertChild(pool, tracknodes::kChildrenSlot, slot ? slot->size() : 0, node);
  compiler_->commitAdopted(*doc_);
}

doc::NodeId
Song::masterNode() const {
  auto slot = doc_->get(doc_->root())->children("master");
  return slot && !slot->empty() ? slot->front() : doc::kNoNode;
}

doc::NodeId
Song::poolNode() const {
  auto slot = doc_->get(doc_->root())->children("instruments");
  return slot && !slot->empty() ? slot->front() : doc::kNoNode;
}

doc::NodeId
Song::busNode(int slot) const {
  auto nodes = doc_->get(doc_->root())->children("bus");
  return nodes && nodes->size() > static_cast<size_t>(slot) ? (*nodes)[static_cast<size_t>(slot)] : doc::kNoNode;
}

// The node of the track whose internal id is `track_id` (the master's
// included), searching its subtree.
static doc::NodeId findTrackNode(const doc::Document & document, doc::NodeId node, int track_id) {
  auto n = document.get(node);
  if (!n) return doc::kNoNode;
  if (auto iid = n->find(tracknodes::kIidKey)) {
    if (auto value = std::get_if<int64_t>(iid); value && *value == track_id) return node;
  }
  if (auto children = n->children(tracknodes::kChildrenSlot)) {
    for (auto child : *children) {
      if (auto found = findTrackNode(document, child, track_id); found != doc::kNoNode) return found;
    }
  }
  return doc::kNoNode;
}

doc::NodeId
Song::trackNode(int track_id) const {
  return findTrackNode(*doc_, masterNode(), track_id);
}

static void collectTrackIds(const doc::Document & document, doc::NodeId node, std::set<std::string> & ids) {
  auto n = document.get(node);
  if (!n) return;
  if (auto id = n->find("id")) {
    if (auto text = std::get_if<std::string>(id)) ids.insert(*text);
  }
  if (auto children = n->children(tracknodes::kChildrenSlot)) {
    for (auto child : *children) collectTrackIds(document, child, ids);
  }
}

std::string
Song::generateUniqueTrackId() const {
  std::set<std::string> taken;
  collectTrackIds(*doc_, masterNode(), taken);
  for (int n = 1; ; n++) {
    auto candidate = "track" + std::to_string(n);
    if (!taken.count(candidate)) return candidate;
  }
}

std::string
Song::generateUniqueInstrumentId() const {
  std::set<std::string> taken;
  if (auto children = doc_->get(poolNode())->children(tracknodes::kChildrenSlot)) {
    for (auto child : *children) {
      if (auto id = doc_->get(child)->find("id")) {
        if (auto text = std::get_if<std::string>(id)) taken.insert(*text);
      }
    }
  }
  for (int n = 1; ; n++) {
    auto candidate = "i" + std::to_string(n);
    if (!taken.count(candidate)) return candidate;
  }
}

const Track &
Song::addTrack(std::unique_ptr<Track> track, int after_track_id) {
  Edit edit(*this, "add track");
  if (track->getId().empty()) track->setId(generateUniqueTrackId());
  std::shared_ptr<Track> shared = std::move(track);

  auto parent = masterNode();
  std::string slot = tracknodes::kChildrenSlot;
  size_t index = doc_->get(parent)->children(slot) ? doc_->get(parent)->children(slot)->size() : 0;
  if (after_track_id >= 0) {
    if (auto after = trackNode(after_track_id); after != doc::kNoNode && after != parent) {
      auto after_node = doc_->get(after);
      parent = after_node->parent;
      slot = after_node->parent_slot;
      auto siblings = doc_->get(parent)->children(slot);
      index = static_cast<size_t>(std::find(siblings->begin(), siblings->end(), after) - siblings->begin()) + 1;
    }
  }
  auto node = compiler_->adopt(*doc_, shared);
  doc_->insertChild(parent, slot, index, node);
  compiler_->commitAdopted(*doc_);
  return *shared;
}

bool Song::canMoveTrack(int track_id, int onto_track_id) const {
  auto from = trackNode(track_id), onto = trackNode(onto_track_id);
  if (from == doc::kNoNode || onto == doc::kNoNode || from == masterNode() || onto == masterNode()) return false;
  auto a = doc_->get(from), b = doc_->get(onto);
  return a && b && a->parent == b->parent && a->parent_slot == b->parent_slot;
}

bool Song::moveTrack(int track_id, int onto_track_id) {
  if (track_id == onto_track_id || !canMoveTrack(track_id, onto_track_id)) return false;
  Edit edit(*this, "move track");
  auto from = trackNode(track_id), onto = trackNode(onto_track_id);
  auto n = doc_->get(from);
  auto parent = n->parent;
  auto slot = n->parent_slot;
  auto siblings = doc_->get(parent)->children(slot);
  auto index_of = [&](doc::NodeId node) {
    return static_cast<size_t>(std::find(siblings->begin(), siblings->end(), node) - siblings->begin());
  };
  doc_->moveChild(parent, slot, index_of(from), index_of(onto));
  return true;
}

// Where an attached node sits: its parent, slot and index there.
struct NodePlace {
  doc::NodeId parent;
  std::string slot;
  size_t index;
};

static NodePlace nodePlace(const doc::Document & document, doc::NodeId node) {
  auto n = document.get(node);
  auto siblings = document.get(n->parent)->children(n->parent_slot);
  return {n->parent, n->parent_slot, static_cast<size_t>(std::find(siblings->begin(), siblings->end(), node) - siblings->begin())};
}

static bool holdsTracks(const Track & track) {
  return track.getType() == TrackType::MASTER || track.getType() == TrackType::GROUP || track.getType() == TrackType::EFFECT;
}

bool Song::canReparentTrack(int track_id, int parent_id) const {
  auto & master = getMasterTrack();
  auto track = master.getChildByInternalId(track_id), parent = master.getChildByInternalId(parent_id);
  return track && parent && track != &master && holdsTracks(*parent) && !track->getChildByInternalId(parent_id);
}

bool Song::reparentTrack(int track_id, int parent_id, int index) {
  if (!canReparentTrack(track_id, parent_id)) return false;
  auto node = trackNode(track_id), parent = trackNode(parent_id);
  auto from = nodePlace(*doc_, node);
  auto children = doc_->get(parent)->children(tracknodes::kChildrenSlot);
  auto count = (children ? children->size() : 0) - (from.parent == parent ? 1 : 0);
  auto to = std::min(static_cast<size_t>(std::max(index, 0)), count);
  if (from.parent == parent && from.index == to) return false;
  Edit edit(*this, "move track");
  if (from.parent == parent) {
    doc_->moveChild(parent, from.slot, from.index, to);
  } else {
    doc_->removeChild(from.parent, from.slot, from.index);
    doc_->insertChild(parent, tracknodes::kChildrenSlot, to, node);
  }
  return true;
}

int Song::wrapTrack(int track_id, std::unique_ptr<Track> wrapper) {
  auto track = getMasterTrack().getChildByInternalId(track_id);
  if (!track || track == &getMasterTrack() || !wrapper || !holdsTracks(*wrapper) || !wrapper->getChildren().empty()) return -1;
  if (auto * effect = dynamic_cast<MonoEffect *>(wrapper.get())) {
    // What it gets has no position any more: it stands where the one source in it does.
    for (auto source = track; source; source = source->getChildren().size() == 1 ? source->getChildren()[0].get() : nullptr) {
      auto take = [effect](const auto & from) {
        effect->setAzimuth(from.getAzimuth());
        effect->setElevation(from.getElevation());
        effect->setDistance(from.getDistance());
        effect->setExtent(from.getExtent());
      };
      if (auto * inner = dynamic_cast<const MonoEffect *>(source)) {
        take(*inner);
        break;
      }
      if (auto * leaf = dynamic_cast<const LeafTrack *>(source)) take(*leaf);
    }
  }
  Edit edit(*this, wrapper->getType() == TrackType::EFFECT ? "add effect" : "add group");
  if (wrapper->getId().empty()) wrapper->setId(generateUniqueTrackId());
  auto wrapper_id = wrapper->getInternalId();
  auto node = trackNode(track_id);
  auto place = nodePlace(*doc_, node);
  auto wrapper_node = compiler_->adopt(*doc_, std::shared_ptr<Track>(std::move(wrapper)));
  doc_->removeChild(place.parent, place.slot, place.index);
  doc_->insertChild(place.parent, place.slot, place.index, wrapper_node);
  compiler_->commitAdopted(*doc_);
  doc_->insertChild(wrapper_node, tracknodes::kChildrenSlot, 0, node);
  return wrapper_id;
}

int Song::wrapContents(int track_id, std::unique_ptr<Track> wrapper) {
  auto & master = getMasterTrack();
  const Track * holder = track_id == master.getInternalId() ? &master : master.getChildByInternalId(track_id);
  if (!holder) return -1;
  std::vector<int> top;
  for (auto & child : holder->getChildren()) top.push_back(child->getInternalId());
  if (top.empty()) return -1;
  Edit edit(*this, "add effect");
  const int id = wrapTrack(top.front(), std::move(wrapper));
  for (size_t i = 1; id >= 0 && i < top.size(); i++) {
    const auto node = trackNode(top[i]);
    const auto place = nodePlace(*doc_, node);
    doc_->removeChild(place.parent, place.slot, place.index);
    doc_->insertChild(trackNode(id), tracknodes::kChildrenSlot, i, node);
  }
  return id;
}

bool Song::unwrapTrack(int track_id) {
  auto track = getMasterTrack().getChildByInternalId(track_id);
  if (!track || track == &getMasterTrack() || !holdsTracks(*track)) return false;
  Edit edit(*this, track->getType() == TrackType::EFFECT ? "remove effect" : "remove group");
  auto node = trackNode(track_id);
  auto place = nodePlace(*doc_, node);
  // While the wrapper is still in the tree, or taking them out would not be recorded.
  auto slot = doc_->get(node)->children(tracknodes::kChildrenSlot);
  for (size_t i = slot ? slot->size() : 0; i > 0; i--) {
    auto child = doc_->removeChild(node, tracknodes::kChildrenSlot, i - 1);
    doc_->insertChild(place.parent, place.slot, place.index + 1, child);
  }
  doc_->removeChild(place.parent, place.slot, place.index);
  return true;
}

bool Song::swapWithInner(int track_id) {
  auto outer = getMasterTrack().getChildByInternalId(track_id);
  if (!outer || outer == &getMasterTrack() || !holdsTracks(*outer) || outer->getChildren().size() != 1 || !holdsTracks(*outer->getChildren()[0])) return false;
  Edit edit(*this, "move effect");
  const auto outer_node = trackNode(track_id), inner_node = trackNode(outer->getChildren()[0]->getInternalId());
  const auto place = nodePlace(*doc_, outer_node);
  // Each is taken out of something that is in the tree, or it would not be recorded.
  doc_->removeChild(outer_node, tracknodes::kChildrenSlot, 0);
  doc_->insertChild(place.parent, place.slot, place.index + 1, inner_node);
  auto slot = doc_->get(inner_node)->children(tracknodes::kChildrenSlot);
  for (size_t i = slot ? slot->size() : 0; i > 0; i--)
    doc_->insertChild(outer_node, tracknodes::kChildrenSlot, 0, doc_->removeChild(inner_node, tracknodes::kChildrenSlot, i - 1));
  doc_->removeChild(place.parent, place.slot, place.index);
  doc_->insertChild(inner_node, tracknodes::kChildrenSlot, 0, outer_node);
  return true;
}

bool
Song::removeTrack(int id) {
  Edit edit(*this, "remove track");
  auto node = trackNode(id);
  // The last playable track stays: the editor has nothing to stand on without one.
  std::function<int(const Track &)> leaves = [&](const Track & track) {
    int count = dynamic_cast<const LeafTrack *>(&track) ? 1 : 0;
    for (auto & child : track.getChildren()) count += leaves(*child);
    return count;
  };
  auto removed = getMasterTrack().getChildByInternalId(id);
  if (node == doc::kNoNode || node == masterNode() || (removed && leaves(*removed) >= leaves(getMasterTrack()))) {
    edit.discard();
    return false;
  }
  auto n = doc_->get(node);
  auto parent = n->parent;
  auto slot = n->parent_slot;
  auto siblings = doc_->get(parent)->children(slot);
  auto index = static_cast<size_t>(std::find(siblings->begin(), siblings->end(), node) - siblings->begin());
  doc_->removeChild(parent, slot, index);
  return true;
}

// Sample rate of the bus effects that only hold settings and never run.
static constexpr int kPlaceholderBusSampleRate = 44100;

static void writeChangedAttributes(doc::Document & document, doc::NodeId node, const tracknodes::ParamBag & before, const tracknodes::ParamBag & after) {
  for (auto & [key, value] : after.values()) {
    auto old = before.values().find(key);
    if (old == before.values().end() || old->second != value) document.setProperty(node, key, doc::Value(value));
  }
  for (auto & [key, value] : before.values()) {
    if (!after.values().count(key)) document.setProperty(node, key, doc::Value());
  }
}

bool
Song::editTrack(int track_id, const std::function<void(Track &)> & edit) {
  auto node = trackNode(track_id);
  if (node == doc::kNoNode) return false;
  auto n = doc_->get(node);

  // A scratch copy built from the node, changed by `edit`; what differs in
  // the attributes it stores is what gets written back. Attributes nothing
  // here recognizes are never in either bag, so they stay as they were.
  auto scratch = tracknodes::makeTrack(n->type);
  if (!scratch) return false;
  scratch->loadParameters(tracknodes::NodeParameterSource(*doc_, node));
  if (node == masterNode()) scratch->setId("master");
  tracknodes::ParamBag before;
  scratch->storeParameters(before);
  edit(*scratch);
  tracknodes::ParamBag after;
  scratch->storeParameters(after);
  if (before.values() == after.values()) return true;

  Edit scope(*this, "edit track");
  writeChangedAttributes(*doc_, node, before, after);
  return true;
}

doc::NodeId Song::sourcesNode() const {
  auto slot = doc_->get(doc_->root())->children("sources");
  return slot && !slot->empty() ? slot->front() : doc::kNoNode;
}

doc::NodeId Song::sourceNode(std::string_view id) const {
  if (auto slot = doc_->get(sourcesNode())->children(tracknodes::kChildrenSlot)) {
    for (auto child : *slot) {
      if (auto text = doc_->get(child)->find("id")) {
        if (auto value = std::get_if<std::string>(text); value && *value == id) return child;
      }
    }
  }
  return doc::kNoNode;
}

static void collectRoutingOwners(const doc::Document & document, doc::NodeId node, std::vector<doc::NodeId> & out) {
  auto n = document.get(node);
  if (!n) return;
  if (n->type == "track") out.push_back(node);
  if (auto children = n->children(tracknodes::kChildrenSlot)) {
    for (auto child : *children) collectRoutingOwners(document, child, out);
  }
}

std::vector<doc::NodeId> Song::routingOwners() const {
  std::vector<doc::NodeId> out;
  if (auto slot = doc_->get(poolNode())->children(tracknodes::kChildrenSlot)) out = *slot;
  collectRoutingOwners(*doc_, masterNode(), out);
  return out;
}

doc::NodeId Song::routingOwner(int owner_id) const {
  for (auto node : routingOwners()) {
    if (auto iid = doc_->get(node)->find(tracknodes::kIidKey)) {
      if (auto value = std::get_if<int64_t>(iid); value && *value == owner_id) return node;
    }
  }
  return doc::kNoNode;
}

static std::vector<Routing> routingsOf(const doc::Document & document, doc::NodeId node) {
  std::vector<Routing> out;
  if (auto slot = document.get(node)->children(tracknodes::kRoutingSlot)) {
    for (auto child : *slot) out.emplace_back().loadParameters(tracknodes::NodeParameterSource(document, child));
  }
  return out;
}

std::vector<Routing> Song::getRoutings(int owner_id) const {
  auto node = routingOwner(owner_id);
  return node == doc::kNoNode ? std::vector<Routing>() : routingsOf(*doc_, node);
}

int Song::countRoutings(std::string_view source_id) const {
  int count = 0;
  for (auto node : routingOwners())
    for (auto & routing : routingsOf(*doc_, node))
      if (routing.source == source_id) count++;
  return count;
}

bool Song::setRoutings(int owner_id, const std::vector<Routing> & routings) {
  auto node = routingOwner(owner_id);
  if (node == doc::kNoNode) return false;
  const auto current = routingsOf(*doc_, node);
  if (current == routings) return true;
  Edit scope(*this, routings.size() > current.size() ? "add routing" : routings.size() < current.size() ? "remove routing"
                                                                                                        : "edit routing");
  for (size_t i = current.size(); i > routings.size(); i--) doc_->removeChild(node, tracknodes::kRoutingSlot, i - 1);
  for (size_t i = 0; i < routings.size(); i++) {
    if (i < current.size() && current[i] == routings[i]) continue;
    tracknodes::ParamBag after;
    routings[i].storeParameters(after);
    if (i < current.size()) {
      const auto child = doc_->get(node)->children(tracknodes::kRoutingSlot)->at(i);
      writeChangedAttributes(*doc_, child, tracknodes::nodeAttributes(*doc_, child), after);
    } else {
      auto added = doc_->create(tracknodes::kRoutingType);
      for (auto & [key, value] : after.values()) doc_->setProperty(added, key, doc::Value(value));
      doc_->insertChild(node, tracknodes::kRoutingSlot, i, added);
    }
  }
  return true;
}

std::string Song::addSource(std::string_view element) {
  auto source = makeSource(element);
  if (!source) return {};
  std::set<std::string> taken;
  if (auto slot = doc_->get(sourcesNode())->children(tracknodes::kChildrenSlot)) {
    for (auto child : *slot) {
      if (auto text = doc_->get(child)->find("id")) {
        if (auto value = std::get_if<std::string>(text)) taken.insert(*value);
      }
    }
  }
  for (auto node : routingOwners())
    for (auto & routing : routingsOf(*doc_, node)) taken.insert(routing.source);
  while (taken.count(source->id())) source->number++;
  addSource(*source);
  return source->id();
}

void Song::addSource(const SongSource & source) {
  Edit scope(*this, "add source");
  auto node = doc_->create(source.element());
  tracknodes::ParamBag bag;
  source.storeParameters(bag);
  for (auto & [key, value] : bag.values()) doc_->setProperty(node, key, doc::Value(value));
  auto parent = sourcesNode();
  auto slot = doc_->get(parent)->children(tracknodes::kChildrenSlot);
  doc_->insertChild(parent, tracknodes::kChildrenSlot, slot ? slot->size() : 0, node);
}

bool Song::editSource(std::string_view id, const std::function<void(SongSource &)> & edit) {
  auto node = sourceNode(id);
  auto source = node == doc::kNoNode ? std::nullopt : makeSource(doc_->get(node)->type);
  if (!source) return false;
  source->loadParameters(tracknodes::NodeParameterSource(*doc_, node));
  tracknodes::ParamBag before, after;
  source->storeParameters(before);
  edit(*source);
  source->storeParameters(after);
  if (before.values() == after.values()) return true;
  Edit scope(*this, "edit source");
  writeChangedAttributes(*doc_, node, before, after);
  return true;
}

int Song::removeSource(std::string_view id) {
  auto node = sourceNode(id);
  if (node == doc::kNoNode) return -1;
  Edit scope(*this, "remove source");
  int removed = 0;
  for (auto owner : routingOwners()) {
    const auto routings = routingsOf(*doc_, owner);
    for (size_t i = routings.size(); i > 0; i--) {
      if (routings[i - 1].source != id) continue;
      doc_->removeChild(owner, tracknodes::kRoutingSlot, i - 1);
      removed++;
    }
  }
  auto parent = sourcesNode();
  const auto & slot = *doc_->get(parent)->children(tracknodes::kChildrenSlot);
  const auto at = static_cast<size_t>(std::find(slot.begin(), slot.end(), node) - slot.begin());
  doc_->removeChild(parent, tracknodes::kChildrenSlot, at);
  return removed;
}

void Song::editBusEffect(int slot, const std::function<void(BusEffect &)> & edit) {
  auto node = busNode(slot);
  auto descriptor = node == doc::kNoNode ? nullptr : findBusEffectDescriptor(doc_->get(node)->type);
  if (!descriptor) return;
  auto scratch = descriptor->factory(kPlaceholderBusSampleRate);
  scratch->loadParameters(tracknodes::NodeParameterSource(*doc_, node));
  tracknodes::ParamBag before, after;
  scratch->storeParameters(before);
  edit(*scratch);
  scratch->storeParameters(after);
  if (before.values() == after.values()) return;

  Edit scope(*this, "edit bus effect");
  writeChangedAttributes(*doc_, node, before, after);
}

void Song::swapBusEffects() {
  Edit scope(*this, "swap bus effects");
  doc_->moveChild(doc_->root(), "bus", 0, 1);
}

void
Song::compileTracks(const InstrumentProvider * provider) {
  TrackCompiler::Roots roots;
  roots.master = masterNode();
  roots.pool = poolNode();
  roots.bus[0] = busNode(0);
  roots.bus[1] = busNode(1);
  roots.sources = sourcesNode();
  auto compiled = std::const_pointer_cast<CompiledTracks>(compiler_->compile(*doc_, roots, provider));
  compiled->generation = ++tracks_generation_;
  tracks_ = std::move(compiled);
  tracks_stamp_ = TrackCompiler::stamp(*doc_, roots);
}

void
Song::recompileTracksIfChanged() {
  TrackCompiler::Roots roots;
  roots.master = masterNode();
  roots.pool = poolNode();
  roots.bus[0] = busNode(0);
  roots.bus[1] = busNode(1);
  roots.sources = sourcesNode();
  if (TrackCompiler::stamp(*doc_, roots) != tracks_stamp_) compileTracks(nullptr);
}

SongScalars
Song::scalars() const {
  SongScalars out;
  out.tempo = getTempo();
  out.swing = getSwing();
  out.standard_pitch = getStandardPitch();
  out.time_signature = getTimeSignature();
  out.running_bars = getRunningBars();
  out.launch_quantization = getLaunchQuantization();
  out.tuning = getTuning();
  out.ear_height = getEarHeight();
  out.limiter = getLimiter();
  out.floor_reflection_enabled = getFloorReflectionEnabled();
  out.floor_reflection_strength = getFloorReflectionStrength();
  out.ground_absorption = getGroundAbsorption();
  out.scale_corrections = just_intonation::scaleCorrectionsFor(getTuning(), getScale(), getKey());
  return out;
}

void
Song::publishContent() const {
  content_publisher_->publish(compileContent());
}

// Sets the content's has_*_commands flags.
static void
noteSeekCommands(PlaybackContent & content) {
  content.has_tempo_commands = !content.arrangement.getTempoChanges().empty();
  auto scan = [&](const Pattern & pattern) {
    for (auto & [row, columns] : pattern.getCommandsByRow()) {
      for (auto & command : columns) {
        if (!command.isDefined()) continue;
        if (command.isGlobalPitchSlide()) content.has_global_pitch_commands = true;
        if (command.isTempoSet()) content.has_tempo_commands = true;
      }
    }
  };
  for (auto & [track_id, pattern] : content.arrangement.getPatternsByTrack()) scan(pattern);
  for (auto & [track_id, clips] : content.clips_by_track)
    for (auto & clip : clips) scan(clip.getLeafPattern());
}

std::unique_ptr<PlaybackContent>
Song::compileContent() const {
  auto content = std::make_unique<PlaybackContent>();
  content->scalars = scalars();
  content->tracks = tracks_;
  content->arrangement = getArrangement().toArrangement();
  for (auto track_id : clipTrackIds()) {
    auto & compiled = content->clips_by_track[track_id];
    for (auto clip : getClips(track_id)) compiled.push_back(clip.toClip());
  }
  for (int scene = 0; scene < sceneCount(); scene++) content->scenes.push_back({getSceneTempo(scene), getSceneTimeSignature(scene), getSceneFollowAction(scene)});
  content->playable_track_ids = getPlayableTrackIds();
  noteSeekCommands(*content);
  if ((content->has_global_pitch_commands || content->has_tempo_commands) && content->tracks && content->tracks->master) content->seek = seek_index::build(*content, SongStructure(*content->tracks->master));
  return content;
}

std::vector<int>
Song::clipTrackIds() const {
  std::vector<int> ids;
  const std::string prefix = "clips:";
  for (auto & slot : doc_->get(doc_->root())->slots) {
    if (slot.name.compare(0, prefix.size(), prefix) == 0) ids.push_back(std::atoi(slot.name.c_str() + prefix.size()));
  }
  return ids;
}

int
Song::getUsedSceneCount() const {
  size_t used = 0;
  for (auto track_id : clipTrackIds()) {
    auto clips = getClips(track_id);
    for (size_t i = clips.size(); i > used; i--) {
      if (!clips[i - 1].isEmpty()) {
        used = i;
        break;
      }
    }
  }
  return static_cast<int>(used);
}

ClipView
Song::addClip(Clip clip) {
  Edit edit(*this, "add clip");
  if (clip.getId().empty()) clip.setId(generateUniqueClipId());
  auto node = ClipView::create(context(), clip.getLeafTrackId());
  ClipView view(context(), node);
  view.assign(clip); // off to the side, so not history
  doc_->insertChild(doc_->root(), ClipList::slotName(clip.getLeafTrackId()), getClips(clip.getLeafTrackId()).size(), node);
  return view;
}

ClipView
Song::ensureClipAt(int track_id, int index) {
  Edit edit(*this, "ensure clip slot");
  auto clips = getClips(track_id);
  while (static_cast<int>(clips.size()) <= index) {
    doc_->insertChild(doc_->root(), ClipList::slotName(track_id), clips.size(), ClipView::create(context(), track_id));
  }
  return clips[static_cast<size_t>(index)];
}

std::string
Song::generateUniqueClipId() const {
  std::set<std::string> taken;
  for (auto track_id : clipTrackIds()) {
    for (auto clip : getClips(track_id)) taken.insert(clip.getId());
  }
  for (int n = 1; ; n++) {
    auto candidate = "clip" + std::to_string(n);
    if (!taken.count(candidate)) return candidate;
  }
}

bool
Song::publishedContentIsCurrent() const {
  auto content = ContentPublisher::Reader(*content_publisher_);
  auto fresh = compileContent();
  return contentDigest(content->scalars, content->arrangement, content->clips_by_track, content->scenes) == contentDigest(fresh->scalars, fresh->arrangement, fresh->clips_by_track, fresh->scenes);
}

// <bus> child elements are resolved to a slot by document order alone (no
// disambiguating attribute - see Song.h's own doc comment and the
// project-file plan): the first child is slot 0 (A), the second is slot 1
// (B). An unrecognized element name falls back to that slot's own default
// type (A -> reverb, B -> delay), never to None - an unrecognized name is
// a corrupted/future-version reference, which should degrade to "play
// something sensible," not go silent.
static void parseBusSlot(Song & song, int slot, XMLElement & element) {
  auto * descriptor = findBusEffectDescriptor(element.Name());
  if (!descriptor) {
    // TODO: route through this codebase's non-fatal load-warning channel
    // (see Controller.cpp) once one exists for Song::open() itself.
    descriptor = &findBusEffectDescriptor(slot == 0 ? BusEffectKind::Reverb : BusEffectKind::Delay);
  }
  std::unique_ptr<BusEffect> effect = descriptor->factory(kPlaceholderBusSampleRate);
  effect->loadParameters(XMLParameterSource(&element));
  song.setBusSlotKind(slot, descriptor->kind, effect.get());
}

// True when `slot` is still exactly the compiled-in default for its
// position (`default_kind`, with every parameter also still at that
// type's own default) - checked generically, via storeParameters()'s own
// deviation-only logic, rather than needing per-type knowledge here of
// what "default" means for every possible parameter.
static bool busSlotIsDefault(const Song & song, int slot, BusEffectKind default_kind) {
  if (song.getBusSlotKind(slot) != default_kind) return false;
  MemoryParameterSource params;
  song.getBusSlot(slot).storeParameters(params);
  return params.isEmpty();
}

static void storeBusSlotChild(const Song & song, int slot, XMLDocument & doc, XMLElement * bus) {
  auto & descriptor = findBusEffectDescriptor(song.getBusSlotKind(slot));
  auto element = doc.NewElement(descriptor.xmlName);
  XMLParameterSource params(element);
  song.getBusSlot(slot).storeParameters(params);
  bus->InsertEndChild(element);
}

// Writes <bus> only when the resolved 2-slot configuration actually
// deviates from the compiled-in default (A = reverb, B = delay, both at
// their own defaults) - the "default config stores nothing" rule, applied
// once to the whole bus rather than per slot, since <bus>'s presence is a
// full override of the default bus, not a per-slot merge with it (see
// Song.h's own doc comment). When something does need writing: slot 0 is
// always present (as <none/> if genuinely empty, otherwise as its own
// element, even bare if only slot 1 actually deviates - an unavoidable
// placeholder under "presence overrides, doesn't merge" - a 1-child <bus>
// always means "slot 0 only, slot 1 is empty" so there's no way to omit a
// non-empty slot 0); slot 1 is omitted only when it's genuinely empty
// (trailing-omission means empty on load, so relying on it here is always
// safe) - written explicitly, even bare, whenever it isn't, including
// when it's still the default delay (which must not be confused with the
// 1-child shorthand for "empty").
static void storeBusConfig(const Song & song, XMLDocument & doc, XMLElement * root) {
  bool a_default = busSlotIsDefault(song, 0, BusEffectKind::Reverb);
  bool b_default = busSlotIsDefault(song, 1, BusEffectKind::Delay);
  if (a_default && b_default) return;

  auto bus = doc.NewElement("bus");
  root->InsertEndChild(bus);

  bool a_none = song.getBusSlotKind(0) == BusEffectKind::None;
  bool b_none = song.getBusSlotKind(1) == BusEffectKind::None;
  if (a_none && b_none) return; // <bus/> - both slots empty

  storeBusSlotChild(song, 0, doc, bus);
  if (!b_none) storeBusSlotChild(song, 1, doc, bus);
}

static_assert(static_cast<int>(Tuning::EDO53) == 4, "songschema::kTuning's default is Tuning::EDO53");
static_assert(static_cast<int>(Scale::NONE) == 0, "songschema::kScale's default is Scale::NONE");

Song::Song(Tuning tuning, short key) {
  // Every transaction is replayed against a copy to check that its undo
  // record restores the tree; slow, for tests and debugging.
  static const bool verify = std::getenv("SYNTH_VERIFY_DOCUMENT") != nullptr;
  doc_->setVerify(verify);
  // The construction arguments are the starting state, not an edit.
  doc::set(*doc_, doc_->root(), songschema::kTuning, static_cast<int>(tuning));
  // A song always has a key; C unless one is given.
  if (key < 0) key = static_cast<short>(Note::stringToKey(tuning, "C"));
  doc::set(*doc_, doc_->root(), songschema::kKey, static_cast<int>(key));
  compiler_ = std::make_shared<TrackCompiler>();
  auto master = std::make_shared<MasterTrack>();
  master->loadParameters(MemoryParameterSource()); // the type's own defaults (collapsed)
  master->setId("master");
  auto master_node = compiler_->adopt(*doc_, master);
  doc_->insertChild(doc_->root(), "master", 0, master_node);
  doc_->insertChild(doc_->root(), "instruments", 0, doc_->create("instruments"));
  doc_->insertChild(doc_->root(), "sources", 0, doc_->create("sources"));
  doc_->insertChild(doc_->root(), "bus", 0, doc_->create(findBusEffectDescriptor(BusEffectKind::Reverb).xmlName));
  doc_->insertChild(doc_->root(), "bus", 1, doc_->create(findBusEffectDescriptor(BusEffectKind::Delay).xmlName));
  compiler_->commitAdopted(*doc_);
  compileTracks();
  arrangement_node_ = ArrangementView::create(*doc_);
  doc_->insertChild(doc_->root(), scoreschema::kArrangementSlot, 0, arrangement_node_);
  doc_->clearJournal();
  history_ = doc::UndoHistory();
}

void
Song::setBusSlotKind(int slot, BusEffectKind kind, const BusEffect * parameters) {
  slot = slot == 0 ? 0 : 1;
  Edit edit(*this, "set bus effect");
  auto node = doc_->create(findBusEffectDescriptor(kind).xmlName);
  if (parameters) {
    tracknodes::ParamBag bag;
    parameters->storeParameters(bag);
    for (auto & [ key, value ] : bag.values()) doc_->setProperty(node, key, doc::Value(value));
  }
  doc_->removeChild(doc_->root(), "bus", static_cast<size_t>(slot));
  doc_->insertChild(doc_->root(), "bus", static_cast<size_t>(slot), node);
}

// The text of a <notes> element: every text child (a comment among them does
// not end it), the file's own indentation taken off and blank lines at both
// ends dropped, so what the XML layout added is not part of the notes.
static std::string tidyNotesText(const XMLElement & element) {
  std::string raw;
  for (auto child = element.FirstChild(); child; child = child->NextSibling()) {
    if (auto text = child->ToText()) raw += text->Value();
  }
  std::vector<std::string> lines;
  for (size_t start = 0; start <= raw.size();) {
    auto end = raw.find('\n', start);
    if (end == std::string::npos) end = raw.size();
    auto line = raw.substr(start, end - start);
    if (!line.empty() && line.back() == '\r') line.pop_back();
    while (!line.empty() && (line.back() == ' ' || line.back() == '\t')) line.pop_back();
    lines.push_back(std::move(line));
    start = end + 1;
  }
  size_t indent = std::string::npos;
  for (auto & line : lines) {
    if (line.empty()) continue;
    indent = std::min(indent, line.find_first_not_of(" \t"));
  }
  if (indent == std::string::npos) return "";
  for (auto & line : lines) line = line.size() >= indent ? line.substr(indent) : "";
  size_t first = 0, last = lines.size();
  while (first < last && lines[first].empty()) first++;
  while (last > first && lines[last - 1].empty()) last--;
  std::string out;
  for (size_t i = first; i < last; i++) out += (i > first ? "\n" : "") + lines[i];
  return out;
}

bool
Song::open(const std::string & filename, const InstrumentProvider & provider, std::string * error) {
  auto fail = [&](const std::string & why) {
    if (error) *error = "Could not load " + filename + ": " + why;
    else fmt::print(stderr, "Could not load {}: {}\n", filename, why);
  };
  // setlocale(..., nullptr) returns a pointer into glibc's own internal
  // locale-name buffer, not a caller-owned string - it's only valid until
  // the very next setlocale() call, so it must be copied into a std::string
  // here rather than kept as a const char*: the setlocale(LC_ALL, "C") call
  // right below would otherwise overwrite the very buffer this points to,
  // so the restore at the end of this function would hand setlocale()
  // garbage instead of the original locale name.
  auto oldLocale = std::string{ setlocale(LC_ALL, nullptr) };
  setlocale(LC_ALL, "C");
  
  XMLDocument doc;
  FILE * song_file = openFile(filename, "rb");
  if (!song_file) {
    fail("cannot open file");
    setlocale(LC_ALL, oldLocale.c_str());
    return false;
  }
  const bool parsed = doc.LoadFile(song_file) == 0;
  fclose(song_file);
  if (!parsed) {
    // Covers both "file doesn't exist" and "file exists but isn't valid
    // XML" - tinyxml2's own ErrorStr() distinguishes them (and gives a
    // line number for the latter), which a caller-side blanket "file not
    // found" message can't - see main.cpp's own callers of openSong().
    fail(doc.ErrorStr());
    // Set the old locale before exiting
    setlocale(LC_ALL, oldLocale.c_str());
    return false;
  }

  auto song = doc.FirstChildElement("song");
  if (song) {
    // Read in another tuning, every note would be a wrong one.
    if (auto tuning = XMLParameterSource(song).get<std::string>("temperament"); !parseTuning(tuning)) {
      fail("the tuning \"" + tuning + "\" is not supported");
      setlocale(LC_ALL, oldLocale.c_str());
      return false;
    }
    loadParameters(XMLParameterSource(song)); // resets both bus slots to their compiled defaults

    // <bus>'s presence fully overrides the default bus (A = reverb,
    // B = delay) rather than merging with it - if absent, both slots
    // stay exactly as loadParameters() just reset them to. Children are
    // resolved to a slot by document order alone (see parseBusSlot()) -
    // a trailing missing child leaves that slot at None (empty), which
    // parseBusSlot() never sees since it's simply never called for it.
    auto bus = song->FirstChildElement("bus");
    if (bus) {
      setBusSlotKind(0, BusEffectKind::None);
      setBusSlotKind(1, BusEffectKind::None);
      int slot = 0;
      for (auto it = bus->FirstChildElement(); it && slot < 2; it = it->NextSiblingElement(), slot++) {
        parseBusSlot(*this, slot, *it);
      }
    }

    auto instruments = song->FirstChildElement("instruments");
    if (instruments) {
      {
	auto from = XMLParameterSource(instruments).get<std::string>("from");
	Edit pool_edit(*this, "set default kit");
	doc_->setProperty(poolNode(), "from", from.empty() ? doc::Value() : doc::Value(from));
      }
      for (auto it = instruments->FirstChildElement(); it; it = it->NextSiblingElement() ) {
	auto instrument = parseChildTrack(*it, provider, getInstrumentPool());
	// Unrecognized (or, recursively, containing an unrecognized child)
	// is fatal to the whole load, not silently dropped - makeTrack()
	// returns null for an unknown element name, which is caught here.
	if (!instrument) {
	  fmt::print(stderr, "Unrecognized or malformed <{}> in {}\n", it->Name(), filename);
	  setlocale(LC_ALL, oldLocale.c_str());
	  return false;
	}
	addInstrument(move(instrument));
      }
    }

    if (auto sources = song->FirstChildElement("sources")) {
      for (auto it = sources->FirstChildElement(); it; it = it->NextSiblingElement()) {
        auto source = makeSource(it->Name());
        if (!source) {
          fmt::print(stderr, "Unrecognized <{}> in {}\n", it->Name(), filename);
          setlocale(LC_ALL, oldLocale.c_str());
          return false;
        }
        source->loadParameters(XMLParameterSource(it));
        while (sourceNode(source->id()) != doc::kNoNode) source->number++;
        addSource(*source);
      }
    }

    auto tracks = song->FirstChildElement("tracks");
    if (tracks) {
      editTrack(getMasterTrack().getInternalId(), [&](Track & master) {
	master.loadParameters(XMLParameterSource(tracks));
	master.setId("master");
      });
      for (auto it = tracks->FirstChildElement(); it ; it = it->NextSiblingElement() ) {
	auto track = parseChildTrack(*it, provider, getInstrumentPool());
	// Same "fatal, not silently dropped" rule as the <instruments> loop
	// above - a song missing a whole track because its element name
	// wasn't recognized must fail to load, not open looking complete.
	if (!track) {
	  fmt::print(stderr, "Unrecognized or malformed <{}> in {}\n", it->Name(), filename);
	  setlocale(LC_ALL, oldLocale.c_str());
	  return false;
	}
	addTrack(move(track));
      }
    }
    // The editor needs a track to stand on: a file with none gets one.
    if (getPlayableTrackIds().empty()) addTrack(make_unique<InstrumentTrack>(0));

    {
      auto notes = song->FirstChildElement("notes");
      setSongNotes(notes ? tidyNotesText(*notes) : "");
    }

    clearScenes();
    if (auto scenes = song->FirstChildElement("scenes")) {
      int scene_index = 0;
      for (auto it = scenes->FirstChildElement("scene"); it; it = it->NextSiblingElement("scene"), scene_index++) {
        auto name = it->Attribute("name");
        setSceneName(scene_index, name ? name : "");
        setSceneTempo(scene_index, std::max(it->IntAttribute("tempo", 0), 0));
        int numerator = 0, denominator = 0;
        if (auto text = it->Attribute("timeSignature"); text && parseSignatureText(text, numerator, denominator) && numerator > 0 && numerator <= 32 && scenename::validDenominator(denominator)) {
          setSceneTimeSignature(scene_index, {numerator, denominator});
        }
        setSceneFollowAction(scene_index, followaction::parse(it->Attribute("followAction")));
        for (auto attribute : followaction::kReservedAttributes) {
          if (auto text = it->Attribute(attribute)) setSceneReservedAttribute(scene_index, attribute, text);
        }
      }
    }

    // Song's own flat, per-track clip list (Song.h's own getClips()
    // comment), read before <arrangement>, whose instances refer to it.
    // One <clip track="..."> per clip, a track's own clips in order. Each
    // <clip> holds its own name/loop/length (Clip::loadParameters()) plus a
    // nested <pattern>
    // for its leaf track's own note/command content - the same shape the
    // arrangement's own inline <pattern> uses (parsePatternContent()
    // above), just with no name/loop/length of its own.
    auto clips_element = song->FirstChildElement("clips");
    if (clips_element) {
      auto load_clip = [&](XMLElement * it, const Track * track) -> bool {
	Clip clip(track->getInternalId());
	auto sample_element = it->FirstChildElement("sample");
	if (sample_element) {
	  // One or more layers (Clip.h's own sample_layers_ comment) - each a
	  // sibling <sample> in take order, layer 0 first.
	  for (; sample_element; sample_element = sample_element->NextSiblingElement("sample")) {
	    // A named, exact file reference - missing/unreadable is fatal to
	    // the whole load, the same way a malformed <pattern> already is
	    // below, not silently skipped the way an unresolved instrument
	    // name falls back to a generic default elsewhere: the artist
	    // named one specific file, not something to resolve loosely.
	    auto file_attr = sample_element->Attribute("file");
	    if (!file_attr) {
	      fmt::print(stderr, "Malformed <sample> (missing file attribute) in {}\n", filename);
	      setlocale(LC_ALL, oldLocale.c_str());
	      return false;
	    }
	    auto sample_path = filesystem::path(filename).parent_path() / file_attr;
	    auto loaded = loadMonoSample(sample_path.string());
	    if (!loaded.buffer) {
	      fmt::print(stderr, "Could not load sample \"{}\" referenced by clip in {}\n", sample_path.string(), filename);
	      setlocale(LC_ALL, oldLocale.c_str());
	      return false;
	    }
	    auto & content = clip.getSampleLayers().empty() ? clip.getSampleContent() : clip.addSampleLayer();
	    content.setBuffer(loaded.buffer);
	    content.setNativeSampleRate(loaded.rate);
	    content.loadParameters(XMLParameterSource(sample_element));
	  }
	} else {
	  auto pattern_element = it->FirstChildElement("pattern");
	  if (pattern_element && !parsePatternContent(*pattern_element, clip.getLeafPattern(), getTuningForTrack(*track), filename)) {
	    setlocale(LC_ALL, oldLocale.c_str());
	    return false;
	  }
	}
	clip.loadParameters(XMLParameterSource(it));
	addClip(std::move(clip));
	return true;
      };
      for (auto it = clips_element->FirstChildElement(); it; it = it->NextSiblingElement()) {
	if (string_view(it->Name()) == "clip") {
	  auto track_text = it->Attribute("track");
	  auto track = track_text ? resolveTrackReference(*this, track_text) : nullptr;
	  if (!track) continue;
	  if (!load_clip(it, track)) return false;
	}
      }
    }

    // <arrangement>: the one timeline - each track's inline <pattern>,
    // its placed clips (<instance>) and a SampleTrack's background bed.
    if (auto arrangement = song->FirstChildElement("arrangement")) {
      auto timeline = getArrangement();
      for (auto it = arrangement->FirstChildElement("pattern"); it ; it = it->NextSiblingElement("pattern")) {
	auto track_text = it->Attribute("track");
	auto track = track_text ? resolveTrackReference(*this, track_text) : nullptr;
	if (!track) continue;

	Pattern pattern;
	if (!parsePatternContent(*it, pattern, getTuningForTrack(*track), filename)) {
	  setlocale(LC_ALL, oldLocale.c_str());
	  return false;
	}
	timeline.setPatternForTrack(track->getInternalId(), pattern);
      }

      // One <instance track row clip> per placement; no clip is a stop.
      for (auto it = arrangement->FirstChildElement(); it ; it = it->NextSiblingElement()) {
	if (string_view(it->Name()) == "instance") {
	  auto track_text = it->Attribute("track");
	  auto track = track_text ? resolveTrackReference(*this, track_text) : nullptr;
	  auto row_text = it->Attribute("row");
	  if (!track || !row_text) continue;
	  auto clip_text = it->Attribute("clip");
	  timeline.setInstance(track->getInternalId(), atoi(row_text), clip_text ? clip_text : "OFF");
	}
      }

      for (auto it = arrangement->FirstChildElement("tempo"); it; it = it->NextSiblingElement("tempo")) {
        auto row_text = it->Attribute("row");
        auto bpm_text = it->Attribute("bpm");
        if (row_text && bpm_text) setTempoChange(atoi(row_text), atoi(bpm_text));
      }
      for (auto it = arrangement->FirstChildElement("signature"); it; it = it->NextSiblingElement("signature")) {
        auto row_text = it->Attribute("row");
        auto signature_text = it->Attribute("timeSignature");
        auto signature = signature_text ? TimeSignature::parse(signature_text) : std::nullopt;
        if (row_text && signature) setSignatureChange(atoi(row_text), *signature);
      }
      for (auto it = arrangement->FirstChildElement("locator"); it; it = it->NextSiblingElement("locator")) {
        auto row_text = it->Attribute("row");
        auto name = it->GetText();
        if (row_text && name) setLocator(atoi(row_text), name);
      }

      // A background bed is never trimmed or tempo-stretched, so it has no
      // in/out/originalTempo of its own, unlike a clip's <sample>.
      for (auto it = arrangement->FirstChildElement("sampleBackground"); it ; it = it->NextSiblingElement("sampleBackground")) {
	auto track_text = it->Attribute("track");
	auto track = track_text ? resolveTrackReference(*this, track_text) : nullptr;
	if (!track) continue;

	auto file_attr = it->Attribute("file");
	if (!file_attr) {
	  fmt::print(stderr, "Malformed <sampleBackground> (missing file attribute) in {}\n", filename);
	  setlocale(LC_ALL, oldLocale.c_str());
	  return false;
	}
	auto sample_path = filesystem::path(filename).parent_path() / file_attr;
	auto loaded = loadMonoSample(sample_path.string());
	if (!loaded.buffer) {
	  fmt::print(stderr, "Could not load sample \"{}\" referenced by <sampleBackground> in {}\n", sample_path.string(), filename);
	  setlocale(LC_ALL, oldLocale.c_str());
	  return false;
	}
	SampleContent content;
	content.setBuffer(loaded.buffer);
	content.setNativeSampleRate(loaded.rate);
	timeline.setSampleBackground(track->getInternalId(), content);
      }
    }
  }

  // Set the old locale before exiting
  setlocale(LC_ALL, oldLocale.c_str());
  compileTracks(&provider); // prepares the default kit; instruments were prepared as they were parsed
  doc_->clearJournal();
  history_ = doc::UndoHistory(); // opening a file is not an edit
  if (content_published_mode_) publishContent();
  return true;
}

namespace {

void collectOwnedSamples(const XMLElement & element, const filesystem::path & samples_dir,
                         unordered_set<string> & names) {
  const string_view tag(element.Name());
  if (tag == "sample" || tag == "sampleBackground") {
    if (const char * file = element.Attribute("file")) {
      auto path = filesystem::path(file).lexically_normal();
      if (path.parent_path() == samples_dir && path.extension() == ".wav") names.insert(path.filename().string());
    }
  }
  for (auto * child = element.FirstChildElement(); child; child = child->NextSiblingElement())
    collectOwnedSamples(*child, samples_dir, names);
}

struct SongSaveFiles {
  filesystem::path staging;
  vector<pair<filesystem::path, filesystem::path>> samples;
  size_t published = 0;
  bool committed = false;

  ~SongSaveFiles() {
    error_code ec;
    if (!committed) {
      for (size_t i = 0; i < published; ++i) filesystem::remove(samples[i].second, ec);
    }
    if (!staging.empty()) filesystem::remove_all(staging, ec);
  }
};

} // namespace

bool
Song::save(const std::string & filename, std::string * error) const {
  namespace fs = filesystem;
  if (error) error->clear();
  auto fail = [&](const string & action, const fs::path & path) {
    if (error) *error = action + ": " + path.string();
    return false;
  };
  if (filename.empty()) return fail("No song filename", filename);

  // Keep the sidecar names reserved against another save in this process.
  static mutex saves;
  lock_guard guard(saves);
  const fs::path song_path(filename);
  error_code ec;
  const auto prior = fs::symlink_status(song_path, ec);
  const auto type = prior.type();
  if (type != fs::file_type::not_found && type != fs::file_type::regular)
    return fail("Cannot replace song file", song_path);

  SongSaveFiles files;
  auto stamp = chrono::steady_clock::now().time_since_epoch().count();
  auto staging = song_path.parent_path() / (".synth-save-" + to_string(stamp));
  if (!fs::create_directory(staging, ec)) return fail("Cannot stage song", song_path);
  files.staging = std::move(staging);
  fs::permissions(files.staging, fs::perms::owner_all, ec);
  if (ec) return fail("Cannot protect staged song", song_path);

  const auto samples_dir = song_path.parent_path() / (song_path.stem().string() + ".samples");
  unordered_set<string> old_names;
  if (type == fs::file_type::regular) {
    if (FILE * previous = openFile(filename, "r+b")) {
      XMLDocument old;
      if (old.LoadFile(previous) == XML_SUCCESS) {
        if (auto * root = old.FirstChildElement("song")) collectOwnedSamples(*root, samples_dir.filename(), old_names);
      }
      fclose(previous);
    } else {
      return fail("Cannot open existing song for writing", song_path);
    }
  }
  unordered_set<string> live_names;
  auto stageSample = [&](fs::path & destination, const SampleContent & content) {
    const auto base = destination.stem().string();
    for (size_t version = 1;; ++version) {
      if (!fs::exists(destination, ec) && !ec && live_names.insert(destination.filename().string()).second) break;
      if (ec) return false;
      destination = samples_dir / (base + "-save" + to_string(version) + ".wav");
    }
    const auto source = files.staging / (to_string(files.samples.size()) + ".wav");
    if (!writeMonoSample(source.string(), *content.getBuffer(), content.getNativeSampleRate())) return false;
    files.samples.emplace_back(source, destination);
    return true;
  };

  struct RestoreLocale {
    string saved = setlocale(LC_ALL, nullptr);
    ~RestoreLocale() { setlocale(LC_ALL, saved.c_str()); }
  } locale;
  setlocale(LC_ALL, "C");

  XMLDocument doc;
  doc.InsertEndChild(doc.NewDeclaration());
    
  auto root = doc.NewElement("song");
  XMLParameterSource song_parameters(root);
  storeParameters(song_parameters);
  doc.InsertEndChild(root);

  storeBusConfig(*this, doc, root);

  if (auto slot = doc_->get(sourcesNode())->children(tracknodes::kChildrenSlot); slot && !slot->empty()) {
    auto sources = doc.NewElement("sources");
    for (auto node : *slot) {
      auto source = makeSource(doc_->get(node)->type);
      if (!source) continue;
      source->loadParameters(tracknodes::NodeParameterSource(*doc_, node));
      auto element = doc.NewElement(source->element());
      XMLParameterSource values(element);
      source->storeParameters(values);
      sources->InsertEndChild(element);
    }
    root->InsertEndChild(sources);
  }

  auto instruments = doc.NewElement("instruments");
  XMLParameterSource instruments_parameters(instruments);
  getInstrumentPool().storeParameters(instruments_parameters);
  root->InsertEndChild(instruments);

  auto tracks = doc.NewElement("tracks");
  XMLParameterSource tracks_parameters(tracks);
  getMasterTrack().storeParameters(tracks_parameters);
  root->InsertEndChild(tracks);

  // Sibling of <tracks>/<arrangement> - Song's own flat, per-track clip list
  // (Song.h's own getClips() comment). Omitted entirely (not written as an
  // empty <clips/>) when there's nothing in it, same "default/empty state
  // stores nothing" rule storeBusConfig() already follows - most songs
  // never use this feature at all, and a spurious empty element on every
  // one of them would just be diff noise. Walked via getRootTrackIds()
  // (tree order), not clips_by_track_ directly, for the same
  // deterministic-output reason storeChildTrack() walks the tree itself
  // rather than some other, unordered collection.
  auto compiled = compileContent();
  bool has_clips = std::any_of(compiled->clips_by_track.begin(), compiled->clips_by_track.end(),
    [](auto & entry) { return !entry.second.empty(); });
  if (has_clips) {
    auto clips_element = doc.NewElement("clips");
    root->InsertEndChild(clips_element);
    for (auto track_id : getRootTrackIds()) {
      auto & clips = compiled->getClips(track_id);
      if (clips.empty()) continue;

      auto track = getMasterTrack().getChildByInternalId(track_id);
      assert(track);
      if (!track) continue;
      auto track_tuning = getTuningForTrack(*track);
      auto track_ref = trackReferenceText(*this, track_id);

      for (auto & clip : clips) {
	auto clip_element = doc.NewElement("clip");
	clip_element->SetAttribute("track", track_ref.c_str());
	XMLParameterSource clip_parameters(clip_element);
	clip.storeParameters(clip_parameters);

	if (clip.hasSample()) {
	  // One <sample> child per layer, in take order (Clip.h's own
	  // sample_layers_ comment) - a single-layer clip (the overwhelming
	  // majority) writes exactly the one <sample> element a pre-overdub
	  // file already had, so this is backward-compatible with every
	  // existing song on disk.
	  auto & layers = clip.getSampleLayers();
	  for (size_t layer_index = 0; layer_index < layers.size(); layer_index++) {
	    auto & content = layers[layer_index];
	    if (!content.getBuffer()) continue;
	    filesystem::path sample_path(sampleSidecarPath(filename, clip.getId(), static_cast<int>(layer_index)));
	    if (!stageSample(sample_path, content)) return fail("Cannot write sample", sample_path);

	    auto sample_element = doc.NewElement("sample");
	    // Relative to the song's own directory (sample_path.parent_path()'s
	    // own last component, ".samples", joined with the file's own
	    // name) - never an absolute path, matching how the loader resolves
	    // it back the same way.
	    auto relative_path = sample_path.parent_path().filename() / sample_path.filename();
	    sample_element->SetAttribute("file", relative_path.string().c_str());
	    XMLParameterSource sample_parameters(sample_element);
	    content.storeParameters(sample_parameters);
	    clip_element->InsertEndChild(sample_element);
	  }
	} else {
	  auto & pattern = clip.getLeafPattern();
	  auto pattern_element = doc.NewElement("pattern");
	  storePatternContent(doc, pattern_element, pattern, track_tuning);
	  clip_element->InsertEndChild(pattern_element);
	}
	clips_element->InsertEndChild(clip_element);
      }
    }
  }

  if (auto notes = getSongNotes(); !notes.empty()) {
    auto element = doc.NewElement("notes");
    element->SetText(notes.c_str());
    root->InsertEndChild(element);
  }

  // One <scene> per scene position, in order; trailing empty ones aren't written.
  auto named_scenes = sceneCount();
  while (named_scenes > 0 && getSceneName(named_scenes - 1).empty() && getSceneTempo(named_scenes - 1) == 0 && !getSceneTimeSignature(named_scenes - 1).isSet() && !sceneHasFollowData(named_scenes - 1)) named_scenes--;
  if (named_scenes > 0) {
    auto scenes = doc.NewElement("scenes");
    root->InsertEndChild(scenes);
    for (int i = 0; i < named_scenes; i++) {
      auto scene = doc.NewElement("scene");
      if (!getSceneName(i).empty()) scene->SetAttribute("name", getSceneName(i).c_str());
      if (getSceneTempo(i) > 0) scene->SetAttribute("tempo", getSceneTempo(i));
      if (getSceneTimeSignature(i).isSet()) scene->SetAttribute("timeSignature", getSceneTimeSignature(i).toString().c_str());
      if (getSceneFollowAction(i) != FollowAction::NONE) scene->SetAttribute("followAction", followaction::name(getSceneFollowAction(i)));
      for (auto attribute : followaction::kReservedAttributes) {
        auto text = getSceneReservedAttribute(i, attribute);
        if (!text.empty()) scene->SetAttribute(attribute, text.c_str());
      }
      scenes->InsertEndChild(scene);
    }
  }

  // <arrangement> - the one timeline. Each track's own content is grouped
  // under one element per kind ("track" once, not on every child).
  auto arrangement_element = doc.NewElement("arrangement");
  root->InsertEndChild(arrangement_element);
  auto & timeline = compiled->arrangement;

  for (auto & [row, bpm] : getTempoChanges()) {
    auto tempo = doc.NewElement("tempo");
    tempo->SetAttribute("row", row);
    tempo->SetAttribute("bpm", bpm);
    arrangement_element->InsertEndChild(tempo);
  }
  for (auto & [row, signature] : getSignatureChanges()) {
    auto change = doc.NewElement("signature");
    change->SetAttribute("row", row);
    change->SetAttribute("timeSignature", signature.toString().c_str());
    arrangement_element->InsertEndChild(change);
  }
  for (auto & [row, name] : getLocators()) {
    auto locator = doc.NewElement("locator");
    locator->SetAttribute("row", row);
    locator->SetText(name.c_str());
    arrangement_element->InsertEndChild(locator);
  }

  for (auto & [ track_id, pattern ] : timeline.getPatternsByTrack()) {
    auto track = getMasterTrack().getChildByInternalId(track_id);
    assert(track);
    if (!track) continue;

    auto pattern_element = doc.NewElement("pattern");
    pattern_element->SetAttribute("track", trackReferenceText(*this, track_id).c_str());
    storePatternContent(doc, pattern_element, pattern, getTuningForTrack(*track));
    arrangement_element->InsertEndChild(pattern_element);
  }

  // One <instance track row clip> per placement; a stop has no clip.
  for (auto & [ track_id, track_instances ] : timeline.getInstancesByTrack()) {
    if (track_instances.empty()) continue;
    auto track = getMasterTrack().getChildByInternalId(track_id);
    assert(track);
    if (!track) continue;

    auto track_ref = trackReferenceText(*this, track_id);
    for (auto & [ row, clip_id ] : track_instances) {
      auto instance_element = doc.NewElement("instance");
      instance_element->SetAttribute("track", track_ref.c_str());
      instance_element->SetAttribute("row", static_cast<int>(row));
      if (clip_id != "OFF") instance_element->SetAttribute("clip", clip_id.c_str());
      arrangement_element->InsertEndChild(instance_element);
    }
  }

  for (auto & [ track_id, background ] : timeline.getSampleBackgroundsByTrack()) {
    if (!background.getBuffer()) continue;
    auto track = getMasterTrack().getChildByInternalId(track_id);
    assert(track);
    if (!track) continue;

    filesystem::path sample_path(sampleBackgroundSidecarPath(filename, track_id));
    if (!stageSample(sample_path, background)) return fail("Cannot write sample", sample_path);

    auto background_element = doc.NewElement("sampleBackground");
    background_element->SetAttribute("track", trackReferenceText(*this, track_id).c_str());
    auto relative_path = sample_path.parent_path().filename() / sample_path.filename();
    background_element->SetAttribute("file", relative_path.string().c_str());
    arrangement_element->InsertEndChild(background_element);
  }

  for (auto & track : getMasterTrack().getChildren()) {
    storeChildTrack(*track, doc, tracks, getInstrumentPool());
  }

  for (auto & instrument : getInstrumentPool().getInstruments()) {
    storeChildTrack(*instrument, doc, instruments, getInstrumentPool());
  }

  const auto xml = files.staging / "song.xml";
  FILE * output = openFile(xml.string(), "wb");
  if (!output) return fail("Cannot stage song XML", song_path);
  const bool written = doc.SaveFile(output) == XML_SUCCESS && !ferror(output);
  const int closed = fclose(output);
  if (!written || closed != 0) return fail("Cannot write song XML", song_path);
  if (type == fs::file_type::regular) {
    fs::permissions(xml, prior.permissions(), ec);
    if (ec) return fail("Cannot preserve song permissions", song_path);
  }

  if (!files.samples.empty()) {
    fs::create_directories(samples_dir, ec);
    if (ec) return fail("Cannot create sample directory", samples_dir);
    // Publish new sidecars under unused names. The old XML and its samples
    // are still a complete song until the XML rename succeeds.
    for (const auto & [source, destination] : files.samples) {
      fs::rename(source, destination, ec);
      if (ec) return fail("Cannot publish sample", destination);
      ++files.published;
    }
  }
  fs::rename(xml, song_path, ec);
  if (ec) return fail("Cannot replace song XML", song_path);
  files.committed = true;

  // Cleanup is best effort. Only the previous XML's own sidecars are
  // eligible, and only after the new song is readable.
  for (const auto & name : old_names) {
    if (!live_names.count(name)) fs::remove(samples_dir / name, ec);
  }
  return true;
}
  
void
Song::loadParameters(const ParameterSource & input) {
  SongObject::loadParameters(input);

  auto song_tuning = parseTuning(input.get<std::string>("temperament")).value_or(Tuning::EDO53);
  setTuning(song_tuning);

  auto key_text = input.get<std::string>("key");
  setKey(Note::stringToKey(song_tuning, key_text.empty() ? "C" : key_text));

  setScale(scaleFromString(input.get<std::string>("scale")));

  setTempo(input.get<int>("tempo", 90));
  setTimeSignature({4, 4});
  auto signature = TimeSignature::parse(input.get<std::string>("timeSignature"));
  if (signature && signature->isSet()) setTimeSignature(*signature);
  auto running = TimeSignature::parse(input.get<std::string>("transportTimeSignature"));
  if (running && running->isSet())
    setRunningBars({*running, input.get<int>("transportBarOrigin", 0)});
  else
    clearRunningBars();
  setLaunchQuantization(input.get<int>("launchQuantization", 0));
  setSwing(input.get<int>("swing", swing::kStraight));
  setStandardPitch(input.get<float>("standardPitch", kNominalStandardPitchHz));
  setRecordQuantize(input.get<bool>("recordQuantize", false));

  setEarHeight(input.get<float>("earHeight", constants::DEFAULT_EAR_HEIGHT));
  setLimiter(input.get<bool>("limiter", true));
  setFloorReflectionEnabled(input.get<bool>("floorReflection", constants::DEFAULT_FLOOR_REFLECTION_ENABLED));
  setFloorReflectionStrength(input.get<float>("floorReflectionStrength", constants::DEFAULT_FLOOR_REFLECTION_STRENGTH));
  setGroundAbsorption(input.get<float>("groundAbsorption", constants::DEFAULT_GROUND_ABSORPTION));

  // The bus (reverb/delay/...) is not a <song> attribute - it's the
  // <bus> child element, parsed separately in Song::open() (mirroring
  // how <tracks>/<instruments>/<arrangement> are handled there too, not
  // here). resetBusToDefaults() puts both slots back at their compiled
  // defaults first, so a Song object reused for a second open() call
  // doesn't retain a stale bus configuration from whatever it loaded
  // previously.
  resetBusToDefaults();
}

const std::string &
Song::getLocator(int row) const {
  return getArrangement().getLocator(row);
}

void
Song::setLocator(int row, std::string name) {
  Edit edit(*this, "set locator");
  if (name == getLocator(row)) {
    edit.discard();
    return;
  }
  getArrangement().setLocator(row, name);
}

std::map<int, std::string>
Song::getLocators() const {
  return getArrangement().getLocators();
}

int
Song::sceneCount() const {
  auto * children = doc_->get(doc_->root())->children(songschema::kScenesSlot);
  return children ? static_cast<int>(children->size()) : 0;
}

void
Song::clearScenes() {
  Edit edit(*this, "clear scenes");
  while (sceneCount() > 0) doc_->removeChild(doc_->root(), songschema::kScenesSlot, static_cast<size_t>(sceneCount() - 1));
}

doc::NodeId
Song::sceneNode(int scene) const {
  auto * children = doc_->get(doc_->root())->children(songschema::kScenesSlot);
  return scene >= 0 && children && static_cast<size_t>(scene) < children->size() ? (*children)[static_cast<size_t>(scene)] : doc::kNoNode;
}

doc::NodeId
Song::ensureSceneNode(int scene) {
  if (scene < 0) return doc::kNoNode;
  while (sceneCount() <= scene) {
    auto node = doc_->create("scene");
    doc_->insertChild(doc_->root(), songschema::kScenesSlot, static_cast<size_t>(sceneCount()), node);
  }
  return sceneNode(scene);
}

const std::string &
Song::getSceneName(int scene) const {
  return doc::getRef(*doc_, sceneNode(scene), songschema::kSceneName);
}

int
Song::getSceneTempo(int scene) const {
  return doc::get(*doc_, sceneNode(scene), songschema::kSceneTempo);
}

TimeSignature
Song::getSceneTimeSignature(int scene) const {
  auto node = sceneNode(scene);
  return { doc::get(*doc_, node, songschema::kSceneTimeNumerator), doc::get(*doc_, node, songschema::kSceneTimeDenominator) };
}

void
Song::setSceneName(int scene, std::string name) {
  if (scene < 0) return;
  Edit edit(*this, "set scene name");
  doc::set(*doc_, ensureSceneNode(scene), songschema::kSceneName, std::move(name));
}

void
Song::setSceneTempo(int scene, int bpm) {
  if (scene < 0) return;
  Edit edit(*this, "set scene tempo");
  doc::set(*doc_, ensureSceneNode(scene), songschema::kSceneTempo, std::max(bpm, 0));
}

FollowAction
Song::getSceneFollowAction(int scene) const {
  auto value = doc::get(*doc_, sceneNode(scene), songschema::kSceneFollowAction);
  return value >= 0 && value < static_cast<int>(followaction::kNames.size()) ? static_cast<FollowAction>(value) : FollowAction::NONE;
}

void Song::setSceneFollowAction(int scene, FollowAction action) {
  if (scene < 0) return;
  Edit edit(*this, "set scene follow action");
  doc::set(*doc_, ensureSceneNode(scene), songschema::kSceneFollowAction, static_cast<int>(action));
}

std::string
Song::getSceneReservedAttribute(int scene, const char * name) const {
  return doc::getRef(*doc_, sceneNode(scene), doc::Prop<std::string>{name, ""});
}

void Song::setSceneReservedAttribute(int scene, const char * name, std::string text) {
  if (scene < 0) return;
  Edit edit(*this, "set scene follow attribute");
  doc::set(*doc_, ensureSceneNode(scene), doc::Prop<std::string>{name, ""}, std::move(text));
}

bool Song::sceneHasFollowData(int scene) const {
  if (getSceneFollowAction(scene) != FollowAction::NONE) return true;
  for (auto attribute : followaction::kReservedAttributes) {
    if (!getSceneReservedAttribute(scene, attribute).empty()) return true;
  }
  return false;
}

void
Song::setSceneTimeSignature(int scene, TimeSignature signature) {
  if (scene < 0) return;
  Edit edit(*this, "set scene time signature");
  bool valid = signature.isSet() && TimeSignature::validDenominator(signature.denominator);
  auto node = ensureSceneNode(scene);
  doc::set(*doc_, node, songschema::kSceneTimeNumerator, valid ? signature.numerator : 0);
  doc::set(*doc_, node, songschema::kSceneTimeDenominator, valid ? signature.denominator : 0);
}

void
Song::setTimeSignature(TimeSignature signature) {
  if (!signature.isSet() || !TimeSignature::validDenominator(signature.denominator)) return;
  Edit edit(*this, "set time signature");
  doc::set(*doc_, doc_->root(), songschema::kTimeNumerator, signature.numerator);
  doc::set(*doc_, doc_->root(), songschema::kTimeDenominator, signature.denominator);
}

void Song::setLaunchQuantization(int rows) {
  Edit edit(*this, "set launch quantization");
  doc::set(*doc_, doc_->root(), songschema::kLaunchQuantization, std::clamp(rows, 0, kMaxLaunchQuantization));
}

RunningBars
Song::getRunningBars() const {
  return { { read(songschema::kTransportNumerator), read(songschema::kTransportDenominator) }, read(songschema::kTransportOrigin) };
}

void
Song::setRunningBars(RunningBars running) {
  // The audio thread owns the running signature; this is its mirror.
  Edit edit(*this, "mirror running bars", Edit::Kind::STRUCTURE, Edit::Origin::SYNC);
  doc::set(*doc_, doc_->root(), songschema::kTransportNumerator, running.signature.numerator);
  doc::set(*doc_, doc_->root(), songschema::kTransportDenominator, running.signature.denominator);
  doc::set(*doc_, doc_->root(), songschema::kTransportOrigin, running.origin);
}

int
Song::getArrangementLength() const {
  int end = 0;
  auto arrangement = getArrangement();
  for (auto & [ track_id, pattern ] : arrangement.getPatternsByTrack()) end = std::max(end, pattern.getContentEnd());
  for (auto & [ track_id, instances ] : arrangement.getInstancesByTrack()) {
    auto clips = getClips(track_id);
    for (auto & [ row, clip_id ] : instances) {
      int length = 0; // a stop ends content, nothing plays on its row
      if (clip_id != "OFF") length = 1;
      for (auto clip : clips) {
        if (clip.getId() == clip_id) { length = std::max(clip.getLength(), 1); break; }
      }
      end = std::max(end, static_cast<int>(row) + length);
    }
  }
  for (auto & [ track_id, background ] : arrangement.getSampleBackgroundsByTrack()) end = std::max(end, background.getRowCount(getTempo()));
  if (auto last = getLocators(); !last.empty()) end = std::max(end, last.rbegin()->first + 1);
  if (auto last = getTempoChanges(); !last.empty()) end = std::max(end, last.rbegin()->first + 1);
  if (auto last = getSignatureChanges(); !last.empty()) end = std::max(end, last.rbegin()->first + 1);
  return getArrangementBars().roundUpToBar(end);
}

int Song::getArrangementTempoAt(int row) const {
  int bpm = getTempo();
  for (auto & [change_row, change_bpm] : getTempoChanges()) {
    if (change_row > row) break;
    bpm = change_bpm;
  }
  return bpm;
}

void Song::setTempoChange(int row, int bpm) {
  Edit edit(*this, "set tempo change");
  auto changes = getTempoChanges();
  auto it = changes.find(row);
  if (bpm <= 0 ? it == changes.end() : (it != changes.end() && it->second == bpm)) {
    edit.discard();
    return;
  }
  getArrangement().setTempoChange(row, bpm);
}

void Song::setSignatureChange(int row, TimeSignature signature) {
  Edit edit(*this, "set time signature change");
  auto changes = getSignatureChanges();
  auto it = changes.find(row);
  if (!signature.isSet() ? it == changes.end() : (it != changes.end() && it->second == signature)) {
    edit.discard();
    return;
  }
  getArrangement().setSignatureChange(row, signature);
}

std::string
Song::formatPosition(int absolute_row) const {
  auto row = std::max(absolute_row, 0);
  auto bars = getBarsAt(row);
  // Numbering carries on from the bar the running bars began in.
  auto arrangement_bars = getArrangementBars();
  auto running = getRunningBars();
  auto bar = running.isActive() && row >= running.origin ? arrangement_bars.barIndex(running.origin) + bars.barIndex(row) : arrangement_bars.barIndex(row);
  auto in_bar = bars.rowInBar(row);
  return std::to_string(bar + 1) + "." + std::to_string(in_bar / bars.beatRows() + 1) + "." + std::to_string(in_bar % bars.beatRows() + 1);
}

void
Song::storeParameters(ParameterSource & output) const {
  SongObject::storeParameters(output);

  if (getKey() >= 0) output.set("key", Note::keyToString(getTuning(), getKey()));
  if (getScale() != Scale::NONE) output.set("scale", to_string(getScale()));
  output.set("temperament", to_string(getTuning()));
  output.set("tempo", getTempo());
  if (getTimeSignature() != TimeSignature{4, 4}) output.set("timeSignature", getTimeSignature().toString());
  if (getRunningBars().isActive()) {
    output.set("transportTimeSignature", getRunningBars().signature.toString());
    output.set("transportBarOrigin", getRunningBars().origin);
  }
  if (getLaunchQuantization() > 0) output.set("launchQuantization", getLaunchQuantization());
  output.set("swing", getSwing(), swing::kStraight);
  output.set("standardPitch", getStandardPitch(), kNominalStandardPitchHz);
  if (getRecordQuantize()) output.set("recordQuantize", true);

  output.set("earHeight", getEarHeight(), constants::DEFAULT_EAR_HEIGHT);
  if (!getLimiter()) output.set("limiter", false);
  if (getFloorReflectionEnabled() != constants::DEFAULT_FLOOR_REFLECTION_ENABLED) output.set("floorReflection", getFloorReflectionEnabled());
  output.set("floorReflectionStrength", getFloorReflectionStrength(), constants::DEFAULT_FLOOR_REFLECTION_STRENGTH);
  output.set("groundAbsorption", getGroundAbsorption(), constants::DEFAULT_GROUND_ABSORPTION);
}

vector<int>
Song::getRootTrackIds() const {
  return SongStructure(*this).getOrderedTrackIds();
}

vector<int>
Song::getPlayableTrackIds() const {
  SongStructure structure(*this);
  vector<int> ids;
  for (auto id : getRootTrackIds()) {
    if (structure.getBaselineInfo(id).color_ordinal_ >= 0) ids.push_back(id);
  }
  return ids;
}

static void collectClipColumns(const Track & track, const std::vector<int> & playable, bool leave_out_folded, std::vector<int> & out) {
  const size_t before = out.size();
  const bool is_playable = std::find(playable.begin(), playable.end(), track.getInternalId()) != playable.end();
  for (auto & child : track.getChildren()) collectClipColumns(*child, playable, leave_out_folded, out);
  const bool has_tracks = out.size() > before;
  if (leave_out_folded && track.getType() == TrackType::GROUP && track.isCollapsed()) out.resize(before); // folded: the group's column alone
  if (is_playable)
    out.push_back(track.getInternalId());
  else if (track.getType() == TrackType::GROUP && has_tracks)
    out.insert(out.begin() + static_cast<std::ptrdiff_t>(before), track.getInternalId());
}

vector<int>
Song::getClipColumnIds(bool leave_out_folded) const {
  vector<int> ids;
  collectClipColumns(getMasterTrack(), getPlayableTrackIds(), leave_out_folded, ids);
  return ids;
}

bool Song::isGroupTrack(int track_id) const {
  auto track = getMasterTrack().getChildByInternalId(track_id);
  return track && track->getType() == TrackType::GROUP;
}

vector<int>
Song::getPlayableTrackIdsUnder(int track_id) const {
  auto track = getMasterTrack().getChildByInternalId(track_id);
  if (!track) return {};
  if (track->getType() != TrackType::GROUP) return {track_id};
  vector<int> ids;
  for (auto id : getPlayableTrackIds()) {
    if (track->getChildByInternalId(id)) ids.push_back(id);
  }
  return ids;
}

vector<int>
Song::getScaleDegreesWindow(int start_index, int count, bool major_if_none) const {
  auto tuning = getTuning();
  auto key_note_number = getKey();
  auto scale = getScale();
  auto edo_steps = edoStepsFor(tuning);
  if (edo_steps <= 0 || count <= 0) return {}; // no interval structure (Tuning::PERCUSSION) to have degrees of at all

  // Same tonic-pitch-class extraction as LaunchpadManager::resolveNote()'s
  // own comment: getKey() is a full note value with its own baked-in
  // octave (Note::stringToKey()'s own octave-4 default whenever the key
  // text omits one) - only its pitch class matters here.
  auto tonic = key_note_number >= 0 ? ((key_note_number % edo_steps) + edo_steps) % edo_steps : 0;

  const Scale degree_scale = scale == Scale::NONE && major_if_none ? Scale::MAJOR : scale;
  auto degree_names = scaleDegreeNames(degree_scale);
  vector<int> offsets_from_tonic;
  if (auto just = justScale(degree_scale)) {
    // A scale with a gamut: each degree is its ratio's nearest step, the key the
    // tuner gives that ratio. A spelling read in a tuning that ignores the arrow can
    // miss it.
    for (auto i : scaleGamutIndices(degree_scale)) offsets_from_tonic.push_back(just->gamut[i].ratio.steps(edo_steps) % edo_steps);
    std::sort(offsets_from_tonic.begin(), offsets_from_tonic.end());
    offsets_from_tonic.erase(std::unique(offsets_from_tonic.begin(), offsets_from_tonic.end()), offsets_from_tonic.end());
  } else if (degree_names.empty()) {
    // No scale chosen (or Scale::NONE resolved nothing) - the plain
    // chromatic scale instead, one degree per semitone/edo-step, cycling
    // every edo_steps the same way a named scale's own degree list cycles
    // every full pass through it below.
    for (int i = 0; i < edo_steps; i++) offsets_from_tonic.push_back(i);
  } else {
    // Each degree name resolved as its own interval from C under this
    // song's actual tuning (Note::stringToKey(tuning_, name) - stringToKey(tuning_, "C")),
    // then added to the tonic below - see this method's own header
    // comment for why this is what keeps the same degree_names list
    // correct under every tuning rather than needing one hardcoded
    // interval set per one.
    auto c_value = Note::stringToKey(tuning, "C");
    for (auto & name : degree_names) offsets_from_tonic.push_back(Note::stringToKey(tuning, name) - c_value);
  }
  auto n = static_cast<int>(offsets_from_tonic.size());
  if (n <= 0) return {};

  // Deliberately never wrapped mod edo_steps: index i's own value keeps
  // climbing past the octave boundary rather than folding back below the
  // tonic (e.g. a transposed scale's own upper degrees genuinely landing
  // above the octave point), and any index outside the degree list's own
  // [0, n) range cycles back through it one octave (edo_steps) higher or
  // lower per full wrap - so a 7-note scale's own index 7 is always its
  // tonic repeated an octave up, index -1 its own 7th degree an octave
  // down, and so on indefinitely in both directions (this method's own
  // header comment covers the "current scale is octave-periodic"
  // assumption that relies on).
  vector<int> degrees;
  for (int i = 0; i < count; i++) {
    auto index = start_index + i;
    auto wraps = index >= 0 ? index / n : -((-index + n - 1) / n); // floor division, n > 0
    auto within = index - wraps * n;
    degrees.push_back(tonic + offsets_from_tonic[static_cast<size_t>(within)] + wraps * edo_steps);
  }
  return degrees;
}

bool
Song::undo() {
  if (edit_depth_ > 0 || doc_->inGroup()) return false;
  breakTypingRun();
  bool done;
  {
    Edit edit(*this, "undo");
    done = history_.undo(*doc_);
    if (!done) edit.discard();
  }
  history_.finish(*doc_);
  return done;
}

bool
Song::redo() {
  if (edit_depth_ > 0 || doc_->inGroup()) return false;
  breakTypingRun();
  bool done;
  {
    Edit edit(*this, "redo");
    done = history_.redo(*doc_);
    if (!done) edit.discard();
  }
  history_.finish(*doc_);
  return done;
}

Song::EditPlace
Song::placeOf(const std::vector<doc::Op> & ops) const {
  using namespace scoreschema;
  auto & d = *doc_;
  // A clip's scene is its position among its track's clips.
  auto sceneOf = [&d](const doc::Node & clip, const doc::Op * op) {
    if (op) return static_cast<int>(op->index);
    auto parent = d.get(clip.parent);
    auto siblings = parent ? parent->children(clip.parent_slot) : nullptr;
    if (!siblings) return -1;
    auto it = std::find(siblings->begin(), siblings->end(), clip.id);
    return it == siblings->end() ? -1 : static_cast<int>(it - siblings->begin());
  };
  for (auto & op : ops) {
    // An inserted or removed node may be detached, so its parent is the op's.
    bool child_op = op.kind == doc::Op::Kind::INSERT || op.kind == doc::Op::Kind::REMOVE;
    auto node = d.get(child_op ? op.child : op.node);
    auto parent_id = child_op ? op.node : node ? node->parent : doc::kNoNode;
    for (int depth = 0; node && depth < 8; depth++) {
      const std::string & type = node->type;
      if (type == "note" || type == "command") {
        auto row = doc::get(d, node->id, type == "note" ? kNoteRow : kCommandRow);
        auto pattern = d.get(parent_id);
        auto owner = pattern ? d.get(pattern->parent) : nullptr;
        bool note = type == "note";
        auto field = !note ? Field::COMMAND : op.kind == doc::Op::Kind::SET && op.key == kNoteVelocity.key ? Field::VELOCITY
                   : op.kind == doc::Op::Kind::SET && op.key == kNoteDelay.key ? Field::DELAY : Field::NOTE;
        auto column = doc::get(d, node->id, note ? kNoteColumn : kCommandColumn);
        if (owner && owner->type == "clip") return { doc::get(d, owner->id, kClipTrack), row, sceneOf(*owner, nullptr), field, column };
        if (pattern) return { doc::get(d, pattern->id, kPatternTrack), row, -1, field, column };
      } else if (type == "pattern") {
        auto owner = d.get(parent_id);
        if (owner && owner->type == "clip") return { doc::get(d, owner->id, kClipTrack), 0, sceneOf(*owner, nullptr) };
        return { doc::get(d, node->id, kPatternTrack), -1, -1 };
      } else if (type == "instance") {
        return { doc::get(d, node->id, kInstanceTrack), doc::get(d, node->id, kInstanceRow), -1 };
      } else if (type == "clip") {
        int row = depth == 0 && op.kind == doc::Op::Kind::SET && op.key == kClipLength.key ? -1 : 0;
        return {doc::get(d, node->id, kClipTrack), row, sceneOf(*node, child_op && depth == 0 ? &op : nullptr)};
      } else if (auto iid = node->find(tracknodes::kIidKey)) {
        if (auto id = std::get_if<int64_t>(iid)) return { static_cast<int>(*id), -1, -1 };
      }
      node = d.get(parent_id);
      parent_id = node ? node->parent : doc::kNoNode;
    }
  }
  return {};
}
